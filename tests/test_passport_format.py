# SPDX-License-Identifier: GPL-3.0-or-later
"""#263 / #125 — independent passport wire-format RFC in RAM, not firmware.

Run: python3 -B tests/test_passport_format.py
Proposed v1: exactly 256 bytes, little endian; no physical address, hardware
commands, SD access, profile lookup or GBA executable header assignment.
Uniform-sector geometry only in this candidate, not a supported-board list.

  0..3   magic B2SP        4..5   format version     6..7   length
  8..9   algorithm rev    10..11 producer build    12..15 profile code
 16..19  NOR capacity     20..23 ROM window        24..27 uniform erase size
 28..31  SAVE bytes        32    SAVE kind          33    SAVE source
   34    NOR outcome       35    SAVE outcome      36..39 NOR covered bytes
 40..43  SAVE covered     44..59 preparation token (not board ID)
 60..247 zero reserved   248..251 CRC32 (bytes 0..247, LE)
252..253 publication marker (00 00); 254..255 revoke marker (FF FF).

All decoded fields are historical, including past PASS results and profile
code. Outcomes describe exactly the reported coverage, not current health.
Unknown, skipped, failed and passed are distinct; absent SAVE is not unknown.
Neither a profile code, token, CRC nor exact record bytes prove provenance,
identity, backup availability or freshness. #262 proved a partial erase can
restore old valid bytes; valid structure is NOT permission to write.
A byte-identical prefix of a game or a copy on another cartridge cannot be
distinguished by a RAM decoder. Do not scan ROM for magic. No record grants
fresh/ready or selects an active command route. Writer/lifecycle not here.
"""

from dataclasses import dataclass, fields, replace
from enum import Enum, IntEnum
import struct
import unittest
import zlib


SIZE = 256
CRC_OFFSET = 248
COMMIT_OFFSET = 252
REVOKE_OFFSET = 254
MAGIC = b"B2SP"
FORMAT = 1
ALGORITHM = 1
MAX_NOR = 32 << 20
# All offsets are inside an abstract record, not physical NOR addresses.
HEADER = struct.Struct("<4sHHHHIIIII4BII16s")
COMMITTED = b"\x00\x00"
NOT_REVOKED = b"\xff\xff"


class SaveKind(IntEnum):
    UNKNOWN = 0
    ABSENT = 1
    SRAM = 2  # parallel protocol; does not distinguish FRAM
    FLASH = 3
    EEPROM = 4


class Source(IntEnum):
    UNKNOWN = 0
    HINT = 1
    BOARD = 2
    TEST = 3


class Outcome(IntEnum):
    UNKNOWN = 0
    SKIPPED = 1
    FAILED = 2
    PASSED = 3


class Status(Enum):
    ABSENT = "absent"
    MALFORMED = "malformed"
    UNSUPPORTED = "unsupported"
    UNPUBLISHED = "unpublished"
    REVOKED = "revoked"
    CORRUPT = "corrupt"
    INCONSISTENT = "inconsistent"
    HISTORICAL = "historical"


@dataclass(frozen=True)
class Snapshot:
    algorithm: int
    build: int
    profile: int
    nor_capacity: int
    rom_window: int
    erase_size: int
    save_bytes: int
    save_kind: SaveKind
    save_source: Source
    nor_outcome: Outcome
    save_outcome: Outcome
    nor_covered: int
    save_covered: int
    token: bytes


@dataclass(frozen=True)
class DecodeResult:
    status: Status
    snapshot: Snapshot | None = None


def uint(value, bits):
    # Avoid Python bool and implicit truncation/coercion.
    return type(value) is int and 0 <= value < (1 << bits)


def power2(n):
    return n > 0 and n & (n - 1) == 0


def coverage_ok(outcome, covered, bound):
    if not 0 <= covered <= bound:
        return False
    if outcome in (Outcome.UNKNOWN, Outcome.SKIPPED):
        return covered == 0
    if outcome == Outcome.PASSED:
        return covered > 0
    return outcome == Outcome.FAILED


def valid(snapshot):
    if not isinstance(snapshot, Snapshot):
        return False
    s = snapshot
    if not (uint(s.algorithm, 16) and s.algorithm == ALGORITHM
            and uint(s.build, 16) and s.build > 0):
        return False
    scalars = (s.profile, s.nor_capacity, s.rom_window, s.erase_size,
               s.save_bytes, s.nor_covered, s.save_covered)
    if not all(uint(x, 32) for x in scalars):
        return False
    if not (isinstance(s.save_kind, SaveKind) and isinstance(s.save_source, Source)
            and isinstance(s.nor_outcome, Outcome) and isinstance(s.save_outcome, Outcome)):
        return False
    if not (type(s.token) is bytes and len(s.token) == 16
            and s.token not in (bytes(16), b"\xff" * 16)):
        return False
    if s.profile == 0:
        # This conservative candidate cannot represent partially known geometry.
        if (s.nor_capacity, s.rom_window, s.erase_size) != (0, 0, 0):
            return False
    else:
        if not (256 <= s.erase_size <= s.nor_capacity <= MAX_NOR
                and power2(s.nor_capacity) and power2(s.erase_size)
                and s.nor_capacity % s.erase_size == 0
                and 0 < s.rom_window <= s.nor_capacity):
            return False
    if not coverage_ok(s.nor_outcome, s.nor_covered, s.rom_window):
        return False
    if s.profile == 0 and s.nor_outcome not in (Outcome.UNKNOWN, Outcome.SKIPPED):
        return False
    if s.save_kind == SaveKind.UNKNOWN:
        return (s.save_bytes == 0 and s.save_source == Source.UNKNOWN
                and s.save_outcome in (Outcome.UNKNOWN, Outcome.SKIPPED)
                and s.save_covered == 0)
    if s.save_kind == SaveKind.ABSENT:
        # Explicit historical board evidence only. A memory test cannot prove
        # absence, and Unknown/0 and a game's None/0 are different concepts.
        return (s.save_bytes == 0 and s.save_source == Source.BOARD
                and s.save_outcome in (Outcome.UNKNOWN, Outcome.SKIPPED)
                and s.save_covered == 0)
    if s.save_kind == SaveKind.SRAM:
        size_ok = 256 <= s.save_bytes <= 65536 and power2(s.save_bytes)
    elif s.save_kind == SaveKind.FLASH:
        size_ok = s.save_bytes in (65536, 131072)
    else:
        size_ok = s.save_bytes in (512, 8192)
    if not size_ok or s.save_source == Source.UNKNOWN:
        return False
    if not coverage_ok(s.save_outcome, s.save_covered, s.save_bytes):
        return False
    if s.save_source == Source.HINT:
        return s.save_outcome in (Outcome.UNKNOWN, Outcome.SKIPPED)
    if s.save_source == Source.TEST:
        # Historical tested size claim needs full successful SAVE coverage.
        return s.save_outcome == Outcome.PASSED and s.save_covered == s.save_bytes
    # Board specification alone does not constitute a successful memory test.
    return s.save_outcome != Outcome.PASSED


def serialize(s):
    """Construct the canonical complete RAM bytes; not a publication routine."""
    if not valid(s):
        raise ValueError("inconsistent snapshot")
    header = HEADER.pack(MAGIC, FORMAT, SIZE, s.algorithm, s.build, s.profile,
                         s.nor_capacity, s.rom_window, s.erase_size,
                         s.save_bytes, s.save_kind, s.save_source,
                         s.nor_outcome, s.save_outcome, s.nor_covered,
                         s.save_covered, s.token)
    body = header + bytes(CRC_OFFSET - len(header))
    return body + struct.pack("<I", zlib.crc32(body)) + COMMITTED + NOT_REVOKED


def decode(raw):
    # Caller supplies one bounded immutable RAM record (not a whole ROM).
    if type(raw) is not bytes:
        return DecodeResult(Status.MALFORMED)
    if len(raw) != SIZE:
        return DecodeResult(Status.MALFORMED)
    if raw[:4] != MAGIC:
        return DecodeResult(Status.ABSENT)
    (magic, version, length, algo, build, profile, capacity, window, erase,
     save_bytes, kind, source, nor_outcome, save_outcome, nor_covered,
     save_covered, token) = HEADER.unpack_from(raw)
    if version != FORMAT or algo != ALGORITHM:
        return DecodeResult(Status.UNSUPPORTED)
    if length != SIZE:
        return DecodeResult(Status.MALFORMED)
    if raw[REVOKE_OFFSET:] != NOT_REVOKED:
        return DecodeResult(Status.REVOKED)
    if raw[COMMIT_OFFSET:REVOKE_OFFSET] != COMMITTED:
        return DecodeResult(Status.UNPUBLISHED)
    if struct.unpack_from("<I", raw, CRC_OFFSET)[0] != zlib.crc32(raw[:CRC_OFFSET]):
        return DecodeResult(Status.CORRUPT)
    if any(raw[HEADER.size:CRC_OFFSET]):
        return DecodeResult(Status.INCONSISTENT)
    try:
        s = Snapshot(algo, build, profile, capacity, window, erase, save_bytes,
                     SaveKind(kind), Source(source), Outcome(nor_outcome),
                     Outcome(save_outcome), nor_covered, save_covered, token)
    except ValueError:
        return DecodeResult(Status.INCONSISTENT)
    if not valid(s):
        return DecodeResult(Status.INCONSISTENT)
    return DecodeResult(Status.HISTORICAL, s)


BASE = Snapshot(1, 606, 0x01234567, 16 << 20, 8 << 20, 64 << 10,
                32768, SaveKind.SRAM, Source.TEST, Outcome.PASSED, Outcome.PASSED,
                8 << 20, 32768, bytes(range(1, 17)))
GOLDEN = bytes.fromhex(
    "423253500100000101005e026745230100000001000080000000010000800000"
    "0203030300008000008000000102030405060708090a0b0c0d0e0f10"
) + bytes(188) + bytes.fromhex("ace19fb7 0000ffff")


def rechecksum(raw):
    # Test helper for semantically invalid but CRC-correct fixtures. Independent
    # byte offsets, not production serializer (which properly refuses these).
    return raw[:248] + zlib.crc32(raw[:248]).to_bytes(4, "little") + raw[252:]


def patch(raw, offset, payload):
    return rechecksum(raw[:offset] + payload + raw[offset+len(payload):])


def u16(n):
    return n.to_bytes(2, "little")


def u32(n):
    return n.to_bytes(4, "little")


class FormatTests(unittest.TestCase):
    def rejected(self, raw, status=None):
        result = decode(raw)
        self.assertNotEqual(result.status, Status.HISTORICAL)
        self.assertIsNone(result.snapshot)
        if status is not None:
            self.assertEqual(result.status, status)

    def test_golden_and_endian(self):
        self.assertEqual(HEADER.size, 60)
        self.assertEqual(len(GOLDEN), 256)
        self.assertEqual(serialize(BASE), GOLDEN)
        result = decode(GOLDEN)
        self.assertEqual(result, DecodeResult(Status.HISTORICAL, BASE))
        self.assertEqual(serialize(result.snapshot), GOLDEN)
        self.assertEqual(GOLDEN[12:16], bytes.fromhex("67452301"))
        self.assertEqual(GOLDEN[16:20], bytes.fromhex("00000001"))
        self.assertEqual(GOLDEN[6:8], bytes.fromhex("0001"))
        self.assertEqual(GOLDEN[-4:], bytes.fromhex("0000ffff"))
        self.assertEqual(zlib.crc32(b"123456789"), 0xcbf43926)

    def test_roundtrip_geometry_and_save(self):
        # Independently enumerated valid categories, not filtering by valid().
        saves = [
            (SaveKind.UNKNOWN, 0, Source.UNKNOWN, Outcome.UNKNOWN, 0),
            (SaveKind.UNKNOWN, 0, Source.UNKNOWN, Outcome.SKIPPED, 0),
            (SaveKind.ABSENT, 0, Source.BOARD, Outcome.SKIPPED, 0),
            (SaveKind.ABSENT, 0, Source.BOARD, Outcome.UNKNOWN, 0),
        ]
        for kind, sizes in ((SaveKind.SRAM, (256, 16384, 32768, 65536)),
                            (SaveKind.FLASH, (65536, 131072)),
                            (SaveKind.EEPROM, (512, 8192))):
            for size in sizes:
                saves.extend(((kind, size, Source.HINT, Outcome.UNKNOWN, 0),
                              (kind, size, Source.HINT, Outcome.SKIPPED, 0),
                              (kind, size, Source.BOARD, Outcome.UNKNOWN, 0),
                              (kind, size, Source.BOARD, Outcome.FAILED, size//2),
                              (kind, size, Source.TEST, Outcome.PASSED, size)))
        geometries = [
            (0, 0, 0, 0, Outcome.UNKNOWN, 0),
            (0, 0, 0, 0, Outcome.SKIPPED, 0),
            (1, 1 << 20, 1 << 20, 256, Outcome.SKIPPED, 0),
            (0xffffffff, MAX_NOR, MAX_NOR, 128 << 10, Outcome.PASSED, MAX_NOR),
            (7, MAX_NOR, MAX_NOR-256, 128 << 10, Outcome.PASSED, 65536),
            (7, 16 << 20, 8 << 20, 64 << 10, Outcome.FAILED, 0),
            (7, 16 << 20, 8 << 20, 64 << 10, Outcome.FAILED, 1),
            (7, 16 << 20, 8 << 20, 64 << 10, Outcome.UNKNOWN, 0),
        ]
        for kind, size, source, save_out, save_cov in saves:
            for profile, cap, window, erase, nor_out, nor_cov in geometries:
                with self.subTest(kind=kind, size=size, source=source, profile=profile,
                                  window=window, nor_out=nor_out, save_out=save_out):
                    s = replace(BASE, profile=profile, nor_capacity=cap, rom_window=window,
                                erase_size=erase, nor_outcome=nor_out, nor_covered=nor_cov,
                                save_kind=kind, save_bytes=size, save_source=source,
                                save_outcome=save_out, save_covered=save_cov)
                    raw = serialize(s)
                    self.assertEqual(decode(raw), DecodeResult(Status.HISTORICAL, s))
                    self.assertEqual(serialize(decode(raw).snapshot), raw)

    def test_every_truncation_and_extension(self):
        for length in range(256):
            with self.subTest(length=length):
                self.rejected(GOLDEN[:length], Status.MALFORMED)
        for extra in (b"\x00", b"\xff", GOLDEN, bytes(4096)):
            self.rejected(GOLDEN + extra, Status.MALFORMED)
        for raw in (None, "", 256, bytearray(GOLDEN), memoryview(GOLDEN)):
            self.rejected(raw, Status.MALFORMED)

    def test_every_single_bit_corruption(self):
        for offset in range(256):
            for bit in range(8):
                with self.subTest(offset=offset, bit=bit):
                    raw = bytearray(GOLDEN)
                    raw[offset] ^= 1 << bit
                    self.rejected(bytes(raw))

    def test_version_length_reserved_and_states_with_correct_crc(self):
        for offset, payload, expected in (
                (4, u16(0), Status.UNSUPPORTED),
                (4, u16(2), Status.UNSUPPORTED),
                (4, u16(65535), Status.UNSUPPORTED),
                (6, u16(0), Status.MALFORMED),
                (6, u16(255), Status.MALFORMED),
                (6, u16(257), Status.MALFORMED),
                (6, u16(65535), Status.MALFORMED),
                (8, u16(0), Status.UNSUPPORTED),
                (8, u16(2), Status.UNSUPPORTED),
                (8, u16(65535), Status.UNSUPPORTED)):
            self.rejected(patch(GOLDEN, offset, payload), expected)
        for offset in range(60, 248):
            with self.subTest(reserved=offset):
                self.rejected(patch(GOLDEN, offset, b"\x01"), Status.INCONSISTENT)
        # Unpublished even if entire body+CRC is intact; any partial commit or
        # partial revoke state is not accepted (two marker fields independent).
        # Exhaustive individual marker values, with other marker valid.
        # CRC excludes these state bytes; no need to recompute it.
        for v in range(1, 65536):
            self.rejected(GOLDEN[:252] + u16(v) + GOLDEN[254:], Status.UNPUBLISHED)
        for v in range(65535):
            self.rejected(GOLDEN[:254] + u16(v), Status.REVOKED)

    def test_semantic_conflicts_even_with_correct_crc(self):
        # Explicit wire edits bypass serializer, with CRC repaired.
        bad = [
            (10, u16(0)), (12, u32(0)),
            (16, u32(0)), (16, u32(3 << 20)),
            (16, u32(MAX_NOR+1)), (16, u32(64 << 20)),
            (16, u32(24 << 20)), (16, u32(0xffffffff)),
            (20, u32(0)), (20, u32((16 << 20)+1)),
            (20, u32(0xffffffff)), (20, u32(1)),
            (24, u32(0)), (24, u32(255)), (24, u32(300)),
            (24, u32(32 << 20)), (24, u32(0xffffffff)),
            (28, u32(0)), (28, u32(255)), (28, u32(32767)),
            (28, u32(65537)), (28, u32(0xffffffff)),
            (32, b"\x00"), (32, b"\x01"), (32, b"\x03"), (32, b"\x04"),
            (32, b"\x05"), (32, b"\xff"),
            (33, b"\x00"), (33, b"\x01"), (33, b"\x02"), (33, b"\x04"),
            (34, b"\x00"), (34, b"\x01"), (34, b"\xff"),
            (35, b"\x00"), (35, b"\x01"), (35, b"\x02"), (35, b"\xff"),
            (36, u32(0)), (36, u32((8 << 20)+1)), (36, u32(0xffffffff)),
            (40, u32(0)), (40, u32(32767)), (40, u32(32769)),
            (40, u32(0xffffffff)), (44, bytes(16)), (44, b"\xff"*16),
        ]
        for offset, payload in bad:
            with self.subTest(offset=offset, payload=payload.hex()):
                self.rejected(patch(GOLDEN, offset, payload), Status.INCONSISTENT)
        # Cross-field cases: same size=0 but Unknown and Absent do not share
        # source or proof, and a hint must not be turned into a tested result.
        for kind, source, outcome, covered in (
                (SaveKind.UNKNOWN, Source.BOARD, Outcome.UNKNOWN, 0),
                (SaveKind.ABSENT, Source.UNKNOWN, Outcome.UNKNOWN, 0),
                (SaveKind.ABSENT, Source.TEST, Outcome.PASSED, 0),
                (SaveKind.UNKNOWN, Source.UNKNOWN, Outcome.PASSED, 0),
                (SaveKind.ABSENT, Source.BOARD, Outcome.SKIPPED, 1)):
            raw = patch(GOLDEN, 28, u32(0)+bytes((kind, source, BASE.nor_outcome, outcome)))
            self.rejected(patch(raw, 40, u32(covered)), Status.INCONSISTENT)

    def test_serializer_rejects_invalid_and_overflow_without_wrapping(self):
        for field in ("profile", "nor_capacity", "rom_window", "erase_size",
                      "save_bytes", "nor_covered", "save_covered"):
            for n in (-1, 1 << 32, (1 << 64)+1, True, 1.5):
                with self.subTest(field=field, value=n):
                    with self.assertRaises(ValueError):
                        serialize(replace(BASE, **{field: n}))
        for field in ("algorithm", "build"):
            for n in (-1, 1 << 16, True, 1.5):
                with self.subTest(field=field, value=n):
                    with self.assertRaises(ValueError):
                        serialize(replace(BASE, **{field: n}))
        for field, value in (("save_kind", 2), ("save_source", 3),
                             ("nor_outcome", 3), ("save_outcome", 3),
                             ("token", b""), ("token", bytes(15)),
                             ("token", bytes(17)), ("token", bytearray(BASE.token))):
            with self.subTest(field=field, value=value):
                with self.assertRaises(ValueError):
                    serialize(replace(BASE, **{field: value}))

    def test_serializer_semantic_vetoes(self):
        bad = (
            replace(BASE, profile=0),
            replace(BASE, nor_capacity=0),
            replace(BASE, nor_capacity=MAX_NOR+1),
            replace(BASE, nor_capacity=64 << 20),
            replace(BASE, nor_capacity=24 << 20),
            replace(BASE, rom_window=BASE.nor_capacity+1),
            replace(BASE, erase_size=300),
            replace(BASE, nor_covered=0),
            replace(BASE, nor_covered=BASE.rom_window+1),
            replace(BASE, nor_outcome=Outcome.UNKNOWN),
            replace(BASE, save_bytes=0),
            replace(BASE, save_kind=SaveKind.UNKNOWN),
            replace(BASE, save_source=Source.HINT),
            replace(BASE, save_source=Source.BOARD),
            replace(BASE, save_outcome=Outcome.FAILED),
            replace(BASE, save_covered=BASE.save_bytes-1),
            replace(BASE, token=bytes(16)),
            replace(BASE, token=b"\xff"*16),
            replace(BASE, algorithm=2),
            replace(BASE, build=0),
            replace(BASE, profile=0, nor_capacity=0, rom_window=0, erase_size=0,
                    nor_covered=0, nor_outcome=Outcome.FAILED),
            replace(BASE, save_kind=SaveKind.ABSENT, save_bytes=0,
                    save_source=Source.UNKNOWN, save_outcome=Outcome.SKIPPED,
                    save_covered=0),
        )
        for s in bad:
            with self.subTest(snapshot=s):
                with self.assertRaises(ValueError):
                    serialize(s)
        # Decoder's cross-field unknown geometry + failed outcome case.
        raw = patch(GOLDEN, 12, bytes(16))
        raw = patch(raw, 36, u32(0))
        raw = patch(raw, 34, bytes((Outcome.FAILED,)))
        self.rejected(raw, Status.INCONSISTENT)

    def test_signatures_copy_and_resurrection_are_not_authority(self):
        for raw in (bytes(256), b"\xff"*256, b"ROM!" + GOLDEN[4:]):
            self.rejected(raw, Status.ABSENT)
        self.rejected(MAGIC + bytes(252))
        self.rejected(b"\x31" + GOLDEN[:-1], Status.ABSENT)
        self.rejected(b"game-prefix" + GOLDEN, Status.MALFORMED)
        self.rejected(GOLDEN + b"game-tail", Status.MALFORMED)
        # Byte-identical record on another cart or in a game's exact prefix:
        # there is no external provenance input. A parser cannot distinguish.
        clone = bytes(bytearray(GOLDEN))
        game = clone + b"synthetic-game"
        self.assertEqual(decode(clone), decode(GOLDEN))
        self.assertEqual(decode(game[:SIZE]), decode(GOLDEN))
        # Explicit no-resurrection counterexample from #262: restore only the
        # revoke marker; CRC valid again because body unchanged. Still HISTORY.
        invalidated = patch(GOLDEN, REVOKE_OFFSET, b"\x00\x00")
        self.rejected(invalidated, Status.REVOKED)
        restored = invalidated[:REVOKE_OFFSET] + NOT_REVOKED
        self.assertEqual(restored, GOLDEN)
        result = decode(restored)
        self.assertEqual(result.status, Status.HISTORICAL)
        # A changed yet semantically valid record with recomputed CRC is
        # indistinguishable from a genuine record with those historical fields.
        edited = patch(GOLDEN, 10, u16(607))
        self.assertEqual(decode(edited),
                         DecodeResult(Status.HISTORICAL, replace(BASE, build=607)))
        self.assertEqual({f.name for f in fields(result)}, {"status", "snapshot"})
        self.assertEqual({f.name for f in fields(result.snapshot)},
                         {"algorithm", "build", "profile", "nor_capacity",
                          "rom_window", "erase_size", "save_bytes", "save_kind",
                          "save_source", "nor_outcome", "save_outcome",
                          "nor_covered", "save_covered", "token"})
        self.assertNotIn("ready", {status.value for status in Status})
        self.assertNotIn("fresh", {status.value for status in Status})


if __name__ == "__main__":
    unittest.main(verbosity=2)
