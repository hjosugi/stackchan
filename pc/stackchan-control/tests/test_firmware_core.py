"""Exercise the Rust firmware core through its production ABI, without a device."""
import base64
import calendar
import ctypes as c
from datetime import datetime, timedelta, timezone
from io import BytesIO
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import wave

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[2]
CORE = ROOT / 'stackchan/voice/rust/src/lib.rs'
ARDUINO_JSON = ROOT / '.local/arduino/user/libraries/ArduinoJson/src'


class Period(c.Structure):
    _fields_ = [(name, c.c_uint32) for name in ('month', 'cycle', 'week', 'next_reset')]


class FirmwareCoreTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.out = Path(temp.name)
        args = ['rustc', '--edition=2021', '-Dwarnings', str(CORE)]
        subprocess.run([*args, '--test', '-o', str(cls.out / 'rust-tests')], check=True)
        subprocess.run([*args, '--crate-name=stackchan_core', '--crate-type=staticlib,cdylib',
                        '-Cpanic=abort', '-O', '--out-dir', str(cls.out)], check=True)
        lib = cls.lib = c.CDLL(str(cls.out / 'libstackchan_core.so'))
        lib.scv_audio_len.argtypes = [c.c_size_t, c.c_bool]
        lib.scv_audio_len.restype = c.c_size_t
        lib.scv_audio_write.argtypes = [c.c_void_p, c.c_size_t, c.c_void_p, c.c_size_t, c.c_bool]
        lib.scv_audio_write.restype = c.c_size_t
        lib.scv_audio_energy.argtypes = [c.c_void_p, c.c_size_t]
        lib.scv_audio_energy.restype = c.c_uint64
        lib.scv_budget_period.argtypes = [c.POINTER(Period), c.c_int64, c.c_uint32, c.c_uint32]
        lib.scv_budget_period.restype = None

    def test_rust_units(self):
        subprocess.run([str(self.out / 'rust-tests')], check=True, timeout=10)

    def run_cpp(self, name, *opts):
        binary = self.out / name
        subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', *opts,
                        str(TESTS / (name + '.cpp')), str(self.out / 'libstackchan_core.a'),
                        '-pthread', '-ldl', '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True, timeout=10)

    def test_cloud_budget_and_abacus_renewal(self):
        self.run_cpp('budget_policy_test')

    @unittest.skipUnless((ARDUINO_JSON / 'ArduinoJson.h').is_file(), 'requires task arduino:setup')
    def test_ledger_with_firmware_json_parser(self):
        self.run_cpp('budget_ledger_test', '-I', str(ARDUINO_JSON))

    def test_renewals_against_calendar(self):
        jst = timezone(timedelta(hours=9))
        for year in (2024, 2027, 2028, 2099):
            for month in range(1, 13):
                for day, minute in ((1, 0), (1, 828), (15, 90), (29, 1439), (31, 300)):
                    def renewal(y, m):
                        actual = min(day, calendar.monthrange(y, m)[1])
                        return int(datetime(y, m, actual, minute // 60, minute % 60, tzinfo=jst).timestamp())
                    start = renewal(year, month)
                    end = renewal(year + (month == 12), month % 12 + 1)
                    for week in range(1, 5):
                        boundary = start + (week - 1) * 604800
                        following = boundary + 604800 if week < 4 else end
                        for now in (boundary, following - 1):
                            if not 1704067200 <= now < 4102444800 - 9 * 3600:
                                continue
                            p = Period()
                            self.lib.scv_budget_period(c.byref(p), now, day, minute)
                            self.assertEqual((p.cycle, p.week, p.next_reset),
                                             (year * 100 + month, week, following))

    def test_pcm_wave_base64_and_energy(self):
        lib = self.lib
        for samples in (1, 2, 3, 4, 5, 1599, 1600, 1601, 16000, 320000):
            pcm = b''.join(struct.pack('<H', (i * 7919 + 32768) & 65535) for i in range(samples))
            stream = BytesIO()
            with wave.open(stream, 'wb') as wav:
                wav.setparams((1, 2, 16000, samples, 'NONE', 'not compressed'))
                wav.writeframes(pcm)
            raw = stream.getvalue()
            self.assertEqual(lib.scv_audio_energy(pcm, samples),
                             sum(s * s for s, in struct.iter_unpack('<h', pcm)))
            for encoded, expected in ((False, raw), (True, base64.b64encode(raw))):
                n = lib.scv_audio_len(samples, encoded)
                self.assertEqual(n, len(expected))
                buf = c.create_string_buffer(b'!' * (n + 2), n + 2)
                dst = c.byref(buf, 1)
                self.assertEqual(lib.scv_audio_write(pcm, samples, dst, n - 1, encoded), 0)
                self.assertEqual(buf.raw, b'!' * (n + 2))
                self.assertEqual(lib.scv_audio_write(pcm, samples, dst, n, encoded), n)
                self.assertEqual(buf.raw, b'!' + expected + b'!')

    def test_invalid_audio_buffers_fail_closed(self):
        for n in (0, 320001, c.c_size_t(-1).value):
            self.assertEqual(self.lib.scv_audio_len(n, True), 0)
            self.assertEqual(self.lib.scv_audio_write(None, n, None, 1, True), 0)
        self.assertEqual(self.lib.scv_audio_write(None, 1, None, 64, True), 0)
