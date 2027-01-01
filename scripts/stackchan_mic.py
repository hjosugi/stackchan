"""USB microphone protocol. The shell entry point verifies the port before opening it."""
import json
import os
import select
import termios
import time
import tty

PREFIX = b"SCV_MIC "
PENDING = {"queued", "preparing", "recording", "stopping"}
MEASUREMENTS = {"measured", "quiet", "clipped", "noisy"}
MAX_LINE = 8192


def _request(fd, command, deadline):
    packet = f"\nmic {command}\n".encode("ascii")
    if os.write(fd, packet) != len(packet):
        raise OSError("incomplete command")
    pending = b""
    while (left := deadline - time.monotonic()) > 0 and select.select([fd], [], [], left)[0]:
        data = os.read(fd, 4096)
        if not data:
            raise OSError("USB disconnected")
        *lines, pending = (pending + data).split(b"\n")
        if len(pending) > MAX_LINE:
            raise ValueError("oversized serial line")
        for line in lines:
            if not line.startswith(PREFIX):
                continue
            if len(line) > MAX_LINE:
                raise ValueError("oversized reply")
            response = json.loads(line[len(PREFIX):])
            if not isinstance(response, dict):
                raise ValueError("unexpected response")
            return response
    raise TimeoutError("応答がありません。AKFW 0.7.16 以降でメニューを閉じ、呼びかけ待機中に試してください。")


def exchange(fd, action, *, timeout=18, interval=0.4):
    """Return the result and its success flag. Never replay a recording or settings command."""
    if action not in {"status", "level", "internal", "pdm_b"}:
        raise ValueError("unknown microphone command")
    original = termios.tcgetattr(fd)
    try:
        tty.setraw(fd)
        termios.tcflush(fd, termios.TCIFLUSH)
        deadline = time.monotonic() + timeout
        result = _request(fd, action, deadline)
        if action != "status":
            if result.get("queued") is not True or "error" in result:
                return result, False
            while True:
                if time.monotonic() + interval >= deadline:
                    raise TimeoutError("音量の測定が終わりません。マイクの接続を確認してください。")
                time.sleep(interval)
                result = _request(fd, "status", deadline)
                stage = result.get("test")
                if "error" in result:
                    return result, False
                if stage in PENDING:
                    continue
                if stage not in MEASUREMENTS:
                    return result, False
                break
        saved = result.get("save_state") == "saved"
        correct_source = action not in {"internal", "pdm_b"} or result.get("source") == action
        return result, "error" not in result and saved and correct_source
    finally:
        termios.tcsetattr(fd, termios.TCSANOW, original)
