#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic host-only tests of independent ROM/dump comparison."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "compare_dump.py"
sys.path.insert(0, str(SCRIPT.parent))
import compare_dump as cd


def fingerprint(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(cd.CHUNK), b""):
            digest.update(block)
    info = path.stat()
    return digest.hexdigest(), info.st_size, info.st_mtime_ns


def changed(data, *offsets):
    result = bytearray(data)
    for offset in offsets:
        result[offset] ^= 0x01
    return bytes(result)


class CompareDumpTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.rom = self.root / "source.gba"
        self.dump = self.root / "dump.bin"
        self.sector = 4096
        self.source = bytes(range(256)) * 16 + b"\x42"
        self.n = len(self.source)
        self.e = 8192
        self.complete = self.source + b"\xff" * (self.e - self.n)

    def pair(self, rom, dump):
        self.rom.write_bytes(rom)
        self.dump.write_bytes(dump)

    def snapshot(self):
        return {p.name: fingerprint(p) for p in sorted(self.root.iterdir())}

    def compare(self, sector=None):
        before = self.snapshot()
        result = cd.compare(self.rom, self.dump, sector)
        self.assertEqual(self.snapshot(), before, "comparison changed its inputs or created a file")
        return result

    def assert_scan(self, scan, status, size, count=0, first=None):
        self.assertEqual((scan.status, scan.checked, scan.mismatches, scan.first),
                         (status, size, count, first))

    def cli(self, *args):
        before = self.snapshot()
        run = subprocess.run([sys.executable, "-B", str(SCRIPT), *map(str, args)],
                             capture_output=True, text=True, timeout=15)
        self.assertEqual(self.snapshot(), before)
        fields = dict(line.split("=", 1) for line in run.stdout.splitlines() if "=" in line)
        return run, fields

    def test_odd_length_full_padding(self):
        self.pair(self.source, self.complete)
        result = self.compare(self.sector)
        self.assertEqual(result.exit_code, 0)
        self.assertEqual((result.rom_bytes, result.dump_bytes), (self.n, self.e))
        self.assertEqual((result.tail_start, result.tail_end), (self.n, self.e))
        self.assert_scan(result.rom, "MATCH", self.n)
        self.assert_scan(result.tail, "MATCH", self.e - self.n)

    def test_exact_boundary_classification(self):
        data = self.complete + b"\x00"
        for offset, expected_rom, expected_tail in [
            (self.n - 1, 1, 0),
            (self.n, 0, 1),
            (self.e - 1, 0, 1),
            (self.e, 0, 0),
        ]:
            with self.subTest(offset=offset):
                self.pair(self.source, changed(data, offset))
                result = self.compare(self.sector)
                self.assertEqual(result.exit_code, int(bool(expected_rom or expected_tail)))
                self.assert_scan(result.rom, "MISMATCH" if expected_rom else "MATCH",
                                 self.n, expected_rom, offset if expected_rom else None)
                self.assert_scan(result.tail, "MISMATCH" if expected_tail else "MATCH",
                                 self.e - self.n, expected_tail, offset if expected_tail else None)

    def test_length_boundaries_and_incomplete_tail(self):
        for length in (self.n - 1, self.n, self.e - 1, self.e, self.e + 1):
            with self.subTest(length=length):
                # The available partial padding is non-FF. It must not be
                # presented as a complete padding comparison.
                data = (self.complete + b"\x00")[:length]
                if self.n < length < self.e:
                    data = changed(data, self.n)
                self.pair(self.source, data)
                result = self.compare(self.sector)
                self.assertEqual(result.dump_bytes, length)
                if length < self.n:
                    self.assertEqual(result.exit_code, 2)
                    self.assert_scan(result.rom, "ERROR", 0)
                else:
                    self.assertEqual(result.exit_code, 0)
                    self.assert_scan(result.rom, "MATCH", self.n)
                if length < self.e:
                    self.assert_scan(result.tail, "NOT_RUN", 0)
                    if length >= self.n:
                        self.assertEqual(result.tail_reason, "INCOMPLETE_PADDING")
                else:
                    self.assert_scan(result.tail, "MATCH", self.e - self.n)

    def test_aligned_empty_tail(self):
        rom = self.source[:-1]
        for extra in (b"", b"\x00" * self.sector):
            with self.subTest(extra=len(extra)):
                self.pair(rom, rom + extra)
                result = self.compare(self.sector)
                self.assertEqual(result.exit_code, 0)
                self.assertEqual((result.tail_start, result.tail_end), (len(rom), len(rom)))
                self.assert_scan(result.rom, "MATCH", len(rom))
                self.assert_scan(result.tail, "EMPTY", 0)
                self.assertEqual(result.tail_reason, "SECTOR_ALIGNED")

    def test_unknown_geometry_ignores_extra_bytes(self):
        self.pair(self.source, self.source + b"\x00" * 99)
        result = self.compare()
        self.assertEqual(result.exit_code, 0)
        self.assert_scan(result.rom, "MATCH", self.n)
        self.assert_scan(result.tail, "NOT_RUN", 0)
        self.assertEqual(result.tail_reason, "GEOMETRY_NOT_PROVIDED")
        self.assertIsNone(result.tail_end)

    def test_rom_mismatch_without_geometry(self):
        self.pair(self.source, changed(self.source, 0, 17, self.n - 1))
        result = self.compare()
        self.assertEqual(result.exit_code, 1)
        self.assert_scan(result.rom, "MISMATCH", self.n, 3, 0)
        self.assert_scan(result.tail, "NOT_RUN", 0)

    def test_both_ranges_reported_independently(self):
        self.pair(self.source, changed(self.complete, 2, self.n - 1, self.n + 1, self.e - 1))
        result = self.compare(self.sector)
        self.assertEqual(result.exit_code, 1)
        self.assert_scan(result.rom, "MISMATCH", self.n, 2, 2)
        self.assert_scan(result.tail, "MISMATCH", self.e - self.n, 2, self.n + 1)

    def test_rom_mismatches_across_blocks(self):
        rom = b"\x5a" * (2 * cd.CHUNK + 1)
        offsets = (cd.CHUNK - 1, cd.CHUNK, 2 * cd.CHUNK)
        self.pair(rom, changed(rom, *offsets))
        result = self.compare()
        self.assertEqual(result.exit_code, 1)
        self.assert_scan(result.rom, "MISMATCH", len(rom), len(offsets), offsets[0])

    def test_padding_mismatches_across_blocks(self):
        rom = b"\x42"
        sector = cd.MAX_SECTOR
        offsets = (1, 1 + cd.CHUNK, sector - 1)
        self.pair(rom, changed(rom + b"\xff" * (sector - 1), *offsets))
        result = self.compare(sector)
        self.assertEqual(result.exit_code, 1)
        self.assert_scan(result.rom, "MATCH", 1)
        self.assert_scan(result.tail, "MISMATCH", sector - 1, len(offsets), 1)

    def test_invalid_sector_geometry(self):
        self.pair(self.source, self.complete)
        for sector in (-4096, 0, 4095, 6144, 524289, 1048576):
            with self.subTest(sector=sector):
                result = self.compare(sector)
                self.assertEqual(result.exit_code, 2)
                self.assert_scan(result.rom, "ERROR", 0)
                self.assert_scan(result.tail, "NOT_RUN", 0)

    def test_empty_and_oversize_rom(self):
        self.pair(b"", b"\xff")
        result = self.compare()
        self.assertEqual(result.exit_code, 2)
        with self.rom.open("wb") as stream:
            stream.truncate(cd.MAX_ROM + 1)
        result = self.compare()
        self.assertEqual(result.exit_code, 2)
        self.assertEqual(result.rom_bytes, cd.MAX_ROM + 1)
        self.assert_scan(result.rom, "ERROR", 0)

    def test_32_mib_and_bounded_reads(self):
        for path, size in ((self.rom, cd.MAX_ROM), (self.dump, cd.MAX_ROM + 1)):
            with path.open("wb") as stream:
                stream.truncate(size)
        with mock.patch.object(cd, "read_exact", wraps=cd.read_exact) as reader:
            result = self.compare(cd.MAX_SECTOR)
            self.assertEqual(result.exit_code, 0)
            self.assert_scan(result.rom, "MATCH", cd.MAX_ROM)
            self.assert_scan(result.tail, "EMPTY", 0)
            self.assertEqual(reader.call_count, 2 * cd.MAX_ROM // cd.CHUNK)
            self.assertTrue(all(0 < call.args[1] <= cd.CHUNK for call in reader.call_args_list))
        with self.dump.open("r+b") as stream:
            stream.seek(cd.MAX_ROM - 1)
            stream.write(b"\x01")
        result = self.compare(cd.MAX_SECTOR)
        self.assertEqual(result.exit_code, 1)
        self.assert_scan(result.rom, "MISMATCH", cd.MAX_ROM, 1, cd.MAX_ROM - 1)

    def test_missing_file_and_directory(self):
        self.rom.write_bytes(self.source)
        before = fingerprint(self.rom)
        for path in (self.dump, self.root):
            with self.subTest(path=path):
                result = cd.compare(self.rom, path)
                self.assertEqual(result.exit_code, 2)
                self.assert_scan(result.rom, "ERROR", 0)
        self.assertFalse(self.dump.exists())
        self.assertEqual(fingerprint(self.rom), before)

    def test_same_file_rejected(self):
        self.rom.write_bytes(self.source)
        before = self.snapshot()
        result = cd.compare(self.rom, self.rom)
        self.assertEqual(result.exit_code, 2)
        self.assertEqual(self.snapshot(), before)

    def test_hard_link_rejected(self):
        self.rom.write_bytes(self.source)
        try:
            os.link(self.rom, self.dump)
        except OSError as exc:
            self.skipTest(f"hard links unavailable: {exc}")
        result = self.compare()
        self.assertEqual(result.exit_code, 2)
        self.assert_scan(result.rom, "ERROR", 0)

    @unittest.skipUnless(hasattr(os, "mkfifo"), "POSIX FIFO unavailable")
    def test_fifo_rejected_without_blocking(self):
        self.rom.write_bytes(self.source)
        os.mkfifo(self.dump)
        run = subprocess.run([sys.executable, "-B", str(SCRIPT), str(self.rom), str(self.dump)],
                             capture_output=True, text=True, timeout=5)
        self.assertEqual(run.returncode, 2)
        self.assertIn("not a regular file", run.stderr)
        self.assertEqual(self.rom.read_bytes(), self.source)

    def test_short_read_after_initial_size_check(self):
        data = b"\x02" * (2 * cd.CHUNK)
        self.pair(data, data)
        before_rom = fingerprint(self.rom)
        original = cd.read_exact
        calls = 0

        def truncate_on_second_dump_read(stream, count, label):
            nonlocal calls
            if label == "dump ROM range":
                calls += 1
                if calls == 2:
                    with self.dump.open("r+b") as other:
                        other.truncate(cd.CHUNK)
            return original(stream, count, label)

        with mock.patch.object(cd, "read_exact", side_effect=truncate_on_second_dump_read):
            result = cd.compare(self.rom, self.dump)
        self.assertEqual(result.exit_code, 2)
        self.assert_scan(result.rom, "ERROR", cd.CHUNK)
        self.assertIn("short read", result.error)
        self.assertEqual(fingerprint(self.rom), before_rom)

    def test_short_read_in_padding(self):
        sector = cd.MAX_SECTOR
        self.pair(b"\x01", b"\x01" + b"\xff" * (sector - 1))
        original = cd.read_exact
        padding_calls = 0

        def truncate_padding(stream, count, label):
            nonlocal padding_calls
            if label == "dump padding range":
                padding_calls += 1
                if padding_calls == 2:
                    with self.dump.open("r+b") as other:
                        other.truncate(1 + cd.CHUNK)
            return original(stream, count, label)

        with mock.patch.object(cd, "read_exact", side_effect=truncate_padding):
            result = cd.compare(self.rom, self.dump, sector)
        self.assertEqual(result.exit_code, 2)
        self.assert_scan(result.rom, "ERROR", 1)
        self.assert_scan(result.tail, "ERROR", cd.CHUNK)
        self.assertIn("short read", result.error)

    def test_same_size_change_invalidates_match(self):
        self.pair(self.source, self.complete)
        original = cd.ensure_unchanged

        def change_before_snapshot(path, stream, info):
            if path == self.dump:
                with self.dump.open("r+b") as other:
                    other.write(b"\xff")
                os.utime(path, ns=(info.st_atime_ns, info.st_mtime_ns + 2_000_000_000))
            return original(path, stream, info)

        with mock.patch.object(cd, "ensure_unchanged", side_effect=change_before_snapshot):
            result = cd.compare(self.rom, self.dump, self.sector)
        self.assertEqual(result.exit_code, 2)
        self.assertEqual(result.rom.status, "ERROR")
        self.assertEqual(result.tail.status, "ERROR")
        self.assertIn("input changed", result.error)

    def test_io_error(self):
        self.pair(self.source, self.complete)
        with mock.patch.object(cd, "read_exact", side_effect=OSError("synthetic read failure")):
            result = self.compare()
        self.assertEqual(result.exit_code, 2)
        self.assert_scan(result.rom, "ERROR", 0)
        self.assertIn("synthetic read failure", result.error)

    def test_cli_help_and_status_fields(self):
        run, _ = self.cli("--help")
        self.assertEqual(run.returncode, 0)
        for token in ("--sector-size", "Exit 0", "Exit 1", "Exit 2", "NOT_RUN", "zero-based"):
            self.assertIn(token, " ".join(run.stdout.split()))
        self.pair(self.source, self.complete)
        for geometry in ("4096", "0x1000"):
            run, fields = self.cli(self.rom, self.dump, "--sector-size", geometry)
            self.assertEqual(run.returncode, 0)
            self.assertEqual(fields["rom_bytes"], str(self.n))
            self.assertEqual(fields["dump_bytes"], str(self.e))
            self.assertEqual(fields["rom_status"], "MATCH")
            self.assertEqual(fields["rom_checked_bytes"], str(self.n))
            self.assertEqual(fields["rom_mismatch_count"], "0")
            self.assertEqual(fields["rom_first_mismatch"], "NONE")
            self.assertEqual(fields["tail_status"], "MATCH")
            self.assertEqual(fields["tail_checked_bytes"], str(self.e - self.n))
            self.assertEqual(fields["tail_start"], str(self.n))
            self.assertEqual(fields["tail_end_exclusive"], str(self.e))
        run, fields = self.cli(self.rom, self.dump)
        self.assertEqual(run.returncode, 0)
        self.assertEqual(fields["tail_status"], "NOT_RUN")
        self.assertEqual(fields["tail_end_exclusive"], "UNKNOWN")

        self.pair(self.source, changed(self.complete, self.n - 1, self.n))
        run, fields = self.cli(self.rom, self.dump, "--sector-size", self.sector)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(fields["rom_first_mismatch"], "0x00001000")
        self.assertEqual(fields["tail_first_mismatch"], "0x00001001")
        self.assertEqual(fields["rom_mismatch_count"], "1")
        self.assertEqual(fields["tail_mismatch_count"], "1")
        self.pair(self.source, self.source[:-1])
        run, fields = self.cli(self.rom, self.dump)
        self.assertEqual(run.returncode, 2)
        self.assertEqual(fields["rom_status"], "ERROR")
        self.assertIn("shorter than ROM", run.stderr)
        for invalid in ("none", "4097"):
            run, _ = self.cli(self.rom, self.dump, "--sector-size", invalid)
            self.assertEqual(run.returncode, 2)
            self.assertTrue(run.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
