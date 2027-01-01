# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05c-02 (#131): native SAVE byte/bank mapping, offline HOST model.

Run: python3 -B tests/test_save_dump_mapping.py

Derived from save_test.cpp (physical SRAM span, Flash off+a with 64 KiB
windows), eeprom.cpp (8-byte blocks, MSB first, four dummy response bits),
and DsBus (only bit zero of a serial response sample carries data).
No cartridge/socket/file I/O, protocol discovery, bus commands, writes,
backup, import parser, SAVE adaptation or authorization to restore.

Representations below are explicit model identifiers, NOT new on-disk
formats or a claim that an arbitrary emulator/vendor dump uses this order.
The input Mapping is independently verified metadata, not a size guess.
Dump parts are ordered and tagged with physical span/bank/block indices;
their tags must already be trusted. The model cannot detect incorrectly
labelled data, a failed physical bank selection, or a valid-length payload
from a different game; #130, physical evidence, #98/#88 handle those.

EEPROM block bytes and EEPROM response samples are separate representations.
The four dummy bits and unused high bits of a sample carry no SAVE data.
Only logical bytes, not arbitrary raw electrical samples, round trip
exactly: encoding uses canonical zero dummy/high bits, decoding ignores
those non-payload bits. No request packets or write command are generated.
"""
from dataclasses import dataclass, replace
from enum import Enum
import unittest

KIB = 1024
WINDOW = 64 * KIB
BLOCK = 8
DUMMY = 4
RESPONSE = DUMMY + BLOCK * 8


class Kind(Enum):
    SRAM = "sram-fram"
    FLASH = "flash"
    EEPROM = "eeprom"


class Layout(Enum):
    SRAM_SPAN = "ascending-physical-sram-bytes"
    FLASH_BANKS = "ascending-64k-flash-banks"
    EEPROM_BLOCKS = "ascending-8-byte-eeprom-blocks"
    EEPROM_SAMPLES = "ascending-eeprom-response-words-msb-first"


@dataclass(frozen=True)
class Mapping:
    kind: Kind
    size: int
    layout: Layout
    verified: bool = False


@dataclass(frozen=True)
class Part:
    index: int
    data: bytes | tuple


@dataclass(frozen=True)
class PhysicalDump:
    layout: Layout
    parts: tuple


class MappingError(ValueError):
    pass


def geometry(mapping):
    """Return exact number/size of payload parts; never infer layout."""
    if not isinstance(mapping, Mapping) or mapping.verified is not True:
        raise MappingError("independent mapping not verified")
    kind, size, layout = mapping.kind, mapping.size, mapping.layout
    if type(size) is not int or size <= 0:
        raise MappingError("invalid size")
    if kind is Kind.SRAM and layout is Layout.SRAM_SPAN:
        # save_test.cpp probes powers of two 256..64K. Read only the
        # independently confirmed physical span, not its repeated window.
        if 256 <= size <= WINDOW and not (size & (size - 1)):
            return 1, size
    elif kind is Kind.FLASH and layout is Layout.FLASH_BANKS:
        if size in (WINDOW, 2 * WINDOW):
            return size // WINDOW, WINDOW
    elif kind is Kind.EEPROM and layout in (Layout.EEPROM_BLOCKS, Layout.EEPROM_SAMPLES):
        if size in (512, 8 * KIB):
            return size // BLOCK, BLOCK
    raise MappingError("unknown, incompatible or unsupported mapping")


def location(mapping, offset):
    """Translate one logical byte to (part index, local byte index)."""
    _, span = geometry(mapping)
    if type(offset) is not int or not 0 <= offset < mapping.size:
        raise MappingError("logical offset out of bounds")
    return divmod(offset, span)


def logical_offset(mapping, index, local):
    """Inverse mapping, no wrap, mirrored window or address truncation."""
    count, span = geometry(mapping)
    if (type(index) is not int or type(local) is not int
            or not 0 <= index < count or not 0 <= local < span):
        raise MappingError("physical coordinate out of bounds")
    return index * span + local


def response_from_block(data):
    """Canonical simulated response samples, NOT an EEPROM write request."""
    if type(data) is not bytes or len(data) != BLOCK:
        raise MappingError("expected one exact 8-byte EEPROM block")
    return (0,) * DUMMY + tuple((value >> shift) & 1
                              for value in data for shift in range(7, -1, -1))


def block_from_response(samples):
    """eeprom.cpp readBlock: ignore four dummy samples, take bit 0 MSB first."""
    if (type(samples) is not tuple or len(samples) != RESPONSE
            or any(type(x) is not int or not 0 <= x <= 0xffff for x in samples)):
        raise MappingError("invalid EEPROM response samples")
    data = bytearray()
    for byte_index in range(BLOCK):
        value = 0
        for bit_index in range(8):
            value = (value << 1) | (samples[DUMMY + byte_index*8 + bit_index] & 1)
        data.append(value)
    return bytes(data)


def to_physical(mapping, logical):
    """Encode the already-identified logical payload into model parts."""
    count, span = geometry(mapping)
    if type(logical) is not bytes or len(logical) != mapping.size:
        raise MappingError("logical payload length is not exact")
    parts = []
    for index in range(count):
        off = logical_offset(mapping, index, 0)
        data = logical[off:off+span]
        if mapping.layout is Layout.EEPROM_SAMPLES:
            data = response_from_block(data)
        parts.append(Part(index, data))
    return PhysicalDump(mapping.layout, tuple(parts))


def to_logical(mapping, physical):
    """Accept only a complete explicit dump, returning immutable bytes."""
    count, span = geometry(mapping)
    if (not isinstance(physical, PhysicalDump) or physical.layout is not mapping.layout
            or type(physical.parts) is not tuple or len(physical.parts) != count):
        raise MappingError("layout or part count differs")
    result = bytearray()
    for index, part in enumerate(physical.parts):
        if (not isinstance(part, Part) or type(part.index) is not int
                or part.index != index):
            raise MappingError("missing, duplicate or out-of-order part")
        data = part.data
        if mapping.layout is Layout.EEPROM_SAMPLES:
            data = block_from_response(data)
        if type(data) is not bytes or len(data) != span:
            raise MappingError("physical part is not exact")
        result.extend(data)
    if len(result) != mapping.size:
        raise MappingError("physical length differs")
    return bytes(result)


def pattern(size):
    # Deliberately distinguish banks, EEPROM block high address and bits.
    return bytes((i*19 ^ (i >> 8) ^ (i >> 16)*0xa7 ^ 0x31) & 255
                 for i in range(size))


def external_response(data, noisy=False):
    # Independent test oracle using binary strings, not the model bit loop.
    # Nonzero dummy/high bits are permitted in the sample abstraction.
    text = "".join(f"{value:08b}" for value in data)
    prefix = (0, 1, 1, 0) if noisy else (0, 0, 0, 0)
    return prefix + tuple((0xa5f0 | int(bit)) if noisy else int(bit) for bit in text)


class MappingTests(unittest.TestCase):
    checks = 0

    def eq(self, got, want):
        type(self).checks += 1
        self.assertEqual(got, want)

    def reject(self, fn, *args):
        type(self).checks += 1
        with self.assertRaises(MappingError):
            fn(*args)

    def test_sram_exact_physical_span(self):
        for power in range(8, 17):
            size = 1 << power
            m = Mapping(Kind.SRAM, size, Layout.SRAM_SPAN, True)
            data = pattern(size)
            expect = PhysicalDump(m.layout, (Part(0, data),))
            self.eq(to_physical(m, data), expect)
            self.eq(to_logical(m, expect), data)
            self.eq(location(m, 0), (0, 0))
            self.eq(location(m, size-1), (0, size-1))
            self.reject(to_physical, m, data[:-1])
            self.reject(to_physical, m, data+b"\xff")
            self.reject(to_logical, m, replace(expect, parts=(Part(0, data[:-1]),)))
            self.reject(to_logical, m, replace(expect, parts=(Part(0, data+b"\xff"),)))
            if size < WINDOW:
                # The full mapped SRAM window may consist of aliases. Never
                # treat it as the physical SAVE or discard its trailing bytes.
                mirror = data * (WINDOW // size)
                self.reject(to_physical, m, mirror)
                self.reject(to_logical, m, PhysicalDump(m.layout, (Part(0, mirror),)))

    def test_flash_bank_boundary_and_order(self):
        for size in (WINDOW, 2*WINDOW):
            m = Mapping(Kind.FLASH, size, Layout.FLASH_BANKS, True)
            data = bytearray(pattern(size))
            data[0], data[WINDOW-1] = 0x11, 0x7e
            if size == 2*WINDOW:
                data[WINDOW], data[-1] = 0x96, 0x42
            data = bytes(data)
            bank0 = Part(0, data[:WINDOW])
            parts = (bank0,) if size == WINDOW else (bank0, Part(1, data[WINDOW:]))
            dump = PhysicalDump(m.layout, parts)
            self.eq(to_physical(m, data), dump)
            self.eq(to_logical(m, dump), data)
            self.eq(location(m, WINDOW-1), (0, WINDOW-1))
            self.eq(logical_offset(m, 0, WINDOW-1), WINDOW-1)
            self.reject(logical_offset, m, 0, WINDOW)
            self.reject(to_logical, m, replace(dump, parts=(Part(0, bank0.data[:-1]),)+parts[1:]))
            self.reject(to_logical, m, replace(dump, parts=(Part(0, bank0.data+b"\0"),)+parts[1:]))
            self.reject(to_physical, m, data+b"\0")
            if size == WINDOW:
                self.reject(location, m, WINDOW)
                self.reject(to_logical, m, replace(dump, parts=(bank0, Part(1, bank0.data))))
            else:
                self.eq(location(m, WINDOW), (1, 0))
                self.eq(location(m, WINDOW+1), (1, 1))
                self.eq(location(m, size-1), (1, WINDOW-1))
                self.eq(logical_offset(m, 1, 0), WINDOW)
                self.eq(logical_offset(m, 1, WINDOW-1), size-1)
                self.eq(dump.parts[0].data[-1], 0x7e)
                self.eq(dump.parts[1].data[0], 0x96)
                self.assertNotEqual(parts[0].data, parts[1].data)
                self.reject(to_logical, m, replace(dump, parts=parts[::-1]))
                self.reject(to_logical, m, replace(dump, parts=(bank0, bank0)))
                self.reject(to_logical, m, replace(dump, parts=(bank0,)))
                self.reject(to_logical, m, replace(dump, parts=parts+(Part(2, bank0.data),)))
                self.reject(to_physical, m, data[:WINDOW])
                # Equal-length/equal-content banks may be genuinely valid.
                # This layer trusts independent bank evidence, not a guess
                # based on whether two byte arrays happen to differ.
                equal = PhysicalDump(m.layout, (bank0, Part(1, bank0.data)))
                self.eq(to_logical(m, equal), bank0.data*2)

    def test_eeprom_exact_msb_first_known_vector(self):
        # Non-palindromic bytes, explicit expected bit order per byte.
        data = bytes.fromhex("01 80 96 69 12 34 a5 7e")
        bits = "00000001 10000000 10010110 01101001 00010010 00110100 10100101 01111110"
        expected = (0, 0, 0, 0) + tuple(int(x) for x in bits.replace(" ", ""))
        self.eq(response_from_block(data), expected)
        self.eq(block_from_response(expected), data)
        self.eq(block_from_response(external_response(data, noisy=True)), data)
        # All 64 payload bit positions individually exercise bit/byte order.
        for pos in range(64):
            raw = (1 << (63-pos)).to_bytes(8, "big")
            expected = (0,) * RESPONSE
            flipped = expected[:DUMMY+pos] + (1,) + expected[DUMMY+pos+1:]
            self.eq(response_from_block(raw), flipped)
            self.eq(block_from_response(flipped), raw)
        for value in (b"", b"\0"*7, b"\0"*9, bytearray(8)):
            self.reject(response_from_block, value)
        samples = response_from_block(data)
        for bad in (samples[:-1], samples+(0,), samples[4:],
                    (0x10000,)+samples[1:], (-1,)+samples[1:],
                    (True,)+samples[1:], bytes(samples), list(samples)):
            self.reject(block_from_response, bad)

    def test_eeprom_complete_blocks_and_boundaries(self):
        for size in (512, 8*KIB):
            data = bytearray(pattern(size))
            # Distinguish first/last and block-address high/low bytes.
            data[:8] = bytes.fromhex("01 80 96 69 12 34 a5 7e")
            data[-8:] = bytes.fromhex("8f 42 23 c1 0e 74 19 b6")
            data = bytes(data)
            count = size // BLOCK
            for layout in (Layout.EEPROM_BLOCKS, Layout.EEPROM_SAMPLES):
                m = Mapping(Kind.EEPROM, size, layout, True)
                parts = tuple(Part(n, data[n*8:n*8+8] if layout is Layout.EEPROM_BLOCKS
                                   else external_response(data[n*8:n*8+8]))
                              for n in range(count))
                dump = PhysicalDump(layout, parts)
                self.eq(to_physical(m, data), dump)
                self.eq(to_logical(m, dump), data)
                self.eq(location(m, 0), (0, 0))
                self.eq(location(m, 7), (0, 7))
                self.eq(location(m, 8), (1, 0))
                self.eq(location(m, size-8), (count-1, 0))
                self.eq(location(m, size-1), (count-1, 7))
                # 6-bit addresses 0..63, 14-bit addresses 0..1023
                # (four unused upper bits zero); logical range is smaller
                # than the 14-bit wire field and must never be masked/wrapped.
                for index in (0, 1, 63, count-1):
                    self.eq(logical_offset(m, index, 0), index*8)
                    self.eq(logical_offset(m, index, 7), index*8+7)
                if size == 8*KIB:
                    self.eq(location(m, 512), (64, 0))
                    self.eq(location(m, 2048), (256, 0))
                    self.eq(logical_offset(m, 1023, 7), 8191)
                    self.reject(logical_offset, m, 16383, 0)
                else:
                    self.reject(logical_offset, m, 64, 0)
                self.reject(location, m, size)
                self.reject(logical_offset, m, count, 0)
                self.reject(logical_offset, m, 0, 8)
                self.reject(to_physical, m, data[:-1])
                self.reject(to_physical, m, data+b"\x00")
                self.reject(to_logical, m, replace(dump, parts=parts[:-1]))
                self.reject(to_logical, m, replace(dump, parts=parts+(parts[0],)))
                self.reject(to_logical, m, replace(dump, parts=(parts[1], parts[0])+parts[2:]))
                self.reject(to_logical, m, replace(dump, parts=(parts[0], parts[0])+parts[2:]))
                self.reject(to_logical, m, replace(dump, parts=(Part(0, parts[0].data[:-1]),)+parts[1:]))
                self.reject(to_logical, m, replace(dump, parts=parts[:-1]+(Part(count-1, parts[-1].data[:-1]),)))
                if layout is Layout.EEPROM_SAMPLES:
                    noisy = PhysicalDump(layout, tuple(Part(n, external_response(data[n*8:n*8+8], True))
                                                       for n in range(count)))
                    self.eq(to_logical(m, noisy), data)
                    self.eq(to_physical(m, to_logical(m, noisy)), dump)

    def test_unknown_or_conflicting_representation_fails_closed(self):
        data = pattern(512)
        m = Mapping(Kind.EEPROM, 512, Layout.EEPROM_BLOCKS, True)
        valid = to_physical(m, data)
        for change in (dict(verified=False), dict(verified=1), dict(kind=None),
                       dict(layout=None), dict(layout="ascending-8-byte-eeprom-blocks"),
                       dict(kind=Kind.FLASH), dict(kind=Kind.SRAM),
                       dict(size=0), dict(size=True), dict(size=513), dict(size=1024),
                       dict(size=128*KIB), dict(size=1 << 32),
                       dict(layout=Layout.SRAM_SPAN), dict(layout=Layout.FLASH_BANKS)):
            bad = replace(m, **change)
            self.reject(to_physical, bad, data)
            self.reject(to_logical, bad, valid)
        # Same byte length is not equivalent to a known layout/protocol.
        sram = Mapping(Kind.SRAM, 512, Layout.SRAM_SPAN, True)
        self.reject(to_logical, sram, valid)
        flash64 = Mapping(Kind.FLASH, WINDOW, Layout.FLASH_BANKS, True)
        sram64 = replace(sram, size=WINDOW)
        self.reject(to_logical, sram64, to_physical(flash64, pattern(WINDOW)))
        self.reject(to_logical, replace(m, layout=Layout.EEPROM_SAMPLES), valid)
        self.reject(to_logical, m, replace(valid, parts=list(valid.parts)))
        self.reject(to_logical, m, replace(valid, parts=(Part(True, valid.parts[0].data),)+valid.parts[1:]))
        self.reject(to_physical, m, bytearray(data))
        self.reject(location, m, -1)
        self.reject(location, m, True)
        self.reject(logical_offset, m, -1, 0)
        self.reject(logical_offset, m, 0, -1)
        self.reject(logical_offset, m, 0, True)

    def test_exhaustive_address_bijection(self):
        # Check every address of all required native geometries with an
        # independent arithmetic oracle, not merely a self-consistent inverse.
        maps = [Mapping(Kind.SRAM, 1 << p, Layout.SRAM_SPAN, True)
                for p in range(8, 17)]
        maps += [Mapping(Kind.FLASH, n, Layout.FLASH_BANKS, True)
                 for n in (WINDOW, 2*WINDOW)]
        maps += [Mapping(Kind.EEPROM, n, layout, True)
                 for n in (512, 8*KIB)
                 for layout in (Layout.EEPROM_BLOCKS, Layout.EEPROM_SAMPLES)]
        checked = 0
        for m in maps:
            span = m.size if m.kind is Kind.SRAM else WINDOW if m.kind is Kind.FLASH else 8
            for off in range(m.size):
                coordinate = location(m, off)
                self.eq(coordinate, (off // span, off % span))
                self.eq(logical_offset(m, *coordinate), off)
                checked += 1
        print(f"Checked {checked} logical addresses, both directions")


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(MappingTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    print(f"M06-05c-02: {MappingTests.checks} checks; "
          f"{len(result.failures) + len(result.errors)} failed test groups")
    raise SystemExit(not result.wasSuccessful())
