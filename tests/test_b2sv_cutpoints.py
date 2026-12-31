# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone #172: structural B2SV v1 read-only check, not import authorization.

The wire format follows arm9/source/save_backup.cpp. No backup receipt,
source authentication, restore, or physical access is provided by this model.
"""
import io
from pathlib import Path
import struct
import tempfile
import unittest
import zlib


HEADER = 188
MAX_SAVE = 128 * 1024
HEADER_FORMAT = "<4s6I3Q2I64s64s"


class InvalidBackup(ValueError):
    pass


def exact(stream, size):
    data = bytearray()
    while len(data) < size:
        chunk = stream.read(size - len(data))
        if not chunk or len(chunk) > size - len(data):
            raise InvalidBackup("short or invalid read")
        data.extend(chunk)
    return bytes(data)


def valid_tag(field, length):
    if not 1 <= length <= 64:
        return False
    tag = field[:length]
    return (b"\x00" not in tag and bool(tag.strip(b" \t\r\n"))
            and field[length:] == bytes(64 - length))


def parse(stream):
    h = exact(stream, HEADER)
    (magic, version, medium, kind, rom_crc, rom_size, size,
     session, generation, operation, p_len, l_len, profile, layout) = struct.unpack(
         HEADER_FORMAT, h)
    if (magic != b"B2SV" or version != 1 or not 0 < rom_size <= 32 * 1024**2
            or not all((session, generation, operation))
            or not valid_tag(profile, p_len) or not valid_tag(layout, l_len)):
        raise InvalidBackup("header")
    if not 0 < size <= MAX_SAVE or medium not in (1, 2):
        raise InvalidBackup("size or medium")
    valid_size = (
        (kind == 1 and 256 <= size <= 65536 and size & (size - 1) == 0)
        or (kind == 2 and size in (65536, 131072))
        or (kind == 3 and size in (512, 8192))
    )
    if not valid_size or (medium == 2 and kind != 1):
        raise InvalidBackup("payload shape")
    payload = exact(stream, size)
    crc, = struct.unpack("<I", exact(stream, 4))
    if crc != zlib.crc32(payload):
        raise InvalidBackup("CRC")
    if stream.read(1) != b"":
        raise InvalidBackup("trailing data")
    return payload


def read_file(path):
    with path.open("rb") as stream:
        return parse(stream)


def fixture(kind=3, size=512, medium=1):
    payload = bytes((17 * i + 41) % 256 for i in range(size))
    # Independently specify offsets, rather than round-trip the parser's format.
    h = bytearray(188)
    h[:4] = b"B2SV"
    for offset, value in ((4, 1), (8, medium), (12, kind), (16, 0x10ABCDEF),
                          (20, 8 * 1024**2), (24, size), (52, 2), (56, 8)):
        h[offset:offset+4] = value.to_bytes(4, "little")
    for offset, token in ((28, 7), (36, 9), (44, 11)):
        h[offset:offset+8] = token.to_bytes(8, "little")
    h[60:62] = b"P1"
    h[124:132] = b"linear-1"
    return bytes(h) + payload + zlib.crc32(payload).to_bytes(4, "little"), payload


class ShortReads(io.BytesIO):
    def read(self, size=-1):
        return super().read(min(size, 7))


class Cutpoints(unittest.TestCase):
    def test_every_cut(self):
        blob, payload = fixture()
        self.assertEqual(len(blob), 704)
        self.assertEqual(parse(io.BytesIO(blob)), payload)
        self.assertEqual(parse(ShortReads(blob)), payload)
        for end in range(len(blob)):
            with self.subTest(end=end):
                with self.assertRaises(InvalidBackup):
                    parse(ShortReads(blob[:end]))
        print("All 704 strict prefixes rejected")

    def test_supported_sizes_and_boundaries(self):
        for medium, kind, size in ((1, 1, 256), (1, 1, 65536), (2, 1, 32768),
                                   (1, 2, 65536), (1, 2, 131072),
                                   (1, 3, 512), (1, 3, 8192)):
            blob, payload = fixture(kind, size, medium)
            self.assertEqual(parse(io.BytesIO(blob)), payload)
            for end in (0, 187, 188, 189, 188+size//2, len(blob)-5,
                        len(blob)-4, len(blob)-1):
                with self.subTest(medium=medium, kind=kind, size=size, end=end):
                    with self.assertRaises(InvalidBackup):
                        parse(io.BytesIO(blob[:end]))

    def test_mutations(self):
        blob, _ = fixture()
        for claimed in (0, 511, 513, 8192, MAX_SAVE+1, 0xffffffff):
            bad = bytearray(blob)
            bad[24:28] = claimed.to_bytes(4, "little")
            with self.subTest(size=claimed), self.assertRaises(InvalidBackup):
                parse(io.BytesIO(bad))
        for offset in (0, 4, 8, 12, 20+3, 52, 56, 62, 132, 188,
                       len(blob)-5, len(blob)-4, len(blob)-1):
            bad = bytearray(blob)
            bad[offset] ^= 0x80
            with self.subTest(offset=offset), self.assertRaises(InvalidBackup):
                parse(io.BytesIO(bad))
        with self.assertRaises(InvalidBackup):
            parse(io.BytesIO(blob + b"\0"))

    def test_neighbor_files_unchanged(self):
        blob, payload = fixture()
        with tempfile.TemporaryDirectory() as root:
            good, last = (Path(root) / name for name in ("B2SV0001.BIN", "B2SV0002.BIN"))
            good.write_bytes(blob)
            last.write_bytes(blob[:-1])
            before = {p.name: (p.read_bytes(), p.stat().st_mtime_ns) for p in (good, last)}
            self.assertEqual(read_file(good), payload)
            with self.assertRaises(InvalidBackup):
                read_file(last)
            self.assertEqual(read_file(good), payload)
            after = {p.name: (p.read_bytes(), p.stat().st_mtime_ns)
                     for p in Path(root).iterdir()}
            self.assertEqual(after, before)


if __name__ == "__main__":
    unittest.main()
