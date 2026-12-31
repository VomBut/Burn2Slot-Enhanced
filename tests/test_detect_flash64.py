# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-03 (#90): Flash 64 KiB ID evidence, synthetic HOST only.

Consume already obtained observations. No bus access, probing commands or
write authorization. Trusted family and backup evidence are external inputs.
Repeated observations and completed read-mode return are required here; equal
ordinary data and ID cannot establish a mode transition. The result identifies
a candidate by the existing ID table (nominal size), not measured capacity,
endurance or physical compatibility. Full memory tests and integration #96,
#98 and #88 remain separate. The model does not prove a transport adapter's
claims or protect against arbitrary identical/correlated read faults.
Run: python3 tests/test_detect_flash64.py
"""

from dataclasses import dataclass, replace
import unittest

FLASH64 = frozenset((0xBFD4, 0xC21C, 0x321B))
FLASH128 = frozenset((0xC209, 0x6213))
SIZE = 64 * 1024


@dataclass(frozen=True)
class Transcript:
    session: int
    before: tuple  # repeated ordinary data, packed ID-byte order
    id_reads: tuple  # repeated ID data
    after: tuple  # repeated ordinary data after reset
    complete: bool = True
    transport_ok: bool = True
    reset_ok: bool = True
    cancelled: bool = False


@dataclass(frozen=True)
class Evidence:
    session: int = 1
    family_session: int = 1
    family_source: str = "verified-board-family"
    # The audited 8-bit family allows evaluation of flash ID evidence.
    # An exact profile can further constrain protocol/size.
    family: str = "8bit-save"
    profile_bytes: int | None = None
    backup_session: int = 1
    backup_verified: bool = True
    active: Transcript | None = None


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
    # The contract requires two complete, consistent 16-bit observations.
    return (len(reads) == 2
            and all(type(value) is int and 0 <= value <= 0xffff for value in reads)
            and reads[0] == reads[1])


def classify(e):
    if (e.family_source != "verified-board-family"
            or e.family_session != e.session
            or e.family not in ("8bit-save", "flash")):
        return unknown("board family unconfirmed or incompatible")
    if not e.backup_verified or e.backup_session != e.session:
        return unknown("backup unconfirmed")
    t = e.active
    if t is None:
        return unknown("no active evidence")
    if t.session != e.session:
        return unknown("stale active evidence")
    if t.cancelled or not t.complete or not t.transport_ok:
        return unknown("incomplete, cancelled or failed observation")
    if not all(stable_word(reads) for reads in (t.before, t.id_reads, t.after)):
        return unknown("incomplete or unstable reads")
    before, raw_id, after = t.before[0], t.id_reads[0], t.after[0]
    if not t.reset_ok or before != after:
        return unknown("return to read mode unconfirmed", raw_id)
    if before == raw_id:
        return unknown("no distinguishable ID mode", raw_id)
    if raw_id in FLASH128:
        return unknown("128 KiB ID outside this model", raw_id)
    if raw_id not in FLASH64:
        # 0000/ffff and unlisted IDs are all inconclusive, including a
        # failed ID command. Only independent evidence may establish SRAM.
        return unknown("unknown or unsupported Flash ID", raw_id)
    if e.profile_bytes is not None and e.profile_bytes != SIZE:
        return unknown("profile size conflicts with ID", raw_id)
    return Detection("flash", SIZE, "verified-family+stable-id+read-mode-return",
                     "identified-by-id", "listed 64 KiB ID", raw_id)


def fixture(raw_id=0xBFD4, before=0x4A37, **changes):
    return replace(Transcript(1, (before, before), (raw_id, raw_id),
                              (before, before)), **changes)


class DetectFlash64(unittest.TestCase):
    def assert_unknown(self, e, reason):
        result = classify(e)
        self.assertEqual((result.kind, result.bytes, result.source, result.confidence),
                         ("unknown", 0, "unconfirmed", "unknown"))
        self.assertEqual(result.reason, reason)

    def test_known_ids_and_ordinary_data(self):
        for raw_id in (0xBFD4, 0xC21C, 0x321B):
            for before in (0x0000, 0xffff, 0x4A37, 0x1234):
                with self.subTest(raw_id=hex(raw_id), before=hex(before)):
                    e = Evidence(active=fixture(raw_id, before))
                    self.assertEqual(
                        classify(e),
                        Detection("flash", 65536,
                                  "verified-family+stable-id+read-mode-return",
                                  "identified-by-id", "listed 64 KiB ID", raw_id))
                    self.assertEqual(classify(replace(e, family="flash",
                                                      profile_bytes=65536)),
                                     classify(e))

    def test_exhaustive_id_table(self):
        # Independent expected oracle. Every 16-bit value is exercised;
        # the ordinary reading is chosen to be distinct from that value.
        expected = {0xBFD4, 0xC21C, 0x321B}
        recognized = set()
        for candidate in range(0x10000):
            before = candidate ^ 0xffff
            result = classify(Evidence(active=fixture(candidate, before)))
            if candidate in expected:
                self.assertEqual((result.kind, result.bytes, result.raw_id),
                                 ("flash", 65536, candidate))
                recognized.add(candidate)
            else:
                self.assertEqual((result.kind, result.bytes), ("unknown", 0),
                                 f"unexpected classification for {candidate:04x}")
        self.assertEqual(recognized, expected)

    def test_unknown_zero_all_ones_and_other_protocol(self):
        for raw_id in (0x0000, 0xffff, 0x1234, 0xD4BF, 0x1CC2, 0x1B32):
            with self.subTest(raw_id=hex(raw_id)):
                self.assert_unknown(Evidence(active=fixture(raw_id)),
                                    "unknown or unsupported Flash ID")
        for raw_id in (0xC209, 0x6213):
            self.assert_unknown(Evidence(active=fixture(raw_id)),
                                "128 KiB ID outside this model")

    def test_id_equal_to_ordinary_data(self):
        for raw_id in (0xBFD4, 0xC21C, 0x321B, 0x0000, 0xffff):
            with self.subTest(raw_id=hex(raw_id)):
                self.assert_unknown(Evidence(active=fixture(raw_id, raw_id)),
                                    "no distinguishable ID mode")

    def test_read_mode_return(self):
        for raw_id in (0xBFD4, 0xC21C, 0x321B):
            for changes in (
                {"reset_ok": False},  # matching bytes alone cannot cure an error
                {"after": (raw_id, raw_id)},  # stayed in ID mode
                {"after": (0x4A36, 0x4A36)},  # different ordinary data
            ):
                with self.subTest(raw_id=hex(raw_id), changes=changes):
                    self.assert_unknown(Evidence(active=fixture(raw_id, **changes)),
                                        "return to read mode unconfirmed")
        # A zero ID is inconclusive even with a successful reset; a reset
        # failure is reported as such, and does not become an SRAM route.
        self.assert_unknown(Evidence(active=fixture(0, reset_ok=False)),
                            "return to read mode unconfirmed")

    def test_incomplete_or_unstable_observations(self):
        for field in ("before", "id_reads", "after"):
            value = getattr(fixture(), field)[0]
            for reads in ((), (value,), (value, value, value),
                          (value, value ^ 1), (-1, -1), (0x10000, 0x10000),
                          (None, None), (True, True)):
                with self.subTest(field=field, reads=reads):
                    self.assert_unknown(
                        Evidence(active=fixture(**{field: reads})),
                        "incomplete or unstable reads")

    def test_cancel_transport_and_freshness(self):
        e = Evidence(active=fixture())
        for changes in ({"complete": False}, {"transport_ok": False},
                        {"cancelled": True}):
            self.assert_unknown(replace(e, active=fixture(**changes)),
                                "incomplete, cancelled or failed observation")
        self.assert_unknown(replace(e, active=None), "no active evidence")
        self.assert_unknown(replace(e, active=fixture(session=2)),
                            "stale active evidence")
        # A new attempt invalidates all old evidence even for the same ID.
        self.assert_unknown(replace(e, session=2),
                            "board family unconfirmed or incompatible")
        self.assert_unknown(replace(e, session=2, family_session=2),
                            "backup unconfirmed")
        self.assert_unknown(replace(e, session=2, family_session=2, backup_session=2),
                            "stale active evidence")
        fresh = replace(e, session=2, family_session=2, backup_session=2,
                        active=fixture(session=2))
        self.assertEqual(classify(fresh).kind, "flash")

    def test_family_backup_and_profile_conflicts(self):
        e = Evidence(active=fixture())
        for changes in ({"family_source": "ROM marker"},
                        {"family_source": "NOR JEDEC only"},
                        {"family_session": 2},
                        {"family": "unknown"}, {"family": "sram"},
                        {"family": "eeprom"}, {"family": "absent"}):
            self.assert_unknown(replace(e, **changes),
                                "board family unconfirmed or incompatible")
        for changes in ({"backup_verified": False}, {"backup_session": 2}):
            self.assert_unknown(replace(e, **changes), "backup unconfirmed")
        for size in (0, 512, 32768, 65535, 65537, 131072):
            self.assert_unknown(replace(e, profile_bytes=size),
                                "profile size conflicts with ID")


if __name__ == "__main__":
    unittest.main(verbosity=2)
