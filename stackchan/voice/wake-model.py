#!/usr/bin/env python3
"""Build the ESP-SR model pack that lets AKFW hear "Hi, Stack Chan" on the device.

The WakeNet9 model comes from Espressif's esp-sr repository at a pinned commit and
is checked against SHA-256 before it is packed. Only the wake word model is packed:
speech after the wake word is transcribed by the configured cloud service.
"""
import hashlib
import struct
import sys
import urllib.request
from pathlib import Path

VOICE = Path(__file__).resolve().parent
ROOT = VOICE.parents[1]
COMMIT = '11beb35c0c219e6cb7b9d1b291385ee7fb22ed61'
MODEL = 'wn9_histackchan_tts3'
FILES = {  # name: (bytes, sha256)
    '_MODEL_INFO_': (45, '96b2615dc51d471796fd5da91330c33733a8ff45ee465692cc630fddbda4572a'),
    'wn9_data': (289665, 'dbba353b4b5cb923984de753012671aa122cd4373739173956d2071ba9618eb3'),
    'wn9_index': (1200, '5810ee84beac8e73b4080a7b765e09900627ff973f2654811dd6a8557f0769b4'),
}
URL = f'https://raw.githubusercontent.com/espressif/esp-sr/{COMMIT}/model/wakenet_model/{MODEL}/'
CACHE = ROOT / '.local/models/esp-sr' / COMMIT / MODEL


def partition(name, table=VOICE / 'StackchanVoice/partitions.csv'):
    """Offset and size of a partition in the sketch's table."""
    for line in table.read_text().splitlines():
        fields = [field.strip() for field in line.split('#', 1)[0].split(',')]
        if len(fields) >= 5 and fields[0] == name:
            return int(fields[3], 0), int(fields[4], 0)
    raise ValueError(f'partitions.csv に {name} がありません。')


def fetch(name):
    size, digest = FILES[name]
    path = CACHE / name
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        CACHE.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(URL + name, timeout=60) as response:
            data = response.read(size + 1)
        temporary = path.with_suffix('.tmp')
        temporary.write_bytes(data)
        temporary.replace(path)
    data = path.read_bytes()
    if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
        path.unlink(missing_ok=True)
        raise ValueError(f'呼びかけモデル {name} のSHA-256が一致しません。')
    return data


def pack(models):
    """Same layout as esp-sr's model/pack_model.py: a header of names and offsets, then the data."""
    file_count = sum(len(files) for files in models.values())
    header_len = 4 + len(models) * (32 + 4) + file_count * (32 + 4 + 4)
    header, data = struct.pack('<I', len(models)), b''
    for model, files in models.items():
        header += model.encode().ljust(32, b'\0') + struct.pack('<I', len(files))
        for name, content in files.items():
            header += name.encode().ljust(32, b'\0') + struct.pack('<II', header_len + len(data), len(content))
            data += content
    assert len(header) == header_len
    return header + data


def main():
    action = sys.argv[1] if len(sys.argv) > 1 else ''
    if action == 'offset':
        print(hex(partition('model')[0]))
    elif action == 'build' and len(sys.argv) == 3:
        image = pack({MODEL: {name: fetch(name) for name in FILES}})
        if len(image) > partition('model')[1]:
            raise ValueError('呼びかけモデルが model 領域に入りません。')
        output = Path(sys.argv[2])
        output.write_bytes(image)
        print(hashlib.sha256(image).hexdigest())
    else:
        raise SystemExit('使用方法: wake-model.py offset | build <出力先>')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(f'エラー: {error}') from None
