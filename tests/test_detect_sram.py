# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-02 (#89): SRAM/FRAM evidence contract, synthetic HOST data only.

No reads/writes or protocol probing are issued by classify(). Passive patterns
are hints, not proof of chip type or size. The evidence for a trusted family,
a verified backup and a completed test must come from other components.
A result describes the tested 64 KiB mapped window, not the underlying chip
technology, its battery, retention or all possible address wiring faults.
"""
from dataclasses import dataclass, replace
import unittest

K = 1024
WINDOW = 64 * K
STEPS = tuple(1 << n for n in range(8, 16))
SIZES = STEPS + (WINDOW,)
SAMPLES = 128


@dataclass(frozen=True)
class Probe:
    step: int
    aliases: int
    independent: int


@dataclass(frozen=True)
class Active:
    session: int
    probes: tuple
    bytes: int
    written_span: int
    verified_span: int
    passes: int = 2
    bad_bytes: int = 0
    completed: bool = True
    cancelled: bool = False


@dataclass(frozen=True)
class Evidence:
    # A session identifies a current board/operation, not just its NOR ID.
    session: int = 1
    family_session: int = 1
    family_source: str = "verified-board-family"
    backup_session: int = 1
    backup_verified: bool = True
    hint: str = "not sampled"
    active: Active | None = None


@dataclass(frozen=True)
class Detection:
    kind: str
    bytes: int
    source: str
    confidence: str
    reason: str


def unknown(reason):
    return Detection("unknown", 0, "unconfirmed", "unknown", reason)


def passive_hint(samples):
    """Same categories as passiveSave, from triples of existing samples.

    The triples describe first read, repeated read, and the +32 KiB read.
    Even perfect equal halves do not establish a physical mirror.
    """
    if len(samples) != SAMPLES:
        return "incomplete"
    if any(a != again for a, again, b in samples):
        return "unstable reads"
    if all(a == samples[0][0] for a, again, b in samples):
        return "uniform/empty/absent"
    if all(a == b for a, again, b in samples):
        return "32 KiB mirror hint"
    return "halves differ (not proof)"


def classify(e):
    if e.family_source != "verified-board-family" or e.family_session != e.session:
        return unknown("board family unconfirmed")
    if e.hint in ("unstable reads", "incomplete"):
        return unknown("unstable or incomplete passive evidence")
    if e.active is None:
        return unknown("no completed active evidence")
    if not e.backup_verified or e.backup_session != e.session:
        return unknown("backup unconfirmed")
    t = e.active
    if t.session != e.session:
        return unknown("stale active evidence")
    if t.cancelled or not t.completed or t.bad_bytes != 0 or t.passes not in (2, 6):
        return unknown("test did not pass")
    # Every lower step must be independent in all six trials. The first
    # unanimous alias terminates the sequence, or the full window is mapped.
    cap = WINDOW
    expected = []
    for step in STEPS:
        if len(t.probes) <= len(expected):
            return unknown("incomplete alias evidence")
        p = t.probes[len(expected)]
        if p.step != step:
            return unknown("out-of-order alias evidence")
        expected.append(p)
        if (p.aliases, p.independent) == (6, 0):
            cap = step
            break
        if (p.aliases, p.independent) != (0, 6):
            return unknown("inconsistent alias evidence")
    if len(t.probes) != len(expected):
        return unknown("trailing alias evidence")
    if t.bytes != cap or t.written_span != cap or t.verified_span != WINDOW:
        return unknown("capacity or coverage mismatch")
    return Detection("sram/fram", cap, "verified-family+active-test",
                     "verified-mapped-window", "complete")


def active_fixture(size, **changes):
    probes = tuple(Probe(s, 6, 0) if s == size else Probe(s, 0, 6)
                   for s in STEPS if s <= size)
    return replace(Active(1, probes, size, size, WINDOW), **changes)


def samples_fixture(size, content, unstable=False):
    """Read-only sampler against supplied byte contents with modulo mapping."""
    result = []
    for i in range(SAMPLES):
        a = 0x100 + 199*i
        x = content[a % size]
        y = content[(a+32*K) % size]
        result.append((x, x ^ 1 if unstable and i == 127 else x, y))
    return tuple(result)


class DetectSram(unittest.TestCase):
    def test_passive_equal_halves_not_mirror(self):
        # The real sampler cannot distinguish a physical mirror from two
        # independent but equal halves, including a 64 KiB chip with empty data.
        common = bytes((i*19 + (i >> 8)) % 256 for i in range(32*K))
        a = samples_fixture(32*K, common)
        b = samples_fixture(WINDOW, common*2)
        self.assertEqual(a, b)
        self.assertEqual(passive_hint(a), "32 KiB mirror hint")
        self.assertEqual(classify(Evidence(hint=passive_hint(a))),
                         unknown("no completed active evidence"))
        for size in (16*K, 32*K, WINDOW):
            data = common[:size] if size < WINDOW else common*2
            self.assertEqual(passive_hint(samples_fixture(size, data)), "32 KiB mirror hint")

    def test_passive_uniform_and_unstable(self):
        for size in (16*K, 32*K, WINDOW):
            for fill in (0, 255, 0x73):
                hint = passive_hint(samples_fixture(size, bytes([fill])*size))
                self.assertEqual(hint, "uniform/empty/absent")
                self.assertEqual(classify(Evidence(hint=hint)).kind, "unknown")
            hint = passive_hint(samples_fixture(size, bytes(size), unstable=True))
            self.assertEqual(hint, "unstable reads")
            self.assertEqual(classify(Evidence(hint=hint, active=active_fixture(size))),
                             unknown("unstable or incomplete passive evidence"))
        first = bytes(range(256)) * 128
        different = first + bytes(x ^ 1 for x in first)
        hint = passive_hint(samples_fixture(WINDOW, different))
        self.assertEqual(hint, "halves differ (not proof)")
        self.assertEqual(classify(Evidence(hint=hint)).kind, "unknown")
        self.assertEqual(passive_hint(()), "incomplete")

    def test_complete_active(self):
        for cap in SIZES:
            for passes in (2, 6):
                with self.subTest(cap=cap, passes=passes):
                    actual = classify(Evidence(hint="uniform/empty/absent",
                                               active=active_fixture(cap, passes=passes)))
                    self.assertEqual(actual, Detection("sram/fram", cap,
                        "verified-family+active-test", "verified-mapped-window", "complete"))

    def test_untrusted_source_or_stale_backup(self):
        for cap in (16*K, 32*K, WINDOW):
            e = Evidence(active=active_fixture(cap))
            for source in ("ROM-marker", "passive-read", "user-mode", "NOR-ID",
                           "zero-FLASH-ID", "unknown"):
                self.assertEqual(classify(replace(e, family_source=source)),
                                 unknown("board family unconfirmed"))
            self.assertEqual(classify(replace(e, family_session=0)), unknown("board family unconfirmed"))
            self.assertEqual(classify(replace(e, backup_session=0)), unknown("backup unconfirmed"))
            self.assertEqual(classify(replace(e, backup_verified=False)), unknown("backup unconfirmed"))
            self.assertEqual(classify(replace(e, active=replace(e.active, session=0))),
                             unknown("stale active evidence"))
            self.assertEqual(classify(replace(e, session=2)).kind, "unknown")

    def test_conflicting_alias_and_coverage(self):
        for cap in (16*K, 32*K, WINDOW):
            t = active_fixture(cap)
            e = Evidence(active=t)
            for wrong in (
                replace(t, probes=()),
                replace(t, probes=t.probes[1:]),
                replace(t, probes=t.probes[:-1]),
                replace(t, probes=t.probes+(Probe(WINDOW, 6, 0),)),
                replace(t, probes=(Probe(256, 3, 3),)+t.probes[1:]),
                replace(t, probes=(Probe(256, 0, 5),)+t.probes[1:]),
                replace(t, probes=(Probe(512, 0, 6),)+t.probes[1:]),
                replace(t, bytes=cap//2),
                replace(t, bytes=cap*2),
                replace(t, written_span=cap-1),
                replace(t, verified_span=WINDOW-1),
                replace(t, verified_span=cap if cap < WINDOW else WINDOW//2),
            ):
                with self.subTest(cap=cap, wrong=wrong):
                    self.assertEqual(classify(replace(e, active=wrong)).kind, "unknown")
            # Only one low-step observation is inconsistent; a later alias
            # still cannot certify the geometry.
            probes=(replace(t.probes[0], aliases=1, independent=5),)+t.probes[1:]
            self.assertEqual(classify(replace(e, active=replace(t, probes=probes))),
                             unknown("inconsistent alias evidence"))

    def test_failed_or_cancelled_completion(self):
        for cap in (16*K, 32*K, WINDOW):
            for change in ({"passes": 0}, {"passes": 1}, {"passes": 7},
                           {"bad_bytes": 1}, {"bad_bytes": -1},
                           {"completed": False}, {"cancelled": True}):
                self.assertEqual(classify(Evidence(active=active_fixture(cap, **change))),
                                 unknown("test did not pass"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
