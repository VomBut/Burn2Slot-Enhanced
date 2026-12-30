# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-11 #83: standalone, synthetic two-slot recovery contract.

Run: python3 tests/test_batteryless_recovery.py
No actual ROM/SAVE, files, bus, hardware, flash commands or write permission.
The illustrative binary envelope is NOT a proposed compatibility format.
Initial empty slots need explicit first-install evidence; damaged or foreign
slots require an operator-reviewed reclaim protocol outside this model.
Assumes independently erasable slots (#80), stable identity and readback,
and that interrupted operations cannot change the other slot. Byte-prefix
cuts, additional torn-marker bit patterns and corruption are modeled; this
is not an electrical power-failure proof. CRC32 detects sampled corruption,
not every possible corruption or intentional collision.
"""
from dataclasses import dataclass, replace
import struct
import unittest
import zlib

MAGIC = b"SIM1"
HEADER = struct.Struct("<4sI16sII")  # magic, version, identity, generation, length
CRC = struct.Struct("<I")
MARKER = b"\x5a\xa5\x3c\xc3"
MASK = (1 << 32)-1


@dataclass(frozen=True)
class Context:
    identity: bytes = b"synthetic-game-A"
    version: int = 1
    length: int = 32

    @property
    def slot_bytes(self):
        return HEADER.size + self.length + CRC.size + len(MARKER)


@dataclass(frozen=True)
class Record:
    generation: int
    payload: bytes


@dataclass(frozen=True)
class Selection:
    status: str
    index: int = -1
    record: Record = None


@dataclass(frozen=True)
class Update:
    status: str
    target: int = -1
    image: bytes = b""


def empty(ctx):
    return b"\xff"*ctx.slot_bytes


def encode(ctx, generation, payload):
    """Synthetic envelope, not a real cartridge format."""
    assert len(ctx.identity) == 16 and len(payload) == ctx.length
    assert 0 <= generation <= MASK
    body = HEADER.pack(MAGIC, ctx.version, ctx.identity, generation, len(payload)) + payload
    return body + CRC.pack(zlib.crc32(body)) + MARKER


def decode(ctx, raw):
    if len(raw) != ctx.slot_bytes or raw[-len(MARKER):] != MARKER:
        return None
    body = raw[:-CRC.size-len(MARKER)]
    crc, = CRC.unpack(raw[-CRC.size-len(MARKER):-len(MARKER)])
    magic, version, identity, generation, length = HEADER.unpack_from(body)
    if (magic != MAGIC or version != ctx.version or identity != ctx.identity
            or length != ctx.length or zlib.crc32(body) != crc):
        return None
    return Record(generation, body[HEADER.size:])


def select(ctx, slots):
    """Recover only a committed record matching the current game/format."""
    if len(slots) != 2:
        return Selection("recovery-required")
    records = tuple(decode(ctx, raw) for raw in slots)
    valid = tuple(i for i, r in enumerate(records) if r is not None)
    if not valid:
        return Selection("blank" if slots == (empty(ctx),)*2 else "recovery-required")
    if len(valid) == 1:
        i = valid[0]
        return Selection("valid", i, records[i])
    # Successful alternation produces adjacent generations, including wrap.
    # An equal, non-adjacent or half-range pair is ambiguous: do not guess.
    a, b = records
    if ((a.generation+1) & MASK) == b.generation:
        return Selection("valid", 1, b)
    if ((b.generation+1) & MASK) == a.generation:
        return Selection("valid", 0, a)
    return Selection("ambiguous")


def plan(ctx, slots, payload, fresh_install=False):
    """Pure planning function. Never auto-reclaim a bad or foreign record."""
    if len(payload) != ctx.length:
        return Update("length-refused")
    selected = select(ctx, slots)
    if selected.status == "blank" and fresh_install:
        return Update("candidate", 0, encode(ctx, 0, payload))
    if selected.status != "valid":
        return Update("recovery-required")
    if selected.record.payload == payload:
        return Update("unchanged")
    target = 1-selected.index
    if slots[target] != empty(ctx) and decode(ctx, slots[target]) is None:
        return Update("reclaim-required")
    generation = (selected.record.generation+1) & MASK
    return Update("candidate", target, encode(ctx, generation, payload))


def body_verified(observed, image):
    return (len(observed) == len(image)
            and observed[:-len(MARKER)] == image[:-len(MARKER)]
            and observed[-len(MARKER):] == b"\xff"*len(MARKER))


def cuts(slots, update, readback_fault=False):
    """Yield persistent snapshots at every synthetic byte-step and phase.

    Program writes 1->0 only, erase affects only the target. The verification
    observation may fail independently. No status is a real hardware success.
    """
    if update.status != "candidate":
        yield "no-change", slots
        return
    target = update.target
    data = bytearray(slots[target])
    image = update.image

    def snapshot():
        return tuple(bytes(data) if i == target else raw for i, raw in enumerate(slots))

    yield "before-erase", snapshot()
    for i in range(len(data)):
        data[i] = 0xff
        yield "erase", snapshot()
    body_end = len(image)-len(MARKER)
    for i in range(body_end):
        data[i] &= image[i]
        phase = "header" if i < HEADER.size else "payload" if i < body_end-CRC.size else "crc"
        yield phase, snapshot()
    # The marker must still be erased; check every byte of the body.
    observed = bytes(data)
    if readback_fault:
        observed = bytes([observed[0]^1])+observed[1:]
    if not body_verified(observed, image):
        yield "verify-failed", snapshot()
        return
    yield "verified-uncommitted", snapshot()
    for i in range(body_end, len(data)):
        data[i] &= image[i]
        yield "commit", snapshot()
    yield "committed", snapshot()


def flip(raw, offset):
    return raw[:offset]+bytes([raw[offset]^1])+raw[offset+1:]


def payload(ctx, seed):
    return bytes((i*17 + seed) % 256 for i in range(ctx.length))


class Recovery(unittest.TestCase):
    def test_every_interruption_preserves_latest(self):
        # Exhaust all modeled byte cuts, both active indices, normal and wrap
        # generations, a blank or previously committed inactive slot.
        total = 0
        for length in (32, 512):
            ctx = Context(length=length)
            old, older, new = (payload(ctx, n) for n in (1, 2, 3))
            for active in (0, 1):
                for generation in (7, MASK):
                    for stale in (False, True):
                        current = encode(ctx, generation, old)
                        other = encode(ctx, (generation-1)&MASK, older) if stale else empty(ctx)
                        slots = (current, other) if active == 0 else (other, current)
                        update = plan(ctx, slots, new)
                        self.assertEqual(update.status, "candidate")
                        self.assertEqual(update.target, 1-active)
                        for stage, snapshot in cuts(slots, update):
                            total += 1
                            self.assertEqual(snapshot[active], current)
                            chosen = select(ctx, snapshot)
                            self.assertEqual(chosen.status, "valid")
                            # Independent expected record from persistent
                            # full marker AND exact intended image, not decode().
                            complete = snapshot[1-active] == update.image
                            self.assertEqual(chosen.record.payload, new if complete else old)
                            self.assertEqual(chosen.record.generation,
                                             (generation+1)&MASK if complete else generation)
                            self.assertEqual(chosen.index, 1-active if complete else active)
                        self.assertEqual(snapshot[1-active], update.image)
                        self.assertEqual(stage, "committed")
        self.assertGreater(total, 0)
        print(f"Interruption matrix: {total} persistent snapshots")

    def test_torn_marker_bits_and_bad_readback(self):
        ctx = Context()
        old, new = payload(ctx, 1), payload(ctx, 2)
        slots = (encode(ctx, 5, old), empty(ctx))
        update = plan(ctx, slots, new)
        # Every nonempty subset of the required 1->0 bits stays erased:
        # 2**16-1 incomplete marker states, including simultaneous torn bytes.
        marker = int.from_bytes(MARKER, "little")
        zero_bits = (~marker)&0xffffffff
        subset = zero_bits
        tested = 0
        while subset:
            raw = update.image[:-len(MARKER)]+(marker|subset).to_bytes(len(MARKER), "little")
            self.assertEqual(select(ctx, (slots[0], raw)).record.payload, old)
            tested += 1
            subset = (subset-1)&zero_bits
        self.assertEqual(tested, 65535)
        # Failed verification never writes any commit bit.
        events = list(cuts(slots, update, readback_fault=True))
        stage, after = events[-1]
        self.assertEqual(stage, "verify-failed")
        self.assertNotIn("commit", [phase for phase, _ in events])
        self.assertEqual(after[1][-len(MARKER):], b"\xff"*len(MARKER))
        self.assertEqual(select(ctx, after).record.payload, old)
        raw_body = update.image[:-len(MARKER)]+b"\xff"*len(MARKER)
        self.assertTrue(body_verified(raw_body, update.image))
        for invalid in (flip(raw_body, 0), flip(raw_body, HEADER.size),
                        flip(raw_body, len(raw_body)-len(MARKER)-1),
                        raw_body[:-1], update.image):
            self.assertFalse(body_verified(invalid, update.image))

    def test_generation_wrap_and_ambiguity(self):
        ctx = Context()
        a, b = payload(ctx, 4), payload(ctx, 5)
        for old_gen, new_gen in ((0, 1), (MASK-1, MASK), (MASK, 0)):
            pair = (encode(ctx, old_gen, a), encode(ctx, new_gen, b))
            for slots in (pair, pair[::-1]):
                result = select(ctx, slots)
                self.assertEqual(result.record, Record(new_gen, b))
                self.assertEqual(plan(ctx, slots, a).target, 1-result.index)
        for a_gen, b_gen in ((0, 0), (8, 8), (0, 2), (3, 3+(1<<31)), (MASK, 1)):
            pair = (encode(ctx, a_gen, a), encode(ctx, b_gen, b))
            self.assertEqual(select(ctx, pair), Selection("ambiguous"))
            self.assertEqual(plan(ctx, pair, a), Update("recovery-required"))
        # Even equal records are not evidence of alternating generations.
        self.assertEqual(select(ctx, (encode(ctx, 8, a),)*2), Selection("ambiguous"))
        for slots in ((), (encode(ctx, 8, a),), (encode(ctx, 8, a),)*3):
            self.assertEqual(select(ctx, slots), Selection("recovery-required"))
            self.assertEqual(plan(ctx, slots, b), Update("recovery-required"))

    def test_corruption_and_binding(self):
        ctx = Context()
        a, b = payload(ctx, 6), payload(ctx, 7)
        old, newest = encode(ctx, 10, a), encode(ctx, 11, b)
        # Every byte including metadata, body, CRC and final marker.
        for pos in range(len(newest)):
            damaged = flip(newest, pos)
            self.assertEqual(select(ctx, (old, damaged)).record, Record(10, a))
            self.assertEqual(plan(ctx, (old, damaged), b), Update("reclaim-required"))
            self.assertEqual(select(ctx, (flip(old, pos), damaged)),
                             Selection("recovery-required"))
        foreign = encode(replace(ctx, identity=b"synthetic-game-B"), 11, b)
        other_version = encode(replace(ctx, version=2), 11, b)
        for raw in (foreign, other_version, newest[:-1], newest+b"\xff"):
            self.assertEqual(select(ctx, (old, raw)).record, Record(10, a))
            self.assertEqual(plan(ctx, (old, raw), b), Update("reclaim-required"))
            self.assertEqual(select(ctx, (empty(ctx), raw)), Selection("recovery-required"))
        # Recompute CRC for an inconsistent length / magic so validation of
        # header fields is tested independently from integrity verification.
        for offset in (0, HEADER.size-4):
            body = flip(newest[:-CRC.size-len(MARKER)], offset)
            raw = body+CRC.pack(zlib.crc32(body))+MARKER
            self.assertIsNone(decode(ctx, raw))

    def test_first_boot_and_interrupted_initialization(self):
        ctx = Context()
        slots = (empty(ctx),)*2
        data = payload(ctx, 9)
        self.assertEqual(select(ctx, slots), Selection("blank"))
        self.assertEqual(plan(ctx, slots, data), Update("recovery-required"))
        update = plan(ctx, slots, data, fresh_install=True)
        self.assertEqual(update.target, 0)
        for stage, snapshot in cuts(slots, update):
            chosen = select(ctx, snapshot)
            if snapshot[0] == update.image:
                self.assertEqual(chosen.record, Record(0, data))
            else:
                self.assertIsNone(chosen.record)
                if snapshot != slots:
                    self.assertEqual(chosen.status, "recovery-required")
                    # Fresh-install flag cannot overwrite partial data.
                    self.assertEqual(plan(ctx, snapshot, data, True),
                                     Update("recovery-required"))
            self.assertEqual(snapshot[1], empty(ctx))

    def test_payload_size_and_erased_value(self):
        for length in (512, 8*1024, 32*1024, 64*1024):
            ctx = Context(length=length)
            data = b"\xff"*length  # valid all-FF payload is not an empty slot
            raw = encode(ctx, 9, data)
            self.assertEqual(select(ctx, (raw, empty(ctx))).record, Record(9, data))
            self.assertEqual(plan(ctx, (raw, empty(ctx)), data), Update("unchanged"))
            for i in (0, length//2, length-1):
                damaged = flip(raw, HEADER.size+i)
                self.assertIsNone(decode(ctx, damaged))
            self.assertIsNone(decode(ctx, raw[:-1]))

    def test_alternation_unchanged_and_new_game(self):
        ctx = Context()
        slots = (empty(ctx),)*2
        for generation in range(6):
            data = payload(ctx, generation)
            update = plan(ctx, slots, data, fresh_install=(generation == 0))
            self.assertEqual(update.target, generation%2)
            _, slots = list(cuts(slots, update))[-1]
            self.assertEqual(select(ctx, slots).record, Record(generation, data))
            unchanged = plan(ctx, slots, data)
            self.assertEqual(unchanged, Update("unchanged"))
            self.assertEqual(list(cuts(slots, unchanged)), [("no-change", slots)])
        for bad in (b"", data[:-1], data+b"\x00"):
            self.assertEqual(plan(ctx, slots, bad), Update("length-refused"))
        # Reflash of the same verified identity does not reset generation or
        # overwrite the latest record, even with the fresh-install flag.
        changed = payload(ctx, 99)
        reflash = plan(ctx, slots, changed, fresh_install=True)
        self.assertEqual(reflash.target, 0)
        self.assertEqual(decode(ctx, reflash.image), Record(6, changed))
        damaged = (flip(slots[0], 0), slots[1])
        self.assertEqual(plan(ctx, damaged, changed, fresh_install=True),
                         Update("reclaim-required"))
        # New game or format cannot silently import/erase existing copies.
        for new_ctx in (replace(ctx, identity=b"synthetic-game-B"), replace(ctx, version=2)):
            self.assertEqual(select(new_ctx, slots), Selection("recovery-required"))
            self.assertEqual(plan(new_ctx, slots, data, fresh_install=True),
                             Update("recovery-required"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
