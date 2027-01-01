# SPDX-License-Identifier: GPL-3.0-or-later
"""P0 #195: actual stress generator CLI and simulated output I/O faults.

All source bytes are synthetic; nothing is launched or written to a cartridge.
"""
import contextlib
import io
import os
from pathlib import Path
import random
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "make_stress_rom.py"
LIMIT = 8 * 1024 * 1024
GOOD = b"synthetic fixture only\x00SRAM_V113\x00"
OLD = b"existing destination data"


class GeneratorTests(unittest.TestCase):
    def setUp(self):
        self.workspace = TemporaryDirectory()
        self.addCleanup(self.workspace.cleanup)
        self.dir = Path(self.workspace.name)
        self.source = self.dir / "source.gba"
        self.dest = self.dir / "Stress8M.gba"
        self.source.write_bytes(GOOD)

    def invoke(self, optimized, source=None, dest=None):
        flags = ["-B", "-O"] if optimized else ["-B"]
        return subprocess.run([sys.executable, *flags, str(SCRIPT),
                               str(source or self.source), str(dest or self.dest)],
                              capture_output=True, text=True)

    def test_valid_deterministic_legacy_bytes(self):
        expected = GOOD + random.Random(0xB203).randbytes(LIMIT - len(GOOD))
        for optimized in (False, True):
            with self.subTest(optimized=optimized):
                self.assertEqual(self.invoke(optimized).returncode, 0)
                self.assertEqual(self.dest.read_bytes(), expected)
                self.assertEqual(self.source.read_bytes(), GOOD)
                self.dest.unlink()

    def test_existing_destination_and_source_aliases(self):
        for optimized in (False, True):
            with self.subTest(optimized=optimized, kind="existing"):
                self.dest.write_bytes(OLD)
                try:
                    result = self.invoke(optimized)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(self.dest.read_bytes(), OLD)
                    self.assertEqual(self.source.read_bytes(), GOOD)
                finally:
                    self.dest.unlink()
            with self.subTest(optimized=optimized, kind="identical"):
                try:
                    result = self.invoke(optimized, dest=self.source)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertEqual(self.source.read_bytes(), GOOD)
                finally:
                    self.source.write_bytes(GOOD)

    def test_hardlink_and_symlink_aliases(self):
        for kind, create in (
            ("hardlink", lambda: os.link(self.source, self.dest)),
            ("symlink", lambda: self.dest.symlink_to(self.source)),
        ):
            for optimized in (False, True):
                with self.subTest(kind=kind, optimized=optimized):
                    try:
                        create()
                    except (OSError, NotImplementedError) as exc:
                        # Link support varies across Windows/filesystems.
                        self.skipTest(f"{kind} unavailable: {exc}")
                    try:
                        result = self.invoke(optimized)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertEqual(self.source.read_bytes(), GOOD)
                        self.assertEqual(self.dest.read_bytes(), GOOD)
                    finally:
                        self.dest.unlink()
                        self.source.write_bytes(GOOD)

    def test_dangling_output_symlink(self):
        target = self.dir / "missing.gba"
        try:
            self.dest.symlink_to(target)
        except (OSError, NotImplementedError) as exc:
            self.skipTest(f"symlink unavailable: {exc}")
        for optimized in (False, True):
            with self.subTest(optimized=optimized):
                result = self.invoke(optimized)
                self.assertNotEqual(result.returncode, 0)
                self.assertTrue(self.dest.is_symlink())
                self.assertFalse(target.exists())

    def test_invalid_input_no_output(self):
        for data in (b"", b"no SRAM marker", GOOD.ljust(LIMIT, b"\0"),
                     GOOD.ljust(LIMIT + 1, b"\0")):
            self.source.write_bytes(data)
            for optimized in (False, True):
                with self.subTest(size=len(data), optimized=optimized):
                    try:
                        result = self.invoke(optimized)
                        self.assertNotEqual(result.returncode, 0)
                        self.assertFalse(self.dest.exists())
                        self.assertEqual(self.source.read_bytes(), data)
                    finally:
                        if self.dest.exists():
                            self.dest.unlink()

    def test_invalid_input_does_not_touch_existing_destination(self):
        self.source.write_bytes(b"no SRAM marker")
        for optimized in (False, True):
            with self.subTest(optimized=optimized):
                self.dest.write_bytes(OLD)
                result = self.invoke(optimized)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.dest.read_bytes(), OLD)

    def test_io_errors_and_argument_errors(self):
        for optimized in (False, True):
            with self.subTest(optimized=optimized):
                for source, dest in (
                    (self.dir / "missing-source", self.dest),
                    (self.source, self.dir / "missing-parent" / "output.gba"),
                    (self.source, self.dir),
                ):
                    result = self.invoke(optimized, source, dest)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertNotIn("Traceback", result.stderr)
                    self.assertFalse(self.dest.exists())
                flags = ["-O"] if optimized else []
                result = subprocess.run([sys.executable, *flags, str(SCRIPT)],
                                        capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertNotIn("Traceback", result.stderr)
                self.assertEqual(self.source.read_bytes(), GOOD)

    def test_partial_output_cleanup(self):
        # Exercise the real CLI path in-process with a file wrapper which
        # writes a real prefix, then reports a short write / I/O / close error.
        original_open = Path.open

        for fault in ("short", "write", "close"):
            with self.subTest(fault=fault):
                observed = []

                class FaultFile:
                    def __init__(self, f):
                        self.f = f

                    def __getattr__(self, name):
                        return getattr(self.f, name)

                    def __enter__(self):
                        self.f.__enter__()
                        return self

                    def __exit__(self, typ, value, tb):
                        result = self.f.__exit__(typ, value, tb)
                        if fault == "close":
                            raise OSError("injected close failure")
                        return result

                    def write(self, data):
                        observed.append(fault)
                        if fault == "short":
                            return self.f.write(data[:17])
                        if fault == "write":
                            self.f.write(data[:17])
                            raise OSError("injected write failure")
                        return self.f.write(data)

                def opening(path, mode="r", *args, **kwargs):
                    f = original_open(path, mode, *args, **kwargs)
                    if path == self.dest and mode in ("wb", "xb"):
                        return FaultFile(f)
                    return f

                status = 0
                with patch.object(Path, "open", opening), patch.object(
                    sys, "argv", [str(SCRIPT), str(self.source), str(self.dest)]
                ), contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                    try:
                        runpy.run_path(str(SCRIPT), run_name="__main__")
                    except SystemExit as exc:
                        status = exc.code
                    except OSError:
                        status = 1
                try:
                    self.assertTrue(observed, "injected output fault not exercised")
                    self.assertNotEqual(status, 0)
                    self.assertFalse(self.dest.exists(), "failed output left behind")
                    self.assertEqual(self.source.read_bytes(), GOOD)
                finally:
                    if self.dest.exists():
                        self.dest.unlink()


if __name__ == "__main__":
    unittest.main()
