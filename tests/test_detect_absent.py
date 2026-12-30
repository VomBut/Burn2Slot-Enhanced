# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05a-07 (#94): absent SAVE hardware vs unknown and ROM None/0.

Executable HOST specification; no GBA/DS/SD access or commands. A unique
verified board revision with explicit absence can prove a profile's
declaration, but an ordinary NOR ID, passive bytes or a game marker cannot.
Actual board identification is the responsibility of #95/#96. Backup
receipts below are inputs from #84/#98, not a backup implementation.
A plan permits only further review; it cannot authorize a write or erase.
"""
from dataclasses import dataclass, replace
from itertools import product
import unittest

K = 1024
MAX_ROM = 32 * 1024 * K


@dataclass(frozen=True)
class Proof:
    kind: str
    size: int
    session: int = 1
    verified: bool = True


@dataclass(frozen=True)
class Board:
    session: int = 1
    contacts_ok: bool = True
    # 'verified-board-revision' means independently matched to the physical
    # board and explicit topology, never inferred from the flash ROM ID.
    profile_source: str = "none"
    profile_session: int = 1
    profile_matches: int = 0
    revision_matched: bool = False
    profile_conflict: bool = False
    declaration: str = "unknown"
    # Optional observations only. First/repeated read pairs.
    reads: tuple | None = None
    present: Proof | None = None


@dataclass(frozen=True)
class Detection:
    kind: str
    size: int | None
    source: str
    confidence: str
    reason: str


def unknown(reason):
    # The size is deliberately unset, unlike confirmed absence (= zero).
    return Detection("unknown", None, "unconfirmed", "unknown", reason)


def valid_proof(p):
    if p.kind == "sram":
        return 256 <= p.size <= 64*K and p.size & (p.size-1) == 0
    return (p.kind, p.size) in {("flash", 64*K), ("flash", 128*K),
                               ("eeprom", 512), ("eeprom", 8192)}


def unstable_bus(b):
    return not b.contacts_ok or (b.reads is not None and
                                 (not b.reads or any(a != repeat for a, repeat in b.reads)))


def classify(b):
    if unstable_bus(b):
        return unknown("unstable or incomplete bus")
    if b.profile_conflict or b.profile_matches > 1:
        return unknown("conflicting board profile")
    exact = (b.profile_source == "verified-board-revision" and
             b.profile_matches == 1 and b.revision_matched and
             b.profile_session == b.session)
    present = (b.present is not None and b.present.verified and
               b.present.session == b.session and valid_proof(b.present))
    if exact and b.declaration == "absent":
        if present:
            return unknown("absence contradicts verified presence")
        return Detection("absent", 0, "verified-board-revision",
                         "profile-confirmed", "explicit no chip")
    if present:
        return Detection(b.present.kind, b.present.size, "verified-protocol",
                         "test-confirmed", "present")
    return unknown("no confirmed physical SAVE evidence")


@dataclass(frozen=True)
class Game:
    kind: str
    size: int
    source: str = "db-crc-length"
    valid: bool = True
    rtc: bool = False
    certain: bool = True


@dataclass(frozen=True)
class Prior:
    # The previous ROM and storage location must be identified separately.
    storage: str = "unknown"
    identity: str = "old-rom"
    generation: int = 1
    session: int = 1
    identified: bool = False


@dataclass(frozen=True)
class Receipt:
    storage: str
    identity: str
    generation: int
    session: int
    verified: bool


@dataclass(frozen=True)
class Nor:
    session: int = 1
    verified: bool = True
    limit: int = 16 * 1024 * K


@dataclass(frozen=True)
class Plan:
    action: str
    new_save: str
    prior: str
    # No actual operations or write authorization in this preliminary model.
    save_commands: tuple = ()


def new_requirement(g):
    if not g.valid or not g.certain or g.rtc:
        return "unknown"
    if g.kind == "none" and g.size == 0 and g.source == "db-crc-length":
        return "skip"
    if g.source == "db-crc-length" and valid_proof(Proof(g.kind, g.size)):
        return "required"
    if g.source == "marker" and ((g.kind == "sram" and g.size == 32*K) or
                                 (g.kind == "flash" and g.size in (64*K, 128*K))):
        return "required"
    return "unknown"


def prior_protection(b, old, receipt):
    if not old.identified or old.session != b.session:
        return "identify prior storage"
    if old.storage in ("none", "verified-empty"):
        return "no prior SAVE"
    if old.storage not in ("parallel", "eeprom", "batteryless"):
        return "identify prior storage"
    if receipt != Receipt(old.storage, old.identity, old.generation,
                          old.session, True):
        return "verify backup"
    return "backup verified"


def plan(g, b, nor, old, receipt=None):
    new = new_requirement(g)
    protection = prior_protection(b, old, receipt)
    if new == "unknown":
        return Plan("block unknown game", new, protection)
    # A safe ROM-only route may accept an unknown *SAVE protocol*, with an
    # independent confirmed NOR profile. Unstable contact is a separate veto.
    if unstable_bus(b) or nor.session != b.session or not nor.verified or not 0 < nor.limit <= MAX_ROM:
        return Plan("block NOR or contact", new, protection)
    if new == "skip" and nor.limit == MAX_ROM:
        return Plan("block 32 MiB quick window", new, protection)
    if protection not in ("no prior SAVE", "backup verified"):
        return Plan("hold prior data", new, protection)
    if new == "skip":
        # No new-game SAVE commands even if the board has an unknown chip.
        # Backups (including NOR Batteryless) precede this separate route.
        return Plan("review ROM-only", new, protection)
    d = classify(b)
    if d.kind == "absent":
        return Plan("incompatible no chip", new, protection)
    if d.kind == "unknown":
        return Plan("block unknown board", new, protection)
    return Plan("review native compatibility", new, protection)


EXACT = Board(profile_source="verified-board-revision", profile_matches=1,
              revision_matched=True, declaration="absent")
NONE = Game("none", 0)
GAMES = (Game("sram", 32*K), Game("flash", 64*K), Game("flash", 128*K),
         Game("eeprom", 512), Game("eeprom", 8192))
EMPTY = Prior(storage="verified-empty", identified=True)
OLD_NOR = Prior(storage="batteryless", identified=True)


class DetectAbsent(unittest.TestCase):
    def test_ambiguous_samples_are_unknown(self):
        # No chip/open bus, blank SRAM/FRAM, erased Flash, stuck data lines,
        # and a chip with identical saved bytes can yield identical samples.
        for samples in (None, ((0, 0),)*128, ((255, 255),)*128,
                        ((0x73, 0x73),)*128, tuple((i, i) for i in range(128))):
            for source in ("none", "NOR-ID", "game-marker", "user-mode", "passive-read"):
                with self.subTest(samples=bool(samples), source=source):
                    b = Board(reads=samples, profile_source=source, declaration="absent",
                              profile_matches=1, revision_matched=True)
                    self.assertEqual(classify(b), unknown("no confirmed physical SAVE evidence"))
        self.assertEqual(classify(Board(reads=())), unknown("unstable or incomplete bus"))
        self.assertEqual(classify(Board(reads=((0, 255),))), unknown("unstable or incomplete bus"))

    def test_explicit_absence_only(self):
        want = Detection("absent", 0, "verified-board-revision", "profile-confirmed",
                         "explicit no chip")
        for samples in (None, ((0, 0),), ((255, 255),), ((0x73, 0x73),)):
            self.assertEqual(classify(replace(EXACT, reads=samples)), want)
        for changes in ({"profile_source": "NOR-ID"}, {"profile_matches": 0},
                        {"revision_matched": False}, {"profile_session": 0},
                        {"session": 2}, {"declaration": "unknown"}):
            self.assertEqual(classify(replace(EXACT, **changes)).kind, "unknown")
            self.assertIsNone(classify(replace(EXACT, **changes)).size)
        for changes in ({"profile_matches": 2}, {"profile_conflict": True}):
            self.assertEqual(classify(replace(EXACT, **changes)),
                             unknown("conflicting board profile"))
        self.assertEqual(classify(replace(EXACT, contacts_ok=False)),
                         unknown("unstable or incomplete bus"))
        self.assertEqual(classify(replace(EXACT, reads=((255, 0),))),
                         unknown("unstable or incomplete bus"))

    def test_present_chip_with_empty_data_and_conflicting_profile(self):
        for g in GAMES:
            proof = Proof(g.kind, g.size)
            for fill in (0, 255):
                b = Board(reads=((fill, fill),)*128, present=proof)
                self.assertEqual(classify(b), Detection(g.kind, g.size,
                    "verified-protocol", "test-confirmed", "present"))
                self.assertEqual(classify(replace(EXACT, reads=b.reads, present=proof)),
                                 unknown("absence contradicts verified presence"))
                for stale in (replace(proof, session=0), replace(proof, verified=False),
                              replace(proof, size=0)):
                    self.assertEqual(classify(replace(b, present=stale)).kind, "unknown")
        self.assertEqual(classify(Board(present=Proof("unknown", 0))).kind, "unknown")

    def test_game_none_independent_of_chip(self):
        boards = (Board(), EXACT, Board(reads=((255, 255),)),
                  Board(present=Proof("sram", 32*K)),
                  Board(present=Proof("flash", 64*K)),
                  Board(present=Proof("eeprom", 512)))
        for b in boards:
            self.assertEqual(plan(NONE, b, Nor(), EMPTY),
                             Plan("review ROM-only", "skip", "no prior SAVE"))
            # Classification of the physical chip is unaffected by a ROM.
            prior = classify(b)
            for g in (Game("unknown", 0), Game("conflict", 0),
                      replace(NONE, source="marker"), replace(NONE, size=1),
                      replace(NONE, valid=False), replace(NONE, certain=False),
                      replace(NONE, rtc=True), Game("eeprom", 0)):
                self.assertEqual(plan(g, b, Nor(), EMPTY),
                                 Plan("block unknown game", "unknown", "no prior SAVE"))
                self.assertEqual(classify(b), prior)
            for g in GAMES:
                p = plan(g, b, Nor(), EMPTY)
                want = {"unknown": "block unknown board",
                        "absent": "incompatible no chip"}.get(prior.kind, "review native compatibility")
                self.assertEqual(p, Plan(want, "required", "no prior SAVE"))

    def test_previous_batteryless_preserved_even_for_none(self):
        # A no-chip board can still hold previous saves inside NOR. The new
        # game's lack of SAVE cannot establish the previous storage location.
        receipt = Receipt("batteryless", OLD_NOR.identity, OLD_NOR.generation, 1, True)
        for b in (Board(), EXACT, Board(present=Proof("sram", 32*K))):
            self.assertEqual(plan(NONE, b, Nor(), Prior()), Plan(
                "hold prior data", "skip", "identify prior storage"))
            self.assertEqual(plan(NONE, b, Nor(), OLD_NOR), Plan(
                "hold prior data", "skip", "verify backup"))
            for bad in (replace(receipt, verified=False), replace(receipt, storage="parallel"),
                        replace(receipt, identity="new-rom"), replace(receipt, generation=0),
                        replace(receipt, session=0)):
                self.assertEqual(plan(NONE, b, Nor(), OLD_NOR, bad), Plan(
                    "hold prior data", "skip", "verify backup"))
            self.assertEqual(plan(NONE, b, Nor(), OLD_NOR, receipt), Plan(
                "review ROM-only", "skip", "backup verified"))
            for g in GAMES:
                self.assertEqual(plan(g, b, Nor(), OLD_NOR), Plan(
                    "hold prior data", "required", "verify backup"))
            self.assertEqual(plan(NONE, b, Nor(), replace(OLD_NOR, session=0), receipt),
                             Plan("hold prior data", "skip", "identify prior storage"))

    def test_prior_separate_save_receipt(self):
        for loc, g in product(("parallel", "eeprom"), (NONE, GAMES[0])):
            old = Prior(storage=loc, identified=True)
            old_receipt = Receipt(loc, old.identity, old.generation, 1, True)
            b = Board(present=Proof("sram", 32*K))
            self.assertEqual(plan(g, b, Nor(), old).action, "hold prior data")
            self.assertEqual(plan(g, b, Nor(), old, old_receipt).prior, "backup verified")
            self.assertEqual(plan(g, b, Nor(), old, replace(old_receipt, storage="batteryless")).action,
                             "hold prior data")
            self.assertEqual(plan(g, b, Nor(), replace(old, generation=2), old_receipt).action,
                             "hold prior data")

    def test_nor_and_contact_independent_vetoes(self):
        for b, g in product((EXACT, Board()), (NONE, GAMES[0])):
            for nor in (Nor(session=0), Nor(verified=False), Nor(limit=MAX_ROM+1),
                        Nor(limit=0), Nor(limit=-1)):
                self.assertEqual(plan(g, b, nor, EMPTY).action, "block NOR or contact")
            self.assertEqual(plan(g, replace(b, contacts_ok=False), Nor(), EMPTY).action,
                             "block NOR or contact")
        for b in (EXACT, Board(), Board(present=Proof("sram", 32*K))):
            for readings in ((), ((0, 255),)):
                self.assertEqual(plan(NONE, replace(b, reads=readings), Nor(), EMPTY).action,
                                 "block NOR or contact")
            self.assertEqual(plan(NONE, b, Nor(limit=MAX_ROM), EMPTY),
                             Plan("block 32 MiB quick window", "skip", "no prior SAVE"))
            self.assertEqual(plan(NONE, b, Nor(limit=MAX_ROM-128*K), EMPTY).action,
                             "review ROM-only")


if __name__ == "__main__":
    unittest.main(verbosity=2)
