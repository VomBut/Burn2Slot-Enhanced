# SPDX-License-Identifier: GPL-3.0-or-later
"""Faults after reading source data in the actual DS ZIP collector and CLI."""
import contextlib
import errno
import hashlib
import io
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import B2S_DS_Collect as collector

REAL_ZIP = zipfile.ZipFile
MANIFEST = "intake_manifest.json"
NOTE = "receipts.txt"


class HalfWrite:
    """Proxy only the destination stream, failing in the central directory."""
    def __init__(self, underlying, hits):
        self.underlying = underlying
        self.hits = hits

    def __getattr__(self, name):
        return getattr(self.underlying, name)

    def write(self, data):
        # A real short write before ENOSPC, not a failure opening the source.
        if not data:
            return self.underlying.write(data)
        amount = max(1, len(data) // 2)
        self.underlying.write(data[:amount])
        self.hits.append("central")
        raise OSError(errno.ENOSPC, "injected central-directory write failure")


class OutputFaults(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.sd = self.root / "sd"
        self.sd.mkdir()
        # The path namespace follows the collector under test (604/606).
        code = re.search(r"\]([0-9]{3})", collector.NAME.pattern).group(1)
        self.names = [role + code + "0000.TXT" for role in ("B", "R", "S", "T")]
        self.rom_report = self.names[0]
        self.receipt = self.sd / NOTE
        for name in self.names:
            (self.sd / name).write_bytes(("synthetic report " + name + "\n").encode())
        self.receipt.write_bytes(b"synthetic display receipt\n")
        (self.sd / "unrelated.bin").write_bytes(b"unchanged unrelated data")
        self.before = self.source_snapshot()

    def source_snapshot(self):
        return {str(p.relative_to(self.sd)): (p.read_bytes(), p.stat().st_mode,
                 p.stat().st_ino, p.stat().st_mtime_ns) for p in self.sd.iterdir()}

    def cli(self, output):
        out, err = io.StringIO(), io.StringIO()
        argv = ["B2S_DS_Collect.py", str(self.sd), str(output), "--receipts", str(self.receipt)]
        with patch.object(sys, "argv", argv), contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = collector.main()
        return code, out.getvalue(), err.getvalue()

    @contextlib.contextmanager
    def inject(self, fault):
        hits = []
        target = self.rom_report

        class FaultZip(REAL_ZIP):
            def writestr(self, name, data, *args, **kwargs):
                if self.mode == "x":
                    if fault == "member" and name == self_name:
                        hits.append(fault)
                        raise OSError(errno.ENOSPC, "injected member write failure")
                    if fault == "member-sha" and name == target:
                        # The real ZIP writes different bytes with a correct
                        # ZIP CRC; capture must still detect the SHA mismatch.
                        hits.append(fault)
                        data = bytes([data[0] ^ 1]) + data[1:]
                    if fault == "note" and name == NOTE:
                        hits.append(fault)
                        data += b"changed"
                    if fault == "manifest" and name == MANIFEST:
                        hits.append(fault)
                        value = json.loads(data)
                        value["hardware_verdict"] = "incorrect synthetic value"
                        data = json.dumps(value).encode()
                return super().writestr(name, data, *args, **kwargs)

            def _write_end_record(self):
                if fault == "central" and self.mode == "x":
                    self.fp = HalfWrite(self.fp, hits)
                return super()._write_end_record()

            def _fpclose(self, fp):
                super()._fpclose(fp)
                if fault == "close" and self.mode == "x" and self._fileRefCnt == 0:
                    hits.append(fault)
                    raise OSError(errno.EIO, "injected final close failure")

            def testzip(self):
                if fault == "crc" and self.mode == "r":
                    hits.append(fault)
                    return target
                return super().testzip()

        self_name = self.names[1]

        def factory(file, mode="r", *args, **kwargs):
            if fault == "reopen" and mode == "r":
                hits.append(fault)
                raise OSError(errno.EIO, "injected archive reopen failure")
            return FaultZip(file, mode, *args, **kwargs)

        with patch.object(collector.zipfile, "ZipFile", factory):
            yield hits

    def test_healthy_control(self):
        output = self.root / "healthy.zip"
        code, stdout, stderr = self.cli(output)
        self.assertEqual(code, 0)
        self.assertIn("CAPTURED:", stdout)
        self.assertEqual(stderr, "")
        with REAL_ZIP(output) as z:
            self.assertIsNone(z.testzip())
            manifest = json.loads(z.read(MANIFEST))
            self.assertEqual(manifest["capture_status"], "CAPTURED")
            self.assertEqual(manifest["hardware_verdict"], "UNTESTED_BY_COLLECTOR")
            self.assertEqual(z.read(NOTE), self.before[NOTE][0])
            self.assertEqual(set(z.namelist()), set(self.names) | {NOTE, MANIFEST})
            for item in manifest["files"]:
                expected = self.before[item["name"]][0]
                self.assertEqual(z.read(item["name"]), expected)
                self.assertEqual(item["sha256"], hashlib.sha256(expected).hexdigest())
        self.assertEqual(self.source_snapshot(), self.before)

    def test_fatal_output_failures(self):
        cases = {
            "member": (OSError, "member write failure"),
            "central": (OSError, "central-directory write failure"),
            "close": (OSError, "final close failure"),
            "reopen": (OSError, "archive reopen failure"),
            "crc": (ValueError, "ошибка контрольного чтения ZIP"),
            "member-sha": (ValueError, "не совпал SHA256 внутри ZIP"),
            "note": (ValueError, "не совпали квитанции"),
            "manifest": (ValueError, "не совпала опись ZIP"),
        }
        for fault, (exc, reason) in cases.items():
            with self.subTest(fault=fault):
                direct = self.root / (fault + "-direct.zip")
                output = self.root / (fault + "-cli.zip")
                with self.inject(fault) as hits:
                    with self.assertRaisesRegex(exc, reason):
                        collector.capture(self.sd, direct, self.receipt)
                self.assertEqual(hits, [fault])
                self.assertEqual(self.source_snapshot(), self.before)
                with self.inject(fault) as hits:
                    code, stdout, stderr = self.cli(output)
                self.assertEqual(hits, [fault])
                self.assertEqual(code, 2)
                self.assertNotIn("CAPTURED:", stdout)
                self.assertNotIn("PARTIAL:", stdout)
                self.assertIn("Сбор не завершён", stderr)
                self.assertIn(reason, stderr)
                self.assertEqual(self.source_snapshot(), self.before)
                # An incomplete destination is intentionally not deleted or
                # repaired by the collector. It is not a successful capture.
                self.assertTrue(output.is_file())
                old = output.read_bytes()
                code, stdout, stderr = self.cli(output)
                self.assertEqual(code, 2)
                self.assertNotIn("CAPTURED:", stdout)
                self.assertEqual(output.read_bytes(), old)
                self.assertEqual(self.source_snapshot(), self.before)
                if fault == "central":
                    with self.assertRaises(zipfile.BadZipFile):
                        REAL_ZIP(output)
                if fault == "member":
                    with REAL_ZIP(output) as z:
                        self.assertNotIn(MANIFEST, z.namelist())
                if fault == "member-sha":
                    with REAL_ZIP(output) as z:
                        self.assertIsNone(z.testzip())
                        self.assertNotEqual(z.read(self.rom_report), self.before[self.rom_report][0])


if __name__ == "__main__":
    unittest.main(verbosity=2)
