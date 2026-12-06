import json
from pathlib import Path
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from faces import Faces, display_name, match_face


class FaceTests(unittest.IsolatedAsyncioTestCase):
    def test_unique_match_required(self):
        self.assertEqual(match_face([1., 0.], {'A': [1., 0.], 'B': [0., 1.]}), 'A')
        self.assertEqual(match_face(None, {'A': [1., 0.]}), '')
        self.assertEqual(match_face([1., 0.], {'A': [0., 1.]}), '')
        self.assertEqual(match_face([1., 0.], {'A': [.99, .1], 'B': [.98, .2]}), '')
        with self.assertRaises(ValueError):
            display_name('A\nB')

    async def test_register_match_delete_without_saving_jpeg(self):
        with tempfile.TemporaryDirectory() as path:
            device = SimpleNamespace(config_path=Path(path) / 'config.json', frame=AsyncMock(return_value=b'jpeg-picture'))
            faces = Faces(device)
            faces.encode = Mock(return_value=None)
            with self.assertRaises(ValueError):
                await faces.change('enroll', 'A')
            self.assertFalse(faces.path.exists())
            faces.encode.return_value = [1., 0.]
            self.assertTrue((await faces.change('enroll', 'A'))['enabled'])
            self.assertEqual(faces.path.stat().st_mode & 0o777, 0o600)
            data = json.loads(faces.path.read_text())
            self.assertEqual(data, {'people': {'A': [1., 0.]}})
            self.assertEqual(Faces(device).state()['names'], ['A'])
            with self.assertRaises(ValueError):
                await faces.change('enroll', 'B')
            # There is no switch: matching follows the registrations.
            with self.assertRaises(ValueError):
                await faces.change('enable', False)
            deleted = await faces.change('delete', 'A')
            self.assertEqual((deleted['names'], deleted['enabled']), ([], False))
            self.assertEqual(json.loads(faces.path.read_text())['people'], {})

    def test_an_old_saved_switch_does_not_stop_matching(self):
        with tempfile.TemporaryDirectory() as path:
            device = SimpleNamespace(config_path=Path(path) / 'config.json')
            (Path(path) / 'faces.json').write_text(json.dumps({'enabled': False, 'people': {'A': [1., 0.]}}))
            self.assertTrue(Faces(device).state()['enabled'])

    async def test_management_routes_keep_enrollment_local(self):
        from aiohttp.test_utils import TestClient, TestServer
        from server import Controller, create_app
        with tempfile.TemporaryDirectory() as directory:
            device = Controller('a' * 64, Path(directory) / 'config.json')
            device.command = AsyncMock(return_value={'name': 'こだま'})
            async with TestClient(TestServer(create_app(device))) as client:
                local = await client.get('/api/people')
                self.assertTrue((await local.json())['local'])
                phone = {'X-Forwarded-For': '100.64.0.2', 'X-Stackchan-UI': '1'}
                self.assertEqual(await (await client.get('/api/people', headers=phone)).json(), {'local': False})
                self.assertEqual((await client.post('/api/people', headers=phone, json={'action':'enroll','value':'A'})).status, 403)
                self.assertEqual((await client.get('/api/assistant')).status, 200)
                self.assertEqual((await client.post('/api/assistant', headers=phone, json={'name':'こだま'})).status, 200)
                device.command.assert_awaited_with({'op':'assistant_config','name':'こだま'})
