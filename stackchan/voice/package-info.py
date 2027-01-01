"""Version and local build/install receipts. Never include credentials in metadata."""
import hashlib
import json
import os
from pathlib import Path
import sys
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[2]
VOICE = ROOT / 'stackchan/voice'
SELECTION = ROOT / '.local/stackchan-control/plugins.json'


def plugin_catalog():
    return json.loads((VOICE / 'plugins.json').read_text())


def validate_plugins(selected):
    catalog = {item['id']: item for item in plugin_catalog()}
    if not isinstance(selected, list) or any(not isinstance(item, str) for item in selected) or len(set(selected)) != len(selected) or set(selected) - catalog.keys():
        raise ValueError('プラグインの選択が不正です。')
    for item in selected:
        if not catalog[item].get('available', True):
            raise ValueError(f'{catalog[item]["name"]}はまだ導入できません。')
        for dependency in catalog[item]['requires']:
            if dependency not in selected:
                raise ValueError(f'{catalog[item]["name"]}には{catalog[dependency]["name"]}が必要です。')
    return [item for item in catalog if item in selected]


def selected_plugins():
    return validate_plugins(json.loads(SELECTION.read_text()) if SELECTION.exists() else [item['id'] for item in plugin_catalog() if item.get('default', True)])


def plugin_mask(selected):
    selected = validate_plugins(selected)
    return sum(1 << item['bit'] for item in plugin_catalog() if item['id'] in selected)


def plugins_from_mask(mask):
    if type(mask) is not int or mask < 0:
        raise ValueError('プラグインの指定が不正です。')
    catalog = plugin_catalog()
    known = sum(1 << item['bit'] for item in catalog)
    if mask & ~known:
        raise ValueError('未対応のプラグインです。')
    return validate_plugins([item['id'] for item in catalog if mask & (1 << item['bit'])])


def source_id(selected=None):
    selected = selected_plugins() if selected is None else validate_plugins(selected)
    digest = hashlib.sha256()
    digest.update(json.dumps(selected, separators=(',', ':')).encode())
    paths = [ROOT / 'versions.env', ROOT / 'scripts/lib/rust-paths.sh', VOICE / 'VERSION', VOICE / 'build.sh',
             VOICE / 'patch-avatar.py', VOICE / 'package-info.py', VOICE / 'plugins.json',
             VOICE / 'wake-model.py', VOICE / 'StackchanVoice/partitions.csv']
    paths += [VOICE / 'rust' / name for name in ('build.sh', 'Cargo.toml', 'Cargo.lock')]
    paths += sorted((VOICE / 'rust/src').rglob('*.rs'))
    paths += [VOICE / 'firmware' / name for name in ('build.py', 'Cargo.toml', 'Cargo.lock', 'sdk.h')]
    paths += sorted((VOICE / 'firmware/src').rglob('*.rs'))
    paths += sorted((VOICE / 'StackchanVoice').rglob('*.h'))
    paths += sorted((VOICE / 'StackchanVoice').glob('*.ino'))
    for path in paths:
        if path.name == 'stackchan_voice_secrets.h':
            continue
        digest.update(str(path.relative_to(ROOT)).encode())
        digest.update(path.read_bytes())
    return digest.hexdigest()[:12]


def write_receipt(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix('.tmp')
    fd = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, 'w') as stream:
        json.dump(data, stream, ensure_ascii=False, indent=2)
    temporary.replace(path)


def verify_backup(marker, expected_size):
    values = dict(line.split('=', 1) for line in Path(marker).read_text().splitlines() if '=' in line)
    backup = Path(values.get('backup', ''))
    if not backup.is_file() or backup.stat().st_size != expected_size:
        raise ValueError('全Flashバックアップのファイル・容量を確認できません。')
    if hashlib.sha256(backup.read_bytes()).hexdigest() != values.get('sha256'):
        raise ValueError('全FlashバックアップのSHA-256が一致しません。')


def file_digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


def auxiliary_digests(build):
    version = next(line.split('=', 1)[1] for line in (ROOT / 'versions.env').read_text().splitlines()
                   if line.startswith('M5_CORE_VERSION='))
    ota = (ROOT / '.local/arduino/data/packages/m5stack/hardware/esp32' / version /
           'tools/partitions/boot_app0.bin')
    paths = [build / f'StackchanVoice.ino.{name}.bin' for name in ('bootloader', 'partitions')] + [ota]
    return {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}


def verify_build(build, *, require_rust=False):
    data = json.loads((build / 'package.json').read_text())
    if (require_rust or data.get('runtime') == 'rust') and (
            data.get('runtime') != 'rust' or data.get('auxiliary_sha256') != auxiliary_digests(build)
            or data.get('source_id') != source_id(data.get('plugins'))):
        raise ValueError('Rust ビルドのソース・ブートローダー・パーティションの照合に失敗しました。')
    if not data.get('sha256') or file_digest(build / 'StackchanVoice.ino.bin') != data.get('sha256'):
        raise ValueError('ビルドしたファームウェアのSHA-256が一致しません。')
    if file_digest(build / 'stackchan-models.bin') != data.get('models_sha256'):
        raise ValueError('呼びかけモデルのSHA-256が一致しません。')
    return data


def main():
    action = sys.argv[1]
    build = ROOT / '.local/build/voice'
    if action == 'id':
        print(source_id(plugins_from_mask(int(sys.argv[2]))) if len(sys.argv) > 2 else source_id())
    elif action == 'plugin-mask':
        if len(sys.argv) > 2:
            print(plugin_mask(plugins_from_mask(int(sys.argv[2]))))
        else:
            print(plugin_mask(selected_plugins()))
    elif action == 'verify-backup':
        verify_backup(sys.argv[2], int(sys.argv[3]))
    elif action == 'verify-build':
        verify_build(build, require_rust=True)
    elif action == 'built':
        binary = build / 'StackchanVoice.ino.bin'
        write_receipt(build / 'package.json', {'package': 'stackchan-voice', 'target': 'M5StackChan K151',
                      'runtime': 'rust', 'auxiliary_sha256': auxiliary_digests(build),
                      'version': (VOICE / 'VERSION').read_text().strip(), 'source_id': sys.argv[2],
                      'plugins': plugins_from_mask(int(sys.argv[3])) if len(sys.argv) > 3 else selected_plugins(),
                      'sha256': hashlib.sha256(binary.read_bytes()).hexdigest(),
                      'models_sha256': file_digest(build / 'stackchan-models.bin'),
                      'built_at': datetime.now(timezone.utc).isoformat()})
    elif action == 'installed':
        data = verify_build(build, require_rust=True)
        data['installed_at'] = datetime.now(timezone.utc).isoformat()
        write_receipt(ROOT / '.local/packages/stackchan-voice.json', data)
    else:
        raise SystemExit('Expected id, built or installed')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from None
