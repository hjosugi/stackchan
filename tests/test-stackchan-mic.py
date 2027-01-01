"""Only synthetic serial traffic on a private pseudo-terminal, never a USB device."""
import concurrent.futures
import json
import os
from pathlib import Path
import select
import sys
import termios
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from stackchan_mic import exchange, MAX_LINE


def reply(**fields):
    return b"SCV_MIC " + json.dumps(fields).encode() + b"\r\n"


class MicrophonePort(unittest.TestCase):
    def simulate(self, action, responses):
        host, port = os.openpty()
        os.set_blocking(port, False)
        original = termios.tcgetattr(port)
        try:
            with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
                result = pool.submit(exchange, port, action, timeout=1.5, interval=0.005)
                for i, response in enumerate(responses):
                    expected = ("\nmic " + (action if i == 0 else "status") + "\n").encode()
                    packet = b""
                    while len(packet) < len(expected):
                        self.assertTrue(select.select([host], [], [], 1)[0])
                        packet += os.read(host, 256)
                    self.assertEqual(packet, expected)
                    if response is None:
                        os.close(host)
                        host = None
                        break
                    # Boot logs, split prefix and a JSON payload across USB packets.
                    os.write(host, b"AKFW online\r\n" + response[:4])
                    time.sleep(0.001)
                    os.write(host, response[4:13])
                    os.write(host, response[13:])
                return result.result(timeout=2)
        finally:
            try:
                if host is not None:
                    self.assertEqual(termios.tcgetattr(port), original)
            finally:
                os.close(port)
                if host is not None:
                    os.close(host)

    def test_quiet_level_is_a_measurement_and_only_status_is_polled(self):
        r, ok = self.simulate("level", [
            reply(queued=True), reply(test="preparing"), reply(test="recording"),
            reply(test="quiet", save_state="saved", peak=17),
        ])
        self.assertTrue(ok)
        self.assertEqual(r["peak"], 17)

    def test_status_and_source(self):
        current = reply(source="pdm_b", save_state="saved", test="measured")
        self.assertTrue(self.simulate("status", [current])[1])
        self.assertTrue(self.simulate("pdm_b", [reply(queued=True), current])[1])
        self.assertFalse(self.simulate("internal", [reply(queued=True), current])[1])
        self.assertFalse(self.simulate("level", [current])[1])

    def test_busy_cancelled_and_unsaved_are_failures(self):
        self.assertFalse(self.simulate("level", [reply(error="mic_busy")])[1])
        for stage, save in [("cancelled", "saved"), ("idle", "saved"), ("mic_error", "saved"),
                            ("measured", "error"), ("unavailable", "saved")]:
            with self.subTest(stage=stage):
                self.assertFalse(self.simulate("level", [
                    reply(queued=True), reply(test=stage, save_state=save)])[1])

    def test_corrupt_and_missing_responses(self):
        for part in (b"SCV_MIC []\n", b"SCV_MIC {broken\n", b"SCV_MIC " + b"x" * MAX_LINE):
            with self.assertRaises(ValueError):
                self.simulate("status", [part])
        with self.assertRaises((OSError, termios.error)):
            self.simulate("status", [None])
        with self.assertRaises(TimeoutError):
            self.simulate("status", [])

    def test_no_arbitrary_commands(self):
        with self.assertRaises(ValueError):
            self.simulate("level\nmic internal", [])


if __name__ == "__main__":
    unittest.main()
