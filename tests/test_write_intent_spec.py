# SPDX-License-Identifier: GPL-3.0-or-later
"""#272: executable QuickWrite specification only. No firmware or bus calls."""
import unittest
from enum import Enum, auto
from itertools import product


class Intent(Enum):
    BACKUP = auto()
    DISCARD = auto()


class FileChoice:
    """One highlighted file in one insertion session. Recreate on selection change."""

    def __init__(self):
        self.armed = False
        self.done = False

    def sample(self, *keys):
        held = frozenset(keys)
        if self.done:
            return None
        if held & {"B", "START", "removed", "error"}:
            self.done = True
        elif not held:
            self.armed = True
        elif self.armed and held in ({"A"}, {"L", "A"}):
            self.done = True
            return Intent.DISCARD if "L" in held else Intent.BACKUP
        elif held != {"L"}:
            self.armed = False
        return None


def decision(intent, *, current, supported, verified_rom, verified_save_or_absence):
    """Expected plan outcome. Never used to authorize a real operation."""
    if not current or not supported:
        return "stop"
    if intent is Intent.DISCARD:
        return "direct"
    if intent is Intent.BACKUP and verified_rom and verified_save_or_absence:
        return "after_backup"
    return "stop"


class Contract(unittest.TestCase):
    def choose(self, *samples):
        picker = FileChoice()
        return [picker.sample(*keys) for keys in samples]

    def test_fresh_keys_only(self):
        for old in (("A",), ("L",), ("A", "L")):
            with self.subTest(old=old):
                self.assertEqual(self.choose(old, ("A", "L"), (), ("A",)),
                                 [None, None, None, Intent.BACKUP])
        self.assertEqual(self.choose((), ("L",), ("L", "A")), [None, None, Intent.DISCARD])
        self.assertEqual(self.choose((), ("A", "L")), [None, Intent.DISCARD])
        self.assertEqual(self.choose((), ("A",), ("L", "A"), (), ("A",)),
                         [None, Intent.BACKUP, None, None, None])

    def test_cancel_and_navigation(self):
        for key in ("B", "START", "removed", "error"):
            self.assertEqual(self.choose((), (key, "A", "L"), (), ("A",)), [None] * 4)
        for key in ("UP", "DOWN", "RIGHT", "LEFT", "SELECT", "R", "X", "Y"):
            self.assertEqual(self.choose((), (key, "A", "L"), ("L", "A"), (), ("A",)),
                             [None, None, None, None, Intent.BACKUP])

    def test_matrix(self):
        for intent, current, supported, rom, save in product(
                (None, Intent.BACKUP, Intent.DISCARD), *([(False, True)] * 4)):
            with self.subTest(intent=intent, current=current, supported=supported, rom=rom, save=save):
                result = decision(intent, current=current, supported=supported,
                                  verified_rom=rom, verified_save_or_absence=save)
                self.assertEqual(result == "direct", current and supported and intent is Intent.DISCARD)
                self.assertEqual(result == "after_backup",
                                 current and supported and intent is Intent.BACKUP and rom and save)
                self.assertIn(result, ("stop", "direct", "after_backup"))


if __name__ == "__main__":
    unittest.main()
