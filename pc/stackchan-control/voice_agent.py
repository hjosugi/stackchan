"""Run explicitly addressed voice requests through the PC's ChatGPT login."""
import asyncio
import contextlib
from datetime import datetime
import json
import os
from pathlib import Path
import shutil
import signal
import tempfile

from aiohttp import ClientError
from bleak.exc import BleakError

ACTIONS = ('none', 'sleep', 'wake')
SCHEMA = {'type': 'object', 'properties': {'reply': {'type': 'string'},
          'action': {'type': 'string', 'enum': list(ACTIONS)}},
          'required': ['reply', 'action'], 'additionalProperties': False}


def clipped(text, size):
    return text.encode()[:size].decode(errors='ignore')


async def ask_codex(question, battery):
    binary = shutil.which('codex')
    if not binary:
        raise ValueError('PCにCodex CLIを導入してください。')
    with tempfile.TemporaryDirectory(prefix='stackchan-agent-') as directory:
        schema = Path(directory, 'schema.json')
        schema.write_text(json.dumps(SCHEMA))
        output = Path(directory, 'answer.json')
        args = [binary, '-a', 'never', 'exec', '--ignore-user-config', '--ephemeral', '--skip-git-repo-check',
                '--sandbox', 'read-only', '-c', 'forced_login_method="chatgpt"', '-c', 'web_search="disabled"',
                '-c', 'model_reasoning_effort="low"', '--output-schema', str(schema), '-o', str(output)]
        for feature in ('shell_tool', 'unified_exec', 'apps', 'plugins', 'multi_agent', 'multi_agent_v2', 'view_image'):
            args.extend(['--disable', feature])
        args.append('-')
        prompt = ('卓上ロボットのアシスタントです。依頼に日本語で短く（60文字程度で）答えてください。'
                  '本体を寝かせる、または起こす明示的な依頼だけに sleep / wake を選び、それ以外は none。'
                  '他の操作や、実行していない作業の成功は報告しないでください。\n'
                  + json.dumps({'local_time': datetime.now().astimezone().isoformat(timespec='minutes'),
                                'battery_percent': battery, 'request': question}, ensure_ascii=False))
        env = {k: v for k, v in os.environ.items() if k in (
            'PATH', 'HOME', 'CODEX_HOME', 'XDG_CONFIG_HOME', 'XDG_RUNTIME_DIR', 'DBUS_SESSION_BUS_ADDRESS',
            'SSL_CERT_FILE', 'NIX_SSL_CERT_FILE', 'LANG', 'TMPDIR', 'HTTPS_PROXY', 'NO_PROXY')}
        child = await asyncio.create_subprocess_exec(*args, cwd=directory, env=env, start_new_session=True,
                    stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.DEVNULL, stderr=asyncio.subprocess.DEVNULL)
        try:
            await asyncio.wait_for(child.communicate(prompt.encode()), timeout=85)
        finally:
            if child.returncode is None:
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(child.pid, signal.SIGKILL)
                await child.wait()
        if child.returncode or not output.is_file():
            raise ValueError('PCのCodexログイン状態・利用枠を確認してください。')
        result = json.loads(output.read_text())
        if not isinstance(result, dict) or not isinstance(result.get('reply'), str) or not result['reply'].strip() or result.get('action') not in ACTIONS:
            raise ValueError('エージェントの返事を確認できませんでした。')
        return clipped(result['reply'].strip(), 240), result['action']


async def watch_agent(controller):
    # The firmware accepts each pending request once and expires a lost worker.
    # Poll only the paired device. Its remote HTTP server never exposes the login.
    while True:
        await asyncio.sleep(1.5)
        try:
            status = controller.last_status or {}
            if not controller.connected or controller.maintenance or not status.get('voice_agent'):
                continue
            target = controller.transport
            async with controller.lock:
                if target is not controller.transport or controller.maintenance:
                    continue
                job = await controller._send(target, {'op': 'agent_take'})
            if not job.get('job'):
                continue
            try:
                hw = await controller.command({'op': 'hardware'})
                answer, action = await ask_codex(job['question'], hw.get('battery_percent'))
            except (ValueError, OSError, TimeoutError, ClientError, BleakError, EOFError):
                answer, action = 'PCのエージェントに接続できません。Codexのログインと利用枠を確認してね。', 'none'
            async with controller.lock:
                if target is controller.transport and not controller.maintenance:
                    await controller._send(target, {'op': 'agent_reply', 'job': job['job'], 'answer': answer, 'action': action})
        except (ValueError, OSError, TimeoutError, ClientError, BleakError, EOFError):
            await asyncio.sleep(2)
