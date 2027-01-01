import asyncio
import importlib.util
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import sys
from unittest.mock import AsyncMock, patch

from aiohttp.test_utils import TestClient, TestServer

BASE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BASE))
spec = importlib.util.spec_from_file_location("stackchan_control", BASE / "server.py")
control = importlib.util.module_from_spec(spec)
spec.loader.exec_module(control)


class ValidationTests(unittest.TestCase):
    def test_timer_commands_are_bounded_and_require_current_revision(self):
        state = dict(op='timer', action='status')
        start = dict(op='timer', action='start', seconds=60, label='休憩', revision=0)
        for data in [state, start, *(dict(op='timer', action=op, revision=0xffffffff)
                                    for op in ('pause', 'resume', 'snooze', 'cancel'))]:
            self.assertEqual(control.validate_command(data), data)
        for data in [state | {'seconds': 0}, state | {'action': 'cancel'}, start | {'action': 'pause'},
                     start | {'revision': -1}, start | {'revision': True}, start | {'seconds': 86401},
                     start | {'seconds': False}, start | {'seconds': 0}, start | {'label': 'あ' * 25},
                     start | {'label': 'x\0y'}, start | {'label': 'x\ny'}, start | {'label': 2}]:
            with self.subTest(data=data), self.assertRaises(ValueError):
                control.validate_command(data)

    @unittest.skipUnless(shutil.which('g++'), 'C++ compiler unavailable')
    def test_timer_speech_expiry_pause_snooze_and_clock_wrap(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'timer-policy-test'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            str(BASE / 'tests/timer_policy_test.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_microphone_settings_reject_wrong_types_bounds_and_steps(self):
        valid = {'op': 'mic_config', 'gain': 125, 'sensitivity': 4, 'silence_ms': 1500, 'wait_start_ms': 4000, 'max_record_ms': 8000}
        self.assertEqual(control.validate_command(valid), valid)
        for source in ('internal', 'pdm_b'):
            self.assertEqual(control.validate_command(valid | {'source': source}), valid | {'source': source})
        for source in (None, 0, True, 'gpio8', 'pdm', {}):
            with self.subTest(source=source), self.assertRaises(ValueError):
                control.validate_command(valid | {'source': source})
        for key, value in [('gain', True), ('gain', 101), ('gain', 301), ('gain', 25), ('gain', 100.0),
                           ('sensitivity', 0), ('sensitivity', 6), ('silence_ms', 1100), ('silence_ms', 5250),
                           ('wait_start_ms', 0), ('wait_start_ms', 11000), ('max_record_ms', 3000), ('max_record_ms', 21000)]:
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                control.validate_command(valid | {key: value})
        with self.assertRaises(ValueError):
            control.validate_command({'op': 'mic_config'})

    def test_microphone_trial_requires_explicit_mode_and_cancel_id(self):
        for command in ({'op': 'mic_calibrate', 'level_only': True}, {'op': 'mic_calibrate', 'level_only': False},
                        {'op': 'mic_cancel', 'trial_id': 7}):
            self.assertEqual(control.validate_command(command), command)
        for command in ({'op': 'mic_calibrate'}, {'op': 'mic_calibrate', 'level_only': 0},
                        {'op': 'mic_calibrate', 'level_only': False, 'phrase': 'overridden'},
                        {'op': 'mic_cancel', 'trial_id': True}, {'op': 'mic_cancel', 'trial_id': 0},
                        {'op': 'mic_cancel', 'trial_id': 2**32}):
            with self.subTest(command=command), self.assertRaises(ValueError):
                control.validate_command(command)

    def test_behavior_and_period_validation(self):
        valid = {'op': 'behavior_config', 'sleep_enabled': True, 'sleep_after_s': 180, 'dim_percent': 10,
                 'history_mode': 2, 'voice_mode': 0, 'autonomy_mode': 0, 'autonomy_interval_s': 60}
        self.assertEqual(control.validate_command(valid), valid)
        for mode in (1, 2, 3):  # tap, call, both
            self.assertEqual(control.validate_command(valid | {'voice_mode': mode})['voice_mode'], mode)
        follow = valid | {'follow_mode': 2, 'follow_minutes': 10}
        self.assertEqual(control.validate_command(follow), follow)
        for wake_only, voice_lights in ((0, 1), (1, 0)):
            voice = follow | {'wake_only': wake_only, 'voice_lights': voice_lights}
            self.assertEqual(control.validate_command(voice), voice)
        for key, value in [('sleep_enabled', 1), ('sleep_after_s', 0), ('dim_percent', 100), ('history_mode', 3),
                           ('voice_mode', True), ('voice_mode', 4), ('autonomy_mode', -1), ('autonomy_interval_s', 1),
                           ('follow_mode', 3), ('follow_mode', True), ('follow_minutes', 0), ('follow_minutes', 60),
                           ('follow_minutes', '3'), ('sensor_actions', [1, 3, 3, 4, 2, 0]),
                           ('sensor_actions', [1, 3, 3, 4, 2, 0, 7]), ('sensor_actions', [1, 3, 3, 4, 2, 0, True]),
                           ('sensor_actions', '1334200'), ('wake_only', 2), ('wake_only', True),
                           ('voice_lights', -1), ('voice_lights', '1')]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                control.validate_command(valid | {key: value})
        sensors = valid | {'sensor_actions': [1, 3, 3, 4, 2, 5, 6]}
        self.assertEqual(control.validate_command(sensors), sensors)
        self.assertEqual(control.validate_command({'op': 'sensor_test', 'event': 'head_tap'}),
                         {'op': 'sensor_test', 'event': 'head_tap'})
        self.assertEqual(control.validate_command({'op': 'sensors'}), {'op': 'sensors'})
        for event in (None, 'head', 0):
            with self.subTest(event=event), self.assertRaises(ValueError):
                control.validate_command({'op': 'sensor_test', 'event': event})
        for op in ('usage', 'listening_stats'):
            self.assertEqual(control.validate_command({'op': op, 'from': 20240229, 'to': 20240301})['from'], 20240229)
            for values in [{'from': 20260229}, {'from': True}, {'from': 20261301}, {'from': 20261202, 'to': 20261101}]:
                with self.subTest(op=op, values=values), self.assertRaises(ValueError):
                    control.validate_command({'op': op} | values)
        for index in [-1, 4, True, '0']:
            with self.assertRaises(ValueError):
                control.validate_command({'op': 'history', 'index': index})

    @unittest.skipUnless(shutil.which('g++'), 'C++ compiler unavailable')
    def test_continuous_wake_audio_and_memory_limits(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'wake-policy-test'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            str(BASE / 'tests/wake_policy_test.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    @unittest.skipUnless(shutil.which('g++'), 'C++ compiler unavailable')
    def test_sleep_autonomy_and_daily_ledger(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'behavior-policy-test'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            str(BASE / 'tests/behavior_policy_test.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    @unittest.skipUnless(shutil.which('g++'), 'C++ compiler unavailable')
    def test_head_touch_shake_hand_and_room_light_events(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'sensor-policy-test'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            str(BASE / 'tests/sensor_policy_test.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    @unittest.skipUnless(shutil.which('g++'), 'C++ compiler unavailable')
    def test_memory_consolidation_retention_and_quote_provenance(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'memory-policy-test'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                            str(BASE / 'tests/memory_policy_test.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    def test_memory_operations_reject_unknown_records_and_indices(self):
        self.assertEqual(control.validate_command({'op': 'memory', 'index': 8191})['index'], 8191)
        self.assertEqual(control.validate_command({'op': 'memory_config', 'organize_mode': 1})['organize_mode'], 1)
        for op in ('memory_summary', 'brain'):
            self.assertEqual(control.validate_command({'op': op}), {'op': op})
        for command in [{'op': 'memory', 'index': -1}, {'op': 'memory', 'index': 8192},
                        {'op': 'memory_config', 'organize_mode': 2}, {'op': 'memory_config', 'organize_mode': True},
                        {'op': 'memory_config'},
                        {'op': 'memory_delete', 'entry_id': 0}, {'op': 'memory_delete', 'entry_id': True}]:
            with self.assertRaises(ValueError):
                control.validate_command(command)
        self.assertEqual(control.validate_command({'op': 'memory_delete', 'entry_id': 1}), {'op': 'memory_delete', 'entry_id': 1})

    def test_chat_accepts_japanese_and_rejects_empty_or_oversized_messages(self):
        self.assertEqual(control.validate_command({'op': 'chat', 'text': '  こんにちは  '}),
                         {'op': 'chat', 'text': 'こんにちは'})
        self.assertEqual(len(control.validate_command({'op': 'chat', 'text': 'あ' * 80})['text']), 80)
        for text in (' ', None, 123, 'あ' * 81, '🙂' * 80):
            with self.subTest(text=text), self.assertRaises(ValueError):
                control.validate_command({'op': 'chat', 'text': text})
    def test_positions_are_bounded_and_numeric(self):
        for values in ({"yaw": 61, "pitch": 45}, {"yaw": 0, "pitch": -1},
                       {"yaw": math.nan, "pitch": 45}, {"yaw": True, "pitch": 45},
                       {"yaw": 0, "pitch": "45"}, {"yaw": 0},
                       {"yaw": 0, "pitch": 45, "speed": 46}):
            with self.subTest(values=values), self.assertRaises(ValueError):
                control.validate_command({"op": "move", **values})
        self.assertEqual(control.validate_command({"op": "home"})["pitch"], 0)
        self.assertEqual(control.validate_command({"op": "stop", "token": "injected"}), {"op": "stop"})

    def test_targets_cannot_be_urls_or_arbitrary_public_services(self):
        for host in ("https://192.168.1.1", "127.0.0.1", "169.254.169.254", "8.8.8.8", "example.com", "192.168.1.1:22"):
            with self.subTest(host=host), self.assertRaises(ValueError):
                control.validate_config({"wifi_host": host})
        for host in ("192.168.1.42", "100.100.1.2", "stackchan-voice.local"):
            self.assertEqual(control.validate_config({"wifi_host": host})["wifi_host"], host)
        with self.assertRaises(ValueError):
            control.validate_config({"transport": "ble"})

    @unittest.skipUnless(shutil.which("g++"), "C++ compiler unavailable")
    def test_menu_waits_for_frame_and_resumes_without_suspended_locks(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / 'render-policy-test'
            subprocess.run(['g++', '-std=c++17', '-pthread', '-Wall', '-Wextra', '-Werror',
                            str(BASE / 'tests/render_policy_test.cpp'), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=10)

    @unittest.skipUnless(shutil.which("g++"), "C++ compiler unavailable")
    def test_firmware_bounds_rate_and_deadman_rollover(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = Path(directory) / "policy-test"
            source = BASE / "tests/remote_policy_test.cpp"
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


class FakeTransport:
    def __init__(self, config, events, reject=False):
        self.kind = config["transport"]
        self.events = events
        self.reject = reject

    async def request(self, body):
        self.events.append((self.kind, body["op"]))
        if self.reject:
            raise OSError("offline")
        return {"ok": True, "id": body["id"], "firmware": "stackchan-voice-remote-1", "servo_ready": True,
                "active": body["op"] == "move", "yaw": 0, "pitch": 45, "reason": "idle"}

    async def close(self):
        self.events.append((self.kind, "close"))


class ControllerTests(unittest.IsolatedAsyncioTestCase):
    async def test_microphone_api_relays_settings_without_motion_commands(self):
        client = TestClient(TestServer(control.create_app(self.controller)))
        await client.start_server()
        # Use the allowed host while TestServer binds a random local port.
        headers = {'Host': '127.0.0.1', 'X-Stackchan-UI': '1'}
        try:
            self.assertEqual((await client.get('/api/microphone', headers=headers)).status, 200)
            values = {'gain': 125, 'sensitivity': 4, 'silence_ms': 1500, 'wait_start_ms': 4000, 'max_record_ms': 8000}
            self.assertEqual((await client.post('/api/microphone', headers=headers, json=values)).status, 200)
            self.assertEqual((await client.post('/api/microphone', headers=headers, json=values | {'source': 'pdm_b'})).status, 200)
            self.assertEqual(self.events, [('wifi', 'mic_settings'), ('wifi', 'mic_config'), ('wifi', 'mic_config')])
            for invalid in [[], values | {'gain': True}, values | {'op': 'home'}, values | {'source': 'unknown'},
                            values | {'source': 'pdm_b', 'pin': 8}]:
                self.assertEqual((await client.post('/api/microphone', headers=headers, json=invalid)).status, 400)
        finally:
            await client.close()

    async def test_memory_page_reads_entries_once_and_supports_old_firmware(self):
        client = TestClient(TestServer(control.create_app(self.controller)))
        await client.start_server()
        transport = self.controller.transport
        replies = {'memory_summary': {'count': 2, 'capacity': 8192, 'percent': 0, 'organize_mode': 'auto',
                                      'organize_needed': False, 'save_state': 'saved', 'revision': 7, 'available': True},
                   'brain': {'mood': 10, 'salience': [35, 25, 25], 'kind_bias': [20, 25, 30, 15, 10]}}
        original = transport.request

        async def device(body):
            reply = await original(body)
            if body['op'] in replies:
                return reply | replies[body['op']]
            if body['op'] == 'memory':
                return reply | {'count': 2, 'entry_id': body['index'] + 1, 'text': f"記憶{body['index']}", 'kind': 'fact'}
            return reply
        transport.request = device
        try:
            data = await (await client.get('/api/memory')).json()
            self.assertEqual([entry['text'] for entry in data['entries']], ['記憶0', '記憶1'])
            self.assertEqual((data['count'], data['organize_mode'], data['self']['mood']), (2, 'auto', 10))
            self.events.clear()
            await client.get('/api/memory')  # same revision: no entry reads
            self.assertEqual([op for _, op in self.events], ['memory_summary', 'brain'])

            async def old_device(body):
                reply = await original(body)
                if body['op'] in replies:
                    return {'ok': False, 'id': body['id'], 'error': 'unknown_operation'}
                return reply | ({'count': 1, 'capacity': 8, 'entry_id': 1, 'text': '古い記憶'} if body['op'] == 'memory' else {})
            transport.request = old_device
            data = await (await client.get('/api/memory')).json()
            self.assertEqual((data['capacity'], data['self'], data['entries'][0]['text']), (8, None, '古い記憶'))
        finally:
            await client.close()

    async def test_read_only_information_never_wakes_or_renews_motion(self):
        client = TestClient(TestServer(control.create_app(self.controller)))
        await client.start_server()
        try:
            for path in ['/api/hardware', '/api/budget', '/api/usage?from=20261201&to=20261202',
                         '/api/listening-stats?from=2026-12-01&to=2026-12-02', '/api/behavior', '/api/history', '/api/memory']:
                self.assertEqual((await client.get(path)).status, 200)
            self.assertEqual(self.events, [('wifi', op) for op in ['hardware', 'budget', 'usage', 'listening_stats', 'behavior_settings', 'history',
                                                                   'memory_summary', 'brain']])
            self.assertEqual((await client.get('/api/usage?from=2026-02-29')).status, 400)
            self.assertEqual((await client.get('/api/listening-stats?from=2026-02-29')).status, 400)
            self.assertEqual((await client.get('/api/listening-stats?from=20261203&to=20261202')).status, 400)
            self.assertEqual((await client.post('/api/behavior', json=[] , headers={'X-Stackchan-UI': '1'})).status, 400)
        finally:
            await client.close()

    async def asyncSetUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.selection_patch = patch('packages.voice.SELECTION', Path(self.directory.name) / 'plugins.json')
        self.selection_patch.start()
        self.events = []
        self.controller = control.Controller("a" * 64, Path(self.directory.name) / "config.json",
                                             lambda config: FakeTransport(config, self.events))

    async def asyncTearDown(self):
        await self.controller.close()
        self.selection_patch.stop()
        self.directory.cleanup()

    async def test_package_update_stops_and_blocks_control_until_transport_is_recreated(self):
        from packages import Packages
        entered = asyncio.Event()
        release = asyncio.Event()
        original = self.controller.transport
        async def run(arguments):
            self.assertEqual(arguments, ['./stackchan/voice/flash.sh', '--allow-flash', '--replace-factory-firmware', '--plugins=510'])
            self.assertTrue(self.controller.maintenance)
            self.assertEqual(self.events[:3], [('wifi', 'stop'), ('wifi', 'stop'), ('wifi', 'close')])
            entered.set()
            await release.wait()
            return 1
        packages = Packages(self.controller, run)
        await packages.start('stackchan-voice', 'install')
        await asyncio.wait_for(entered.wait(), timeout=2)
        with self.assertRaises(ValueError):
            await packages.start('stackchan-docs', 'build')
        with self.assertRaises(ValueError):
            await self.controller.command({'op': 'home'})
        release.set()
        await packages.task
        self.assertEqual(packages.job['state'], 'error')
        self.assertFalse(self.controller.maintenance)
        self.assertIsNot(self.controller.transport, original)
        await self.controller.command({'op': 'status'})

    async def test_package_api_cannot_execute_arbitrary_commands(self):
        from packages import Packages
        runner = AsyncMock(return_value=0)
        packages = Packages(self.controller, runner)
        for package, action in [('shell', 'rm'), ('stackchan-voice', 'install; echo bad'), ('../stackchan-voice', 'build')]:
            with self.assertRaises(ValueError):
                await packages.start(package, action)
        runner.assert_not_awaited()
        await packages.start('stackchan-docs', 'build')
        await packages.task
        self.assertEqual(packages.job['state'], 'done')
        runner.assert_awaited_once_with(['mkdocs', 'build', '--strict'])

    async def test_switch_stops_old_transport_before_connecting_new(self):
        await self.controller.command({"op": "move", "yaw": 10, "pitch": 40})
        await self.controller.configure({"transport": "ble", "ble_address": "00:11:22:33:44:55"})
        self.assertEqual(self.events, [("wifi", "move"), ("wifi", "stop"), ("wifi", "close"), ("ble", "status")])
        self.assertEqual(json.loads(self.controller.config_path.read_text())["transport"], "ble")
        self.assertEqual(self.controller.config_path.stat().st_mode & 0o777, 0o600)

    async def test_failed_switch_does_not_save_broken_connection(self):
        self.controller.factory = lambda config: FakeTransport(config, self.events, reject=config["transport"] == "ble")
        with self.assertRaises(OSError):
            await self.controller.configure({"transport": "ble", "ble_address": "00:11:22:33:44:55"})
        self.assertEqual(self.controller.config["transport"], "wifi")
        self.assertFalse(self.controller.config_path.exists())
        self.assertFalse(self.controller.connected)
        self.assertIn(("ble", "close"), self.events)

    async def test_switch_retries_only_candidate_status_after_transient_failure(self):
        attempts = 0
        def factory(config):
            nonlocal attempts
            attempts += 1
            return FakeTransport(config, self.events, reject=attempts == 1)
        self.controller.factory = factory
        result = await self.controller.configure({'transport':'ble', 'ble_address':'00:11:22:33:44:55'})
        self.assertTrue(result['ok'])
        self.assertEqual(attempts, 2)
        self.assertEqual(self.events, [('wifi','stop'),('wifi','close'),('ble','status'),('ble','close'),('ble','status')])

    async def test_service_never_renews_motion_without_browser(self):
        await self.controller.command({"op": "move", "yaw": 10, "pitch": 40})
        await asyncio.sleep(1.05)
        await self.controller.command({"op": "status"})
        self.assertEqual(self.events, [("wifi", "move"), ("wifi", "status")])

    async def test_stale_ble_reply_is_rejected(self):
        async def stale(body):
            return {"ok": True, "id": body["id"] - 1}
        self.controller.transport.request = stale
        with self.assertRaisesRegex(ValueError, "応答"):
            await self.controller.command({"op": "status"})

    async def test_chat_jobs_and_errors_are_relayed_without_motor_heartbeats(self):
        count = 0
        async def reply(body):
            nonlocal count
            count += 1
            self.assertIn(body['op'], ('chat', 'chat_status'))
            return {'ok': True, 'id': body['id'], 'firmware': 'stackchan-voice-remote-1',
                    'chat_id': 1, 'chat_state': 'pending' if count == 1 else 'done', 'answer': 'こんにちは'}
        self.controller.transport.request = reply
        client = TestClient(TestServer(control.create_app(self.controller)))
        await client.start_server()
        try:
            response = await client.post('/api/chat', json={'text': 'こんにちは'}, headers={'X-Stackchan-UI': '1'})
            self.assertEqual((await response.json())['chat_state'], 'pending')
            response = await client.get('/api/chat')
            self.assertEqual((await response.json())['answer'], 'こんにちは')
            self.assertEqual(count, 2)
            response = await client.post('/api/chat', json={'text': ''}, headers={'X-Stackchan-UI': '1'})
            self.assertEqual(response.status, 400)
            self.assertEqual(count, 2)
        finally:
            await client.close()

    async def test_video_rejects_arbitrary_paths_before_network_access(self):
        with self.assertRaises(ValueError):
            await self.controller.frame('../config')

    async def test_ble_japanese_payload_fits_gatt_and_round_trips(self):
        transport = control.BleTransport({'ble_address': '00:11:22:33:44:55'})
        transport.client = AsyncMock()
        transport.client.is_connected = True
        transport.client.read_gatt_char.return_value = b'{"ok":true}'
        text = 'あ' * 80
        await transport.request({'op': 'chat', 'id': 1, 'token': 'a' * 64, 'text': text})
        payload = transport.client.write_gatt_char.call_args.args[1]
        self.assertLessEqual(len(payload), 512)
        self.assertEqual(json.loads(payload)['text'], text)

    async def test_ble_eof_on_disconnect_does_not_block_wifi_switch(self):
        transport = control.BleTransport({'ble_address': '00:11:22:33:44:55'})
        client = AsyncMock()
        client.is_connected = True
        client.disconnect.side_effect = EOFError()
        transport.client = client
        transport.request = self.controller.transport.request
        self.controller.transport = transport
        result = await self.controller.configure({'transport': 'wifi', 'wifi_host': '192.168.1.42'})
        self.assertTrue(result['ok'])
        self.assertIsNone(transport.client)
        client.disconnect.assert_awaited_once()

    async def test_wifi_does_not_expand_japanese_beyond_device_limit(self):
        transport = control.WifiTransport({'wifi_host': '192.168.1.42'})
        with patch.object(control.ClientSession, 'post', side_effect=OSError('test')):
            with self.assertRaises(OSError):
                await transport.request({'op': 'chat'})
        try:
            payload = transport.session.json_serialize({'op': 'chat', 'id': 1, 'token': 'a' * 64, 'text': 'あ' * 80})
            self.assertLessEqual(len(payload.encode()), 512)
        finally:
            await transport.close()

    async def test_http_blocks_cross_origin_and_bad_commands(self):
        client = TestClient(TestServer(control.create_app(self.controller)))
        await client.start_server()
        try:
            response = await client.post('/api/command', json={"op": "home"})
            self.assertEqual(response.status, 403)
            response = await client.post('/api/command', json={"op": "home"}, headers={"X-Stackchan-UI": "1", "Origin": "https://example.com"})
            self.assertEqual(response.status, 403)
            response = await client.get('/api/config', headers={"Host": "example.com"})
            self.assertEqual(response.status, 403)
            response = await client.post('/api/command', json={"op": "move", "yaw": 999, "pitch": 45}, headers={"X-Stackchan-UI": "1"})
            self.assertEqual(response.status, 400)
            self.assertFalse(self.events)
            response = await client.get('/api/config')
            self.assertNotIn(self.controller.token, await response.text())
            response = await client.post('/api/command', json={"op": "home"}, headers={"X-Stackchan-UI": "1"})
            self.assertEqual(response.status, 200)
            self.assertTrue((await response.json())["servo_ready"])
        finally:
            await client.close()

    async def test_remote_browsers_cannot_redirect_the_key_or_start_updates(self):
        class Request:
            def __init__(self, peer, headers=None):
                self.transport = self
                self.peer = peer
                self.headers = headers or {}

            def get_extra_info(self, name):
                return self.peer if name == 'peername' else None

        self.assertTrue(control.is_local_operator(Request(('127.0.0.1', 50000))))
        self.assertFalse(control.is_local_operator(Request(('100.64.0.9', 50000))))
        self.assertFalse(control.is_local_operator(Request(None)))
        # `tailscale serve` arrives over loopback but identifies itself as a proxy.
        self.assertFalse(control.is_local_operator(Request(('127.0.0.1', 50000), {'X-Forwarded-For': '100.64.0.9'})))

        client = TestClient(TestServer(control.create_app(self.controller)))
        await client.start_server()
        local = {'X-Stackchan-UI': '1'}
        remote = local | {'X-Forwarded-For': '100.64.0.9'}
        saved = dict(self.controller.config)
        try:
            for target in [{'wifi_host': '100.64.0.9'}, {'transport': 'ble', 'ble_address': '00:11:22:33:44:55'}]:
                response = await client.post('/api/config', json=saved | target, headers=remote)
                self.assertEqual(response.status, 403)
                self.assertIn('このPC', (await response.json())['error'])
            self.assertEqual(self.events, [])
            self.assertEqual(self.controller.config, saved)
            # Reconnecting to the saved target is still allowed from a phone.
            self.assertEqual((await client.post('/api/config', json=saved, headers=remote)).status, 200)

            with patch('packages.Packages.start', new=AsyncMock(return_value={})) as start:
                response = await client.post('/api/packages', json={'package': 'stackchan-voice', 'action': 'install'}, headers=remote)
                self.assertEqual(response.status, 403)
                start.assert_not_awaited()
                response = await client.post('/api/packages', json={'package': 'stackchan-docs', 'action': 'build'}, headers=local)
                self.assertEqual(response.status, 200)
                start.assert_awaited_once()

            response = await client.post('/api/config', json=saved | {'wifi_host': '192.168.1.42'}, headers=local)
            self.assertEqual(response.status, 200)
            self.assertEqual(self.controller.config['wifi_host'], '192.168.1.42')
        finally:
            await client.close()

    async def test_device_refusal_keeps_the_link_connected(self):
        class Refusing(FakeTransport):
            def __init__(self, config, events, error):
                super().__init__(config, events)
                self.error = error

            async def request(self, body):
                self.events.append((self.kind, body["op"]))
                return {"ok": False, "id": body["id"], "error": self.error}

        self.controller.transport = Refusing(self.controller.config, self.events, 'feature_not_installed')
        with self.assertRaises(ValueError):
            await self.controller.command({'op': 'memory', 'index': 0})
        # The device answered, so it is reachable: the launcher must not show it as offline.
        self.assertTrue(self.controller.connected)

        self.controller.transport = Refusing(self.controller.config, self.events, 'unauthorized')
        with self.assertRaises(ValueError):
            await self.controller.command({'op': 'status'})
        self.assertFalse(self.controller.connected)

        # An oversized request is rejected on the PC and never reaches the device.
        sent = len(self.events)
        with self.assertRaises(control.RequestTooLong):
            await self.controller._send(self.controller.transport, {'op': 'chat', 'text': 'x' * 600})
        self.assertEqual(len(self.events), sent)


class SecondStartTests(unittest.TestCase):
    def serve(self, body):
        import http.server
        import threading

        class Page(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(200)
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        server = http.server.HTTPServer(('127.0.0.1', 0), Page)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server.server_address[1]

    def test_recognises_only_this_app_on_the_port(self):
        self.assertTrue(control.already_running(self.serve(b'<html><title>StackChanAKFM \xe7\xae\xa1\xe7\x90\x86</title>')))
        self.assertFalse(control.already_running(self.serve(b'<html><title>other</title>')))
        closed = self.serve(b'')
        self.assertFalse(control.already_running(closed + 1 if closed < 65535 else closed - 1))


if __name__ == '__main__':
    unittest.main()
