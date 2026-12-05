#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)

if [[ ${1:-} == --install-shortcut ]]; then
  python3 - "$SCRIPT_DIR/launch.sh" << 'PY'
import os
from pathlib import Path
import sys
root = Path(os.environ.get('XDG_DATA_HOME', Path.home() / '.local/share')) / 'applications'
root.mkdir(parents=True, exist_ok=True)
command = sys.argv[1].replace('\\', '\\\\').replace('"', '\\"').replace('`', '\\`').replace('$', '\\$').replace('%', '%%')
(root / 'stackchan-control.desktop').write_text(
    '[Desktop Entry]\nType=Application\nName=StackChanAKFM 管理画面\n'
    'Comment=会話・首の操作・ファームウェアの更新\n'
    f'Exec="{command}"\nTerminal=false\nCategories=Utility;\n')
print('アプリ一覧へ「StackChanAKFM 管理画面」を追加しました。')
PY
elif [[ $# != 0 ]]; then
  printf '使用方法: %s [--install-shortcut]\n' "$0" >&2
  exit 1
fi

if ! systemctl --user is-active --quiet stackchan-control.service; then
  systemctl --user reset-failed stackchan-control.service 2> /dev/null || true
  systemd-run --user --unit=stackchan-control --collect \
    --setenv="PATH=$PATH" --property=Restart=on-failure \
    "$SCRIPT_DIR/run.sh" --tailscale
fi
python3 - << 'PY'
import time
import urllib.request
for _ in range(60):
    try:
        with urllib.request.urlopen('http://127.0.0.1:8781/', timeout=1) as response:
            if response.status == 200:
                break
    except OSError:
        time.sleep(.5)
else:
    raise SystemExit('管理画面を起動できません。journalctl --user -u stackchan-control で確認してください。')
PY
exec xdg-open 'http://127.0.0.1:8781/#launcher'
