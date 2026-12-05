import asyncio
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import AsyncMock, patch

import test_control as helpers
import packages


def running(pid):
    path = Path(f'/proc/{pid}/stat')
    return path.exists() and path.read_text().split()[2] != 'Z'


class PackageTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.selection_patch = patch.object(packages.voice, 'SELECTION', self.root / 'plugins.json')
        self.selection_patch.start()
        self.controller = helpers.control.Controller('a' * 64, self.root / 'config.json',
                                                     lambda config: helpers.FakeTransport(config, []))

    async def asyncTearDown(self):
        await self.controller.close()
        self.selection_patch.stop()
        self.temp.cleanup()

    async def test_install_freezes_selection_and_leaves_ble_when_removed(self):
        self.controller.config = {'transport': 'ble', 'ble_address': '00:11:22:33:44:55', 'wifi_host': '192.168.1.42'}
        self.controller.transport = self.controller.factory(self.controller.config)
        runner = AsyncMock(return_value=0)
        manager = packages.Packages(self.controller, runner, self.root / 'job.json')
        selected = ['motion']
        await manager.start('stackchan-voice', 'install', selected)
        self.assertEqual(json.loads(packages.voice.SELECTION.read_text()), ['motion'])
        # The queued build must use its accepted selection, even if the caller
        # or the saved selection changes before execution begins.
        selected.append('ai_chat')
        packages.voice.SELECTION.write_text('[]')
        await manager.task
        runner.assert_awaited_once_with(['./stackchan/voice/flash.sh', '--allow-flash', '--replace-factory-firmware', '--plugins=8'])
        self.assertEqual(manager.job['plugins'], ['motion'])
        self.assertEqual(manager.job['state'], 'done')
        self.assertEqual(self.controller.config['transport'], 'wifi')
        self.assertEqual(json.loads(self.controller.config_path.read_text())['transport'], 'wifi')

    async def test_invalid_selection_does_not_start_or_persist_an_update(self):
        runner = AsyncMock(return_value=0)
        manager = packages.Packages(self.controller, runner)
        for selected in [['microphone'], ['live_voice'], ['autonomy', 'autonomy'], ['shell']]:
            with self.subTest(selected=selected), self.assertRaises(ValueError):
                await manager.start('stackchan-voice', 'install', selected)
        self.assertFalse(packages.voice.SELECTION.exists())
        self.assertIsNone(manager.job)
        self.assertIsNone(manager.task)
        runner.assert_not_awaited()

    async def test_optional_models_require_explicit_selection(self):
        runner = AsyncMock(return_value=0)
        manager = packages.Packages(self.controller, runner, self.root / 'job.json')
        self.assertTrue(next(p for p in manager.inventory()['packages'] if p['id'] == 'local-stt-model')['optional'])
        runner.assert_not_awaited()
        for enabled in [False, None, 1, 'true']:
            with self.assertRaises(ValueError):
                await manager.start('local-stt-model', 'download', optional_enabled=enabled)
        runner.assert_not_awaited()
        await manager.start('local-stt-model', 'download', optional_enabled=True)
        await manager.task
        runner.assert_awaited_once_with(['python3', 'pc/local-ai/download-model.py', 'stt'])

    async def test_native_install_requires_queued_request_and_does_not_replay(self):
        runner = AsyncMock(return_value=0)
        manager = packages.Packages(self.controller, runner, self.root / 'job.json')
        command = AsyncMock(side_effect=[{'state': 'queued', 'request_id': 123, 'mask': 510}, {'ok': True}])
        self.controller.command = command
        with patch.object(manager, 'run', new_callable=AsyncMock):
            await manager.accept_device_request()
            await manager.task
        self.assertEqual(manager.job['device_request'], 123)
        self.assertNotIn('microphone', manager.job['plugins'])
        self.assertEqual(command.call_args_list[1].args[0], {'op': 'device_update_ack', 'request_id': 123, 'state': 2})
        self.controller.command = AsyncMock(side_effect=[{'state': 'queued', 'request_id': 123, 'mask': 1535}, {'ok': True}])
        with patch.object(manager, 'start', new_callable=AsyncMock) as start:
            await manager.accept_device_request()
            start.assert_not_awaited()
        self.assertEqual(self.controller.command.call_args_list[1].args[0]['state'], 3)
        self.controller.command = AsyncMock(side_effect=[{'state': 'queued', 'request_id': 124, 'mask': 2048}, {'ok': True}])
        with patch.object(manager, 'start', new_callable=AsyncMock) as start:
            await manager.accept_device_request()
            start.assert_not_awaited()

    async def test_restart_reserves_update_slot_and_result_survives_restart(self):
        state = self.root / 'job.json'
        manager = packages.Packages(self.controller, AsyncMock(return_value=0), state)
        await manager.start('stackchan-control', 'restart')
        for _ in range(100):
            if manager.job['state'] == 'restarting':
                break
            await asyncio.sleep(.01)
        self.assertEqual(manager.job['state'], 'restarting')
        try:
            with self.assertRaises(ValueError):
                await manager.start('stackchan-voice', 'install')
        finally:
            await manager.close()
        resumed = packages.Packages(self.controller, state_path=state)
        self.assertEqual(resumed.job['state'], 'done')
        self.assertEqual(state.stat().st_mode & 0o777, 0o600)

    async def test_interrupted_update_never_appears_successful(self):
        state = self.root / 'job.json'
        state.write_text(json.dumps({'state': 'running', 'package': 'stackchan-voice', 'action': 'install', 'log': ''}))
        manager = packages.Packages(self.controller, state_path=state)
        self.assertEqual(manager.job['state'], 'error')

    async def test_cancelling_job_terminates_child_processes(self):
        manager = packages.Packages(self.controller)
        manager.job = {'log': ''}
        code = 'import subprocess,sys,time; p=subprocess.Popen([sys.executable,"-c","import time; time.sleep(60)"]); print(p.pid,flush=True); time.sleep(60)'
        task = asyncio.create_task(manager.execute([sys.executable, '-c', code]))
        try:
            for _ in range(100):
                if manager.job['log'].strip():
                    break
                await asyncio.sleep(.01)
            child = int(manager.job['log'].strip())
            self.assertTrue(running(child))
        finally:
            task.cancel()
            with self.assertRaises(asyncio.CancelledError):
                await task
        self.assertFalse(running(child))

    async def test_oversized_output_stops_the_process_and_log_redacts_secrets(self):
        manager = packages.Packages(self.controller)
        manager.job = {'log': ''}
        (self.root / '.env').write_text('WIFI_PASSWORD=test-private-password\n')
        with patch.object(packages, 'ROOT', self.root):
            code = 'print("test-private-password 12:34:56:78:90:AB")'
            self.assertEqual(await manager.execute([sys.executable, '-c', code]), 0)
            self.assertNotIn('test-private-password', manager.job['log'])
            self.assertNotIn('12:34:56:78:90:AB', manager.job['log'])
            pidfile = self.root / 'pid'
            code = 'import os,sys,time; open(sys.argv[1],"w").write(str(os.getpid())); print("x"*2097152,flush=True); time.sleep(60)'
            with self.assertRaises(ValueError):
                await asyncio.wait_for(manager.execute([sys.executable, '-c', code, str(pidfile)]), 5)
            self.assertFalse(running(int(pidfile.read_text())))

    async def test_connected_unversioned_device_does_not_use_stale_install_receipt(self):
        # The local receipt is history; a different connected firmware is authoritative.
        with patch.object(packages, 'ROOT', self.root), patch.object(packages.voice, 'source_id', return_value='current'):
            (self.root / 'stackchan/voice').mkdir(parents=True)
            (self.root / 'stackchan/voice/VERSION').write_text('0.1.1')
            (self.root / '.local/packages').mkdir(parents=True)
            (self.root / '.local/packages/stackchan-voice.json').write_text('{"source_id":"current"}')
            (self.root / 'pc/stackchan-control').mkdir(parents=True)
            (self.root / 'pc/stackchan-control/pyproject.toml').write_text('[project]\nversion="0.1.0"')
            self.controller.connected = True
            self.controller.last_status = {'firmware': 'stackchan-voice-remote-1'}
            self.assertFalse(packages.Packages(self.controller).inventory()['packages'][0]['current'])


class BuildSafetyTests(unittest.TestCase):
    def test_local_start_never_downloads_models(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for relative in ('pc/local-ai/up.sh', 'scripts/lib/common.sh', 'versions.env'):
                destination = root / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_bytes((packages.ROOT / relative).read_bytes())
            commands = root / 'commands'
            commands.mkdir()
            calls = root / 'calls.txt'
            (commands / 'curl').write_text('#!/usr/bin/env bash\nexit 0\n')
            (commands / 'ollama').write_text(
                '#!/usr/bin/env bash\n'
                'printf "%s\\n" "$*" >> "$STACKCHAN_TEST_CALLS"\n'
                'if [[ $1 == show ]]; then exit "$STACKCHAN_TEST_MODEL_MISSING"; fi\n'
                'exit 99\n')
            for command in commands.iterdir():
                command.chmod(0o700)
            for missing in ('0', '1'):
                with self.subTest(model_missing=missing):
                    calls.write_text('')
                    env = os.environ | {'PATH': str(commands) + os.pathsep + os.environ['PATH'],
                                        'LOCAL_LLM_MODEL': 'qwen2.5:3b',
                                        'OLLAMA_MODELS': str(root / '.local/models'),
                                        'STACKCHAN_TEST_CALLS': str(calls),
                                        'STACKCHAN_TEST_MODEL_MISSING': missing}
                    result = subprocess.run(['bash', str(root / 'pc/local-ai/up.sh')], env=env,
                                            capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertEqual(calls.read_text().splitlines(), ['show qwen2.5:3b'])

    def test_plugins_are_opt_in_validated_and_change_the_build_identity(self):
        catalog = packages.voice.plugin_catalog()
        defaults = [item['id'] for item in catalog if item.get('default', True)]
        self.assertNotIn('microphone', defaults)
        self.assertNotIn('live_voice', defaults)
        self.assertEqual(packages.voice.plugin_mask(defaults), 510)
        voice = defaults + ['microphone', 'live_voice']
        self.assertEqual(packages.voice.plugin_mask(voice), 1535)
        self.assertNotEqual(packages.voice.source_id(defaults), packages.voice.source_id(voice))
        for invalid in [['live_voice'], ['microphone'], ['shell'], ['ai_chat', 'ai_chat'], 'ai_chat', ['autonomy', 'autonomy']]:
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                packages.voice.validate_plugins(invalid)
        self.assertEqual(packages.voice.plugins_from_mask(0), [])
        with self.assertRaises(ValueError): packages.voice.plugins_from_mask(2048)

    def test_backup_and_built_binary_must_match_hash_and_size(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            binary = root / 'StackchanVoice.ino.bin'
            binary.write_bytes(b'original')
            digest = hashlib.sha256(binary.read_bytes()).hexdigest()
            marker = root / 'backup.marker'
            marker.write_text(f'backup={binary}\nsha256={digest}\n')
            (root / 'package.json').write_text(json.dumps({'sha256': digest}))
            packages.voice.verify_backup(marker, 8)
            packages.voice.verify_build(root)
            with self.assertRaises(ValueError):
                packages.voice.verify_backup(marker, 16)
            binary.write_bytes(b'corrupt!')
            with self.assertRaises(ValueError):
                packages.voice.verify_backup(marker, 8)
            with self.assertRaises(ValueError):
                packages.voice.verify_build(root)

    def test_build_and_flash_lock_is_exclusive_but_inherited_by_nested_build(self):
        lock = packages.ROOT / 'stackchan/voice/lock.sh'
        setup = 'require_command(){ command -v "$1" >/dev/null; }; die(){ exit 1; }; REPO_ROOT=$1; source "$2"; '
        with tempfile.TemporaryDirectory() as directory:
            command = setup + 'bash -c "$3" lock-nested "$1" "$2" || exit 1; printf "ready\\n"; read -r'
            parent = subprocess.Popen(['bash', '-c', command, 'lock-test', directory, str(lock), setup],
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
            try:
                self.assertEqual(parent.stdout.readline().strip(), 'ready')
                other = subprocess.run(['bash', '-c', setup, 'lock-test', directory, str(lock)], capture_output=True)
                self.assertNotEqual(other.returncode, 0)
            finally:
                parent.communicate('\n', timeout=3)
            unlocked = subprocess.run(['bash', '-c', setup, 'lock-test', directory, str(lock)], capture_output=True)
            self.assertEqual(unlocked.returncode, 0)


if __name__ == '__main__':
    unittest.main()
