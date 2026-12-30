#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only independent ROM/dump comparison for B2S M08-03b."""
import argparse
from dataclasses import dataclass, field
import os
from pathlib import Path
import stat
import sys
from typing import BinaryIO, Optional

# Same uniform sector size limits as canTestNor in flasher.cpp. This
# tool does not detect a physical geometry or authorize cartridge writes.
MAX_ROM = 32 * 1024 * 1024
MIN_SECTOR = 4 * 1024
MAX_SECTOR = 512 * 1024
CHUNK = 64 * 1024


class InputError(Exception):
    """Input is unsuitable or a stable comparison could not be completed."""


@dataclass
class RangeResult:
    status: str = "NOT_RUN"
    checked: int = 0
    mismatches: int = 0
    first: Optional[int] = None

    def record(self, offset: int, count: int, first: Optional[int], size: int) -> None:
        if count and self.first is None:
            assert first is not None
            self.first = offset + first
        self.mismatches += count
        self.checked += size

    def finish(self) -> None:
        self.status = "MISMATCH" if self.mismatches else "MATCH"


@dataclass
class Comparison:
    rom_bytes: Optional[int] = None
    dump_bytes: Optional[int] = None
    sector_size: Optional[int] = None
    tail_start: Optional[int] = None
    tail_end: Optional[int] = None
    tail_reason: str = "GEOMETRY_NOT_PROVIDED"
    rom: RangeResult = field(default_factory=RangeResult)
    tail: RangeResult = field(default_factory=RangeResult)
    error: Optional[str] = None

    @property
    def exit_code(self) -> int:
        if self.error is not None:
            return 2
        if "MISMATCH" in (self.rom.status, self.tail.status):
            return 1
        return 0


def open_regular(path: Path) -> BinaryIO:
    # O_NONBLOCK prevents waiting for a FIFO on POSIX. Reject special files
    # using the opened descriptor, not an earlier path-only stat.
    fd = os.open(path, os.O_RDONLY | getattr(os, "O_BINARY", 0) |
                 getattr(os, "O_NONBLOCK", 0))
    try:
        if not stat.S_ISREG(os.fstat(fd).st_mode):
            raise InputError(f"not a regular file: {path}")
        return os.fdopen(fd, "rb")
    except BaseException:
        os.close(fd)
        raise


def snapshot(st: os.stat_result) -> tuple:
    # Access time can legitimately change on a read. Check identity, length,
    # modification and metadata timestamps, but make no authentication claim.
    return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns)


def ensure_unchanged(path: Path, stream: BinaryIO, before: os.stat_result) -> None:
    if (snapshot(os.fstat(stream.fileno())) != snapshot(before) or
            snapshot(path.stat()) != snapshot(before)):
        raise InputError(f"input changed during comparison: {path}")


def read_exact(stream: BinaryIO, count: int, label: str) -> bytes:
    data = stream.read(count)
    if len(data) != count:
        raise InputError(f"short read from {label}: expected {count}, got {len(data)}")
    return data


def compare_rom(rom: BinaryIO, dump: BinaryIO, length: int, out: RangeResult) -> None:
    # Compare exactly [0,N). Equality is fast for clean blocks; a different
    # block is examined byte by byte to give the complete mismatch count.
    for offset in range(0, length, CHUNK):
        size = min(CHUNK, length - offset)
        a = read_exact(rom, size, "ROM")
        b = read_exact(dump, size, "dump ROM range")
        count = 0
        first = None
        if a != b:
            for i, (x, y) in enumerate(zip(a, b)):
                if x != y:
                    if first is None:
                        first = i
                    count += 1
        out.record(offset, count, first, size)
    out.finish()


def compare_padding(dump: BinaryIO, start: int, end: int, out: RangeResult) -> None:
    # The dump is already positioned at N. Offsets remain absolute.
    for offset in range(start, end, CHUNK):
        size = min(CHUNK, end - offset)
        data = read_exact(dump, size, "dump padding range")
        count = size - data.count(b"\xff")
        first = next((i for i, value in enumerate(data) if value != 0xff), None) if count else None
        out.record(offset, count, first, size)
    out.finish()


def compare(rom_path: Path, dump_path: Path, sector_size: Optional[int] = None) -> Comparison:
    rom_path, dump_path = Path(rom_path), Path(dump_path)
    result = Comparison(sector_size=sector_size)
    try:
        with open_regular(rom_path) as rom:
            rom_stat = os.fstat(rom.fileno())
            result.rom_bytes = n = rom_stat.st_size
            with open_regular(dump_path) as dump:
                dump_stat = os.fstat(dump.fileno())
                result.dump_bytes = dump_stat.st_size
                if os.path.samestat(rom_stat, dump_stat):
                    raise InputError("ROM and independent dump must be distinct files")
                if not 1 <= n <= MAX_ROM:
                    raise InputError(f"ROM length must be 1..{MAX_ROM} bytes")
                if sector_size is not None:
                    if (not MIN_SECTOR <= sector_size <= MAX_SECTOR or
                            sector_size & (sector_size - 1)):
                        raise InputError("sector size must be a power of two from 4096 to 524288 bytes")
                    result.tail_start = n
                    result.tail_end = ((n + sector_size - 1) // sector_size) * sector_size
                    if result.tail_end > MAX_ROM:
                        raise InputError("sector end exceeds the 32 MiB ROM window")
                if result.dump_bytes < n:
                    raise InputError("dump is shorter than ROM")

                compare_rom(rom, dump, n, result.rom)
                if sector_size is not None:
                    assert result.tail_end is not None
                    if result.tail_end == n:
                        result.tail.status = "EMPTY"
                        result.tail_reason = "SECTOR_ALIGNED"
                    elif result.dump_bytes < result.tail_end:
                        # No partial padding PASS, even if the available
                        # bytes happen to be FF. The ROM result is separate.
                        result.tail_reason = "INCOMPLETE_PADDING"
                    else:
                        result.tail_reason = "CHECKED"
                        compare_padding(dump, n, result.tail_end, result.tail)

                # Detect ordinary changes/truncation/replacement while
                # reading. Use stationary files; this is not a file lock.
                ensure_unchanged(rom_path, rom, rom_stat)
                ensure_unchanged(dump_path, dump, dump_stat)
    except (OSError, InputError) as exc:
        result.error = str(exc)
        result.rom.status = "ERROR"
        if result.tail.status != "NOT_RUN" or result.tail_reason == "CHECKED":
            result.tail.status = "ERROR"
        result.tail_reason = "INPUT_ERROR"
    return result


def number(value: Optional[int]) -> str:
    return str(value) if value is not None else "UNKNOWN"


def address(value: Optional[int]) -> str:
    return f"0x{value:08X}" if value is not None else "NONE"


def print_result(result: Comparison) -> None:
    print(f"rom_bytes={number(result.rom_bytes)}")
    print(f"dump_bytes={number(result.dump_bytes)}")
    print(f"sector_size={number(result.sector_size)}")
    print(f"tail_start={number(result.tail_start)}")
    print(f"tail_end_exclusive={number(result.tail_end)}")
    for name, scan in (("rom", result.rom), ("tail", result.tail)):
        print(f"{name}_status={scan.status}")
        print(f"{name}_checked_bytes={scan.checked}")
        print(f"{name}_mismatch_count={scan.mismatches}")
        print(f"{name}_first_mismatch={address(scan.first)}")
    print(f"tail_reason={result.tail_reason}")
    if result.error is not None:
        print(f"input error: {result.error}", file=sys.stderr)


def parse_bytes(value: str) -> int:
    try:
        return int(value, 16 if value.lower().startswith("0x") else 10)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected byte count (decimal or 0xHEX)") from exc


def main(argv: Optional[list] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Compare a ROM file and a distinct independent dump without writing either.",
        epilog=(
            "Exit 0: ROM matches and any checked padding matches (EMPTY/NOT_RUN padding is "
            "not a padding verification). Exit 1: mismatch in ROM or checked padding. "
            "Exit 2: invalid input or I/O error. Offsets are zero-based byte addresses. "
            "Counts on ERROR describe only completed read blocks, not a verified result. "
            "Bytes beyond the checked ranges are ignored. This compares files only; "
            "it does not prove cartridge geometry, SAVE, or cold boot.")
    )
    parser.add_argument("rom", type=Path, help="source ROM (1 byte to 32 MiB)")
    parser.add_argument("dump", type=Path, help="independently read dump file")
    parser.add_argument(
        "--sector-size", type=parse_bytes, metavar="BYTES",
        help="confirmed uniform NOR sector size, aligned from byte 0 (4096..524288, "
             "power of two; decimal or 0xHEX). Without it padding is NOT_RUN. "
             "With it, check FF only from ROM end to the next sector boundary "
             "when the entire range is present."
    )
    args = parser.parse_args(argv)
    result = compare(args.rom, args.dump, args.sector_size)
    print_result(result)
    return result.exit_code


if __name__ == "__main__":
    sys.exit(main())
