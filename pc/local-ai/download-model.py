"""Explicit, allowlisted model downloads. Importing this module never downloads."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import urllib.request

ROOT = Path(__file__).resolve().parents[2]
WHISPER_MODEL = 'Systran/faster-whisper-small'
WHISPER_REVISION = '536b0662742c02347bc0e980a01041f333bce120'


def save_receipt(name, data):
    path = ROOT / '.local/packages' / f'{name}.json'
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.tmp')
    with os.fdopen(os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), 'w') as stream:
        json.dump(data, stream)
    temporary.replace(path)


def download_whisper():
    from faster_whisper.utils import download_model
    path = Path(download_model(WHISPER_MODEL, revision=WHISPER_REVISION,
                               cache_dir=str(ROOT / '.local/hf-cache/hub'), use_auth_token=False))
    hashes = {}
    for name in ('config.json', 'model.bin', 'tokenizer.json'):
        with (path / name).open('rb') as stream:
            hashes[name] = hashlib.file_digest(stream, 'sha256').hexdigest()
    save_receipt('local-stt-model', {'model': WHISPER_MODEL, 'revision': WHISPER_REVISION, 'path': str(path), 'sha256': hashes})
    print('音声認識モデルを保存しました。マイクと音声サーバーは起動していません。')


def download_llm():
    request = urllib.request.Request('http://127.0.0.1:11434/api/pull',
                                     data=json.dumps({'model': 'qwen2.5:3b', 'stream': True}).encode(),
                                     headers={'Content-Type': 'application/json'})
    previous = None
    with urllib.request.urlopen(request, timeout=120) as response:
        for line in response:
            item = json.loads(line)
            if item.get('error'):
                raise RuntimeError('Ollamaがモデルを取得できませんでした。')
            if item.get('status') != previous:
                previous = item.get('status')
                print(previous, flush=True)
    if previous != 'success':
        raise RuntimeError('モデルの取得完了を確認できません。')
    with urllib.request.urlopen('http://127.0.0.1:11434/api/tags', timeout=10) as response:
        installed = next(model for model in json.load(response)['models'] if model['name'] == 'qwen2.5:3b')
    save_receipt('local-llm-model', {'model': installed['name'], 'digest': installed['digest'], 'size': installed['size']})
    print('会話モデルを取得しました。本体の会話先は変更していません。')


def main():
    if sys.argv[1:] == ['stt']:
        env = os.environ | {'HF_HOME': str(ROOT / '.local/hf-cache'), 'UV_PROJECT_ENVIRONMENT': str(ROOT / '.local/venvs/local-ai')}
        subprocess.run(['uv', 'run', '--project', str(ROOT / 'pc/local-ai'), '--frozen',
                        'python', str(Path(__file__).resolve()), '_whisper'], env=env, check=True)
    elif sys.argv[1:] == ['_whisper']:
        download_whisper()
    elif sys.argv[1:] == ['llm']:
        download_llm()
    else:
        raise SystemExit('Usage: download-model.py stt|llm')


if __name__ == '__main__':
    main()
