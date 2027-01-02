# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare both DS screens to reviewed #266 and #269 frames, including the live version."""
import hashlib
from pathlib import Path
import re
import struct
import sys
import zlib

HEADER = b'P6\n256 384\n255\n'
# 605, #266, run 53249371384. Never refresh these from the candidate.
STEPS = {
    60: ('RU boot', '4dc16c0defc91b8574ac608310917032731339aa2b40994ec0b47c54f76ca08e'),
    120: ('Down', '3196fef04b22e87a877576338e311b7d7f06d6e097f616faadd3057bd66b0d44'),
    180: ('Y English', '94e5b7c14f395d58193d467ac8a691e61bc63bd87cfce6759d79fd48f33e523b'),
    240: ('SELECT both', 'bb0b62a96680b0bde9f5a7a1882c4ec459e5a37d1c5244267cdc82f2280e4239'),
    300: ('Y Russian', '67d08fd6098821454d8a5912f4e968d55d2cb775e79c6c36d1dc12000e55dd4f'),
    360: ('SELECT lower', '3196fef04b22e87a877576338e311b7d7f06d6e097f616faadd3057bd66b0d44'),
    # #269: both file extensions, TXT hidden, exact CRC, invalid header and return.
    420: ('Up to Analyze', '4dc16c0defc91b8574ac608310917032731339aa2b40994ec0b47c54f76ca08e'),
    480: ('FAT browser', '15b0ea70460aca3b729cad24c9f3c5caf79cd707d36221b0ee15962faa50d26b'),
    540: ('B2S FAT TEST / BEEE75C0 / SRAM 32768', '97cabd6082d7ce91c031d4e74b3ca96f152d2fb6c9835611c76742064fce10e1'),
    600: ('B after analysis', '4dc16c0defc91b8574ac608310917032731339aa2b40994ec0b47c54f76ca08e'),
    660: ('Reopen browser', '15b0ea70460aca3b729cad24c9f3c5caf79cd707d36221b0ee15962faa50d26b'),
    720: ('Select ZZ_BAD.gba', 'cdcbd82bc2c4b87717e461b6cce8b93c0cde721933901bda28cf405f01b9899b'),
    780: ('Reject bad header', '7552a1aad3ffb73222113510ccfd8e8f8df4b2565eca88d85c397a3464724883'),
    840: ('B after error', '4dc16c0defc91b8574ac608310917032731339aa2b40994ec0b47c54f76ca08e'),
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def identify(build, commit):
    if (build / 'commit.txt').read_text().strip() != commit:
        raise ValueError('wrong build commit')
    version, = re.findall(r'^TARGET\s*:=\s*Burn2Slot_Enhanced_v(\d+\.\d+\.\d+)[ \t]*$',
                          Path('Makefile').read_text(), re.M)
    rom, = build.glob('*.nds')
    if rom.name != f'Burn2Slot_Enhanced_v{version}.nds':
        raise ValueError('wrong NDS name')
    sha = digest(rom.read_bytes())
    if (build / 'SHA256SUMS').read_text().splitlines().count(f'{sha}  {rom.name}') != 1:
        raise ValueError('wrong NDS digest')
    print(f'commit={commit} NDS={rom.name} sha256={sha}')
    return version


def png(path, pixels):
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))
    rows = b''.join(b'\0' + pixels[i:i+768] for i in range(0, len(pixels), 768))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 256, 384, 8, 2, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def check(raw, frame, version, tiles):
    if not raw.startswith(HEADER) or len(raw) != len(HEADER) + 768 * 384:
        raise ValueError('invalid PPM')
    pixels = bytearray(raw[len(HEADER):])
    # Validate the actual title first. Canonicalize only its version and shifted suffix.
    def title(x, y, suffix=''):
        for row in range(8):
            def render(v):
                text = v + suffix
                if len(text) > 32-x:
                    raise ValueError('title overflow')
                rgb = bytearray()
                for ch in text.ljust(32-x):
                    offset = 16*ord(ch) + 2*row
                    for word in tiles[offset:offset+2]:
                        for shift in range(0, 16, 4):
                            rgb.extend(b'\xfb\xfb\xfb' if (word >> shift) & 15 else b'8i\xa2')
                return rgb
            start = (y+row)*768 + 24*x
            end = (y+row+1)*768
            if pixels[start:end] != render(version):
                raise ValueError('version or title mismatch')
            pixels[start:end] = render('0.6.5')
    if frame in (180, 240):
        title(5, 194, ' main menu')
    elif frame in (60, 120, 300, 360, 420, 600, 840):
        title(18, 194)
    if frame in (240, 300):
        title(20, 2)
    if digest(HEADER + pixels) != STEPS[frame][1]:
        raise ValueError('screen mismatch')


def tiles():
    return [int(x, 16) for x in re.findall(r'0x[0-9a-fA-F]+', Path('arm9/include/font.inc').read_text())]


if __name__ == '__main__':
    build, commit, work, out = sys.argv[1:]
    version = identify(Path(build), commit)
    if work == '--preflight':
        sys.exit(0)
    failed = False
    for frame, (label, _) in STEPS.items():
        try:
            raw = (Path(work) / f'frame-{frame:04}.ppm').read_bytes()
            if len(raw) == len(HEADER) + 768 * 384:
                png(Path(out) / f'{frame:04}.png', raw[len(HEADER):])
            check(raw, frame, version, tiles())
            print(f'PASS {frame} {label} {digest(raw)}')
        except (OSError, ValueError) as error:
            print(f'FAIL {frame} {label}: {error}')
            failed = True
    sys.exit(int(failed))
