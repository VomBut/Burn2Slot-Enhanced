#!/usr/bin/env python3
"""Pad the project's trusted original SaveTest homebrew for HOST stress tests.

A marker is a format check, not proof of the input's identity. Never overwrite
an input or an earlier output; choose a new destination on the PC.
"""
import argparse
import os
from pathlib import Path
import random
import sys

LIMIT = 8 * 1024 * 1024


def write_new(path, data):
    # Hold the exclusive creation result before entering the cleanup block:
    # if opening fails (including an existing link), never unlink that path.
    out = path.open("xb")
    created = None
    try:
        with out:
            created = os.fstat(out.fileno())
            if out.write(data) != len(data):
                raise OSError("short output write")
            out.flush()
            os.fsync(out.fileno())
    except BaseException:
        # Remove only our own incomplete destination on a handled failure.
        # If cleanup cannot be confirmed, explicitly report that condition.
        try:
            if created is None or not os.path.samestat(created, path.lstat()):
                raise OSError("cannot confirm identity of incomplete output")
            path.unlink()
        except FileNotFoundError:
            pass
        except OSError as cleanup:
            raise OSError(f"incomplete output could not be removed: {path}: {cleanup}") from cleanup
        raise


def generate(source, destination):
    with source.open("rb") as f:
        # The old contract requires an input strictly smaller than 8 MiB.
        # Reading at most LIMIT bytes also bounds memory for oversized files.
        src = f.read(LIMIT)
    if len(src) >= LIMIT:
        raise ValueError("source must be smaller than 8 MiB")
    if b"SRAM_V113" not in src:
        raise ValueError("source lacks expected SRAM_V113 marker")
    data = src + random.Random(0xB203).randbytes(LIMIT - len(src))
    write_new(destination, data)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path, help="new output file (must not exist)")
    args = parser.parse_args(argv)
    try:
        generate(args.source, args.destination)
    except (OSError, ValueError) as exc:
        print(f"Stress ROM not created: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("Stress ROM generation interrupted.", file=sys.stderr)
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
