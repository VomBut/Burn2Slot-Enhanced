# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-05 (#92): EEPROM 512 B evidence contract, synthetic HOST only.

No ROM, SD or bus access, no command encoding or automatic address-width
probing. A verified board revision with independent exact EEPROM size is an
input from future discovery (#95/#96); a manual selection or game requirement
alone is insufficient. A successful 512-byte transcript cannot distinguish a
512-byte chip from a larger device exposing that same prefix. This model
combines those independent inputs with the existing six-pass test coverage.

The existing 32 MiB EEPROM restrictions are preserved: neither an ambiguous
NOR window nor a full 32 MiB physical NOR (even with a smaller reported
limit) is accepted here. The backup and session proof are supplied by
#84/#98. The result describes the tested window, not physical compatibility,
retention, arbitrary correlated transport faults or write permission.
Run: python3 tests/test_detect_ee512.py
"""

from dataclasses import dataclass, replace
import unittest

SIZE = 512
BLOCK = 8
BLOCKS = 64
WIDTH = 6
MAX_ROM = 32 * 1024 * 1024
MIB = 1024 * 1024

# Independent expected data for the six existing testEeprom passes.
LOW = bytes(range(256)) * 2
HIGH = b"\x00" * 256 + b"\x01" * 256
PATTERNS = (b"\x55" * SIZE, b"\xaa" * SIZE, LOW,
            bytes(x ^ 255 for x in LOW), HIGH, bytes(x ^ 255 for x in HIGH))


@dataclass(frozen=True)
class Observation:
    phase: str
    block: int
    width: int = WIDTH
    request_ok: bool = True
    completion_ok: bool = True  # ready for population, response for observation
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
        return unknown("independent EEPROM 512 B size unconfirmed")
    # Game markers or ROM database size are game requirements, never hardware
    # evidence. They need not be present for an independent hardware test.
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
    # Check an explicit failure even in a truncated transcript. A positive
    # result requires all 64 ordered populations followed by all 64 reads in
    # each pass. No masking an out-of-range block down to six bits.
    for index, record in enumerate(active.passes):
        if record.index != index or len(record.steps) > 2 * BLOCKS:
            return unknown("out-of-order or extra block evidence")
        first_bad = None
        for order, step in enumerate(record.steps):
            phase = "populated" if order < BLOCKS else "observed"
            block = order % BLOCKS
            if (step.phase != phase or type(step.block) is not int
                    or not 0 <= step.block < BLOCKS or step.block != block
                    or step.width != WIDTH):
                return unknown("wrong phase, block or address width", first_bad)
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
                     "verified-selected-window", "complete 512-byte evidence")


def fixture(physical_bytes=SIZE, alias_blocks=None):
    """Synthetic memory arrays only; no actual operations or bus encoding.

    A large array can produce exactly the same observations over its first
    512 bytes. An aliased prefix can pass uniform/low-byte patterns; the
    independent high-byte patterns distinguish the two 256-byte halves.
    """
    records = []
    physical = bytearray(physical_bytes)
    for index, expected in enumerate(PATTERNS):
        steps = []
        for block in range(BLOCKS):
            address = block * BLOCK
            mapped = (block if alias_blocks is None else block % alias_blocks) * BLOCK
            physical[mapped:mapped + BLOCK] = expected[address:address + BLOCK]
            steps.append(Observation("populated", block))
        for block in range(BLOCKS):
            mapped = (block if alias_blocks is None else block % alias_blocks) * BLOCK
            steps.append(Observation("observed", block, response_bits=68,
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
    prefix = active.passes[:pass_index]
    last = active.passes[pass_index]
    return replace(active, passes=prefix + (replace(last, steps=last.steps[:count]),),
                   complete=False)


def corrupt(data, offset):
    return data[:offset] + bytes((data[offset] ^ 1,)) + data[offset + 1:]


class DetectEe512(unittest.TestCase):
    def assert_unknown(self, e, reason, first_bad=None):
        result = classify(e)
        self.assertEqual((result.kind, result.bytes, result.source, result.confidence),
                         ("unknown", 0, "unconfirmed", "unknown"))
        self.assertEqual((result.reason, result.first_bad), (reason, first_bad))

    def test_positive_512_and_all_blocks(self):
        e = evidence()
        self.assertEqual(classify(e), Detection(
            "eeprom", 512, "verified-board-size+manual-selection+readback",
            "verified-selected-window", "complete 512-byte evidence"))
        for record in GOOD.passes:
            self.assertEqual(tuple(s.block for s in record.steps[:64]), tuple(range(64)))
            self.assertEqual(tuple(s.block for s in record.steps[64:]), tuple(range(64)))
            self.assertTrue(all(len(s.data) == 8 for s in record.steps[64:]))
        # Neither a marker nor the game database is needed for a board test.
        self.assertEqual(classify(replace(e, game_marker="", game_bytes=None)), classify(e))
        self.assertEqual(classify(replace(e, game_bytes=8192)), classify(e))

    def test_size_evidence_not_game_or_prefix_inference(self):
        self.assertEqual(fixture(8192), GOOD)
        for change in (
            {"size_source": "ROM library marker", "game_bytes": 512},
            {"size_source": "CRC32+length database", "game_bytes": 512},
            {"size_source": "manual-selection"},
            {"size_source": "NOR JEDEC only"},
            {"profile_verified": False}, {"profile_conflict": True},
            {"profile_session": 2}, {"profile_kind": "sram"},
            {"profile_kind": "unknown"}, {"profile_bytes": None},
            *({"profile_bytes": size} for size in (0, 256, 511, 513, 8192)),
        ):
            self.assert_unknown(evidence(**change), "independent EEPROM 512 B size unconfirmed")
        for change in ({"manual_bytes": None}, {"manual_bytes": 8192},
                       {"manual_bytes": 0}, {"manual_session": 2}):
            self.assert_unknown(evidence(**change), "manual size selection conflicts or is stale")

    def test_window_veto_including_32_mib_with_small_limit(self):
        for nor, limit in ((0, 0), (16*MIB, 0), (16*MIB, 17*MIB),
                           (MAX_ROM, MAX_ROM), (MAX_ROM, 16*MIB),
                           (MAX_ROM + 1, 16*MIB), (-1, -1)):
            with self.subTest(nor=nor, limit=limit):
                self.assert_unknown(evidence(nor_bytes=nor, rom_window=limit),
                                    "EEPROM NOR window unconfirmed or blocked")
        for changes in ({"geometry_verified": False}, {"geometry_session": 2}):
            self.assert_unknown(evidence(**changes), "EEPROM NOR window unconfirmed or blocked")
        for nor in (8*MIB, 16*MIB):
            self.assertEqual(classify(evidence(nor_bytes=nor, rom_window=nor)).bytes, SIZE)

    def test_address_boundaries_no_wrapping_or_width_fallback(self):
        for step_index in (0, 32, 63, 64, 96, 127):
            for change in ({"block": -1}, {"block": 64}, {"block": 1023},
                           {"block": True}, {"block": 0.0},
                           {"width": 14}, {"width": 0}, {"width": 5}):
                with self.subTest(step=step_index, change=change):
                    bad = modify_step(GOOD, 0, step_index, **change)
                    self.assert_unknown(evidence(active=bad), "wrong phase, block or address width")
        # Exhaustively challenge each of 64 legal labels in both phases with
        # the adjacent wrong label, including 63 -> 64 (no masked wrap).
        for phase_offset in (0, 64):
            for block in range(64):
                bad = modify_step(GOOD, 0, phase_offset + block, block=block+1)
                self.assert_unknown(evidence(active=bad), "wrong phase, block or address width")

    def test_order_and_complete_coverage(self):
        record = GOOD.passes[0]
        steps = record.steps
        for changed in (steps[:-1], steps[:64], ()):
            bad = replace(GOOD, passes=(replace(record, steps=changed),))
            self.assert_unknown(evidence(active=bad), "incomplete EEPROM block coverage")
        for changed in (steps[:63] + (steps[64], steps[63]) + steps[65:],
                        steps[:127] + (steps[126],)):
            bad = replace(GOOD, passes=(replace(record, steps=changed),))
            self.assert_unknown(evidence(active=bad), "wrong phase, block or address width")
        bad = replace(GOOD, passes=(replace(record, steps=steps + (steps[-1],)),))
        self.assert_unknown(evidence(active=bad), "out-of-order or extra block evidence")
        bad = replace(GOOD, passes=(replace(record, index=1),))
        self.assert_unknown(evidence(active=bad), "out-of-order or extra block evidence")
        for passes in ((), GOOD.passes[:-1]):
            self.assert_unknown(evidence(active=replace(GOOD, passes=passes)),
                                "incomplete EEPROM pass coverage")
        self.assert_unknown(evidence(active=replace(GOOD, passes=GOOD.passes+(record,))),
                            "unexpected extra pass")

    def test_transport_failures_at_all_blocks_both_stages(self):
        for block in range(64):
            for phase, offset in (("write request/ready", 0), ("read request/response", 64)):
                for field in ("request_ok", "completion_ok"):
                    with self.subTest(block=block, phase=phase, field=field):
                        index = block + offset
                        failed = modify_step(GOOD, 0, index, **{field: False})
                        aborted = truncate(failed, 0, index + 1)
                        self.assert_unknown(evidence(active=aborted),
                                            f"EEPROM {phase} failure", block * 8)

    def test_malformed_response_and_byte_mismatch(self):
        for block in (0, 32, 63):
            index = 64 + block
            data = GOOD.passes[0].steps[index].data
            for change in ({"response_bits": 67}, {"response_bits": 69},
                           {"response_bits": None}, {"data": None}, {"data": b""},
                           {"data": data[:-1]}, {"data": data + b"\xff"}):
                bad = modify_step(GOOD, 0, index, **change)
                self.assert_unknown(evidence(active=bad),
                                    "incomplete or malformed EEPROM response", block*8)
            for offset in (0, 4, 7):
                bad = modify_step(GOOD, 0, index, data=corrupt(data, offset))
                self.assert_unknown(evidence(active=bad), "EEPROM mismatch", block*8+offset)
        # A later transport error remains the cause while the first known
        # mismatch address survives, as required by the existing #58 fix.
        bad = modify_step(GOOD, 0, 64, data=corrupt(GOOD.passes[0].steps[64].data, 3))
        bad = modify_step(bad, 0, 127, completion_ok=False)
        self.assert_unknown(evidence(active=bad), "EEPROM read request/response failure", 3)

    def test_aliased_half_and_independent_high_byte_pattern(self):
        mirror = fixture(alias_blocks=32)
        self.assertEqual(mirror.passes[:4], GOOD.passes[:4])
        self.assert_unknown(evidence(active=mirror), "EEPROM mismatch", 0)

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
