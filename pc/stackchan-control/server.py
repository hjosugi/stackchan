"""StackChan Voice control UI. The PC owns Wi-Fi/BLE; browsers never receive the key."""
from __future__ import annotations

import argparse
import asyncio
import contextlib
import errno
import ipaddress
import json
import logging
import os
from pathlib import Path
import re
import subprocess
import time
from urllib.parse import urlsplit
from urllib.request import ProxyHandler, build_opener

from aiohttp import ClientError, ClientSession, ClientTimeout, TCPConnector, web
from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError
from voice_agent import watch_agent
from faces import Faces
from packages import Packages
from protocol import DEFAULT_CONFIG, validate_config, validate_command

ROOT = Path(__file__).resolve().parents[2]
STATIC = Path(__file__).with_name("static")
SERVICE = "9c2a0001-cc26-4a80-bb17-6a4a19ef43a1"
COMMAND = "9c2a0002-cc26-4a80-bb17-6a4a19ef43a1"
REPLY = "9c2a0003-cc26-4a80-bb17-6a4a19ef43a1"
# `tailscale serve` and other reverse proxies reach this server over loopback,
# but always add at least one of these headers.
PROXY_HEADERS = ("Forwarded", "X-Forwarded-For", "X-Forwarded-Host", "X-Real-IP", "Via", "Tailscale-User-Login")


class RequestTooLong(ValueError):
    """Rejected on the PC before anything was sent."""


class DeviceRefused(ValueError):
    """The device answered this request and declined it, so the link itself works."""


def is_local_operator(request):
    """True only for a browser on this PC, talking to the loopback socket directly."""
    peer = request.transport.get_extra_info("peername") if request.transport else None
    try:
        loopback = ipaddress.ip_address(peer[0]).is_loopback
    except (TypeError, ValueError, IndexError):
        return False
    return loopback and not any(name in request.headers for name in PROXY_HEADERS)


class WifiTransport:
    def __init__(self, config):
        self.host = config["wifi_host"]
        self.session = None

    async def request(self, body):
        if self.session is None:
            self.session = ClientSession(timeout=ClientTimeout(total=3),
                                         json_serialize=lambda value: json.dumps(value, ensure_ascii=False, separators=(",", ":")))
        async with self.session.post(f"http://{self.host}/api/remote", json=body, allow_redirects=False) as response:
            response.raise_for_status()
            return await response.json()

    async def close(self):
        if self.session:
            await self.session.close()


class BleTransport:
    def __init__(self, config):
        self.address = config["ble_address"]
        self.client = None

    async def request(self, body):
        try:
            if self.client is None or not self.client.is_connected:
                self.client = BleakClient(self.address, timeout=8, services=[SERVICE])
                await self.client.connect()
            payload = json.dumps(body, separators=(",", ":"), ensure_ascii=False).encode()
            await self.client.write_gatt_char(COMMAND, payload, response=True)
            # ESP32's callback completes the reply before acknowledging the write.
            raw = await self.client.read_gatt_char(REPLY)
            return json.loads(raw)
        except (EOFError, OSError, BleakError):
            await self.close()
            raise

    async def close(self):
        client, self.client = self.client, None
        if client and client.is_connected:
            # BlueZ/dbus-fast can report EOF after the peer has disconnected.
            # Never retain that broken client or block a switch to Wi-Fi on it.
            with contextlib.suppress(EOFError, OSError, BleakError):
                async with asyncio.timeout(5):
                    await client.disconnect()


class Controller:
    def __init__(self, token, config_path, factory=None):
        self.token = token
        self.config_path = Path(config_path)
        self.config = DEFAULT_CONFIG.copy()
        if self.config_path.exists():
            self.config = validate_config(json.loads(self.config_path.read_text()))
        self.factory = factory or (lambda config: BleTransport(config) if config["transport"] == "ble" else WifiTransport(config))
        self.transport = self.factory(self.config)
        self.lock = asyncio.Lock()
        self.counter = 0
        self.connected = False
        self.last_status = None
        self.video_lock = asyncio.Lock()
        self.video_session = None
        self.maintenance = False

    async def _send(self, transport, command):
        self.counter += 1
        request_id = self.counter
        payload = command | {"token": self.token, "id": request_id}
        if len(json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode()) > 512:
            raise RequestTooLong("送信する文章をもう少し短くしてください。")
        async with asyncio.timeout(12):
            reply = await transport.request(payload)
        if not isinstance(reply, dict) or reply.get("id") != request_id:
            raise ValueError("本体からの応答を確認できません。再接続してください。")
        if not reply.get("ok"):
            messages = {"unauthorized": "本体とPCの通信キーが一致しません。同じ環境で再ビルド・書き込みしてください。",
                        "timer_changed": "本体のタイマーが変わりました。現在の状態を確認してください。",
                        "invalid_timer": "タイマーの時間、用件と状態を確認してください。",
                        "mic_busy": "マイクのテストが終わるまでお待ちください。",
                        "voice_off": "音声入力をオンにして動作設定を保存してください。",
                        "trial_ended": "テストは終了したか、すでに音声を送信しています。",
                        "chat_busy": "本体が返答中です。少し待ってから送信してください。",
                        "invalid_message": "会話は1回80文字以内で入力してください。",
                        "servo_unavailable": "本体のサーボを初期化できません。配線・電源を確認してください。",
                        "feature_not_installed": "この機能は未導入です。ランチャーで選んで本体を更新してください。",
                        "menu_open": "本体の設定メニューが開いています。とじてから試してください。"}
            message = messages.get(reply.get("error"), "本体が操作を受け付けませんでした。")
            # A key mismatch means this PC cannot use the device at all: keep it "not connected".
            raise ValueError(message) if reply.get("error") == "unauthorized" else DeviceRefused(message)
        if reply.get("firmware") != "stackchan-voice-remote-1":
            raise ValueError("遠隔操作版ファームを確認できません。")
        return reply

    async def command(self, data):
        command = validate_command(data)
        async with self.lock:
            if self.maintenance:
                raise ValueError('本体を更新しています。完了後に接続してください。')
            try:
                reply = await self._send(self.transport, command)
                self.connected = True
                if 'wifi_connected' in reply:
                    self.last_status = reply
                return reply | {'transport': self.config['transport']}
            except RequestTooLong:
                raise
            except DeviceRefused:
                self.connected = True
                raise
            except Exception:
                self.connected = False
                raise

    async def configure(self, data):
        candidate = validate_config(data)
        async with self.lock:
            if self.maintenance:
                raise ValueError('本体を更新しています。通信方法は完了後に切り替えてください。')
            # Stop the previous connection before switching. If it is unreachable,
            # wait longer than the firmware deadman before enabling the next one.
            try:
                await self._send(self.transport, {"op": "stop"})
            except Exception:
                await asyncio.sleep(1)
            await self.transport.close()
            self.connected = False
            replacement = self.factory(candidate)
            try:
                for attempt in range(2):
                    try:
                        status = await self._send(replacement, {"op": "status"})
                        break
                    except (ClientError, OSError, EOFError, BleakError):
                        if attempt:
                            raise
                        await replacement.close()
                        replacement = self.factory(candidate)
                        await asyncio.sleep(.35)
                self.config_path.parent.mkdir(parents=True, exist_ok=True)
                temporary = self.config_path.with_suffix(".tmp")
                fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
                with os.fdopen(fd, "w") as stream:
                    json.dump(candidate, stream)
                temporary.replace(self.config_path)
            except BaseException:
                await replacement.close()
                self.transport = self.factory(self.config)
                raise
            self.transport = replacement
            self.config = candidate
            self.connected = True
            self.last_status = status
            return status

    async def close(self):
        async with self.lock:
            if self.connected:
                with contextlib.suppress(Exception):
                    await self._send(self.transport, {"op": "stop"})
            await self.transport.close()
        async with self.video_lock:
            if self.video_session:
                await self.video_session.close()
                self.video_session = None

    async def frame(self, source):
        if self.maintenance:
            raise ValueError('本体の更新中は映像を停止しています。')
        if source not in ('face', 'camera'):
            raise ValueError('映像は顔またはカメラを選んでください。')
        host = self.config['wifi_host']
        if self.config['transport'] == 'ble' and self.last_status and self.last_status.get('wifi_connected'):
            host = self.last_status['wifi_ip']
        validate_config({'wifi_host': host})
        async with self.video_lock:
            if self.maintenance:
                raise ValueError('本体の更新中は映像を停止しています。')
            if self.video_session is None:
                self.video_session = ClientSession(timeout=ClientTimeout(total=4),
                                                   connector=TCPConnector(limit=1, keepalive_timeout=5))
            async with self.video_session.get(f'http://{host}:8081/{source}.jpg', headers={'X-Stackchan-Key': self.token}, allow_redirects=False) as reply:
                if reply.status == 503:
                    raise ValueError('映像を取得できません。本体の設定メニューを閉じて再試行してください。')
                if reply.status != 200 or reply.content_type != 'image/jpeg':
                    raise ValueError('映像に接続できません。本体のファームと通信キーを確認してください。')
                image = bytearray()
                async for chunk in reply.content.iter_chunked(16384):
                    image.extend(chunk)
                    if len(image) > 200000:
                        raise ValueError('映像のサイズが上限を超えました。')
                if not image.startswith(b'\xff\xd8') or not image.endswith(b'\xff\xd9'):
                    raise ValueError('映像データが不正です。')
                return bytes(image)


def create_app(controller, public_hosts=()):
    allowed_hosts = {"localhost", "127.0.0.1", "::1", *public_hosts}
    packages = Packages(controller, state_path=controller.config_path.parent / 'update-job.json')

    faces = Faces(controller)

    @web.middleware
    async def protect(request, handler):
        hostname = urlsplit("http://" + request.host).hostname
        if hostname not in allowed_hosts:
            raise web.HTTPForbidden(text="Host not allowed")
        if request.method == "POST":
            origin = request.headers.get("Origin")
            if request.headers.get("X-Stackchan-UI") != "1" or (origin and urlsplit(origin).netloc != request.host):
                raise web.HTTPForbidden(text="Use the control page")
        try:
            response = await handler(request)
        except ValueError as error:
            response = web.json_response({"error": str(error)}, status=400)
        except (asyncio.TimeoutError, OSError) as error:
            logging.getLogger(__name__).warning('Connection failed: %s (%s)', request.path, type(error).__name__)
            response = web.json_response({"error": "Stackchanに接続できません。通信方法と接続先を確認してください。"}, status=502)
        except web.HTTPException:
            raise
        except Exception as error:
            # Do not include library exceptions: they can contain requests / tokens.
            logging.getLogger(__name__).warning('Request failed: %s (%s)', request.path, type(error).__name__)
            response = web.json_response({"error": "通信に失敗しました。接続を確認して再接続してください。"}, status=502)
        response.headers["Cache-Control"] = "no-store"
        response.headers["X-Content-Type-Options"] = "nosniff"
        response.headers["Content-Security-Policy"] = "default-src 'self'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self' blob:; frame-ancestors 'none'; base-uri 'none'"
        if request.path.startswith('/docs/'):
            # The locally built MkDocs theme uses inline configuration. These pages share an
            # origin with the control API, so no third-party script or style may load here.
            response.headers['Content-Security-Policy'] = "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data: https:; worker-src 'self' blob:; frame-ancestors 'none'; base-uri 'none'"
        return response

    app = web.Application(middlewares=[protect], client_max_size=2048)

    async def index(request):
        return web.FileResponse(STATIC / "index.html")

    async def config(request):
        return web.json_response({"config": controller.config, "connected": controller.connected})

    async def configure(request):
        data = await request.json()
        if not is_local_operator(request):
            # The remote key is sent to whatever target is configured. A remote
            # browser may switch between the saved targets, never name a new one.
            candidate = validate_config(data)
            if any(candidate[key] != controller.config[key] for key in ("wifi_host", "ble_address")):
                return web.json_response({"error": "接続先の変更は、このPCで開いた管理画面から行ってください。"}, status=403)
        status = await controller.configure(data)
        return web.json_response({"config": controller.config, "status": status})

    async def status(request):
        return web.json_response(await controller.command({"op": "status"}))

    async def command(request):
        return web.json_response(await controller.command(await request.json()))

    async def chat(request):
        data = await request.json()
        if not isinstance(data, dict):
            raise ValueError("会話の形式が不正です。")
        return web.json_response(await controller.command({"op": "chat", "text": data.get("text")}))

    async def chat_status(request):
        return web.json_response(await controller.command({"op": "chat_status"}))

    async def chat_reset(request):
        return web.json_response(await controller.command({'op': 'chat_reset'}))

    async def assistant(request):
        if request.method == 'GET':
            return web.json_response(await controller.command({'op': 'assistant_settings'}))
        data = await request.json()
        if not isinstance(data, dict):
            raise ValueError('本体の呼び名を入力してください。')
        return web.json_response(await controller.command({'op': 'assistant_config', 'name': data.get('name')}))

    async def people(request):
        if not is_local_operator(request):
            return web.json_response({'local': False}, status=403 if request.method == 'POST' else 200)
        if request.method == 'POST':
            data = await request.json()
            if not isinstance(data, dict):
                raise ValueError('顔の登録設定を確認してください。')
            await faces.change(data.get('action'), data.get('value'))
        return web.json_response({'local': True, **faces.state()})

    async def microphone(request):
        if request.method == 'GET':
            command = {'op': 'mic_settings'}
        else:
            data = await request.json()
            required = {'gain', 'sensitivity', 'silence_ms', 'wait_start_ms', 'max_record_ms'}
            if not isinstance(data, dict) or set(data) - {'source'} != required:
                raise ValueError('マイク設定の形式が不正です。')
            command = data | {'op': 'mic_config'}
        return web.json_response(await controller.command(command))

    async def display_settings(request):
        if request.method == 'GET':
            command = {'op': 'screen_settings'}
        else:
            data = await request.json()
            if not isinstance(data, dict) or set(data) != {'font_size', 'bubble_width', 'scroll_speed'}:
                raise ValueError('表示設定の形式が不正です。')
            command = data | {'op': 'screen_config'}
        return web.json_response(await controller.command(command))

    async def video(request):
        return web.Response(body=await controller.frame(request.match_info['source']), content_type='image/jpeg')

    async def hardware(request):
        return web.json_response(await controller.command({'op': 'hardware'}))

    async def budget(request):
        return web.json_response(await controller.command({'op': 'budget'}))

    async def usage(request):
        try:
            period = {key: int(request.query.get(key, '0').replace('-', '')) for key in ('from', 'to')}
        except ValueError as error:
            raise ValueError('期間を年月日で指定してください。') from error
        op = 'listening_stats' if request.path == '/api/listening-stats' else 'usage'
        return web.json_response(await controller.command({'op': op} | period))

    async def behavior(request):
        command = {'op': 'behavior_settings'}
        if request.method == 'POST':
            data = await request.json()
            if not isinstance(data, dict):
                raise ValueError('動作設定の形式が不正です。')
            command = data | {'op': 'behavior_config'}
        return web.json_response(await controller.command(command))

    memory_page = {}

    async def memory(request):
        if request.method == 'POST':
            memory_page.clear()
            data = await request.json()
            if not isinstance(data, dict) or data.get('action') not in ('delete', 'organize', 'config'):
                raise ValueError('記憶の操作を選んでください。')
            if data['action'] == 'delete':
                command = {'op': 'memory_delete', 'entry_id': data.get('entry_id')}
            elif data['action'] == 'organize':
                command = {'op': 'memory_organize'}
            else:
                command = {'op': 'memory_config', 'organize_mode': data.get('organize_mode')}
            return web.json_response(await controller.command(command))
        try:
            offset = max(0, int(request.query.get('offset', '0')))
        except ValueError:
            raise ValueError('記憶の表示位置が不正です。') from None
        try:
            summary = await controller.command({'op': 'memory_summary'})
            state = await controller.command({'op': 'brain'})
        except DeviceRefused:
            # Firmware before 0.6 keeps at most 8 memories and has no learned parameters.
            first = await controller.command({'op': 'memory', 'index': 0})
            summary = {key: first.get(key) for key in ('count', 'capacity', 'save_state')} | {'available': True}
            state = None
        count = summary.get('count') or 0
        offset = min(offset, max(count - 1, 0)) // MEMORY_PAGE * MEMORY_PAGE
        # The page polls every few seconds: read entries again only when the device's memory changed.
        page_key = (controller.transport, summary.get('revision'), count, offset)
        if memory_page.get('key') != page_key or time.monotonic() - memory_page.get('at', 0) > 60:
            entries = []
            for index in range(offset, min(count, offset + MEMORY_PAGE)):
                entry = await controller.command({'op': 'memory', 'index': index})
                if entry.get('entry_id'):
                    entries.append({key: entry.get(key) for key in MEMORY_FIELDS})
            memory_page.update(key=page_key, at=time.monotonic(), entries=entries)
        entries = memory_page['entries']
        return web.json_response({key: summary.get(key) for key in MEMORY_SUMMARY} | {
            'offset': offset, 'page': MEMORY_PAGE, 'entries': entries,
            'self': {key: state.get(key) for key in BRAIN_FIELDS} if state else None})

    async def history(request):
        first = await controller.command({'op': 'history', 'index': 0})
        entries = [first] if first.get('count') else []
        for index in range(1, min(first.get('count', 0), 4)):
            entries.append(await controller.command({'op': 'history', 'index': index}))
        return web.json_response({'entries': [{'question': e.get('question', ''), 'answer': e.get('answer', '')} for e in entries]})

    async def package_list(request):
        return web.json_response(packages.inventory() | {'local_operator': is_local_operator(request)})

    async def package_action(request):
        if not is_local_operator(request):
            # Only this PC may start maintenance jobs.
            return web.json_response({"error": "更新は管理用PCで行ってください。"}, status=403)
        data = await request.json()
        if not isinstance(data, dict) or not isinstance(data.get('package'), str) or not isinstance(data.get('action'), str):
            raise ValueError('更新するパッケージと操作を選んでください。')
        return web.json_response(await packages.start(data['package'], data['action'], data.get('plugins')))

    async def docs(request):
        root = ROOT / '.local/site'
        relative = request.match_info.get('path', '')
        path = (root / relative).resolve()
        if not path.is_relative_to(root.resolve()):
            raise web.HTTPForbidden()
        if path.is_dir():
            path /= 'index.html'
        if not path.is_file():
            raise web.HTTPNotFound(text='ランチャーで説明書を更新してください。')
        return web.FileResponse(path)

    async def scan(request):
        async with controller.lock:
            if controller.maintenance:
                raise ValueError('本体の更新中はBluetooth検索を停止しています。')
            devices = await BleakScanner.discover(timeout=5, return_adv=True, service_uuids=[SERVICE])
        return web.json_response({"devices": [{"address": device.address, "name": advertisement.local_name or device.name or "Stackchan Remote"}
                                              for device, advertisement in devices.values()
                                              if SERVICE in [uuid.lower() for uuid in advertisement.service_uuids]]})

    async def cleanup(app):
        # 見張りが例外で止まっていても、更新の中断と本体への停止は必ず行う
        for task in (agent_watcher, face_watcher, watcher):
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError, Exception):
                await task
        await packages.close()
        await controller.close()

    async def watch_device_updates():
        while True:
            await asyncio.sleep(5)
            if controller.maintenance:
                continue
            try:
                if not controller.connected:
                    await controller.command({'op': 'status'})
                version = (controller.last_status or {}).get('version', '0.0.0')
                if not re.fullmatch(r'\d+\.\d+\.\d+', version) or tuple(map(int, version.split('.'))) < (0, 3, 0):
                    continue
                await packages.accept_device_request()
            except (ValueError, ClientError, OSError, EOFError, asyncio.TimeoutError, BleakError):
                # Keep the local server usable while the device is unplugged.
                await asyncio.sleep(10)

    watcher = face_watcher = agent_watcher = None

    async def startup(app):
        nonlocal watcher, face_watcher, agent_watcher
        agent_watcher = asyncio.create_task(watch_agent(controller))
        face_watcher = asyncio.create_task(faces.watch())
        watcher = asyncio.create_task(watch_device_updates())

    app.router.add_get("/", index)
    app.router.add_get("/api/config", config)
    app.router.add_post("/api/config", configure)
    app.router.add_get("/api/status", status)
    app.router.add_post("/api/command", command)
    app.router.add_post("/api/chat", chat)
    app.router.add_get("/api/chat", chat_status)
    app.router.add_post('/api/chat/reset', chat_reset)
    app.router.add_get('/api/people', people)
    app.router.add_post('/api/people', people)
    app.router.add_get('/api/assistant', assistant)
    app.router.add_post('/api/assistant', assistant)
    app.router.add_get('/api/microphone', microphone)
    app.router.add_post('/api/microphone', microphone)
    app.router.add_get('/api/display', display_settings)
    app.router.add_post('/api/display', display_settings)
    app.router.add_get('/api/hardware', hardware)
    app.router.add_get('/api/budget', budget)
    app.router.add_get('/api/usage', usage)
    app.router.add_get('/api/listening-stats', usage)
    app.router.add_get('/api/history', history)
    app.router.add_get('/api/memory', memory)
    app.router.add_post('/api/memory', memory)
    app.router.add_get('/api/behavior', behavior)
    app.router.add_post('/api/behavior', behavior)
    app.router.add_get("/api/video/{source}", video)
    app.router.add_get('/api/packages', package_list)
    app.router.add_post('/api/packages', package_action)
    app.router.add_get('/docs/{path:.*}', docs)
    app.router.add_post("/api/scan", scan)
    app.router.add_static("/static/", STATIC)
    app.on_cleanup.append(cleanup)
    app.on_startup.append(startup)
    return app


MEMORY_PAGE = 20
MEMORY_FIELDS = ('entry_id', 'key', 'text', 'kind', 'manual', 'updated', 'mentions', 'importance', 'strength',
                 'valence', 'liking')
MEMORY_SUMMARY = ('available', 'count', 'capacity', 'percent', 'organize_mode', 'organize_needed', 'save_state')
BRAIN_FIELDS = ('mood', 'energy', 'curiosity', 'expected_reward', 'learning_rate', 'rewards', 'salience', 'kind_bias')


def tailscale_self():
    try:
        result = subprocess.run(["tailscale", "status", "--json"], capture_output=True, text=True, timeout=3, check=True)
        state = json.loads(result.stdout)
        return state.get("Self", {}) if state.get("BackendState") == "Running" else {}
    except (OSError, ValueError, subprocess.SubprocessError):
        return {}


def already_running(port):
    """True when this management app already answers on the local port."""
    try:
        with build_opener(ProxyHandler({})).open(f"http://127.0.0.1:{port}/", timeout=2) as response:
            return b"<title>StackChanAKFM" in response.read(4096)
    except OSError:
        return False


def service_active():
    try:
        return subprocess.run(["systemctl", "--user", "is-active", "--quiet", "stackchan-control.service"],
                              timeout=3, check=False).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8781)
    parser.add_argument("--public-host", action="append", default=[])
    parser.add_argument("--tailscale", action="store_true", help="Tailscale専用IPv4でも待ち受ける")
    args = parser.parse_args()
    token_file = ROOT / ".local/stackchan-remote-token"
    if not token_file.is_file():
        parser.error("先に task stackchan:build を実行してください。")
    token = token_file.read_text().strip()
    if not re.fullmatch("[0-9a-f]{64}", token):
        parser.error("遠隔操作キーが不正です。")
    if already_running(args.port):
        # The launcher keeps the app running as a user service; a second start only needs the address.
        print(f"管理画面は起動済みです: http://127.0.0.1:{args.port}", flush=True)
        if service_active():
            print("変更を反映するには systemctl --user restart stackchan-control.service を実行します。", flush=True)
        else:
            print("起動し直すには、動いている task stackchan:control を Ctrl+C で止めてから実行します。", flush=True)
        return
    ts = tailscale_self()
    hostname = ts.get("DNSName", "").rstrip(".")
    hosts = args.public_host + ([hostname] if hostname else [])
    bindings = ["127.0.0.1"]
    if args.tailscale:
        for address in ts.get("TailscaleIPs", []):
            if ipaddress.ip_address(address).version == 4:
                bindings.append(address)
                hosts.append(address)
                print(f"Tailscale管理画面: http://{address}:{args.port}", flush=True)
    controller = Controller(token, ROOT / ".local/stackchan-control/config.json")
    print(f"管理画面: http://127.0.0.1:{args.port}", flush=True)
    try:
        web.run_app(create_app(controller, hosts), host=bindings, port=args.port, access_log=None)
    except OSError as error:
        if error.errno != errno.EADDRINUSE:
            raise
        raise SystemExit(f"ポート {args.port} は別のプログラムが使っています。--port で別の番号を指定してください。") from None


if __name__ == "__main__":
    main()
