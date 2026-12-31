# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-06 (#93): EEPROM 8 KiB evidence contract, synthetic HOST only.

Independent executable specification, aligned with #92 but without importing
its unmerged file. No bus, ROM, SD or command encoding. Exact physical size
and board revision are supplied by future discovery (#95/#96), and the
manual selection must agree. A game marker/database describes the game,
not physical EEPROM. A successful prefix is not evidence for another size.
Only the selected 14-bit address field is evaluated; its block values must
stay within 0..1023, including the four upper bits being zero. No fallback
or trial of the 6-bit protocol is modeled or authorized.

The existing six-pass testEeprom coverage distinguishes a 512-byte mirror
from the full window, even when the first four patterns match. Both the
physical NOR size and mapped limit must respect the existing 32 MiB
restriction, and backup/session evidence is supplied by #84/#98. The model
describes verified logical observations, not actual chip identification,
retention, arbitrary correlated transport errors or permission to write.
Run: python3 tests/test_detect_ee8192.py
"""

from dataclasses import dataclass, replace
import unittest

SIZE = 8192
BLOCK = 8
BLOCKS = 1024
WIDTH = 14
MIB = 1024 * 1024
MAX_ROM = 32 * MIB

LOW = bytes(range(256)) * (SIZE // 256)
HIGH = bytes(address >> 8 for address in range(SIZE))
PATTERNS = (b"\x55" * SIZE, b"\xaa" * SIZE, LOW,
            bytes(x ^ 255 for x in LOW), HIGH, bytes(x ^ 255 for x in HIGH))


@dataclass(frozen=True)
class Observation:
    phase: str
    block: int  # logical requested block
    address: int  # unmasked observed address field, not a command encoding
    width: int = WIDTH
    request_ok: bool = True
    completion_ok: bool = True
    response_bits: int | None = None
    data: bytes | None = None


@dataclass(frozen=True)
class Pass:
    index: int
    steps: tuple


@dataclass(frozen=True)
class Active:
    session: int
    passes: tuple
    complete: bool = True
    cancelled: bool = False


@dataclass(frozen=True)
class Evidence:
    session: int = 1
    profile_session: int = 1
    size_source: str = "verified-board-revision"
    profile_kind: str = "eeprom"
    profile_bytes: int | None = SIZE
    profile_verified: bool = True
    profile_conflict: bool = False
    manual_session: int = 1
    manual_bytes: int | None = SIZE
    geometry_session: int = 1
    geometry_verified: bool = True
    nor_bytes: int = 16 * MIB
    rom_window: int = 16 * MIB
    backup_session: int = 1
    backup_verified: bool = True
    game_marker: str = "EEPROM_V"
    game_bytes: int | None = None
    active: Active | None = None


@dataclass(frozen=True)
class Detection:
    kind: str
    bytes: int
    source: str
    confidence: str
    reason: str
    first_bad: int | None = None


def unknown(reason, first_bad=None):
    return Detection("unknown", 0, "unconfirmed", "unknown", reason, first_bad)


def classify(e):
    if (e.size_source != "verified-board-revision" or not e.profile_verified
            or e.profile_conflict or e.profile_session != e.session
            or e.profile_kind != "eeprom" or e.profile_bytes != SIZE):
        return unknown("independent EEPROM 8 KiB size unconfirmed")
    if e.manual_session != e.session or e.manual_bytes != SIZE:
        return unknown("manual size selection conflicts or is stale")
    if (not e.geometry_verified or e.geometry_session != e.session
            or not 0 < e.rom_window <= e.nor_bytes < MAX_ROM):
        return unknown("EEPROM NOR window unconfirmed or blocked")
    if not e.backup_verified or e.backup_session != e.session:
        return unknown("backup unconfirmed")
    active = e.active
    if active is None or active.session != e.session:
        return unknown("missing or stale active evidence")
    if active.cancelled:
        return unknown("EEPROM observation cancelled")
    if len(active.passes) > len(PATTERNS):
        return unknown("unexpected extra pass")
    for index, record in enumerate(active.passes):
        if record.index != index or len(record.steps) > 2 * BLOCKS:
            return unknown("out-of-order or extra block evidence")
        first_bad = None
        # Both population and observation must cover every block in order.
        # A failed prefix carries the explicit fault, but cannot be certified.
        for order, step in enumerate(record.steps):
            phase = "populated" if order < BLOCKS else "observed"
            block = order % BLOCKS
            if (step.phase != phase or type(step.block) is not int
                    or not 0 <= step.block < BLOCKS or step.block != block
                    or step.width != WIDTH):
                return unknown("wrong phase, block or address width", first_bad)
            if (type(step.address) is not int
                    or not 0 <= step.address < BLOCKS or step.address != block):
                return unknown("wrong or out-of-range observed address", first_bad)
            address = block * BLOCK
            if not step.request_ok or not step.completion_ok:
                reason = ("EEPROM write request/ready failure" if phase == "populated"
                          else "EEPROM read request/response failure")
                return unknown(reason, address if first_bad is None
                               else min(address, first_bad))
            if phase == "observed":
                if (step.response_bits != 68 or not isinstance(step.data, bytes)
                        or len(step.data) != BLOCK):
                    return unknown("incomplete or malformed EEPROM response",
                                   address if first_bad is None else min(address, first_bad))
                expected = PATTERNS[index][address:address + BLOCK]
                for offset, (actual, wanted) in enumerate(zip(step.data, expected)):
                    if actual != wanted and first_bad is None:
                        first_bad = address + offset
        if len(record.steps) != 2 * BLOCKS:
            return unknown("incomplete EEPROM block coverage", first_bad)
        if first_bad is not None:
            return unknown("EEPROM mismatch", first_bad)
    if not active.complete or len(active.passes) != len(PATTERNS):
        return unknown("incomplete EEPROM pass coverage")
    return Detection("eeprom", SIZE, "verified-board-size+manual-selection+readback",
                     "verified-selected-window", "complete 8192-byte evidence")


def fixture(alias_blocks=BLOCKS):
    """Synthetic mapping of logical observations to bytes in an array.

    Labels are requested logical addresses, even for a falsely mirrored
    physical region. All populations precede all reads, so identical data
    patterns cannot accidentally serve as proof of distinct blocks.
    """
    records = []
    physical = bytearray(alias_blocks * BLOCK)
    for index, expected in enumerate(PATTERNS):
        steps = []
        for block in range(BLOCKS):
            address = block * BLOCK
            mapped = (block % alias_blocks) * BLOCK
            physical[mapped:mapped + BLOCK] = expected[address:address + BLOCK]
            steps.append(Observation("populated", block, block))
        for block in range(BLOCKS):
            mapped = (block % alias_blocks) * BLOCK
            steps.append(Observation("observed", block, block, response_bits=68,
                                     data=bytes(physical[mapped:mapped + BLOCK])))
        records.append(Pass(index, tuple(steps)))
    return Active(1, tuple(records))


GOOD = fixture()


def evidence(**changes):
    return replace(Evidence(active=GOOD), **changes)


def modify_step(active, pass_index, step_index, **changes):
    passes = list(active.passes)
    record = passes[pass_index]
    steps = list(record.steps)
    steps[step_index] = replace(steps[step_index], **changes)
    passes[pass_index] = replace(record, steps=tuple(steps))
    return replace(active, passes=tuple(passes))


def truncate(active, pass_index, count):
    last = active.passes[pass_index]
    return replace(active, passes=active.passes[:pass_index] +
                   (replace(last, steps=last.steps[:count]),), complete=False)


def corrupt(data, offset):
    return data[:offset] + bytes((data[offset] ^ 1,)) + data[offset + 1:]


class DetectEe8192(unittest.TestCase):
    def assert_unknown(self, e, reason, first_bad=None):
        result = classify(e)
        self.assertEqual((result.kind, result.bytes, result.source, result.confidence),
                         ("unknown", 0, "unconfirmed", "unknown"))
        self.assertEqual((result.reason, result.first_bad), (reason, first_bad))

    def test_full_window_and_every_address(self):
        e = evidence()
        self.assertEqual(classify(e), Detection(
            "eeprom", 8192, "verified-board-size+manual-selection+readback",
            "verified-selected-window", "complete 8192-byte evidence"))
        for record in GOOD.passes:
            for steps in (record.steps[:1024], record.steps[1024:]):
                self.assertEqual(tuple(s.block for s in steps), tuple(range(1024)))
                self.assertEqual(tuple(s.address for s in steps), tuple(range(1024)))
                self.assertTrue(all(s.width == 14 for s in steps))
            self.assertTrue(all(len(s.data) == 8 for s in record.steps[1024:]))
        self.assertEqual(classify(replace(e, game_marker="", game_bytes=None)), classify(e))
        # A conflicting game requirement is for the route selector, not
        # evidence for physical chip size in this model.
        self.assertEqual(classify(replace(e, game_bytes=512)), classify(e))

    def test_512_byte_mirror_and_other_aliases(self):
        mirror = fixture(alias_blocks=64)
        self.assertEqual(mirror.passes[:4], GOOD.passes[:4])
        self.assert_unknown(evidence(active=mirror), "EEPROM mismatch", 0)
        for alias in (32, 128, 256, 512):
            with self.subTest(alias=alias):
                self.assert_unknown(evidence(active=fixture(alias)), "EEPROM mismatch", 0)
        # Equal halves from uniform/low-address patterns alone prove nothing.
        self.assert_unknown(evidence(active=replace(GOOD, passes=GOOD.passes[:4])),
                            "incomplete EEPROM pass coverage")

    def test_size_conflict_and_no_inference_from_game(self):
        for change in (
            {"size_source": "ROM library marker", "game_bytes": 8192},
            {"size_source": "CRC32+length database", "game_bytes": 8192},
            {"size_source": "manual-selection"}, {"size_source": "NOR JEDEC only"},
            {"profile_verified": False}, {"profile_conflict": True},
            {"profile_session": 2}, {"profile_kind": "sram"},
            {"profile_kind": "unknown"}, {"profile_bytes": None},
            *({"profile_bytes": size} for size in (0, 512, 8191, 8193, 16384)),
        ):
            self.assert_unknown(evidence(**change), "independent EEPROM 8 KiB size unconfirmed")
        for change in ({"manual_bytes": None}, {"manual_bytes": 512},
                       {"manual_bytes": 0}, {"manual_session": 2}):
            self.assert_unknown(evidence(**change), "manual size selection conflicts or is stale")

    def test_window_veto(self):
        for nor, limit in ((0, 0), (16*MIB, 0), (16*MIB, 17*MIB),
                           (MAX_ROM, MAX_ROM), (MAX_ROM, 16*MIB),
                           (MAX_ROM+1, 16*MIB), (-1, -1)):
            with self.subTest(nor=nor, limit=limit):
                self.assert_unknown(evidence(nor_bytes=nor, rom_window=limit),
                                    "EEPROM NOR window unconfirmed or blocked")
        for changes in ({"geometry_verified": False}, {"geometry_session": 2}):
            self.assert_unknown(evidence(**changes), "EEPROM NOR window unconfirmed or blocked")
        for nor in (8*MIB, 16*MIB):
            self.assertEqual(classify(evidence(nor_bytes=nor, rom_window=nor)).bytes, SIZE)

    def test_no_width_fallback_or_address_masking(self):
        for offset in (0, BLOCKS):
            for block in (0, 63, 64, 511, 512, 1023):
                index = offset + block
                for change in ({"width": 6}, {"width": 10}, {"width": 0},
                               {"block": -1}, {"block": 1024},
                               {"block": True}, {"block": 0.0}):
                    bad = modify_step(GOOD, 0, index, **change)
                    self.assert_unknown(evidence(active=bad), "wrong phase, block or address width")
                for address in (-1, 1024, 0x3fff, 0x4000, block | 0x400,
                                block | 0x2000, block ^ 1, True, 0.0):
                    bad = modify_step(GOOD, 0, index, address=address)
                    self.assert_unknown(evidence(active=bad), "wrong or out-of-range observed address")
        # All possible nonzero combinations of the four upper address bits
        # must be rejected without masking or reducing to ten bits.
        for upper in range(1, 16):
            for block in (0, 63, 1023):
                bad = modify_step(GOOD, 0, block, address=(upper << 10) | block)
                self.assert_unknown(evidence(active=bad), "wrong or out-of-range observed address")
        for offset in (0, BLOCKS):
            for block in range(BLOCKS):
                bad = modify_step(GOOD, 0, offset+block, address=block+1)
                self.assert_unknown(evidence(active=bad), "wrong or out-of-range observed address")
        # A late switch to the small-width protocol after full earlier data
        # is still invalid; no transparent fallback after attempted transfer.
        bad = modify_step(GOOD, 5, 2*BLOCKS-1, width=6)
        self.assert_unknown(evidence(active=bad), "wrong phase, block or address width")

    def test_transport_failures(self):
        # Four distinct transport failures at every legal block.
        for block in range(BLOCKS):
            for phase, offset in (("write request/ready", 0),
                                  ("read request/response", BLOCKS)):
                for field in ("request_ok", "completion_ok"):
                    with self.subTest(block=block, phase=phase, field=field):
                        index = block + offset
                        failed = modify_step(GOOD, 0, index, **{field: False})
                        aborted = truncate(failed, 0, index+1)
                        self.assert_unknown(evidence(active=aborted),
                                            f"EEPROM {phase} failure", block*BLOCK)

    def test_exact_response_and_mismatch_address(self):
        for block in (0, 63, 64, 511, 512, 1023):
            index = BLOCKS+block
            data = GOOD.passes[0].steps[index].data
            for change in ({"response_bits": 67}, {"response_bits": 69},
                           {"response_bits": None}, {"data": None}, {"data": b""},
                           {"data": data[:-1]}, {"data": data+b"\xff"}):
                bad = modify_step(GOOD, 0, index, **change)
                self.assert_unknown(evidence(active=bad),
                                    "incomplete or malformed EEPROM response", block*BLOCK)
            for offset in (0, 4, 7):
                bad = modify_step(GOOD, 0, index, data=corrupt(data, offset))
                self.assert_unknown(evidence(active=bad), "EEPROM mismatch", block*BLOCK+offset)
        # Preserve the earlier verified mismatch even if transport later fails.
        bad = modify_step(GOOD, 0, BLOCKS, data=corrupt(GOOD.passes[0].steps[BLOCKS].data, 3))
        bad = modify_step(bad, 0, 2*BLOCKS-1, completion_ok=False)
        self.assert_unknown(evidence(active=bad), "EEPROM read request/response failure", 3)

    def test_order_and_complete_coverage(self):
        record = GOOD.passes[0]
        steps = record.steps
        for changed in (steps[:-1], steps[:BLOCKS], ()):
            bad = replace(GOOD, passes=(replace(record, steps=changed),))
            self.assert_unknown(evidence(active=bad), "incomplete EEPROM block coverage")
        for changed in (steps[:BLOCKS-1]+(steps[BLOCKS], steps[BLOCKS-1])+steps[BLOCKS+1:],
                        steps[:-1]+(steps[-2],)):
            bad = replace(GOOD, passes=(replace(record, steps=changed),))
            self.assert_unknown(evidence(active=bad), "wrong phase, block or address width")
        bad = replace(GOOD, passes=(replace(record, steps=steps+(steps[-1],)),))
        self.assert_unknown(evidence(active=bad), "out-of-order or extra block evidence")
        bad = replace(GOOD, passes=(replace(record, index=1),))
        self.assert_unknown(evidence(active=bad), "out-of-order or extra block evidence")
        for passes in ((), GOOD.passes[:-1]):
            self.assert_unknown(evidence(active=replace(GOOD, passes=passes)),
                                "incomplete EEPROM pass coverage")
        self.assert_unknown(evidence(active=replace(GOOD, passes=GOOD.passes+(record,))),
                            "unexpected extra pass")

    def test_freshness_backup_cancel_and_incomplete(self):
        for change in ({"backup_verified": False}, {"backup_session": 2}):
            self.assert_unknown(evidence(**change), "backup unconfirmed")
        self.assert_unknown(evidence(active=None), "missing or stale active evidence")
        self.assert_unknown(evidence(active=replace(GOOD, session=2)), "missing or stale active evidence")
        self.assert_unknown(evidence(active=replace(GOOD, cancelled=True)), "EEPROM observation cancelled")
        self.assert_unknown(evidence(active=replace(GOOD, complete=False)), "incomplete EEPROM pass coverage")
        fresh = evidence(session=2, profile_session=2, manual_session=2,
                         geometry_session=2, backup_session=2, active=replace(GOOD, session=2))
        self.assertEqual(classify(fresh).bytes, SIZE)


if __name__ == "__main__":
    unittest.main(verbosity=2)
