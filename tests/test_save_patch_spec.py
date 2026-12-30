# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-06 #81: standalone, conservative SAVE adaptation decision contract.

Run: python3 tests/test_save_patch_spec.py
All library IDs, source identities and SAVE samples are synthetic. No ROM
inspection, patch generation, file modification, hardware access or write
permission. The supplied evidence is a prerequisite, not a detector.
A candidate means further review only (M06-05b/c, 07, 08 and existing gates).
The hypothetical banked 128 KiB SRAM case is not a supported B2S profile.
"""
from dataclasses import dataclass, replace
import unittest


KIB = 1024
FLAT_SRAM = tuple(2**n for n in range(8, 17))
# Illustrative exact library/size pairs, NOT claims about real GBA libraries.
LIBRARIES = {
    "synthetic-ee-small-v1": ("eeprom", 512),
    "synthetic-ee-large-v1": ("eeprom", 8*KIB),
    "synthetic-flash-v1": ("flash", 64*KIB),
    "synthetic-flash-banked-v1": ("flash", 128*KIB),
}


@dataclass(frozen=True)
class Game:
    kind: str
    size: int
    library: str = ""
    exact: bool = True
    original: str = "original"
    rtc: bool = False


@dataclass(frozen=True)
class Target:
    kind: str
    capacity: int
    addressed: int
    confirmed: bool = True
    fresh: bool = True
    independent_banks: bool = False
    bank_access_verified: bool = False


@dataclass(frozen=True)
class Evidence:
    # Exact original-code identification and complete semantic review,
    # not marker-string replacement or a library name alone.
    matches: int
    procedures: frozenset
    addressing_verified: bool  # source logical order, full target mapping
    source_before: bytes
    source_after: bytes
    saved: bytes
    restored: bytes


def known_size(kind, size):
    if kind == "sram":
        return size in FLAT_SRAM
    return (kind, size) in {("eeprom", 512), ("eeprom", 8*KIB),
                            ("flash", 64*KIB), ("flash", 128*KIB)}


def target_valid(t):
    if not (t.confirmed and t.fresh and 0 < t.addressed <= t.capacity):
        return False
    if t.kind == "sram":
        if t.capacity == 128*KIB:
            # Capacity alone cannot prove two accessible independent banks.
            return (t.addressed == t.capacity and t.independent_banks
                    and t.bank_access_verified)
        return t.capacity in FLAT_SRAM and t.addressed == t.capacity
    return (known_size(t.kind, t.capacity) and t.addressed == t.capacity
            and (t.capacity != 128*KIB or
                 (t.independent_banks and t.bank_access_verified)))


def decision(g, t, e=None):
    """Return a route or refusal reason, never permission to write."""
    if not g.exact or g.rtc or g.original != "original":
        return "game-refused"
    if g.kind == "none" and g.size == 0:
        return "rom-only"  # only new game's SAVE; prior SAVE still protected
    if not known_size(g.kind, g.size):
        return "game-refused"
    if not target_valid(t):
        return "target-refused"
    if g.size > t.addressed:
        return "capacity-refused"
    if g.kind == t.kind and (g.kind == "sram" or g.size == t.addressed):
        return "native"  # no transformation/evidence needed
    if t.kind != "sram" or g.kind not in ("eeprom", "flash"):
        return "route-refused"
    if LIBRARIES.get(g.library) != (g.kind, g.size) or e is None or e.matches != 1:
        return "library-refused"
    required = {"read", "write"}
    if g.kind == "flash":
        required.add("erase")
        if g.size == 128*KIB:
            required.add("bank")
    if not required.issubset(e.procedures):
        return "procedures-refused"
    if not e.addressing_verified:
        return "addressing-refused"
    if not e.source_before or e.source_before != e.source_after:
        return "source-refused"
    if len(e.saved) != g.size or e.saved != e.restored:
        return "data-refused"
    return "adaptation-candidate"


GAMES = (
    Game("sram", 32*KIB),
    Game("eeprom", 512, "synthetic-ee-small-v1"),
    Game("eeprom", 8*KIB, "synthetic-ee-large-v1"),
    Game("flash", 64*KIB, "synthetic-flash-v1"),
    Game("flash", 128*KIB, "synthetic-flash-banked-v1"),
)


def flat(size):
    return Target("sram", size, size)


def banked(kind="sram"):
    return Target(kind, 128*KIB, 128*KIB, independent_banks=True,
                  bank_access_verified=True)


def sample(size):
    # Nonuniform data; the two Flash banks deliberately differ.
    return bytes((i*31 + (i//256)*13 + (i//65536)*71) % 256 for i in range(size))


def evidence(g):
    data = sample(g.size)
    return Evidence(1, frozenset(("read", "write", "erase", "bank")), True,
                    b"synthetic original image A", b"synthetic original image A",
                    data, data)


class PatchContract(unittest.TestCase):
    def test_capacity_and_protocol_matrix(self):
        targets = (flat(256), flat(512), flat(8*KIB), flat(32*KIB),
                   flat(64*KIB), banked(), Target("eeprom", 512, 512),
                   Target("eeprom", 8*KIB, 8*KIB),
                   Target("flash", 64*KIB, 64*KIB), banked("flash"))
        # Explicit expected cells independent of the decision function.
        native = ({3, 4, 5}, {6}, {7}, {8}, {9})
        candidates = (set(), {1, 2, 3, 4, 5}, {2, 3, 4, 5}, {4, 5}, {5})
        for g, n, c in zip(GAMES, native, candidates):
            e = evidence(g)
            for i, t in enumerate(targets):
                with self.subTest(game=g.kind, size=g.size, target=t):
                    result = decision(g, t, e)
                    if i in n:
                        self.assertEqual(result, "native")
                    elif i in c:
                        self.assertEqual(result, "adaptation-candidate")
                    else:
                        self.assertTrue(result.endswith("-refused"), result)

    def test_native_first(self):
        for g, t in zip(GAMES, (flat(32*KIB), Target("eeprom", 512, 512),
                                 Target("eeprom", 8*KIB, 8*KIB),
                                 Target("flash", 64*KIB, 64*KIB), banked("flash"))):
            # No patch library or patch evidence required for the unmodified,
            # exactly classified game on a natively compatible target.
            self.assertEqual(decision(replace(g, library="unknown"), t), "native")
            self.assertEqual(decision(g, t, replace(evidence(g), matches=2)), "native")

    def test_source_classification_and_repeat_patch(self):
        for g in GAMES:
            for field, value in (("exact", False), ("rtc", True),
                                 ("original", "patched"), ("original", "unknown"),
                                 ("original", "ambiguous"), ("size", 0)):
                with self.subTest(game=g, field=field, value=value):
                    self.assertEqual(decision(replace(g, **{field: value}),
                                              banked(), evidence(g)), "game-refused")
        for g in (Game("unknown", 0), Game("conflict", 0), Game("none", 1)):
            self.assertEqual(decision(g, flat(64*KIB)), "game-refused")
        self.assertEqual(decision(Game("none", 0), Target("unknown", 0, 0)),
                         "rom-only")

    def test_library_and_procedures(self):
        for g in GAMES[1:]:
            e = evidence(g)
            for library in ("", "unknown", g.library+"-other",
                            next(x for x in LIBRARIES if x != g.library)):
                self.assertEqual(decision(replace(g, library=library), banked(), e),
                                 "library-refused")
            for matches in (0, 2):
                self.assertEqual(decision(g, banked(), replace(e, matches=matches)),
                                 "library-refused")
            self.assertEqual(decision(g, banked()), "library-refused")
            required = ["read", "write"]
            if g.kind == "flash":
                required.append("erase")
                if g.size == 128*KIB:
                    required.append("bank")
            for op in required:
                self.assertEqual(decision(g, banked(), replace(e, procedures=e.procedures-{op})),
                                 "procedures-refused")
            self.assertEqual(decision(g, banked(), replace(e, procedures=frozenset(required))),
                             "adaptation-candidate")
            self.assertEqual(decision(g, banked(), replace(e, addressing_verified=False)),
                             "addressing-refused")

    def test_addressability_and_banks(self):
        g = GAMES[-1]
        e = evidence(g)
        self.assertEqual(decision(g, banked(), e), "adaptation-candidate")
        for t in (replace(banked(), addressed=64*KIB),
                  replace(banked(), independent_banks=False),
                  replace(banked(), bank_access_verified=False),
                  replace(banked(), confirmed=False), replace(banked(), fresh=False),
                  replace(banked(), addressed=128*KIB+1),
                  Target("unknown", 128*KIB, 128*KIB),
                  Target("sram", 128*KIB, 0)):
            self.assertEqual(decision(g, t, e), "target-refused")
        self.assertEqual(decision(g, flat(64*KIB), e), "capacity-refused")

    def test_source_and_full_save_preservation(self):
        for g in GAMES[1:]:
            e = evidence(g)
            self.assertEqual(decision(g, banked(), e), "adaptation-candidate")
            for bad in (replace(e, source_after=b"modified"),
                        replace(e, source_before=b"", source_after=b"")):
                self.assertEqual(decision(g, banked(), bad), "source-refused")
            # Exact length, full byte equality, including first/middle/last.
            for p in (0, g.size//2, g.size-1):
                wrong = bytearray(e.saved)
                wrong[p] ^= 1
                self.assertEqual(decision(g, banked(), replace(e, restored=bytes(wrong))),
                                 "data-refused")
            for data in (e.saved[:-1], e.saved+b"\x00", bytes(g.size)):
                self.assertEqual(decision(g, banked(), replace(e, restored=data)),
                                 "data-refused")
            for data in (b"", e.saved[:-1], e.saved+b"\x00"):
                self.assertEqual(decision(g, banked(), replace(e, saved=data, restored=data)),
                                 "data-refused")
        e = evidence(GAMES[-1])
        low, high = e.saved[:64*KIB], e.saved[64*KIB:]
        self.assertNotEqual(low, high)
        for data in (low+low, high+low, high+high):
            self.assertEqual(decision(GAMES[-1], banked(), replace(e, restored=data)),
                             "data-refused")


if __name__ == "__main__":
    unittest.main(verbosity=2)
