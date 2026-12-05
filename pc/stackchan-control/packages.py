"""Allowlisted local packages and asynchronous, bounded update jobs."""
import asyncio
from datetime import datetime, timezone
import importlib.util
import json
import os
from pathlib import Path
import re
import signal
import time
import tomllib

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('voice_package', ROOT / 'stackchan/voice/package-info.py')
voice = importlib.util.module_from_spec(spec)
spec.loader.exec_module(voice)

CATALOG = {
    'stackchan-voice': {'name': 'StackChanAKFM ファームウェア', 'description': '顔・カメラ・会話・首の操作。本体をUSBで接続して更新します。',
                       'actions': {'build': ('ビルドする', ['./stackchan/voice/build.sh']),
                                   'install': ('本体へ更新する', ['./stackchan/voice/flash.sh', '--allow-flash', '--replace-factory-firmware'])}},
    'stackchan-control': {'name': 'StackChanAKFM 管理画面', 'description': '会話・映像・リモコンと、このランチャー。依存関係は固定版へ同期します。', 'url': '/',
                         'actions': {'sync': ('依存関係を同期する', ['uv', 'sync', '--project', 'pc/stackchan-control', '--frozen']),
                                     'restart': ('管理画面を再起動する', ['systemd-run', '--user', '--collect', '--unit=stackchan-control-restart', '--on-active=2s',
                                                                          'systemctl', '--user', 'restart', 'stackchan-control'])}},
    'stackchan-docs': {'name': '使い方・ファームの説明', 'description': 'MkDocsの説明書を、この作業フォルダーから更新します。', 'url': '/docs/',
                    'actions': {'build': ('説明書を更新する', ['mkdocs', 'build', '--strict'])}},
    'local-stt-model': {'name': 'PC用の音声認識モデル（任意）', 'description': 'faster-whisper smallと固定した実行ライブラリを取得します。音声OFFやcloud構成には不要です。取得だけではマイクを起動しません。', 'optional': True,
                        'actions': {'download': ('音声認識モデルを取得する', ['python3', 'pc/local-ai/download-model.py', 'stt'])}},
    'local-llm-model': {'name': 'PC用の会話モデル（任意）', 'description': 'qwen2.5:3bを取得します。このPCでOllamaが起動している必要があります。cloud構成には不要です。', 'optional': True,
                        'actions': {'download': ('会話モデルを取得する', ['python3', 'pc/local-ai/download-model.py', 'llm'])}},
}


class Packages:
    def __init__(self, controller, runner=None, state_path=None):
        self.controller = controller
        self.runner = runner or self.execute
        self.job = None
        self.task = None
        self.state_path = Path(state_path) if state_path else None
        if self.state_path and self.state_path.exists():
            try:
                self.job = json.loads(self.state_path.read_text())
                if self.job and self.job['state'] in ('running', 'restarting'):
                    restarted = self.job['state'] == 'restarting'
                    self.job['state'] = 'done' if restarted else 'error'
                    self.job['log'] += '\n管理画面を再起動しました。' if restarted else '\n前回の更新は中断されました。ログを確認して再実行してください。'
                    self.job['finished_at'] = datetime.now(timezone.utc).isoformat()
                    self.save()
            except (ValueError, KeyError, TypeError):
                self.job = None

    def save(self):
        if self.state_path:
            voice.write_receipt(self.state_path, self.job)

    def inventory(self):
        result = []
        for key, package in CATALOG.items():
            item = {'id': key, 'name': package['name'], 'description': package['description'],
                    'actions': [{'id': action, 'label': value[0]} for action, value in package['actions'].items()],
                    'url': package.get('url'), 'optional': package.get('optional', False)}
            if key == 'stackchan-voice':
                item['version'] = (ROOT / 'stackchan/voice/VERSION').read_text().strip()
                item['source_id'] = voice.source_id()
                receipt = ROOT / '.local/packages/stackchan-voice.json'
                installed = json.loads(receipt.read_text()) if receipt.exists() else {}
                item['installed'] = installed.get('version', '未記録')
                status = self.controller.last_status or {}
                item['device_version'] = status.get('version', '未確認') if self.controller.connected else '未接続'
                source = status.get('build_id') if self.controller.connected else installed.get('source_id')
                item['current'] = source == item['source_id']
            elif key == 'stackchan-control':
                item['version'] = tomllib.loads((ROOT / 'pc/stackchan-control/pyproject.toml').read_text())['project']['version']
                item['installed'] = '起動中'
            elif package.get('optional'):
                item['version'] = '任意の追加データ'
                item['installed'] = '取得記録あり' if (ROOT / '.local/packages' / f'{key}.json').exists() else '未取得'
            else:
                item['version'] = 'ローカル文書'
                item['installed'] = '生成済み' if (ROOT / '.local/site/index.html').exists() else '未生成'
            result.append(item)
        status = self.controller.last_status or {}
        installed_plugins = None
        if self.controller.connected and type(status.get('plugins_mask')) is int:
            installed_plugins = voice.plugins_from_mask(status['plugins_mask'])
        return {'packages': result, 'job': self.job,
                'plugins': {'catalog': voice.plugin_catalog(), 'selected': voice.selected_plugins(), 'installed': installed_plugins}}

    async def start(self, package, action, selected=None, optional_enabled=False):
        if package not in CATALOG or action not in CATALOG[package]['actions']:
            raise ValueError('未対応のパッケージ操作です。')
        if CATALOG[package].get('optional') and optional_enabled is not True:
            raise ValueError('追加データを選択してから取得してください。')
        if self.task and not self.task.done():
            raise ValueError('別の更新を実行中です。完了を待ってください。')
        if selected is not None and package != 'stackchan-voice':
            raise ValueError('プラグインを選択できるのは本体ファームです。')
        chosen = None
        if package == 'stackchan-voice':
            chosen = voice.selected_plugins() if selected is None else voice.validate_plugins(selected)
            if selected is not None:
                voice.write_receipt(voice.SELECTION, chosen)
        self.job = {'id': time.time_ns(), 'package': package, 'action': action, 'state': 'running',
                    'started_at': datetime.now(timezone.utc).isoformat(), 'log': ''}
        if chosen is not None:
            self.job['plugins'] = chosen
        self.save()
        self.task = asyncio.create_task(self.run(package, action))
        return self.job.copy()

    async def accept_device_request(self):
        if self.task and not self.task.done():
            return
        request = await self.controller.command({'op': 'device_update'})
        request_id = request.get('request_id')
        if request.get('state') not in ('queued', 'accepted') or type(request_id) is not int or not 1 <= request_id <= 0xffffffff:
            return
        # An accepted request is never replayed after a PC restart or failed flash.
        if request['state'] == 'accepted' or (self.job or {}).get('device_request') == request_id:
            await self.controller.command({'op': 'device_update_ack', 'request_id': request_id, 'state': 3})
            return
        try:
            mask = request.get('mask')
            if type(mask) is not int or not 0 <= mask <= 2047:
                raise ValueError('Invalid device plugin selection')
            chosen = voice.validate_plugins(voice.plugins_from_mask(mask))
            await self.controller.command({'op': 'device_update_ack', 'request_id': request_id, 'state': 2})
            await self.start('stackchan-voice', 'install', chosen)
            self.job['device_request'] = request_id
            self.save()
        except ValueError:
            await self.controller.command({'op': 'device_update_ack', 'request_id': request_id, 'state': 3})

    async def run(self, package, action):
        updating_device = package == 'stackchan-voice' and action == 'install'
        try:
            if updating_device:
                try:
                    await self.controller.command({'op': 'stop'})
                except Exception:
                    await asyncio.sleep(1)
                self.controller.maintenance = True
                await self.controller.close()
            arguments = list(CATALOG[package]['actions'][action][1])
            if package == 'stackchan-voice':
                arguments.append(f'--plugins={voice.plugin_mask(self.job["plugins"])}')
            code = await self.runner(arguments)
            if package == 'stackchan-control' and action == 'restart' and code == 0:
                # Keep the update slot until this process exits. Otherwise a flash
                # could start during the timer's two seconds and be killed by it.
                self.job['state'] = 'restarting'
                self.save()
                await asyncio.sleep(15)
                cancel = await asyncio.create_subprocess_exec('systemctl', '--user', 'stop', 'stackchan-control-restart.timer',
                                                             stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.DEVNULL)
                await cancel.wait()
                code = 1
                self.job['log'] += '\n再起動を確認できませんでした。ランチャーから起動して再試行してください。'
            self.job['state'] = 'done' if code == 0 else 'error'
            self.job['exit_code'] = code
        except asyncio.CancelledError:
            if self.job['state'] != 'restarting':
                self.job['state'] = 'error'
                self.job['log'] += '\n更新を中断しました。'
            raise
        except Exception:
            self.job['state'] = 'error'
            self.job['log'] += '\n更新を開始できませんでした。必要なツールとPCの権限を確認してください。'
        finally:
            if updating_device:
                if self.job['state'] == 'done' and 'bluetooth' not in self.job['plugins'] and self.controller.config['transport'] == 'ble':
                    # A BLE-free image must be reachable after the USB update.
                    self.controller.config = self.controller.config | {'transport': 'wifi'}
                    address = (self.controller.last_status or {}).get('wifi_ip')
                    if address:
                        self.controller.config['wifi_host'] = address
                    voice.write_receipt(self.controller.config_path, self.controller.config)
                self.controller.transport = self.controller.factory(self.controller.config)
                self.controller.connected = False
                self.controller.video_session = None
            self.controller.maintenance = False
            if self.job['state'] != 'restarting':
                self.job['finished_at'] = datetime.now(timezone.utc).isoformat()
            self.save()

    async def close(self):
        if self.task and not self.task.done():
            self.task.cancel()
            try:
                await self.task
            except asyncio.CancelledError:
                pass

    async def execute(self, arguments):
        secrets = []
        for path in [ROOT / '.env', ROOT / 'stackchan/voice/.env', ROOT / '.local/stackchan-remote-token']:
            if path.exists():
                for line in path.read_text().splitlines():
                    if path.name == 'stackchan-remote-token':
                        secrets.append(line)
                    elif '=' in line and not line.startswith('#'):
                        key, value = line.split('=', 1)
                        if any(word in key for word in ('KEY', 'PASSWORD', 'SSID', 'SERIAL', 'DEEPSEEK_API')) and value:
                            secrets.append(value)
        process = await asyncio.create_subprocess_exec(*arguments, cwd=ROOT, stdout=asyncio.subprocess.PIPE,
                                                        stderr=asyncio.subprocess.STDOUT, limit=1024 * 1024,
                                                        start_new_session=True)
        last_save = time.monotonic()
        try:
            async with asyncio.timeout(1800):
                while line := await process.stdout.readline():
                    text = line.decode(errors='replace')
                    for secret in sorted(secrets, key=len, reverse=True):
                        text = text.replace(secret, '[非公開]')
                    text = re.sub(r'\x1b\[[0-9;]*[A-Za-z]', '', text)
                    text = re.sub(r'(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}', '[機器ID]', text)
                    self.job['log'] = (self.job['log'] + text)[-12000:]
                    if time.monotonic() - last_save >= 1:
                        self.save()
                        last_save = time.monotonic()
                return await process.wait()
        except BaseException:
            # Terminate the whole shell/compiler/uploader group, including failures
            # while reading output; never leave a detached writer running.
            try:
                os.killpg(process.pid, signal.SIGTERM)
            except ProcessLookupError:
                pass
            try:
                await asyncio.wait_for(process.wait(), timeout=3)
            except asyncio.TimeoutError:
                pass
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            await process.wait()
            raise
