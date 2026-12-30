# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05 #82. Executable routing contract, independent of firmware.

Run python3 tests/test_save_route_spec.py. No device or ROM access.
Inputs describe an already classified game and independently verified board.
The result selects a candidate protocol only. It never authorizes an erase:
backup, identity recheck and the firmware write gates are separate requirements.
An explicit Batteryless request can only reach a later review, never native
fallback. No adaptation, NOR layout or runtime is implemented here.
"""
from dataclasses import dataclass, replace
from itertools import product
import unittest

MAX = 32 << 20
FLASH = {0xbfd4: 65536, 0xc21c: 65536, 0x321b: 65536,
         0xc209: 131072, 0x6213: 131072}


@dataclass(frozen=True)
class Game:
    kind: str
    size: int
    source: str = "db-crc-length"
    certain: bool = True
    rtc: bool = False
    length: int = 1 << 20


@dataclass(frozen=True)
class Board:
    kind: str
    size: int
    chip: int = 0
    source: str = "verified"
    certain: bool = True
    limit: int = 16 << 20
    profile: bool = True
    stable: bool = True
    fresh: bool = True
    layout_verified: bool = False


@dataclass(frozen=True)
class Plan:
    result: str
    show_choice: bool = False
    save_steps: tuple = ()


def valid(kind, size):
    if kind == "sram":  # includes protocol-compatible FRAM
        return 256 <= size <= 65536 and size & (size - 1) == 0
    return (kind, size) in {("flash", 65536), ("flash", 131072),
                            ("eeprom", 512), ("eeprom", 8192)}


def route(game, board, mode="ordinary"):
    if mode == "back":
        return Plan("cancel")
    if mode not in ("ordinary", "batteryless"):
        return Plan("mode")
    if not (board.profile and board.stable and board.fresh and
            0 < game.length <= board.limit <= MAX):
        return Plan("nor")
    if game.rtc or not game.certain:
        return Plan("game")
    exact = game.source == "db-crc-length"
    if game.kind == "none":
        if not exact or game.size != 0:
            return Plan("game")
        return Plan("window" if board.limit == MAX else "rom-only")
    marker = game.source == "marker" and (game.kind == "flash" or
                                         (game.kind == "sram" and game.size == 32768))
    if not (exact or marker) or not valid(game.kind, game.size):
        return Plan("game")
    if board.source != "verified" or not board.certain or not valid(board.kind, board.size):
        return Plan("board")
    if board.kind == "flash":
        if FLASH.get(board.chip) != board.size:
            return Plan("chip")
    elif board.chip != 0:
        return Plan("chip")
    if board.kind == "eeprom" and board.limit == MAX:
        return Plan("window")
    if game.size > board.size:
        return Plan("capacity")
    if mode == "batteryless":
        if board.kind != "sram" or game.kind != "sram" or not board.layout_verified:
            return Plan("batteryless-blocked", True)
        return Plan("batteryless-review", True)
    if game.kind != board.kind or (game.kind != "sram" and game.size != board.size):
        return Plan("incompatible", True)
    return Plan("native", True, ((board.kind, board.size),))


GAMES = [Game("sram", 32768), Game("flash", 65536), Game("flash", 131072),
         Game("eeprom", 512), Game("eeprom", 8192)]
BOARDS = [Board("sram", 32768), Board("sram", 65536), Board("flash", 65536, 0xbfd4),
          Board("flash", 131072, 0x6213), Board("eeprom", 512), Board("eeprom", 8192),
          Board("unknown", 0, source="hint"), Board("absent", 0)]
NONE = Game("none", 0)


class Routes(unittest.TestCase):
    def test_native_matrix(self):
        # Explicit expected board columns, independent of route().
        for g, columns in zip(GAMES, [{0, 1}, {2}, {3}, {4}, {5}]):
            for index, b in enumerate(BOARDS):
                with self.subTest(game=g, board=b):
                    p = route(g, b)
                    self.assertEqual(p.result == "native", index in columns)
                    self.assertEqual(p.save_steps, ((b.kind, b.size),) if index in columns else ())
                    self.assertEqual(p, route(g, b, "ordinary"))

    def test_none_and_ambiguity(self):
        for b, mode in product(BOARDS, ("ordinary", "batteryless")):
            self.assertEqual(route(NONE, b, mode), Plan("rom-only"))
            for g in (Game("unknown", 0), Game("conflict", 0), Game("none", 1),
                      replace(NONE, source="marker"), replace(NONE, certain=False),
                      Game("eeprom", 0), Game("eeprom", 512, "marker"),
                      Game("sram", 32767), Game("flash", 131073),
                      Game("batteryless", 0), Game("sram", 32768, "conflicting-markers")):
                self.assertEqual(route(g, b, mode), Plan("game"))

    def test_provenance(self):
        for g, b in zip(GAMES, (BOARDS[i] for i in (0, 2, 3, 4, 5))):
            self.assertEqual(route(replace(g, source="marker"), b).result,
                             "game" if g.kind == "eeprom" else "native")
            for source in ("hint", "user-mode", "game-marker", "passive-read"):
                self.assertEqual(route(g, replace(b, source=source)), Plan("board"))
            self.assertEqual(route(g, replace(b, certain=False)), Plan("board"))
            self.assertEqual(route(g, replace(b, chip=0xffff)), Plan("chip"))
        for chip, size in FLASH.items():
            b = Board("flash", size, chip)
            self.assertEqual(route(Game("flash", size), b).result, "native")
            self.assertEqual(route(Game("flash", size), replace(b, size=196608-size)), Plan("chip"))

    def test_global_vetoes(self):
        for g, b, mode in product(GAMES+[NONE], BOARDS, ("ordinary", "batteryless")):
            self.assertEqual(route(replace(g, rtc=True), b, mode), Plan("game"))
            self.assertEqual(route(replace(g, certain=False), b, mode), Plan("game"))
            self.assertEqual(route(g, b, "back"), Plan("cancel"))
            self.assertEqual(route(g, b, "auto-battery"), Plan("mode"))
            for key in ("fresh", "stable", "profile"):
                self.assertEqual(route(g, replace(b, **{key: False}), mode), Plan("nor"))
            for size in (-1, 0, b.limit+1, 2**32+1):
                self.assertEqual(route(replace(g, length=size), b, mode), Plan("nor"))
            self.assertEqual(route(g, replace(b, limit=MAX+1), mode), Plan("nor"))

    def test_window(self):
        for i in (4, 5):
            b = replace(BOARDS[i], limit=MAX)
            self.assertEqual(route(GAMES[i-1], b), Plan("window"))
            self.assertEqual(route(NONE, b), Plan("window"))
        self.assertEqual(route(replace(GAMES[0], length=MAX),
                               replace(BOARDS[0], limit=MAX)).result, "native")

    def test_user_mode_never_supplies_evidence(self):
        for g, b in product(GAMES, BOARDS):
            self.assertFalse(route(g, b, "batteryless").save_steps)
            self.assertNotEqual(route(g, b, "batteryless").result, "batteryless-review")
            ready = replace(b, layout_verified=True)
            p = route(g, ready, "batteryless")
            self.assertEqual(p.result == "batteryless-review",
                             g == GAMES[0] and b in BOARDS[:2])
            self.assertFalse(p.save_steps)
            self.assertEqual(route(g, ready), route(g, b))


if __name__ == "__main__":
    unittest.main(verbosity=2)
