# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05c-01 (#130): fail-closed, read-only SAVE import contract.

Run: python3 -B tests/test_save_import_format.py

B2SV v1 describes the *existing* #98 save_backup.cpp wire format, not a new
production format. Raw data has no self-describing identity. A caller must
supply an independently established source record (including an exact file
digest, payload CRC, ROM identity and mapping), and an independently known
target identity. The record is a model input, not a manifest file format;
hashes read from the candidate itself are NOT independent evidence.

This conservative contract only considers an exact same-identity transfer.
No conversion, bank mapping, EEPROM byte reordering, patch adaptation,
Batteryless slot recovery, backup, bus access or restore authorization.
The only success value is immutable identified payload for further review.
Historical B2SV session tokens describe the capture, not a current permit.
"""
from dataclasses import dataclass, replace
from enum import Enum, IntEnum
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

KIB = 1024
MAX_ROM = 32 * 1024 * KIB
MAX_SAVE = 128 * KIB
HEADER = 188
TRAILER = 4
CHUNK = 4096
U32_MAX = (1 << 32) - 1
U64_MAX = (1 << 64) - 1


class Encoding(Enum):
    RAW_GAME = "raw-game"
    RAW_PHYSICAL = "raw-physical-window"
    B2SV_V1 = "b2sv-v1"


class Medium(IntEnum):
    SEPARATE = 1
    BATTERYLESS_NOR = 2


class Payload(IntEnum):
    SRAM = 1
    FLASH = 2
    EEPROM = 3


@dataclass(frozen=True)
class Identity:
    rom_crc: int
    rom_bytes: int
    medium: Medium
    kind: Payload
    size: int
    profile: bytes
    layout: bytes  # exact versioned encoding, including patch/layout if any


@dataclass(frozen=True)
class Evidence:
    encoding: Encoding
    identity: Identity
    length: int
    file_digest: bytes
    payload_crc: int
    # The original capture tokens are mandatory for B2SV, absent for raw.
    capture: tuple | None = None
    independent: bool = False


@dataclass(frozen=True)
class Target:
    identity: Identity
    independently_known: bool = False


class Status(Enum):
    IDENTIFIED = "payload identified, review only"
    UNKNOWN_FORMAT = "unknown or unspecified format"
    UNPROVEN = "independent evidence required"
    INVALID_IDENTITY = "invalid or unsupported identity"
    INCOMPATIBLE = "ROM, medium, protocol, size, profile or layout differs"
    LENGTH = "invalid, short or appended file length"
    HEADER = "incorrect B2SV metadata/version/canonical header"
    CRC = "payload CRC differs"
    FILE_CHANGED = "selected file differs from independent record"
    IO = "read/open/close failed"


@dataclass(frozen=True)
class Result:
    status: Status
    payload: bytes | None = None


def uint(n, limit):
    return type(n) is int and 0 <= n <= limit


def valid_tag(tag):
    return (type(tag) is bytes and 0 < len(tag) <= 64
            and b"\0" not in tag and bool(tag.strip(b" \t\r\n")))


def valid_identity(i):
    if not (isinstance(i, Identity) and uint(i.rom_crc, U32_MAX)
            and uint(i.rom_bytes, MAX_ROM) and i.rom_bytes >= 0xc0
            and type(i.medium) is Medium and type(i.kind) is Payload
            and uint(i.size, MAX_SAVE) and valid_tag(i.profile)
            and valid_tag(i.layout)):
        return False
    if i.medium is Medium.BATTERYLESS_NOR and i.kind is not Payload.SRAM:
        return False
    if i.kind is Payload.SRAM:
        return 256 <= i.size <= 64*KIB and not (i.size & (i.size-1))
    if i.kind is Payload.FLASH:
        return i.size in (64*KIB, 128*KIB)
    return i.kind is Payload.EEPROM and i.size in (512, 8*KIB)


def valid_capture(tokens):
    return (type(tokens) is tuple and len(tokens) == 3
            and all(uint(t, U64_MAX) and t != 0 for t in tokens))


def crc(data):
    return zlib.crc32(data) & U32_MAX


def canonical_header(e):
    # The caller validated all fixed-width fields and tags before packing.
    i = e.identity
    return struct.pack("<4s6I3Q2I64s64s", b"B2SV", 1, i.medium, i.kind,
                       i.rom_crc, i.rom_bytes, i.size, *e.capture,
                       len(i.profile), len(i.layout), i.profile, i.layout)


def bounded_read(open_source, length):
    """Read exactly the bounded independently known length and EOF.
    Return immutable bytes; do not reopen the mutable path for consumption.
    Short positive reads are valid; zero early, oversize, IO/close are not.
    """
    data = bytearray()
    try:
        with open_source() as source:
            while len(data) < length:
                count = min(CHUNK, length-len(data))
                piece = source.read(count)
                if type(piece) is not bytes or len(piece) > count:
                    return Result(Status.IO)
                if not piece:
                    return Result(Status.LENGTH)
                data.extend(piece)
            eof = source.read(1)
            if type(eof) is not bytes or len(eof) > 1:
                return Result(Status.IO)
            if eof:
                return Result(Status.LENGTH)
    except (OSError, ValueError):
        return Result(Status.IO)
    return bytes(data)


def inspect_import(open_source, e, target):
    if type(e.encoding) is not Encoding:
        return Result(Status.UNKNOWN_FORMAT)
    if e.independent is not True or target.independently_known is not True:
        return Result(Status.UNPROVEN)
    if not valid_identity(e.identity) or not valid_identity(target.identity):
        return Result(Status.INVALID_IDENTITY)
    if e.identity != target.identity:
        return Result(Status.INCOMPATIBLE)
    container = e.encoding is Encoding.B2SV_V1
    if container and not valid_capture(e.capture):
        return Result(Status.INVALID_IDENTITY)
    if not container and e.capture is not None:
        return Result(Status.INVALID_IDENTITY)
    # No guessed conversion of logical game bytes into physical NOR slots.
    if e.encoding is Encoding.RAW_GAME and e.identity.medium is not Medium.SEPARATE:
        return Result(Status.INCOMPATIBLE)
    if (type(e.file_digest) is not bytes or len(e.file_digest) != 32
            or not uint(e.payload_crc, U32_MAX)):
        return Result(Status.UNPROVEN)
    # Compute length from bounded identity, never from a container field.
    length = e.identity.size + (HEADER + TRAILER if container else 0)
    if not uint(e.length, MAX_SAVE + HEADER + TRAILER) or e.length != length:
        return Result(Status.LENGTH)
    file = bounded_read(open_source, length)
    if isinstance(file, Result):
        return file
    if container:
        # Full canonical header comparison validates magic, version, tags,
        # zero padding and capture identity. Never allocate from parsed sizes.
        if file[:HEADER] != canonical_header(e):
            return Result(Status.HEADER)
        payload = file[HEADER:-TRAILER]
        trailer_crc = struct.unpack("<I", file[-TRAILER:])[0]
        if trailer_crc != e.payload_crc:
            return Result(Status.CRC)
    else:
        payload = file  # no slicing, guessing a header or trimming padding
    if crc(payload) != e.payload_crc:
        return Result(Status.CRC)
    if sha256(file).digest() != e.file_digest:
        return Result(Status.FILE_CHANGED)
    return Result(Status.IDENTIFIED, payload)


# Synthetic fixture producer: explicit offsets transcribed from the C++
# writer rather than invoking the model's canonical_header().
def fixture_b2sv(i, data, capture):
    h = bytearray(HEADER)
    h[0:4] = b"B2SV"
    for offset, value in ((4, 1), (8, i.medium), (12, i.kind),
                          (16, i.rom_crc), (20, i.rom_bytes),
                          (24, i.size), (52, len(i.profile)), (56, len(i.layout))):
        h[offset:offset+4] = int(value).to_bytes(4, "little")
    for offset, value in zip((28, 36, 44), capture):
        h[offset:offset+8] = value.to_bytes(8, "little")
    h[60:60+len(i.profile)] = i.profile
    h[124:124+len(i.layout)] = i.layout
    return bytes(h) + data + crc(data).to_bytes(4, "little")


def fixture(i, encoding, data=None):
    if data is None:
        data = bytes((n ^ (n >> 8)) & 255 for n in range(i.size))
    capture = (11, 22, 33) if encoding is Encoding.B2SV_V1 else None
    file = fixture_b2sv(i, data, capture) if capture else data
    evidence = Evidence(encoding, i, len(file), sha256(file).digest(),
                        crc(data), capture, True)
    return file, evidence, data


class ShortReads(BytesIO):
    def read(self, size):
        return super().read(min(size, 17))


class ImportTests(unittest.TestCase):
    checks = 0
    identity = Identity(0x12345678, 1 << 20, Medium.SEPARATE,
                        Payload.EEPROM, 512, b"board-rev-A", b"exact-format-v1")

    def check(self, file, e, status, data=None, *, target=None, opener=None):
        type(self).checks += 1
        if target is None:
            target = Target(e.identity, True)
        result = inspect_import(opener or (lambda: BytesIO(file)), e, target)
        self.assertEqual(result, Result(status, data))
        if result.payload is not None:
            self.assertIs(type(result.payload), bytes)

    def test_exact_supported_lengths_and_formats(self):
        pairs = [(Payload.EEPROM, 512), (Payload.EEPROM, 8*KIB),
                 (Payload.SRAM, 256), (Payload.SRAM, 512),
                 (Payload.SRAM, 8*KIB), (Payload.SRAM, 32*KIB),
                 (Payload.SRAM, 64*KIB), (Payload.FLASH, 64*KIB),
                 (Payload.FLASH, 128*KIB)]
        for kind, size in pairs:
            i = replace(self.identity, kind=kind, size=size)
            for encoding in Encoding:
                with self.subTest(kind=kind, size=size, encoding=encoding):
                    file, e, data = fixture(i, encoding)
                    self.check(file, e, Status.IDENTIFIED, data)
                    self.check(file, e, Status.IDENTIFIED, data,
                               opener=lambda: ShortReads(file))
                    self.check(file[:-1], e, Status.LENGTH)
                    self.check(file+b"\0", e, Status.LENGTH)
        i = replace(self.identity, medium=Medium.BATTERYLESS_NOR,
                    kind=Payload.SRAM, size=32*KIB, layout=b"batteryless-v1")
        for encoding in (Encoding.RAW_PHYSICAL, Encoding.B2SV_V1):
            file, e, data = fixture(i, encoding)
            self.check(file, e, Status.IDENTIFIED, data)
        file, e, _ = fixture(i, Encoding.RAW_GAME)
        self.check(file, e, Status.INCOMPATIBLE)

    def test_never_infer_format_from_bytes_or_name(self):
        for prefix in (b"B2SV", b"\xff"*4, b"\0"*4):
            data = prefix + b"\x95" * (512-len(prefix))
            for encoding in (Encoding.RAW_GAME, Encoding.RAW_PHYSICAL):
                file, e, _ = fixture(self.identity, encoding, data)
                self.check(file, e, Status.IDENTIFIED, data)
                self.check(file, replace(e, encoding=None), Status.UNKNOWN_FORMAT)
                self.check(file, replace(e, encoding="raw-game"), Status.UNKNOWN_FORMAT)
        # A whole container mislabeled as raw cannot be silently stripped.
        file, e, data = fixture(self.identity, Encoding.B2SV_V1)
        raw = fixture(self.identity, Encoding.RAW_PHYSICAL, data)[1]
        self.check(file, raw, Status.LENGTH)
        self.check(data, e, Status.LENGTH)
        # Real local file, not user data. Filename doesn't establish format.
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "external.sav"
            p.write_bytes(file)
            self.check(file, e, Status.IDENTIFIED, data, opener=lambda: p.open("rb"))
            self.assertEqual(p.read_bytes(), file)
            p.write_bytes(data)
            self.check(data, e, Status.LENGTH, opener=lambda: p.open("rb"))
            p.unlink()
            self.check(data, raw, Status.IO, opener=lambda: p.open("rb"))

    def test_identity_and_evidence(self):
        file, e, _ = fixture(self.identity, Encoding.RAW_PHYSICAL)
        for change in (dict(rom_crc=0), dict(rom_bytes=2 << 20),
                       dict(kind=Payload.SRAM), dict(size=8192),
                       dict(profile=b"board-rev-B"), dict(layout=b"exact-format-v2"),
                       dict(kind=Payload.SRAM, medium=Medium.BATTERYLESS_NOR)):
            self.check(file, e, Status.INCOMPATIBLE,
                       target=Target(replace(self.identity, **change), True))
        for change in (dict(rom_bytes=0), dict(rom_bytes=MAX_ROM+1),
                       dict(rom_crc=1 << 32), dict(size=0), dict(size=513),
                       dict(size=1 << 32), dict(kind=0), dict(medium=0),
                       dict(profile=b""), dict(profile=b"x"*65),
                       dict(layout=b" \t"), dict(layout=b"v1\0v2"),
                       dict(medium=Medium.BATTERYLESS_NOR)):
            self.check(file, replace(e, identity=replace(self.identity, **change)),
                       Status.INVALID_IDENTITY)
        # Both 512B and 64KiB have more than one plausible protocol.
        for size, a, b in ((512, Payload.EEPROM, Payload.SRAM),
                           (64*KIB, Payload.SRAM, Payload.FLASH)):
            i = replace(self.identity, size=size, kind=a)
            file, e, _ = fixture(i, Encoding.RAW_GAME)
            self.check(file, e, Status.INCOMPATIBLE,
                       target=Target(replace(i, kind=b), True))
        self.check(file, replace(e, independent=False), Status.UNPROVEN)
        self.check(file, e, Status.UNPROVEN, target=Target(e.identity))
        self.check(file, replace(e, file_digest=b""), Status.UNPROVEN)
        self.check(file, replace(e, payload_crc=-1), Status.UNPROVEN)
        self.check(file, replace(e, capture=(11, 22, 33)), Status.INVALID_IDENTITY)
        for n in (False, -1, 0, 1 << 32, (1 << 64)-1, MAX_SAVE+HEADER+TRAILER+1):
            self.check(file, replace(e, length=n), Status.LENGTH,
                       opener=lambda: self.fail("invalid length opened source"))

    def test_b2sv_metadata_corruption_even_with_updated_file_digest(self):
        file, e, _ = fixture(self.identity, Encoding.B2SV_V1)
        self.assertEqual(len(canonical_header(e)), HEADER)
        # Every byte in the documented header, including padding.
        for offset in range(HEADER):
            bad = file[:offset] + bytes([file[offset] ^ 0x80]) + file[offset+1:]
            self.check(bad, replace(e, file_digest=sha256(bad).digest()), Status.HEADER)
        for tokens in (None, (), (0, 22, 33), (11, 22, 1 << 64), (True, 22, 33)):
            self.check(file, replace(e, capture=tokens), Status.INVALID_IDENTITY)
        other = fixture_b2sv(e.identity, file[HEADER:-TRAILER], (44, 55, 66))
        self.check(other, replace(e, file_digest=sha256(other).digest()), Status.HEADER)
        # Tokens are capture provenance; no relation to a destination session.
        self.check(file, e, Status.IDENTIFIED, file[HEADER:-TRAILER])

    def test_changed_payload_trailer_or_record(self):
        for encoding in Encoding:
            file, e, data = fixture(self.identity, encoding)
            off = HEADER if encoding is Encoding.B2SV_V1 else 0
            replacement = bytes([data[0] ^ 1]) + data[1:]
            changed = file[:off] + replacement + file[off+len(data):]
            self.check(changed, e, Status.CRC)
            if encoding is Encoding.B2SV_V1:
                bad_tail = file[:-1] + bytes([file[-1] ^ 1])
                self.check(bad_tail, replace(e, file_digest=sha256(bad_tail).digest()),
                           Status.CRC)
                changed = fixture_b2sv(e.identity, replacement, e.capture)
                self.check(changed, e, Status.CRC)
            # Updating CRC metadata without the independently recorded whole
            # file hash still fails, even with internally consistent trailer.
            self.check(changed, replace(e, payload_crc=crc(replacement)),
                       Status.FILE_CHANGED)
            self.check(file, replace(e, file_digest=b"\x00"*32), Status.FILE_CHANGED)
            self.check(file, e, Status.IDENTIFIED, data)

    def test_io_and_read_boundary(self):
        i = replace(self.identity, kind=Payload.FLASH, size=128*KIB)
        file, e, data = fixture(i, Encoding.B2SV_V1)

        class Fault(BytesIO):
            def __init__(self, mode):
                super().__init__(file)
                self.mode = mode

            def read(self, n):
                if self.mode == "short" and self.tell() >= CHUNK:
                    return b""
                if self.mode == "read" and self.tell() >= CHUNK:
                    raise OSError("read failure")
                if self.mode == "oversized":
                    return super().read(n+1)
                if self.mode == "eof" and self.tell() == len(file):
                    raise OSError("EOF read failed")
                return super().read(n)

            def close(self):
                super().close()
                if self.mode == "close":
                    raise OSError("close failure")

        for mode, status in (("short", Status.LENGTH), ("read", Status.IO),
                             ("oversized", Status.IO), ("eof", Status.IO),
                             ("close", Status.IO)):
            self.check(file, e, status, opener=lambda: Fault(mode))
        # Substitution after the record was selected. No second path reopen:
        # later consumers receive the immutable snapshot, not a path/permit.
        buf = BytesIO(file)
        self.check(file, e, Status.IDENTIFIED, data, opener=lambda: buf)
        self.assertTrue(buf.closed)
        self.assertEqual(crc(bytes(range(256))*2), 0x1c613576)


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(ImportTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    print(f"M06-05c-01: {ImportTests.checks} import cases; "
          f"{len(result.failures)+len(result.errors)} failed test groups")
    raise SystemExit(not result.wasSuccessful())
