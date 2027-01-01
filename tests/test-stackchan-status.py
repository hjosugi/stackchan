"""Cover the transition from a stale controller connection to a fresh boot."""
from importlib.util import module_from_spec, spec_from_file_location
from io import BytesIO
from pathlib import Path
import unittest
from unittest.mock import patch
from urllib.error import HTTPError

spec = spec_from_file_location("board_status", Path(__file__).resolve().parents[1] /
                               "scripts/stackchan-status.py")
status = module_from_spec(spec)
spec.loader.exec_module(status)


def failure(code):
    return HTTPError("local", code, "unavailable", {}, BytesIO())


class StatusTests(unittest.TestCase):
    def test_reopens_same_local_read_after_restart(self):
        for code in (502, 503, 504):
            with self.subTest(code=code), patch.object(status.client, "open") as fetch, \
                    patch.object(status.time, "sleep"):
                error = failure(code)
                fetch.side_effect = [error, BytesIO(b'{"build_id":"active"}')]
                self.assertEqual(status.read("status")["build_id"], "active")
                self.assertTrue(error.closed)
                self.assertEqual(fetch.call_count, 2)
                self.assertEqual(fetch.call_args_list[0], fetch.call_args_list[1])
                fetch.assert_called_with("http://127.0.0.1:8781/api/status", timeout=8)

    def test_does_not_loop_or_retry_denials(self):
        for code, attempts in ((502, 2), (400, 1), (403, 1), (429, 1)):
            with self.subTest(code=code), patch.object(status.client, "open") as fetch, \
                    patch.object(status.time, "sleep"):
                fetch.side_effect = [failure(code), failure(code)]
                with self.assertRaises(HTTPError):
                    status.read("microphone")
                self.assertEqual(fetch.call_count, attempts)

    def test_does_not_retry_invalid_payload(self):
        with patch.object(status.client, "open", return_value=BytesIO(b"bad json")) as fetch:
            with self.assertRaises(ValueError):
                status.read("status")
            self.assertEqual(fetch.call_count, 1)


if __name__ == "__main__":
    unittest.main()
