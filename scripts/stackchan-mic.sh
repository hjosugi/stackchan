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
python3 - "$port" "$1" << 'PY'
import json
import os
import select
import sys
import termios
import time
import tty

port, action = sys.argv[1:]
fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
original = termios.tcgetattr(fd)

def request(command):
    os.write(fd, f"\nmic {command}\n".encode("ascii"))
    deadline = time.monotonic() + 18
    pending = b""
    while (left := deadline - time.monotonic()) > 0 and select.select([fd], [], [], left)[0]:
        data = os.read(fd, 4096)
        if not data:
            raise SystemExit("USB接続が切れました。")
        *lines, pending = (pending + data).split(b"\n")
        for line in lines:
            if line.startswith(b"SCV_MIC "):
                return json.loads(line[8:])
    raise SystemExit("応答がありません。AKFW 0.7.16 以降でメニューを閉じ、呼びかけ待機中に試してください。")

try:
    tty.setraw(fd)
    termios.tcflush(fd, termios.TCIFLUSH)
    result = request(action)
    if result.get("queued"):
        result = request("status")
    print(json.dumps(result, ensure_ascii=False))
    if ("error" in result or result.get("save_state") != "saved"
            or (action in {"internal", "pdm_b"} and result.get("source") != action)
            or (action != "status" and result.get("test") in {"cancelled", "unavailable", "mic_error"})):
        raise SystemExit(1)
finally:
    termios.tcsetattr(fd, termios.TCSANOW, original)
    os.close(fd)
PY
