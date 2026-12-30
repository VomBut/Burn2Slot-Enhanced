# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-04 (#91): evidence of two independent Flash SAVE windows.

Pure HOST model consuming observations; no device, ROM, SD or bus access.
ID-mode observations use the same evidence contract as #90. The seven
synthetic passes follow the coverage of the current testFlashSave: six
identical-per-bank address/data patterns, then distinct final bank contents.
Both banks must be populated before either is verified. Finally the entire
bank 0 window must be observed again after bank 1. Requested bank labels or
successful command status alone are not selection evidence.

Family, backup, freshness and the ordered transcript are external evidence;
future integration #96/#98 must establish them. This tests logical mapped
windows under the supplied observations, not physical chip authenticity,
arbitrary correlated transport errors, retention, endurance, data restoration
or write authorization. It introduces no extra hardware test pass.
Run: python3 tests/test_detect_flash128.py
"""

from dataclasses import dataclass, replace
import unittest

BANK = 64 * 1024
SIZE = 2 * BANK
IDS = frozenset((0xC209, 0x6213))

# Synthetic expected bytes for the existing six data/address passes and
# the final distinction. No hardware procedures are implemented.
LOW = bytes(range(256)) * 256
HIGH = bytes(value for value in range(256) for _ in range(256))
COMMON = (b"\x55" * BANK, b"\xaa" * BANK, LOW,
          bytes(~x & 255 for x in LOW), HIGH, bytes(~x & 255 for x in HIGH))
PATTERNS = tuple((data, data) for data in COMMON) + ((b"\x5a" * BANK, b"\xa5" * BANK),)
ORDER = (("prepared", None), ("populated", 0), ("populated", 1),
         ("observed", 0), ("observed", 1))


@dataclass(frozen=True)
class IdEvidence:
    session: int
    before: tuple
    id_reads: tuple
    after: tuple
    complete: bool = True
    transport_ok: bool = True
    reset_ok: bool = True
    cancelled: bool = False


@dataclass(frozen=True)
class Step:
    kind: str
    bank: int | None = None  # requested logical window, not proof of selection
    data: bytes | None = None
    ok: bool = True


@dataclass(frozen=True)
class Pass:
    index: int
    steps: tuple


@dataclass(frozen=True)
class BankEvidence:
    session: int
    passes: tuple
    returned: Step | None
    complete: bool = True
    transport_ok: bool = True
    cancelled: bool = False


@dataclass(frozen=True)
class Evidence:
    session: int = 1
    family_session: int = 1
    family_source: str = "verified-board-family"
    family: str = "8bit-save"
    profile_bytes: int | None = None
    backup_session: int = 1
    backup_verified: bool = True
    identity: IdEvidence | None = None
    active: BankEvidence | None = None


@dataclass(frozen=True)
class Detection:
    kind: str
    bytes: int
    source: str
    confidence: str
    reason: str
    raw_id: int | None = None


def unknown(reason, raw_id=None):
    return Detection("unknown", 0, "unconfirmed", "unknown", reason, raw_id)


def stable_word(reads):
    return (len(reads) == 2
            and all(type(value) is int and 0 <= value <= 0xffff for value in reads)
            and reads[0] == reads[1])


def exact_window(observed, expected):
    return isinstance(observed, bytes) and len(observed) == BANK and observed == expected


def classify(e):
    if (e.family_source != "verified-board-family"
            or e.family_session != e.session
            or e.family not in ("8bit-save", "flash")):
        return unknown("board family unconfirmed or incompatible")
    if not e.backup_verified or e.backup_session != e.session:
        return unknown("backup unconfirmed")
    ident = e.identity
    if ident is None or ident.session != e.session:
        return unknown("missing or stale ID evidence")
    if ident.cancelled or not ident.complete or not ident.transport_ok:
        return unknown("incomplete, cancelled or failed ID observation")
    if not all(stable_word(reads) for reads in (ident.before, ident.id_reads, ident.after)):
        return unknown("incomplete or unstable ID reads")
    before, raw_id, after = ident.before[0], ident.id_reads[0], ident.after[0]
    if not ident.reset_ok or before != after:
        return unknown("return to read mode unconfirmed", raw_id)
    if before == raw_id:
        return unknown("no distinguishable ID mode", raw_id)
    if raw_id not in IDS:
        return unknown("unknown or non-128 KiB Flash ID", raw_id)
    if e.profile_bytes is not None and e.profile_bytes != SIZE:
        return unknown("profile size conflicts with ID", raw_id)
    active = e.active
    if active is None or active.session != e.session:
        return unknown("missing or stale bank evidence", raw_id)
    if active.cancelled or not active.complete or not active.transport_ok:
        return unknown("incomplete, cancelled or failed bank observation", raw_id)
    if len(active.passes) != len(PATTERNS):
        return unknown("incomplete bank pass sequence", raw_id)
    for index, (record, expected) in enumerate(zip(active.passes, PATTERNS)):
        if record.index != index or tuple((s.kind, s.bank) for s in record.steps) != ORDER:
            return unknown("out-of-order bank evidence", raw_id)
        if any(not s.ok for s in record.steps):
            return unknown("bank operation failed", raw_id)
        for bank, step in enumerate(record.steps[3:]):
            if not exact_window(step.data, expected[bank]):
                return unknown(f"pass {index + 1}: bank {bank} readback mismatch", raw_id)
    # The sixth prior pass (and blank/identical data) cannot identify a bank.
    # Check the final distinguishing data, not merely a returned bank label.
    returned = active.returned
    if (returned is None or returned.kind != "observed" or returned.bank != 0
            or not returned.ok or not exact_window(returned.data, PATTERNS[-1][0])):
        return unknown("final bank 0 return unconfirmed", raw_id)
    return Detection("flash", SIZE, "verified-family+stable-id+two-bank-readback",
                     "verified-mapped-windows", "complete two-bank evidence", raw_id)


def id_fixture(raw_id=0xC209, before=0x4A37, **changes):
    return replace(IdEvidence(1, (before, before), (raw_id, raw_id),
                              (before, before)), **changes)


def bank_fixture(fault=None):
    """Produce only synthetic observations of two in-memory arrays.

    The requested bank remains in the transcript even when the simulated
    mapping/selection is wrong. Mirroring, fixed windows, ignored selection
    and stuck return can therefore have successful-looking operation status.
    """
    records = []
    selected = 0
    for index, patterns in enumerate(PATTERNS):
        physical = [b"\xff" * BANK, b"\xff" * BANK]
        steps = [Step("prepared")]

        def select(requested):
            nonlocal selected
            if fault in ("mirror", "stuck-0"):
                selected = 0
            elif fault == "stuck-1":
                selected = 1
            elif fault == "ignore-select-1" and requested == 1:
                pass
            elif fault == "ignore-select-0" and requested == 0:
                pass
            else:
                selected = requested

        for requested in (0, 1):
            select(requested)
            physical[selected] = patterns[requested]
            steps.append(Step("populated", requested))
        for requested in (0, 1):
            select(requested)
            steps.append(Step("observed", requested, physical[selected]))
        records.append(Pass(index, tuple(steps)))

    if fault != "ignore-final-return":
        select(0)
    return BankEvidence(1, tuple(records), Step("observed", 0, physical[selected]))


GOOD = bank_fixture()


def evidence(raw_id=0xC209, **changes):
    return replace(Evidence(identity=id_fixture(raw_id), active=GOOD), **changes)


def modify_step(active, pass_index, step_index, **changes):
    passes = list(active.passes)
    record = passes[pass_index]
    steps = list(record.steps)
    steps[step_index] = replace(steps[step_index], **changes)
    passes[pass_index] = replace(record, steps=tuple(steps))
    return replace(active, passes=tuple(passes))


def flip(data, address):
    return data[:address] + bytes((data[address] ^ 1,)) + data[address + 1:]


class DetectFlash128(unittest.TestCase):
    def assert_unknown(self, e, reason):
        result = classify(e)
        self.assertEqual((result.kind, result.bytes, result.source, result.confidence),
                         ("unknown", 0, "unconfirmed", "unknown"))
        self.assertEqual(result.reason, reason)

    def test_known_ids_with_complete_two_bank_evidence(self):
        for raw_id in (0xC209, 0x6213):
            for before in (0, 0xffff, 0x4A37):
                with self.subTest(raw_id=hex(raw_id), before=hex(before)):
                    e = evidence(identity=id_fixture(raw_id, before))
                    self.assertEqual(
                        classify(e),
                        Detection("flash", 131072,
                                  "verified-family+stable-id+two-bank-readback",
                                  "verified-mapped-windows",
                                  "complete two-bank evidence", raw_id))
                    self.assertEqual(classify(replace(e, family="flash",
                                                      profile_bytes=131072)),
                                     classify(e))

    def test_exhaustive_id_table(self):
        # Explicit independent oracle. No other 16-bit ID can classify.
        recognized = set()
        for raw_id in range(0x10000):
            result = classify(evidence(identity=id_fixture(raw_id, raw_id ^ 0xffff)))
            if raw_id in (0xC209, 0x6213):
                self.assertEqual((result.kind, result.bytes, result.raw_id),
                                 ("flash", 131072, raw_id))
                recognized.add(raw_id)
            else:
                self.assertEqual((result.kind, result.bytes), ("unknown", 0),
                                 f"unexpected classification for {raw_id:04x}")
        self.assertEqual(recognized, {0xC209, 0x6213})

    def test_id_only_and_identical_data_do_not_prove_two_banks(self):
        self.assert_unknown(evidence(active=None), "missing or stale bank evidence")
        self.assert_unknown(evidence(active=replace(GOOD, passes=GOOD.passes[:6])),
                            "incomplete bank pass sequence")
        # Simulated mirrors pass the first six tests because their data are
        # identical. They fail the distinguishing seventh pass.
        mirror = bank_fixture("mirror")
        self.assertEqual(mirror.passes[:6], GOOD.passes[:6])
        self.assert_unknown(evidence(active=mirror), "pass 7: bank 0 readback mismatch")
        same = modify_step(GOOD, 6, 4, data=PATTERNS[-1][0])
        self.assert_unknown(evidence(active=same), "pass 7: bank 1 readback mismatch")
        for value in (0, 0xff):
            blank = modify_step(GOOD, 6, 3, data=bytes((value,)) * BANK)
            self.assert_unknown(evidence(active=blank), "pass 7: bank 0 readback mismatch")

    def test_ignored_switch_and_one_accessible_bank(self):
        for fault in ("stuck-0", "stuck-1", "ignore-select-1", "ignore-select-0"):
            with self.subTest(fault=fault):
                active = bank_fixture(fault)
                self.assert_unknown(evidence(active=active), "pass 7: bank 0 readback mismatch")
        # Both reads really match, but the last selection did not change.
        bad_return = bank_fixture("ignore-final-return")
        self.assertEqual(bad_return.passes, GOOD.passes)
        self.assert_unknown(evidence(active=bad_return), "final bank 0 return unconfirmed")

    def test_full_window_coverage_and_first_middle_last_mismatches(self):
        for index in (0, 6):
            for bank in (0, 1):
                expected = PATTERNS[index][bank]
                for data in (None, b"", expected[:-1], expected + b"\x00",
                             *(flip(expected, address) for address in (0, BANK // 2, BANK - 1))):
                    with self.subTest(index=index, bank=bank):
                        bad = modify_step(GOOD, index, 3 + bank, data=data)
                        self.assert_unknown(evidence(active=bad),
                                            f"pass {index + 1}: bank {bank} readback mismatch")
        for address in (0, BANK // 2, BANK - 1):
            returned = replace(GOOD.returned, data=flip(PATTERNS[-1][0], address))
            self.assert_unknown(evidence(active=replace(GOOD, returned=returned)),
                                "final bank 0 return unconfirmed")

    def test_ordered_passes_and_both_populations_before_read(self):
        for passes in ((), GOOD.passes[1:], GOOD.passes + (GOOD.passes[-1],)):
            self.assert_unknown(evidence(active=replace(GOOD, passes=passes)),
                                "incomplete bank pass sequence")
        record = GOOD.passes[6]
        steps = record.steps
        for changed in (steps[:-1], steps[:2] + (steps[3], steps[2], steps[4]),
                        steps[:4] + (steps[3],), steps[:3] + (steps[4], steps[3])):
            bad = replace(GOOD, passes=GOOD.passes[:6] + (replace(record, steps=changed),))
            self.assert_unknown(evidence(active=bad), "out-of-order bank evidence")
        bad = replace(GOOD, passes=GOOD.passes[:6] + (replace(record, index=5),))
        self.assert_unknown(evidence(active=bad), "out-of-order bank evidence")
        for step_index in range(len(ORDER)):
            self.assert_unknown(evidence(active=modify_step(GOOD, 6, step_index, ok=False)),
                                "bank operation failed")

    def test_final_return_evidence(self):
        for returned in (None, replace(GOOD.returned, ok=False),
                         replace(GOOD.returned, bank=1),
                         replace(GOOD.returned, kind="populated"),
                         replace(GOOD.returned, data=PATTERNS[-1][1]),
                         replace(GOOD.returned, data=PATTERNS[-1][0][:-1]),
                         replace(GOOD.returned, data=PATTERNS[-1][0] + b"\xff")):
            self.assert_unknown(evidence(active=replace(GOOD, returned=returned)),
                                "final bank 0 return unconfirmed")

    def test_id_read_mode_and_transport_failures(self):
        for raw_id in (0, 0xffff, 0xbfd4, 0xc21c, 0x321b, 0x09c2, 0x1362):
            self.assert_unknown(evidence(raw_id), "unknown or non-128 KiB Flash ID")
        for raw_id in (0xC209, 0x6213):
            for changed in (id_fixture(raw_id, reset_ok=False),
                            id_fixture(raw_id, after=(raw_id, raw_id))):
                self.assert_unknown(evidence(identity=changed),
                                    "return to read mode unconfirmed")
            self.assert_unknown(evidence(identity=id_fixture(raw_id, raw_id)),
                                "no distinguishable ID mode")
        for field in ("before", "id_reads", "after"):
            for reads in ((), (1,), (1, 2), (-1, -1), (0x10000, 0x10000)):
                self.assert_unknown(evidence(identity=id_fixture(**{field: reads})),
                                    "incomplete or unstable ID reads")
        for field in ("cancelled", "complete", "transport_ok"):
            self.assert_unknown(evidence(identity=id_fixture(**{field: field == "cancelled"})),
                                "incomplete, cancelled or failed ID observation")
            self.assert_unknown(evidence(active=replace(GOOD, **{field: field == "cancelled"})),
                                "incomplete, cancelled or failed bank observation")

    def test_freshness_family_backup_and_profile(self):
        e = evidence()
        for changed in (replace(e, family_source="ROM marker"),
                        replace(e, family_source="NOR JEDEC only"),
                        replace(e, family_session=2), replace(e, family="unknown"),
                        replace(e, family="eeprom"), replace(e, family="sram")):
            self.assert_unknown(changed, "board family unconfirmed or incompatible")
        for changed in (replace(e, backup_verified=False), replace(e, backup_session=2)):
            self.assert_unknown(changed, "backup unconfirmed")
        for size in (0, 512, 32768, 65536, 131071, 131073):
            self.assert_unknown(replace(e, profile_bytes=size),
                                "profile size conflicts with ID")
        self.assert_unknown(replace(e, identity=None), "missing or stale ID evidence")
        self.assert_unknown(replace(e, identity=id_fixture(session=2)),
                            "missing or stale ID evidence")
        self.assert_unknown(replace(e, active=replace(GOOD, session=2)),
                            "missing or stale bank evidence")
        fresh = replace(e, session=2, family_session=2, backup_session=2,
                        identity=id_fixture(session=2), active=replace(GOOD, session=2))
        self.assertEqual(classify(fresh).bytes, SIZE)


if __name__ == "__main__":
    unittest.main(verbosity=2)
