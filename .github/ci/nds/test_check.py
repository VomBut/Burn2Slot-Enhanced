# SPDX-License-Identifier: GPL-3.0-or-later
"""Negative controls on this run's actual frames, after the positive checks."""
from pathlib import Path
import sys
from check import HEADER, check, identify, tiles

build, commit, work = sys.argv[1:]
version = identify(Path(build), commit)
font = tiles()


def reject(label, fn, *args):
    try:
        fn(*args)
    except ValueError:
        print('Rejected', label)
    else:
        raise SystemExit('False positive: ' + label)


boot = (Path(work) / 'frame-0060.ppm').read_bytes()
both = (Path(work) / 'frame-0240.ppm').read_bytes()
reject('stale commit', identify, Path(build), commit + '0')
reject('frozen cursor', check, boot, 120, version, font)
reject('wrong language', check, boot, 180, version, font)
reject('blank output', check, HEADER + bytes(768 * 384), 60, version, font)
reject('truncated image', check, boot[:-1], 60, version, font)
reject('missing top screen', check, boot[:len(HEADER)+768*192] + both[-768*192:], 240, version, font)
reject('wrong version', check, both, 240, version + '1', font)

browser = (Path(work) / 'frame-0480.ppm').read_bytes()
valid = (Path(work) / 'frame-0540.ppm').read_bytes()
bad = (Path(work) / 'frame-0780.ppm').read_bytes()
reject('browser skipped', check, valid, 480, version, font)
reject('stuck on first file', check, browser, 720, version, font)
reject('bad header accepted', check, valid, 780, version, font)
reject('stale error after B', check, bad, 840, version, font)
