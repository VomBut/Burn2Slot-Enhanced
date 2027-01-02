# SPDX-License-Identifier: GPL-3.0-or-later
"""#262 / #125: two-station passport lifecycle, executable HOST RFC only.

Run: python3 -B tests/test_passport_lifecycle.py
Tiny synthetic NOR, not a wire format (#263), real geometry or driver. No ROM,
SAVE, SD or device I/O. Only historical hints survive transport/reboot. Current
admission, old-data protection and consent are independent inputs from future
integration; no passport grants them. A matching profile is not board identity.

Assume stable read mode after recovery and correct mapping for complete
commands. Interrupted erase/program may change ANY subset of targeted bits
in their normal direction. In particular, a partial erase can undo a revoke
bit without touching an old committed record. Thus even a byte-perfect
historical record is NOT durable "ready". The model explicitly demonstrates
this counterexample: physical publication/deletion remains blocked until a
profile-specific design proves the stronger no-resurrection requirement.
"""
from dataclasses import dataclass, replace
import unittest

# Deliberately scaled-down, opaque fixture; neither offsets nor bytes specify
# the proposed format, a chip command, actual sector size or GBA header.
SECTOR = 16
SIZE = 2 * SECTOR
BODY = 4
COMMIT = 4
REVOKE = 5
SPAN = 6
FF = 0xff
ERASED = bytes([FF]) * SIZE
OLD_GAME = bytes(range(32))
SHORT_GAME = b"\x31\xf7\x97\x04\xa6\x55\x39"


def record(tag):
    # Exact fixture matching stands in for #263's future integrity decoder.
    return bytes((0x61, tag, tag ^ FF, 0x35, 0, FF))


def historical(raw):
    for tag in (0x12, 0x34):
        if raw[:SPAN] == record(tag):
            return tag
    return None


@dataclass(frozen=True)
class Step:
    label: str
    kind: str
    offset: int = 0
    data: bytes = b""


class Nor:
    def __init__(self, initial=OLD_GAME):
        if len(initial) != SIZE:
            raise ValueError("fixture size")
        self.raw = bytearray(initial)
        self.commands = []

    def perform(self, step, masks=None):
        """Apply a complete command or selected changed bits of one command."""
        start = step.offset
        stop = start + len(step.data)
        if not (0 <= start <= stop <= SIZE):
            raise ValueError("range")
        if step.kind == "verify":
            return self.raw[start:stop] == step.data
        if step.kind == "finish":
            return True
        if step.kind not in ("erase", "program"):
            raise ValueError("kind")
        if step.kind == "erase" and (start % SECTOR or
                step.data != bytes([FF]) * SECTOR):
            raise ValueError("sector")
        if masks is None:
            masks = bytes([FF]) * len(step.data)
        if len(masks) != len(step.data):
            raise ValueError("mask")
        self.commands.append(step.label)
        for i, (wanted, mask) in enumerate(zip(step.data, masks), start):
            before = self.raw[i]
            # Physical abstraction: program only clears bits; erase sets bits.
            after = before & wanted if step.kind == "program" else FF
            self.raw[i] = before ^ ((before ^ after) & mask)
        return True


@dataclass(frozen=True)
class Evidence:
    # Station + insertion/attempt epoch and target; not a cartridge serial.
    scope: tuple
    action: str
    target: object
    backup: str
    backup_verified: bool = True
    old_data_safe: bool = True
    consent: bool = True
    current_profile: bool = True
    current_diagnostics: bool = True
    current_source: bool = True


class Station:
    def __init__(self, name, sd=None):
        self.name = name
        # Represents available backup files, not an ID/passport registry.
        self.sd = set() if sd is None else sd
        self.epoch = 0
        self.nor = None
        self.steps = []
        self.outcome = None
        self.poll_reads = 0
        self.action = None

    @property
    def scope(self):
        return self.name, self.epoch

    def insert(self, nor):
        self.nor = nor
        self._end_attempt()

    def _end_attempt(self, outcome=None):
        self.epoch += 1
        self.steps = []
        self.action = None
        self.outcome = outcome

    def cut_power(self):
        # Keep only the NOR bytes and this station's own SD; volatile state lost.
        self._end_attempt()

    def observe(self):
        if self.steps:
            return "busy", None
        if self.nor is None:
            return "absent", None
        self.poll_reads += 1
        tag = historical(self.nor.raw)
        return ("historical", tag) if tag is not None else ("absent", None)

    def admitted(self, proof, action, target):
        return (self.nor is not None and not self.steps and proof is not None
                and proof.scope == self.scope and proof.action == action
                and proof.target == target and proof.backup in self.sd
                and proof.backup_verified and proof.old_data_safe and proof.consent
                and proof.current_profile and proof.current_diagnostics
                and proof.current_source)

    def start(self, action, target, proof=None):
        if action == "prepare":
            if target not in (0x12, 0x34):
                return False
            expected = record(target) + ERASED[SPAN:]
            sectors = SIZE // SECTOR
        elif action == "write":
            if not isinstance(target, bytes) or not 0 < len(target) <= SIZE:
                return False
            # Do not perform a generic "delete passport" after writing a game.
            sectors = (len(target) + SECTOR - 1) // SECTOR
            expected = target + ERASED[len(target):sectors * SECTOR]
        else:
            return False
        if not self.admitted(proof, action, target):
            return False
        self.outcome = None
        self.action = action
        steps = []
        if historical(self.nor.raw) is not None:
            steps += [Step("revoke", "program", REVOKE, b"\x00"),
                      Step("check-revoke", "verify", REVOKE, b"\x00")]
        for sector in range(sectors):
            steps.append(Step("erase-%d" % sector, "erase", sector * SECTOR,
                              ERASED[:SECTOR]))
        steps.append(Step("check-blank", "verify", 0, ERASED[:sectors * SECTOR]))
        if action == "prepare":
            # Publish only after checking body and erased commit/revoke fields.
            steps += [Step("body", "program", 0, expected[:BODY]),
                      Step("check-body", "verify", 0,
                           expected[:BODY] + ERASED[BODY:]),
                      Step("publish", "program", COMMIT, b"\x00")]
        else:
            steps.append(Step("game", "program", 0, target))
        steps += [Step("final-readback", "verify", 0, expected),
                  Step("finish", "finish")]
        self.steps = steps
        return True

    def advance(self, interrupted_mask=None):
        if not self.steps:
            raise ValueError("no active operation")
        step = self.steps[0]
        if interrupted_mask is not None:
            if step.kind not in ("program", "erase"):
                raise ValueError("not a command")
            self.nor.perform(step, interrupted_mask)
            self.cut_power()
            return
        if not self.nor.perform(step):
            self._end_attempt("failed")
            return
        self.steps.pop(0)
        if step.kind == "finish":
            self._end_attempt("prepared" if self.action == "prepare" else "written")

    def complete(self):
        while self.steps:
            self.advance()


def evidence(station, action, target):
    # Fixture builder, not a discovery mechanism. Each station has to obtain
    # its own verified old-data evidence; a station-A filename is not enough.
    backup = "backup-" + station.name
    station.sd.add(backup)
    return Evidence(station.scope, action, target, backup)


def setup(initial):
    card = Nor(initial)
    station = Station("A")
    station.insert(card)
    return station, card


def ready_image(tag=0x12):
    return record(tag) + ERASED[SPAN:]


class Lifecycle(unittest.TestCase):
    def test_two_stations_no_registry_or_transferred_permission(self):
        a, card = setup(OLD_GAME)
        pa = evidence(a, "prepare", 0x12)
        self.assertTrue(a.start("prepare", 0x12, pa))
        a.complete()
        self.assertEqual(a.outcome, "prepared")
        self.assertEqual(bytes(card.raw), ready_image())
        a.cut_power()
        a.insert(None)  # physical move with both stations powered down
        b = Station("B")
        b.insert(card)
        self.assertEqual(b.sd, set())
        self.assertEqual(a.observe(), ("absent", None))
        self.assertEqual(b.observe(), ("historical", 0x12))
        self.assertIsNone(b.outcome)
        before = list(card.commands)
        self.assertFalse(b.start("write", SHORT_GAME))
        self.assertFalse(b.start("write", SHORT_GAME, pa))
        # Even a well-formed current proof referencing A's unavailable copy is
        # insufficient. Neither setting "verified" nor the passport creates it.
        self.assertFalse(b.start("write", SHORT_GAME,
                                replace(pa, scope=b.scope, action="write",
                                        target=SHORT_GAME)))
        self.assertEqual(card.commands, before)
        # Positive control with independent, explicitly supplied current proof.
        pb = evidence(b, "write", SHORT_GAME)
        self.assertTrue(b.start("write", SHORT_GAME, pb))
        b.complete()
        self.assertEqual(b.outcome, "written")
        self.assertEqual(bytes(card.raw), SHORT_GAME + ERASED[len(SHORT_GAME):])
        self.assertEqual(b.observe(), ("absent", None))
        self.assertEqual(card.commands[len(before):], ["revoke", "erase-0", "game"])
        self.assertEqual(a.sd, {"backup-A"})

    def test_every_gate_and_stale_scope(self):
        for action, target in (("prepare", 0x34), ("write", SHORT_GAME)):
            for field in ("backup_verified", "old_data_safe", "consent",
                          "current_profile", "current_diagnostics", "current_source"):
                with self.subTest(action=action, missing=field):
                    a, card = setup(ready_image())
                    proof = evidence(a, action, target)
                    self.assertFalse(a.start(action, target, replace(proof, **{field: False})))
                    self.assertEqual(card.commands, [])
                    self.assertEqual(bytes(card.raw), ready_image())
            for change in ("reboot", "reinsert", "clone", "target", "backup", "purpose"):
                with self.subTest(action=action, change=change):
                    a, card = setup(ready_image())
                    proof = evidence(a, action, target)
                    if change == "reboot":
                        a.cut_power()
                    elif change == "reinsert":
                        a.insert(card)
                    elif change == "clone":
                        card = Nor(bytes(card.raw))
                        a.insert(card)
                    elif change == "target":
                        proof = replace(proof, target=0x12 if action == "prepare" else b"other")
                    elif change == "purpose":
                        proof = replace(proof, action="write" if action == "prepare" else "prepare")
                    else:
                        a.sd.clear()
                    self.assertEqual(a.observe(), ("historical", 0x12))
                    self.assertFalse(a.start(action, target, proof))
                    self.assertEqual(card.commands, [])
                    self.assertEqual(bytes(card.raw), ready_image())

    def test_all_transition_cuts_and_retry(self):
        # Cover boundaries before/after every abstract transition, including
        # final verification and the successful result before the next boot.
        for initial in (OLD_GAME, ready_image()):
            for action, target in (("prepare", 0x34), ("write", SHORT_GAME)):
                trial, _ = setup(initial)
                self.assertTrue(trial.start(action, target, evidence(trial, action, target)))
                labels = [step.label for step in trial.steps]
                count = len(labels)
                for boundary in range(count + 1):
                    with self.subTest(action=action, old=initial == ready_image(), boundary=boundary):
                        a, card = setup(initial)
                        proof = evidence(a, action, target)
                        self.assertTrue(a.start(action, target, proof))
                        for i in range(boundary):
                            reads, commands = a.poll_reads, list(card.commands)
                            self.assertEqual(a.observe(), ("busy", None))
                            self.assertEqual(a.poll_reads, reads)
                            self.assertFalse(a.start(action, target, proof))
                            self.assertEqual(card.commands, commands)
                            a.advance()
                        executed = labels[:boundary]
                        # Check actual bytes as well as the public status.
                        expected_tag = (0x12 if initial == ready_image()
                                        and "revoke" not in executed else None)
                        if action == "prepare" and "publish" in executed:
                            expected_tag = target
                        self.assertEqual(historical(card.raw), expected_tag)
                        self.assertEqual(a.outcome,
                                         ("prepared" if action == "prepare" else "written")
                                         if "finish" in executed else None)
                        a.cut_power()
                        self.assertIsNone(a.outcome)
                        before = list(card.commands)
                        self.assertFalse(a.start(action, target, proof))
                        self.assertEqual(card.commands, before)
                        # Transfer to B with independent SD; never a fresh pass.
                        b = Station("B")
                        b.insert(card)
                        self.assertIn(b.observe()[0], ("historical", "absent"))
                        self.assertFalse(b.start("write", SHORT_GAME, proof))
                        self.assertEqual(card.commands, before)
                        # Explicit fresh retry. No phantom grant or automatic restart.
                        self.assertTrue(a.start(action, target, evidence(a, action, target)))
                        a.complete()
                        expected = (ready_image(target) if action == "prepare" else
                                    target + ERASED[len(target):SECTOR] + initial[SECTOR:])
                        self.assertEqual(bytes(card.raw), expected)
                        self.assertEqual(a.outcome, "prepared" if action == "prepare" else "written")

    def test_partial_commands_and_readback_errors(self):
        # For each command: zero/all progress, every single changed bit and
        # all byte-prefix boundaries. Not exhaustive over arbitrary subsets.
        for initial in (OLD_GAME, ready_image()):
            for action, target in (("prepare", 0x34), ("write", SHORT_GAME)):
                reference, _ = setup(initial)
                self.assertTrue(reference.start(action, target, evidence(reference, action, target)))
                for index, step in enumerate(reference.steps):
                    if step.kind not in ("program", "erase"):
                        continue
                    n = len(step.data)
                    masks = {bytes(n), bytes([FF]) * n}
                    masks.update(bytes([FF]) * k + bytes(n-k) for k in range(n+1))
                    masks.update(bytes(i) + bytes([1 << bit]) + bytes(n-i-1)
                                 for i in range(n) for bit in range(8))
                    for mask in sorted(masks):
                        with self.subTest(action=action, old=initial == ready_image(),
                                          command=step.label, mask=mask.hex()):
                            a, card = setup(initial)
                            proof = evidence(a, action, target)
                            self.assertTrue(a.start(action, target, proof))
                            for _ in range(index):
                                a.advance()
                            a.advance(mask)
                            self.assertIsNone(a.outcome)
                            before = list(card.commands)
                            b = Station("B")
                            b.insert(card)
                            self.assertIn(b.observe()[0], ("historical", "absent"))
                            self.assertFalse(b.start(action, target))
                            self.assertFalse(b.start(action, target, proof))
                            self.assertEqual(card.commands, before)
                            # Before publication there cannot be a NEW valid
                            # snapshot (a partially erased OLD one may revive).
                            if action == "prepare" and step.label != "publish":
                                self.assertNotEqual(historical(card.raw), target)
                            if action == "prepare" and step.label == "publish":
                                self.assertEqual(historical(card.raw),
                                                 target if mask[0] == FF else None)
                            b.insert(None)
                            self.assertTrue(a.start(action, target, evidence(a, action, target)))
                            a.complete()
                            expected = (ready_image(target) if action == "prepare" else
                                        target + ERASED[len(target):SECTOR] + initial[SECTOR:])
                            self.assertEqual(bytes(card.raw), expected)
                            self.assertEqual(a.outcome,
                                             "prepared" if action == "prepare" else "written")
                for index, step in enumerate(reference.steps):
                    if step.kind != "verify":
                        continue
                    with self.subTest(action=action, old=initial == ready_image(), verify=step.label):
                        a, card = setup(initial)
                        self.assertTrue(a.start(action, target, evidence(a, action, target)))
                        for _ in range(index):
                            a.advance()
                        card.raw[step.offset] ^= 1  # injected readback mismatch
                        before = list(card.commands)
                        a.advance()
                        self.assertEqual(a.outcome, "failed")
                        self.assertEqual(a.steps, [])
                        self.assertEqual(card.commands, before)

    def test_partial_erase_can_resurrect_old_bytes_but_not_authority(self):
        for action, target in (("prepare", 0x34), ("write", SHORT_GAME)):
            with self.subTest(action=action):
                a, card = setup(ready_image())
                self.assertTrue(a.start(action, target, evidence(a, action, target)))
                a.advance()  # revoke (complete)
                self.assertIsNone(historical(card.raw))
                a.advance()  # verify revoke
                self.assertEqual(a.steps[0].label, "erase-0")
                # Allowed subset of 0->1 changes: only revoke byte becomes FF.
                a.advance(bytes(REVOKE) + b"\xff" + bytes(SECTOR-REVOKE-1))
                self.assertEqual(bytes(card.raw), ready_image())
                b = Station("B")
                b.insert(card)
                self.assertEqual(b.observe(), ("historical", 0x12))
                self.assertIsNone(b.outcome)
                before = list(card.commands)
                self.assertFalse(b.start("write", SHORT_GAME))
                self.assertEqual(card.commands, before)

    def test_game_prefix_collision_is_only_a_hint(self):
        a, card = setup(OLD_GAME)
        # Exact fixture bytes may be game data; format integrity cannot
        # establish provenance. Never erase it merely to remove a record.
        target = record(0x12) + b"\x6a\xab"
        self.assertTrue(a.start("write", target, evidence(a, "write", target)))
        a.complete()
        self.assertEqual(a.outcome, "written")
        self.assertEqual(a.observe(), ("historical", 0x12))
        before = bytes(card.raw), list(card.commands)
        a.cut_power()
        self.assertFalse(a.start("write", SHORT_GAME))
        self.assertFalse(a.start("delete-passport", target))
        self.assertEqual((bytes(card.raw), card.commands), before)

    def test_no_cleanup_over_game_and_no_reserved_tail(self):
        for size in (1, SPAN, SECTOR-1, SECTOR, SECTOR+1, SIZE):
            with self.subTest(size=size):
                a, card = setup(ready_image())
                target = bytes([0x93]) * size
                self.assertTrue(a.start("write", target, evidence(a, "write", target)))
                a.complete()
                self.assertEqual(bytes(card.raw), target + ERASED[size:])
                self.assertEqual(card.commands[-1], "game")
                self.assertEqual(a.observe(), ("absent", None))
                before = bytes(card.raw), list(card.commands)
                self.assertFalse(a.start("delete-passport", target))
                self.assertEqual((bytes(card.raw), card.commands), before)
        a, card = setup(OLD_GAME)
        self.assertTrue(a.start("write", SHORT_GAME, evidence(a, "write", SHORT_GAME)))
        a.complete()
        self.assertEqual(bytes(card.raw), SHORT_GAME + ERASED[len(SHORT_GAME):SECTOR]
                         + OLD_GAME[SECTOR:])
        self.assertEqual(card.commands, ["erase-0", "game"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
