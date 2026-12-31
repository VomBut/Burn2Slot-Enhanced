# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-08 (#95). Run python3 tests/test_detect_profiles.py.

Synthetic, passive HOST contract for #96. A session is a fresh, non-reused
insertion/operation token supplied by the caller. Independent revision
identification and trusted catalog provenance are external prerequisites.
No actual board discovery, bus commands, SAVE test or write authorization.
A matching declaration still needs separate protocol and backup checks.
"""

from dataclasses import dataclass, replace
from itertools import permutations
import unittest


@dataclass(frozen=True)
class Save:
    kind: str
    size: int


@dataclass(frozen=True)
class Profile:
    board: str
    revision: str
    nor: str
    save: Save


@dataclass(frozen=True)
class Observation:
    session: int
    board: str
    revision: str
    nor: str
    source: str
    stable: bool
    conflict: bool = False


@dataclass(frozen=True)
class Detection:
    kind: str
    size: int | None
    source: str
    confidence: str
    reason: str


def unknown(reason):
    return Detection("unknown", None, "unconfirmed", "unknown", reason)


def supported(save):
    if type(save.size) is not int:
        return False
    if save.kind == "sram":
        return 256 <= save.size <= 65536 and save.size & (save.size - 1) == 0
    return (save.kind, save.size) in {
        ("flash", 65536), ("flash", 131072),
        ("eeprom", 512), ("eeprom", 8192), ("absent", 0),
    }


def classify(session, seen, profiles):
    """Return the declaration for one exact board revision in this session."""
    if (type(session) is not int or session <= 0 or seen is None
            or type(seen.session) is not int or seen.session != session):
        return unknown("missing or stale observation")
    if not seen.stable or seen.conflict:
        return unknown("unstable or conflicting observations")
    if (seen.source != "independent-board-revision"
            or not all(isinstance(x, str) and x.strip()
                       for x in (seen.board, seen.revision, seen.nor))):
        return unknown("independent board identity unconfirmed")

    # Resolve identity before checking NOR. Filtering by NOR first could
    # silently hide a second inconsistent entry for the same revision.
    matches = [p for p in profiles
               if p.board == seen.board and p.revision == seen.revision]
    if not matches:
        return unknown("no exact board revision")
    if len(matches) != 1:
        return unknown("ambiguous board revision")
    profile = matches[0]
    if profile.nor != seen.nor:
        return unknown("NOR conflicts with board revision")
    if not supported(profile.save):
        return unknown("invalid SAVE declaration")
    return Detection(profile.save.kind, profile.save.size,
                     "verified-board-revision", "profile-confirmed",
                     "unique exact board revision")


# Deliberately invented labels. The same NOR occurs on different boards
# and on revisions of one board with different physical SAVE layouts.
A = Profile("board-A", "r1", "nor-X", Save("sram", 32768))
B = Profile("board-B", "r1", "nor-X", Save("flash", 131072))
C = Profile("board-A", "r2", "nor-X", Save("eeprom", 512))
D = Profile("board-B", "r2", "nor-X", Save("absent", 0))
CATALOG = (A, B, C, D)
CURRENT = Observation(1, "board-A", "r1", "nor-X",
                      "independent-board-revision", True)


class Profiles(unittest.TestCase):
    def reject(self, seen, reason, profiles=CATALOG, session=1):
        self.assertEqual(classify(session, seen, profiles),
                         Detection("unknown", None, "unconfirmed", "unknown", reason))

    def test_same_nor_different_boards_and_revisions(self):
        cases = (("board-A", "r1", "sram", 32768),
                 ("board-B", "r1", "flash", 131072),
                 ("board-A", "r2", "eeprom", 512),
                 ("board-B", "r2", "absent", 0))
        for catalog in permutations(CATALOG):
            for board, revision, kind, size in cases:
                observation = replace(CURRENT, board=board, revision=revision)
                self.assertEqual(classify(1, observation, catalog),
                                 Detection(kind, size, "verified-board-revision",
                                           "profile-confirmed", "unique exact board revision"))

    def test_nor_only_even_with_one_candidate(self):
        for source in ("NOR JEDEC", "CFI", "ROM marker", "manual", ""):
            self.reject(replace(CURRENT, source=source),
                        "independent board identity unconfirmed", (A,))
        for field in ("board", "revision", "nor"):
            for value in ("", " ", None):
                self.reject(replace(CURRENT, **{field: value}),
                            "independent board identity unconfirmed")

    def test_exact_identity_and_nor_consistency(self):
        for revision in ("r10", "R1", "r1 ", "*"):
            self.reject(replace(CURRENT, revision=revision), "no exact board revision")
        self.reject(replace(CURRENT, board="board-C"), "no exact board revision")
        self.reject(CURRENT, "no exact board revision", ())
        self.reject(replace(CURRENT, nor="nor-Y"), "NOR conflicts with board revision")
        for change in ({"stable": False}, {"conflict": True}):
            self.reject(replace(CURRENT, **change), "unstable or conflicting observations")

    def test_ambiguous_catalog_never_uses_first_match(self):
        for other in (A, replace(A, save=B.save), replace(A, nor="nor-Y"),
                      replace(A, save=Save("unknown", 0))):
            for catalog in permutations((A, other, C)):
                self.reject(CURRENT, "ambiguous board revision", catalog)

    def test_swap_revokes_old_evidence_even_for_identical_replacement(self):
        self.assertEqual(classify(1, CURRENT, CATALOG).kind, "sram")
        self.reject(CURRENT, "missing or stale observation", session=2)
        self.reject(None, "missing or stale observation", session=2)
        new = replace(CURRENT, session=2, board="board-B")
        self.assertEqual(classify(2, new, CATALOG).kind, "flash")
        self.reject(new, "missing or stale observation", session=3)
        # A -> B -> A cannot revive the initial observation.
        self.reject(CURRENT, "missing or stale observation", session=3)
        fresh = replace(CURRENT, session=3)
        self.assertEqual(classify(3, fresh, CATALOG).kind, "sram")
        self.reject(fresh, "missing or stale observation", session=4)
        for token in (0, -1, True, None):
            self.reject(replace(CURRENT, session=token),
                        "missing or stale observation", session=token)

    def test_declaration_boundaries_and_absence(self):
        for kind, sizes in (("flash", (65536, 131072)), ("eeprom", (512, 8192)),
                            ("sram", (256, 16384, 32768, 65536)), ("absent", (0,))):
            for size in sizes:
                profile = replace(A, save=Save(kind, size))
                result = classify(1, CURRENT, (profile,))
                self.assertEqual((result.kind, result.size), (kind, size))
        for bad in (Save("unknown", 0), Save("none", 0), Save("absent", 1),
                    Save("absent", False), Save("flash", 8192), Save("eeprom", 0),
                    Save("eeprom", 512.0), Save("sram", 128), Save("sram", 768),
                    Save("sram", 131072)):
            self.reject(CURRENT, "invalid SAVE declaration", (replace(A, save=bad),))


if __name__ == "__main__":
    unittest.main(verbosity=2)
