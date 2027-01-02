# SPDX-License-Identifier: GPL-3.0-or-later
"""#264 / #125 — advisory fit RFC for two DS stations, pure HOST model.

Run python3 -B tests/test_passport_fit.py. No files, ROM, SD, device access
or commands. Independent of unmerged #262/#263 implementation; an already
decoded historical snapshot is an input, never current diagnostic evidence.
No cartridge ID registry; scope is a volatile station/insertion/selection
context only, not a serial number or evidence of physical identity.

Results are recommendations WITH reasons, not firmware Fit::Compatible,
diagnostic PASS, backup verification, active protocol selection or admission.
A current observation must be provided separately; even a matching one does
not authorize write. #82 and current 606 NOR-window restrictions inform the
conservative advisory. SRAM means parallel protocol (not battery detection).
Batteryless layout is an independent current estimate, not a patch planner
or proof of a safe runtime. No silent adaptation, mode fallback or cleanup;
no space reserved for the temporary passport in an ordinary ROM window.
"""
from dataclasses import dataclass, fields, replace
from enum import Enum
import unittest


MIB = 1 << 20
MAX = 32 * MIB
MIN_ROM = 0xc0


class Fit(Enum):
    SHAPE = "shape-match"
    MISMATCH = "mismatch"
    UNKNOWN = "unknown"
    NOT_REQUIRED = "not-required"


class Advice(Enum):
    CANDIDATE = "candidate-only"
    DIFFERENT_CART = "different-cart-or-game"
    RECHECK = "recheck"
    BATTERYLESS_REVIEW = "batteryless-review"
    CANCELLED = "cancelled"


@dataclass(frozen=True)
class Scope:
    station: str
    insertion: int
    selection: int


@dataclass(frozen=True)
class Game:
    length: int
    kind: str
    size: int
    source: str = "db-crc-length"
    certain: bool = True
    rtc: bool = False


@dataclass(frozen=True)
class Board:
    profile: int
    physical: int
    window: int
    erase: int
    nor_outcome: str
    nor_covered: int
    kind: str
    size: int
    source: str
    save_outcome: str
    save_covered: int


@dataclass(frozen=True)
class Observation:
    scope: Scope
    board: Board
    stable: bool = True


@dataclass(frozen=True)
class LayoutEstimate:
    # Supplied by a different planner for this specific source selection.
    scope: Scope
    game: Game
    profile: int
    prepared: int
    end: int
    independent_slots: bool
    gba_access: bool


@dataclass(frozen=True)
class Evaluation:
    advice: Advice
    source: str
    mode: str
    rom: Fit
    save: Fit
    reasons: tuple
    required_next: tuple = ("current-profile-and-diagnostics",
                            "current-rom-and-explicit-consent",
                            "protect-old-rom-save-including-batteryless",
                            "normal-firmware-write-gates")


def integer(n, lo, hi):
    return type(n) is int and lo <= n <= hi


def power_two(n):
    return n > 0 and n & (n - 1) == 0


def size_ok(kind, size):
    if not integer(size, 1, 131072):
        return False
    if kind == "sram":
        return 256 <= size <= 65536 and power_two(size)
    if kind == "flash":
        return size in (65536, 131072)
    return kind == "eeprom" and size in (512, 8192)


def geometry_ok(b):
    # Deliberately the uniform-sector subset of current 606 canTestNor.
    return (integer(b.profile, 1, 0xffffffff)
            and integer(b.physical, 1, MAX)
            and integer(b.window, 1, b.physical)
            and integer(b.erase, 4096, 512 << 10)
            and power_two(b.erase)
            and b.physical % b.erase == 0 and b.window % b.erase == 0)


def game_save_ok(g):
    if g.certain is not True:
        return False
    if g.kind == "none":
        return g.source == "db-crc-length" and integer(g.size, 0, 0)
    marker = g.source == "marker" and (g.kind == "flash"
                                       or (g.kind == "sram" and g.size == 32768))
    return (g.source == "db-crc-length" or marker) and size_ok(g.kind, g.size)


def board_save_ok(b):
    # Historical TEST+coverage is evidence of reported shape only.
    if b.kind == "absent":
        return (integer(b.size, 0, 0) and b.source == "board"
                and b.save_outcome in ("unknown", "skipped")
                and integer(b.save_covered, 0, 0))
    return (b.source == "test" and b.save_outcome == "passed"
            and size_ok(b.kind, b.size)
            and integer(b.save_covered, b.size, b.size))


def compare_facts(old, current):
    # Incompleteness is also a change: do not silently trust stale historical
    # profile/geometry/SAVE or promote an old PASS after a failed fresh check.
    names = ("profile", "physical", "window", "erase", "kind", "size",
             "source", "nor_outcome", "nor_covered", "save_outcome", "save_covered")
    return tuple("changed-" + name for name in names
                 if getattr(old, name) != getattr(current, name))


def recommend(scope, game, passport=None, current=None, mode="ordinary",
              manual_recheck=False, layout=None):
    reasons = []
    recheck = False
    hard = False
    if mode == "back":
        return Evaluation(Advice.CANCELLED, "none", mode, Fit.UNKNOWN,
                          Fit.UNKNOWN, ("cancelled",))
    if mode not in ("ordinary", "batteryless"):
        return Evaluation(Advice.RECHECK, "none", mode, Fit.UNKNOWN,
                          Fit.UNKNOWN, ("mode-unknown",))

    # No lookup by token, profile, same ID, or contents of another station's SD.
    board = passport
    source = "historical" if passport is not None else "none"
    valid_current = (current is not None and current.scope == scope
                     and current.stable is True)
    if current is not None and not valid_current:
        reasons.append("current-stale-or-unstable")
        recheck = True
    if valid_current:
        board = current.board
        source = "current-observation"
        if passport is not None:
            changes = compare_facts(passport, board)
            if changes:
                reasons += list(changes)
                recheck = True
    if manual_recheck and not valid_current:
        reasons.append("manual-recheck-required")
        recheck = True
    if board is None:
        reasons.append("board-unknown")
        recheck = True
    # Report independent ROM and SAVE reasons, including combined failures.
    rom = Fit.UNKNOWN
    length_ok = integer(game.length, MIN_ROM, MAX)
    if not length_ok:
        reasons.append("rom-length-invalid")
        rom = Fit.MISMATCH
        hard = True
    geo = board is not None and geometry_ok(board)
    if not geo:
        reasons.append("geometry-unknown-or-invalid")
        recheck = True
    else:
        if length_ok:
            if game.length > board.window:  # entire window, no 256 B deduction
                reasons.append("rom-too-large")
                rom = Fit.MISMATCH
                hard = True
            elif board.nor_outcome != "passed" or not integer(
                    board.nor_covered, board.window, board.window):
                reasons.append("nor-coverage-incomplete")
                recheck = True
            else:
                rom = Fit.SHAPE

    if game.rtc is not False:
        # No evidence of supported RTC path in the current build.
        reasons.append("rtc-unsupported")
        hard = True
    game_ok = game_save_ok(game)
    save = Fit.UNKNOWN
    if not game_ok:
        reasons.append("game-save-unknown-or-conflict")
        recheck = True
    elif game.kind == "none":
        save = Fit.NOT_REQUIRED
        if board is not None and not board_save_ok(board):
            # New game needs no SAVE. Old data/physical memory is a separate
            # uncertainty; never turn Unknown into confirmed Absent.
            reasons.append("old-save-unknown")
            recheck = True
    elif board is None or not board_save_ok(board):
        reasons.append("board-save-unknown-or-incomplete")
        recheck = True
    elif board.kind == "absent":
        reasons.append("save-absent")
        save = Fit.MISMATCH
        hard = True
    else:
        bad_protocol = game.kind != board.kind
        bad_size = (game.size > board.size or
                    (not bad_protocol and game.kind != "sram" and game.size != board.size))
        if bad_protocol:
            reasons.append("save-protocol")
        if bad_size:
            reasons.append("save-size")
        if bad_protocol or bad_size:
            save = Fit.MISMATCH
            hard = True
        else:
            save = Fit.SHAPE

    # Physical capacity, not a reduced ROM window nor selected game length,
    # determines the current 32 MiB EEPROM mapping restriction.
    if board is not None and board.physical == MAX:
        if board.kind == "eeprom" or (game_ok and game.kind == "eeprom"):
            reasons.append("eeprom-window-overlap")
            hard = True
        elif board.kind not in ("sram", "flash") or not board_save_ok(board):
            reasons.append("32m-window-not-established")
            recheck = True
        if game_ok and game.kind == "none":
            # 606 Quick None at a physical 32 MiB remains blocked; manual
            # route conditions must be assessed separately, not inferred.
            reasons.append("32m-rom-only-review")
            recheck = True

    if mode == "batteryless":
        if not game_ok or game.kind != "sram":
            reasons.append("batteryless-requires-native-sram-game")
            hard = True
        if board is None or not board_save_ok(board) or board.kind != "sram":
            reasons.append("batteryless-requires-sram-board")
            recheck = True
            if board is not None and board_save_ok(board) and board.kind != "sram":
                hard = True
        # An old passport or prior source selection cannot supply layout.
        if (not valid_current or layout is None or layout.scope != scope
                or layout.game != game or not geo or layout.profile != board.profile):
            reasons.append("batteryless-layout-new-review")
            recheck = True
        else:
            if layout.independent_slots is not True or layout.gba_access is not True:
                reasons.append("batteryless-layout-unproven")
                recheck = True
            if not (integer(layout.prepared, game.length, MAX)
                    and integer(layout.end, layout.prepared+1, MAX)):
                reasons.append("batteryless-layout-invalid")
                recheck = True
            elif layout.end > board.window:
                reasons.append("batteryless-no-room")
                hard = True

    # Fresh mismatch/stale request dominates a cached recommendation, even
    # when new shape fits. The per-axis reasons remain visible to the operator.
    if any(x.startswith("changed-") or x in ("current-stale-or-unstable",
                                            "manual-recheck-required") for x in reasons):
        advice = Advice.RECHECK
    elif hard:
        advice = Advice.DIFFERENT_CART
    elif recheck:
        advice = Advice.RECHECK
    elif mode == "batteryless":
        advice = Advice.BATTERYLESS_REVIEW
    else:
        advice = Advice.CANDIDATE
    return Evaluation(advice, source, mode, rom, save, tuple(reasons))


SCOPE = Scope("DS-B", 1, 1)
OTHER = Scope("DS-A", 1, 1)
BASE = Board(1, 16 * MIB, 16 * MIB, 64 << 10, "passed", 16 * MIB,
             "sram", 32768, "test", "passed", 32768)
GAME = Game(MIB, "sram", 32768)
NONE = Game(MIB, "none", 0)


def board(kind, size, **kwargs):
    if kind == "unknown":
        b = replace(BASE, kind=kind, size=0, source="unknown",
                    save_outcome="unknown", save_covered=0)
    elif kind == "absent":
        b = replace(BASE, kind=kind, size=0, source="board",
                    save_outcome="skipped", save_covered=0)
    else:
        b = replace(BASE, kind=kind, size=size, save_covered=size)
    return replace(b, **kwargs)


def observe(b=BASE, scope=SCOPE, stable=True):
    return Observation(scope, b, stable)


def layout_for(game=GAME, scope=SCOPE, **kwargs):
    l = LayoutEstimate(scope, game, BASE.profile, game.length + 4096,
                       game.length + 2 * (64 << 10), True, True)
    return replace(l, **kwargs)


class PassportFitTests(unittest.TestCase):
    def test_native_size_protocol_matrix(self):
        games = [Game(MIB, k, n) for k, n in
                 (("sram", 256), ("sram", 32768), ("sram", 65536),
                  ("flash", 65536), ("flash", 131072), ("eeprom", 512),
                  ("eeprom", 8192))]
        boards = [board(k, n) for k, n in
                  (("sram", 256), ("sram", 32768), ("sram", 65536),
                   ("flash", 65536), ("flash", 131072), ("eeprom", 512),
                   ("eeprom", 8192), ("unknown", 0), ("absent", 0))]
        # Explicit positive columns independently given, no derivation from model.
        matches = ({0, 1, 2}, {1, 2}, {2}, {3}, {4}, {5}, {6})
        for g, accepted in zip(games, matches):
            for index, b in enumerate(boards):
                with self.subTest(game=g, board=b):
                    r = recommend(SCOPE, g, b)
                    self.assertEqual(r.rom, Fit.SHAPE)
                    expected = (Advice.CANDIDATE if index in accepted else
                                Advice.RECHECK if index == 7 else Advice.DIFFERENT_CART)
                    self.assertEqual(r.advice, expected)
                    self.assertEqual(r.source, "historical")
                    self.assertEqual(r.save, Fit.SHAPE if index in accepted else
                                     Fit.UNKNOWN if index == 7 else Fit.MISMATCH)
                    fresh = recommend(SCOPE, g, b, observe(b))
                    self.assertEqual(fresh, replace(r, source="current-observation"))

    def test_rom_window_and_no_reserved_passport_tail(self):
        for cap in (1 * MIB, 8 * MIB, 16 * MIB, MAX):
            for window in (cap, cap // 2):
                b = replace(BASE, physical=cap, window=window, nor_covered=window)
                for length, result in ((MIN_ROM-1, Advice.DIFFERENT_CART),
                                       (MIN_ROM, Advice.CANDIDATE),
                                       (window-256, Advice.CANDIDATE),
                                       (window-1, Advice.CANDIDATE),
                                       (window, Advice.CANDIDATE),
                                       (window+1, Advice.DIFFERENT_CART),
                                       (MAX+1, Advice.DIFFERENT_CART)):
                    with self.subTest(cap=cap, window=window, length=length):
                        r = recommend(SCOPE, replace(GAME, length=length), b)
                        self.assertEqual(r.advice, result)
                        self.assertEqual(r.rom, Fit.SHAPE if result == Advice.CANDIDATE
                                         else Fit.MISMATCH)
        # Exact ROM window is a shape match with or without a passport.
        g = replace(GAME, length=BASE.window)
        self.assertEqual(recommend(SCOPE, g, BASE).rom, Fit.SHAPE)
        self.assertEqual(recommend(SCOPE, g, current=observe()).rom, Fit.SHAPE)

    def test_none_unknown_markers_and_rtc(self):
        for b in (BASE, board("flash", 65536), board("eeprom", 512),
                  board("absent", 0), board("unknown", 0)):
            with self.subTest(board=b):
                r = recommend(SCOPE, NONE, b)
                self.assertEqual(r.save, Fit.NOT_REQUIRED)
                self.assertEqual(r.rom, Fit.SHAPE)
                self.assertEqual(r.advice, Advice.RECHECK if b.kind == "unknown"
                                 else Advice.CANDIDATE)
                self.assertEqual("old-save-unknown" in r.reasons, b.kind == "unknown")
                for g in (Game(MIB, "unknown", 0), Game(MIB, "conflict", 0),
                          replace(NONE, size=1), replace(NONE, source="marker"),
                          replace(NONE, certain=False), replace(NONE, size=False),
                          Game(MIB, "eeprom", 0), Game(MIB, "eeprom", 512, "marker"),
                          Game(MIB, "sram", 65536, "marker"),
                          Game(MIB, "sram", 32767), Game(MIB, "flash", 131073),
                          Game(MIB, "batteryless", 32768)):
                    a = recommend(SCOPE, g, b)
                    self.assertEqual(a.save, Fit.UNKNOWN)
                    self.assertEqual(a.advice, Advice.RECHECK)
                    self.assertIn("game-save-unknown-or-conflict", a.reasons)
                r = recommend(SCOPE, replace(NONE, rtc=True), b)
                self.assertEqual(r.advice, Advice.DIFFERENT_CART)
                self.assertIn("rtc-unsupported", r.reasons)
        self.assertEqual(recommend(SCOPE, replace(GAME, source="marker"), BASE).advice,
                         Advice.CANDIDATE)
        self.assertEqual(recommend(SCOPE, Game(MIB, "flash", 65536, "marker"),
                                   board("flash", 65536)).advice, Advice.CANDIDATE)

    def test_32m_mapping_uses_physical_not_window(self):
        for window in (8*MIB, 16*MIB, MAX):
            for kind, size in (("eeprom", 512), ("eeprom", 8192)):
                b = board(kind, size, physical=MAX, window=window, nor_covered=window)
                for g in (Game(MIB, kind, size), NONE, GAME):
                    with self.subTest(window=window, kind=kind, game=g):
                        r = recommend(SCOPE, g, b)
                        self.assertEqual(r.advice, Advice.DIFFERENT_CART)
                        self.assertIn("eeprom-window-overlap", r.reasons)
            for kind, size in (("unknown", 0), ("absent", 0)):
                b = board(kind, size, physical=MAX, window=window, nor_covered=window)
                r = recommend(SCOPE, NONE, b)
                self.assertEqual(r.advice, Advice.RECHECK)
                self.assertIn("32m-window-not-established", r.reasons)
                self.assertIn("32m-rom-only-review", r.reasons)
            for kind, size in (("sram", 32768), ("flash", 65536)):
                b = board(kind, size, physical=MAX, window=window, nor_covered=window)
                self.assertEqual(recommend(SCOPE, Game(window, kind, size), b).advice,
                                 Advice.CANDIDATE)
                r = recommend(SCOPE, NONE, b)
                self.assertEqual(r.advice, Advice.RECHECK)
                self.assertIn("32m-rom-only-review", r.reasons)
                weak = replace(b, source="hint", save_outcome="unknown", save_covered=0)
                self.assertIn("32m-window-not-established",
                              recommend(SCOPE, Game(MIB, kind, size), weak).reasons)
            b = replace(BASE, physical=MAX, window=window, nor_covered=window)
            self.assertIn("eeprom-window-overlap",
                          recommend(SCOPE, Game(MIB, "eeprom", 512), b).reasons)

    def test_invalid_geometry_and_incomplete_evidence(self):
        for b in (replace(BASE, profile=0), replace(BASE, physical=0),
                  replace(BASE, physical=64*MIB), replace(BASE, window=0),
                  replace(BASE, window=BASE.physical+1),
                  replace(BASE, window=BASE.physical+BASE.erase,
                          nor_covered=BASE.physical+BASE.erase),
                  replace(BASE, window=BASE.window-1, nor_covered=BASE.window-1),
                  replace(BASE, erase=256), replace(BASE, erase=1<<20),
                  replace(BASE, erase=12288),
                  replace(BASE, erase=2048),
                  replace(BASE, physical=BASE.physical+1),
                  replace(BASE, nor_covered=BASE.window-1),
                  replace(BASE, nor_covered=BASE.window+1),
                  replace(BASE, nor_outcome="failed"),
                  replace(BASE, nor_outcome="unknown")):
            with self.subTest(b=b):
                r = recommend(SCOPE, GAME, b)
                self.assertEqual(r.advice, Advice.RECHECK)
                self.assertEqual(r.rom, Fit.UNKNOWN)
        for b in (replace(BASE, source="hint"), replace(BASE, source="board"),
                  replace(BASE, save_outcome="failed"), replace(BASE, save_covered=32767),
                  replace(BASE, save_covered=32769), replace(BASE, size=0),
                  replace(BASE, kind="flash"), replace(BASE, size=32767),
                  replace(BASE, size=True)):
            with self.subTest(b=b):
                r = recommend(SCOPE, GAME, b)
                self.assertEqual(r.advice, Advice.RECHECK)
                self.assertEqual(r.save, Fit.UNKNOWN)

    def test_independent_combined_reasons(self):
        g = Game(BASE.window+1, "flash", 131072, rtc=True)
        r = recommend(SCOPE, g, BASE)
        self.assertEqual(r.advice, Advice.DIFFERENT_CART)
        self.assertEqual((r.rom, r.save), (Fit.MISMATCH, Fit.MISMATCH))
        self.assertEqual(set(r.reasons),
                         {"rom-too-large", "rtc-unsupported", "save-protocol", "save-size"})
        r = recommend(SCOPE, Game(BASE.window+1, "unknown", 0), BASE)
        self.assertEqual((r.rom, r.save), (Fit.MISMATCH, Fit.UNKNOWN))
        self.assertEqual(set(r.reasons), {"rom-too-large", "game-save-unknown-or-conflict"})

    def test_two_stations_and_fresh_disagreement(self):
        # Same historical contents on another station, including copied data,
        # have the same advisory, never a current observation.
        a = recommend(OTHER, GAME, BASE)
        b = recommend(SCOPE, GAME, replace(BASE))
        self.assertEqual(a, b)
        self.assertEqual(b.source, "historical")
        self.assertEqual(recommend(SCOPE, GAME).advice, Advice.RECHECK)
        for scope, stable in ((OTHER, True), (replace(SCOPE, insertion=2), True),
                              (replace(SCOPE, selection=2), True), (SCOPE, False)):
            r = recommend(SCOPE, GAME, BASE, observe(scope=scope, stable=stable))
            self.assertEqual(r.advice, Advice.RECHECK)
            self.assertEqual(r.source, "historical")
            self.assertIn("current-stale-or-unstable", r.reasons)
        # Recheck without new observations, even after an old successful pass.
        r = recommend(SCOPE, GAME, BASE, manual_recheck=True)
        self.assertEqual(r.advice, Advice.RECHECK)
        self.assertIn("manual-recheck-required", r.reasons)
        r = recommend(SCOPE, GAME, BASE, observe(), manual_recheck=True)
        self.assertEqual(r.advice, Advice.CANDIDATE)
        self.assertEqual(r.source, "current-observation")
        # Each salient observed field changes; retain current reasoning,
        # even if the other fields still match a former passport.
        changes = (("profile", 2), ("physical", 8*MIB), ("window", 8*MIB),
                   ("erase", 128<<10), ("kind", "flash"), ("size", 65536),
                   ("source", "hint"), ("nor_outcome", "failed"),
                   ("nor_covered", 0), ("save_outcome", "failed"), ("save_covered", 0))
        for name, value in changes:
            with self.subTest(name=name):
                changed = replace(BASE, **{name: value})
                r = recommend(SCOPE, GAME, BASE, observe(changed))
                self.assertEqual(r.advice, Advice.RECHECK)
                self.assertIn("changed-"+name, r.reasons)
                self.assertEqual(r.source, "current-observation")
        changed = replace(BASE, physical=8*MIB, window=8*MIB, nor_covered=8*MIB)
        r = recommend(SCOPE, replace(GAME, length=BASE.window), BASE, observe(changed))
        self.assertEqual(r.advice, Advice.RECHECK)
        self.assertEqual(r.rom, Fit.MISMATCH)
        self.assertIn("rom-too-large", r.reasons)
        # Current alone can assist selection when no passport exists, but
        # there is no cached state to be re-used on the next selection.
        self.assertEqual(recommend(SCOPE, GAME, current=observe()).advice, Advice.CANDIDATE)
        self.assertEqual(recommend(replace(SCOPE, selection=2), GAME,
                                   current=observe()).advice, Advice.RECHECK)

    def test_batteryless_explicit_only_no_fallback(self):
        r = recommend(SCOPE, GAME, BASE, mode="batteryless")
        self.assertEqual(r.advice, Advice.RECHECK)
        self.assertIn("batteryless-layout-new-review", r.reasons)
        self.assertEqual(r.mode, "batteryless")
        for l in (None, layout_for(scope=OTHER), layout_for(game=replace(GAME, length=MIB+1)),
                  layout_for(profile=2), layout_for(independent_slots=False),
                  layout_for(gba_access=False), layout_for(prepared=GAME.length-1),
                  layout_for(end=GAME.length), layout_for(end=MAX+1),
                  layout_for(scope=replace(SCOPE, selection=2))):
            with self.subTest(layout=l):
                r = recommend(SCOPE, GAME, BASE, observe(), "batteryless", layout=l)
                self.assertEqual(r.advice, Advice.RECHECK)
                self.assertEqual(r.mode, "batteryless")
        r = recommend(SCOPE, GAME, BASE, observe(), "batteryless",
                      layout=layout_for(end=BASE.window+1))
        self.assertEqual(r.advice, Advice.DIFFERENT_CART)
        self.assertIn("batteryless-no-room", r.reasons)
        for g, b in ((NONE, BASE), (GAME, board("flash", 65536)),
                     (Game(MIB, "eeprom", 512), board("eeprom", 512)),
                     (Game(MIB, "flash", 65536), board("flash", 65536))):
            r = recommend(SCOPE, g, b, observe(b), "batteryless", layout=layout_for(game=g))
            self.assertEqual(r.advice, Advice.DIFFERENT_CART)
            self.assertEqual(r.mode, "batteryless")
        for end in (GAME.length+2*(64<<10), BASE.window):
            r = recommend(SCOPE, GAME, BASE, observe(), "batteryless", layout=layout_for(end=end))
            self.assertEqual(r.advice, Advice.BATTERYLESS_REVIEW)
            self.assertEqual(r.mode, "batteryless")
        self.assertEqual(recommend(SCOPE, GAME, BASE, mode="back").advice, Advice.CANCELLED)
        self.assertEqual(recommend(SCOPE, GAME, BASE, mode="automatic").advice, Advice.RECHECK)

    def test_no_authority_or_state_mutation_in_any_result(self):
        # No result even on ideal histories/current observations is a write,
        # backup, diagnostic or freshness permission. The API returns only a
        # recommendation with invariant prerequisites; no side effects.
        before = BASE, GAME, SCOPE
        for g in (GAME, NONE, Game(MIB, "unknown", 0), replace(GAME, rtc=True)):
            for b in (BASE, None, board("unknown", 0), board("absent", 0)):
                for mode in ("ordinary", "batteryless", "back", "automatic"):
                    r = recommend(SCOPE, g, b, mode=mode)
                    self.assertEqual(r.required_next,
                                     ("current-profile-and-diagnostics",
                                      "current-rom-and-explicit-consent",
                                      "protect-old-rom-save-including-batteryless",
                                      "normal-firmware-write-gates"))
                    self.assertEqual({f.name for f in fields(r)},
                                     {"advice", "source", "mode", "rom", "save",
                                      "reasons", "required_next"})
                    self.assertEqual(r, recommend(SCOPE, g, b, mode=mode))
        self.assertEqual(before, (BASE, GAME, SCOPE))
        self.assertNotIn("ready", {x.value for x in Advice})
        self.assertNotIn("pass", {x.value for x in Fit})


if __name__ == "__main__":
    unittest.main(verbosity=2)
