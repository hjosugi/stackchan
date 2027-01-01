#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=lib/common.sh
source "$SCRIPT_DIR/lib/common.sh"

[[ $# == 1 && $1 =~ ^(status|level|internal|pdm_b)$ ]] || die "使用方法: $0 status|level|internal|pdm_b"
require_command python3
REPO_ROOT=$M5_REPO_ROOT
# shellcheck source=../stackchan/voice/lock.sh
source "$REPO_ROOT/stackchan/voice/lock.sh"
load_local_env
require_model_config
[[ $BOARD_KEY == stackchan ]] || die "StackChan K151 専用です。"
verify_bound_device
port=$(require_port_access)

# 本体の録音や会話は出力せず、マイクの応答だけを読む。DTR/RTS は操作しない。
cd "$SCRIPT_DIR"
python3 - "$port" "$1" << 'PY'
import json
import os
import sys
import termios

from stackchan_mic import exchange

try:
    fd = os.open(sys.argv[1], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        result, success = exchange(fd, sys.argv[2])
    finally:
        os.close(fd)
except TimeoutError as exc:
    raise SystemExit(str(exc)) from None
except (ValueError, TypeError, RecursionError):
    raise SystemExit("マイクの応答形式を確認できませんでした。") from None
except (OSError, termios.error):
    raise SystemExit("USB接続を確認してください。") from None
print(json.dumps(result, ensure_ascii=False))
raise SystemExit(0 if success else 1)
PY
