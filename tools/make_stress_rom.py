#!/usr/bin/env python3
"""Pad the project's original save-test homebrew to exercise the full writer."""
import sys,random
from pathlib import Path
src=Path(sys.argv[1]).read_bytes()
assert len(src)<8*1024*1024 and b'SRAM_V113' in src
out=src+random.Random(0xB203).randbytes(8*1024*1024-len(src))
Path(sys.argv[2]).write_bytes(out)
