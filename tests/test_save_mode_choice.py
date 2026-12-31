# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-09b (#134): standalone synthetic selection contract, not a writer.

Run python3 -B tests/test_save_mode_choice.py. No cartridge, ROM data,
battery probing, bus commands or write authorization. #88 supplies proven
common and per-mode route prerequisites; #81 supplies adaptation evidence;
#80 supplies a layout *candidate* for the already adapted SAVE shape.
These are externally established facts, not inferred from selection, and
must be tied to the exact current ROM, board, attempt and evidence revision.
Proof roles are separate: an ordinary candidate cannot impersonate layout.
No hardware PASS or assertion about #80's integration in firmware.

Ordinary is the default highlighted option, NOT a cached confirmation.
A fresh A chooses it; X chooses Batteryless only if its independent route
AND layout are candidates. Failure ends this dialog, with no fallback.
B wins over A/X. A+X is ambiguous. A neutral sample after opening is a
conservative HOST rule to prevent a held key from another screen choosing.
The caller owns fresh attempt/identity tokens, actual input sampling,
cancellation/errors, physical revalidation and the separate backup/write
gates. Exact None/0 skips ONLY this choice, never protection of old data.
"""
from dataclasses import dataclass, replace
from enum import Enum, IntFlag
from itertools import product
import unittest


KIB = 1024


class Kind(Enum):
    NONE = "none"
    SRAM = "sram"  # includes protocol-compatible FRAM
    FLASH = "flash"
    EEPROM = "eeprom"
    UNKNOWN = "unknown"
    CONFLICT = "conflict"


class Verdict(Enum):
    CANDIDATE = "candidate"
    UNKNOWN = "unknown"
    CONFLICT = "conflict"
    NO_SPACE = "no-space"
    UNSUPPORTED = "unsupported"


class Role(Enum):
    COMMON = "common"
    ORDINARY = "ordinary"
    BATTERY_ROUTE = "battery-route"
    LAYOUT = "layout"


class Phase(Enum):
    WAIT = "choose mode"
    ORDINARY = "ordinary selected"
    BATTERYLESS = "batteryless selected"
    SKIP = "exact none/zero: no mode choice"
    BLOCK = "blocked; new dialog/decision required"
    CANCEL = "cancelled"
    REVOKE = "stale or failed; choice revoked"


class Key(IntFlag):
    IDLE = 0
    A = 1
    X = 2
    B = 4


@dataclass(frozen=True)
class Binding:
    rom_digest: bytes
    board: str  # opaque independently observed identity, not just NOR ID
    attempt: int
    revision: int  # owner changes this when any evidence is refreshed


@dataclass(frozen=True)
class Requirement:
    binding: Binding
    kind: Kind
    size: int
    certain: bool
    exact: bool
    rtc: bool = False


@dataclass(frozen=True)
class Proof:
    binding: Binding
    verdict: Verdict
    role: Role


@dataclass(frozen=True)
class Context:
    binding: Binding
    requirement: Requirement
    common: Proof | None  # common fit/profile/freshness guards, #88
    ordinary: Proof | None  # proven ordinary route candidate
    battery_route: Proof | None  # verified SRAM/adaptation candidate
    layout: Proof | None  # independent #80 result, mapped to Verdict


@dataclass(frozen=True)
class State:
    snapshot: Context
    phase: Phase
    reason: str = ""
    armed: bool = False

    @property
    def choice(self):
        # Derived, not a separate mode flag that could survive refusal.
        if self.phase is Phase.ORDINARY:
            return "ordinary"
        if self.phase is Phase.BATTERYLESS:
            return "batteryless"
        return None

    @property
    def default(self):
        return "ordinary" if self.phase is Phase.WAIT else None


def binding_shape(b):
    return (type(b) is Binding and type(b.rom_digest) is bytes
            and len(b.rom_digest) == 32 and type(b.board) is str
            and bool(b.board) and type(b.attempt) is int and b.attempt > 0
            and type(b.revision) is int and b.revision > 0)


def context_shape(c):
    if type(c) is not Context or not binding_shape(c.binding):
        return False
    r = c.requirement
    if (type(r) is not Requirement or not binding_shape(r.binding)
            or type(r.kind) is not Kind or type(r.size) is not int
            or any(type(v) is not bool for v in (r.certain, r.exact, r.rtc))):
        return False
    return all(p is None or (type(p) is Proof and binding_shape(p.binding)
                             and type(p.verdict) is Verdict and type(p.role) is Role)
               for p in (c.common, c.ordinary, c.battery_route, c.layout))


def valid_requirement(r):
    if not r.certain or r.rtc:
        return False
    if r.kind is Kind.NONE:
        return r.exact and r.size == 0
    if r.kind is Kind.SRAM:
        return 256 <= r.size <= 64*KIB and r.size & (r.size-1) == 0
    return (r.kind, r.size) in {(Kind.FLASH, 64*KIB), (Kind.FLASH, 128*KIB),
                               (Kind.EEPROM, 512), (Kind.EEPROM, 8*KIB)}


def refusal(p, binding, role):
    prefix = role.value
    if p is None:
        return prefix + ":missing"
    if p.role is not role:
        return prefix + ":wrong-role"
    if p.binding != binding:
        return prefix + ":stale"
    if p.verdict is not Verdict.CANDIDATE:
        return prefix + ":" + p.verdict.value
    return ""


def begin(c):
    """Enter a new dialog, not an implied A; no calls beyond selection."""
    if not context_shape(c):
        return State(c, Phase.BLOCK, "malformed-context")
    if c.requirement.binding != c.binding or not valid_requirement(c.requirement):
        return State(c, Phase.BLOCK, "game-requirement")
    why = refusal(c.common, c.binding, Role.COMMON)
    if why:
        return State(c, Phase.BLOCK, why)
    if c.requirement.kind is Kind.NONE:
        return State(c, Phase.SKIP, "exact-none")
    return State(c, Phase.WAIT)


def step(state, current, keys=Key.IDLE, *, failed=False):
    """One sample in the same dialog. Refusals are terminal for selection.

    Even after an explicit choice or a None skip, B/error/stale evidence
    invalidate the selection. Returning to an old snapshot cannot resurrect
    it; the caller must start a new attempt/dialog. No state is approval for
    subsequent destructive actions.
    """
    if not context_shape(current) or current != state.snapshot:
        return State(current, Phase.REVOKE, "context-changed")
    if type(failed) is not bool or failed:
        return State(current, Phase.REVOKE, "failed")
    if type(keys) is not Key or int(keys) & ~7:
        return State(current, Phase.BLOCK, "invalid-input")
    if keys & Key.B:
        return State(current, Phase.CANCEL, "back")
    if state.phase is not Phase.WAIT:
        return state
    if keys == Key.IDLE:
        return replace(state, armed=True)
    if not state.armed:
        return state  # require release after screen entry
    if keys == (Key.A | Key.X):
        return State(current, Phase.BLOCK, "ambiguous-input")
    if keys == Key.A:
        why = refusal(current.ordinary, current.binding, Role.ORDINARY)
        return State(current, Phase.BLOCK, why) if why else State(current, Phase.ORDINARY)
    if keys == Key.X:
        why = refusal(current.battery_route, current.binding, Role.BATTERY_ROUTE)
        if not why:
            why = refusal(current.layout, current.binding, Role.LAYOUT)
        return State(current, Phase.BLOCK, why) if why else State(current, Phase.BATTERYLESS)
    return State(current, Phase.BLOCK, "invalid-input")


def fixture(kind=Kind.SRAM, size=32*KIB, *, exact=True):
    binding = Binding(bytes(range(32)), "synthetic-board-a", 1, 1)
    return Context(binding, Requirement(binding, kind, size, True, exact),
                   *(Proof(binding, Verdict.CANDIDATE, role) for role in Role))


def rebind(c, binding):
    # New independent evidence snapshot for deliberate fresh attempts.
    return Context(binding, replace(c.requirement, binding=binding),
                   *(replace(p, binding=binding) if p is not None else None
                     for p in (c.common, c.ordinary, c.battery_route, c.layout)))


def armed(c):
    return step(begin(c), c, Key.IDLE)


class ModeTests(unittest.TestCase):
    checked = 0

    def expect(self, state, phase, reason=None):
        self.assertIs(state.phase, phase)
        self.assertEqual(state.choice, {Phase.ORDINARY: "ordinary",
                                       Phase.BATTERYLESS: "batteryless"}.get(phase))
        self.assertEqual(state.default, "ordinary" if phase is Phase.WAIT else None)
        if reason is not None:
            self.assertEqual(state.reason, reason)
        type(self).checked += 1
        return state

    def test_default_and_button_matrix(self):
        c = fixture()
        self.expect(begin(c), Phase.WAIT)
        table = ((Key.IDLE, Phase.WAIT), (Key.A, Phase.ORDINARY),
                 (Key.X, Phase.BATTERYLESS), (Key.A|Key.X, Phase.BLOCK),
                 (Key.B, Phase.CANCEL), (Key.A|Key.B, Phase.CANCEL),
                 (Key.X|Key.B, Phase.CANCEL), (Key.A|Key.X|Key.B, Phase.CANCEL))
        for keys, expected in table:
            with self.subTest(keys=keys):
                self.expect(step(armed(c), c, keys), expected)
        self.expect(step(armed(c), c, Key.A|Key.X), Phase.BLOCK, "ambiguous-input")
        # Entering a screen with a held A/X cannot silently choose.
        for keys in (Key.A, Key.X, Key.A|Key.X):
            s = begin(c)
            for _ in range(3):
                s = self.expect(step(s, c, keys), Phase.WAIT)
                self.assertFalse(s.armed)
            s = self.expect(step(s, c, Key.IDLE), Phase.WAIT)
            self.assertTrue(s.armed)
            self.expect(step(s, c, Key.X), Phase.BATTERYLESS)
        for keys in (Key.B, Key.B|Key.A, Key.B|Key.X, Key.B|Key.A|Key.X):
            self.expect(step(begin(c), c, keys), Phase.CANCEL, "back")
        for keys in (1, True, None, Key(8), Key(15)):
            self.expect(step(armed(c), c, keys), Phase.BLOCK, "invalid-input")

    def test_exact_none_and_invalid_game_requirements(self):
        c = fixture(Kind.NONE, 0)
        # A layout or ordinary route is unnecessary for a precise None.
        c = replace(c, ordinary=None, battery_route=None, layout=None)
        self.expect(begin(c), Phase.SKIP, "exact-none")
        for keys in (Key.IDLE, Key.A, Key.X, Key.A|Key.X):
            self.expect(step(begin(c), c, keys), Phase.SKIP)
        self.expect(step(begin(c), c, Key.B), Phase.CANCEL)
        self.expect(step(begin(c), c, failed=True), Phase.REVOKE, "failed")
        for kind, size in ((Kind.SRAM, 256), (Kind.SRAM, 64*KIB),
                           (Kind.FLASH, 64*KIB), (Kind.FLASH, 128*KIB),
                           (Kind.EEPROM, 512), (Kind.EEPROM, 8*KIB)):
            # This is selection given upstream candidate evidence, not
            # physical compatibility of every kind with Batteryless.
            self.expect(begin(fixture(kind, size)), Phase.WAIT)
        for kind, size in ((Kind.UNKNOWN, 0), (Kind.UNKNOWN, 32*KIB),
                           (Kind.CONFLICT, 0), (Kind.CONFLICT, 32*KIB),
                           (Kind.NONE, 1), (Kind.NONE, -1), (Kind.SRAM, 0),
                           (Kind.SRAM, 257), (Kind.SRAM, 128*KIB),
                           (Kind.FLASH, 32*KIB), (Kind.EEPROM, 513)):
            bad = fixture(kind, size)
            self.expect(begin(bad), Phase.BLOCK, "game-requirement")
            self.expect(step(armed(bad), bad, Key.X), Phase.BLOCK)
        for bad in (replace(c, requirement=replace(c.requirement, exact=False)),
                    replace(c, requirement=replace(c.requirement, certain=False)),
                    replace(c, requirement=replace(c.requirement, rtc=True))):
            self.expect(begin(bad), Phase.BLOCK, "game-requirement")

    def test_common_guards_precede_none_or_any_choice(self):
        for kind, size in ((Kind.NONE, 0), (Kind.SRAM, 32*KIB)):
            c = fixture(kind, size)
            for verdict in (Verdict.UNKNOWN, Verdict.CONFLICT, Verdict.NO_SPACE,
                            Verdict.UNSUPPORTED):
                bad = replace(c, common=Proof(c.binding, verdict, Role.COMMON))
                s = self.expect(begin(bad), Phase.BLOCK, "common:"+verdict.value)
                for key in (Key.IDLE, Key.A, Key.X):
                    self.expect(step(s, bad, key), Phase.BLOCK)
            for proof, reason in ((None, "common:missing"),
                                  (Proof(replace(c.binding, attempt=2), Verdict.CANDIDATE, Role.COMMON),
                                   "common:stale")):
                self.expect(begin(replace(c, common=proof)), Phase.BLOCK, reason)

    def test_independent_mode_matrix_no_fallback(self):
        base = fixture()
        options = (Verdict.CANDIDATE, Verdict.UNKNOWN, Verdict.CONFLICT,
                   Verdict.NO_SPACE, Verdict.UNSUPPORTED, None)
        # Enumerate 216 independent combinations, two explicit buttons.
        # SELECTED means candidate only; X failure must not select A.
        for a, x, layout in product(options, repeat=3):
            def proof(v, role):
                return Proof(base.binding, v, role) if v is not None else None
            c = replace(base, ordinary=proof(a, Role.ORDINARY),
                        battery_route=proof(x, Role.BATTERY_ROUTE),
                        layout=proof(layout, Role.LAYOUT))
            with self.subTest(ordinary=a, battery_route=x, layout=layout):
                self.expect(step(armed(c), c, Key.IDLE), Phase.WAIT)
                astate = self.expect(step(armed(c), c, Key.A),
                                     Phase.ORDINARY if a is Verdict.CANDIDATE else Phase.BLOCK)
                xstate = self.expect(step(armed(c), c, Key.X),
                                     Phase.BATTERYLESS if x is Verdict.CANDIDATE
                                     and layout is Verdict.CANDIDATE else Phase.BLOCK)
                # Never choose the other mode after a decision/refusal in
                # the same dialog, including when its proof was valid.
                self.expect(step(xstate, c, Key.A), xstate.phase)
                self.expect(step(astate, c, Key.X), astate.phase)
                if xstate.phase is Phase.BLOCK:
                    first = x if x is not Verdict.CANDIDATE else layout
                    prefix = "battery-route" if x is not Verdict.CANDIDATE else "layout"
                    self.assertEqual(xstate.reason, prefix+":"+
                                     ("missing" if first is None else first.value))
                if astate.phase is Phase.BLOCK:
                    self.assertEqual(astate.reason, "ordinary:"+
                                     ("missing" if a is None else a.value))

    def test_stale_proofs_and_malformed_inputs(self):
        c = fixture()
        for binding in (replace(c.binding, rom_digest=bytes(32)),
                        replace(c.binding, board="synthetic-board-b"),
                        replace(c.binding, attempt=2), replace(c.binding, revision=2)):
            for field, key, role in (("ordinary", Key.A, Role.ORDINARY),
                                       ("battery_route", Key.X, Role.BATTERY_ROUTE),
                                       ("layout", Key.X, Role.LAYOUT)):
                bad = replace(c, **{field: Proof(binding, Verdict.CANDIDATE, role)})
                reason = role.value+":stale"
                self.expect(step(armed(bad), bad, key), Phase.BLOCK, reason)
            self.expect(begin(replace(c, requirement=replace(c.requirement, binding=binding))),
                        Phase.BLOCK, "game-requirement")
        for bad in (replace(c, binding=replace(c.binding, attempt=True)),
                    replace(c, binding=replace(c.binding, revision=0)),
                    replace(c, binding=replace(c.binding, board="")),
                    replace(c, binding=replace(c.binding, rom_digest=b"short")),
                    replace(c, requirement=replace(c.requirement, size=True)),
                    replace(c, requirement=replace(c.requirement, kind="none")),
                    replace(c, requirement=replace(c.requirement, certain=1)),
                    replace(c, layout=Proof(c.binding, "layout-candidate", Role.LAYOUT)),
                    replace(c, common=True), None):
            self.expect(begin(bad), Phase.BLOCK, "malformed-context")

    def test_proof_roles_cannot_be_substituted(self):
        c = fixture()
        fields = (("common", Role.COMMON, Key.IDLE),
                  ("ordinary", Role.ORDINARY, Key.A),
                  ("battery_route", Role.BATTERY_ROUTE, Key.X),
                  ("layout", Role.LAYOUT, Key.X))
        for field, expected, key in fields:
            for supplied in Role:
                if supplied is expected:
                    continue
                bad = replace(c, **{field: Proof(c.binding, Verdict.CANDIDATE, supplied)})
                self.expect(step(armed(bad), bad, key), Phase.BLOCK,
                            expected.value+":wrong-role")

    def test_context_change_revokes_even_completed_selection(self):
        c = fixture()
        previous = (armed(c), step(armed(c), c, Key.A), step(armed(c), c, Key.X))
        variants = [rebind(c, b) for b in
                    (replace(c.binding, rom_digest=bytes(32)),
                     replace(c.binding, board="synthetic-board-b"),
                     replace(c.binding, attempt=2), replace(c.binding, revision=2))]
        variants.extend((replace(c, layout=None),
                         replace(c, ordinary=Proof(c.binding, Verdict.CONFLICT, Role.ORDINARY)),
                         replace(c, requirement=replace(c.requirement, size=64*KIB)),
                         replace(c, binding=replace(c.binding, attempt=True))))
        for s, changed, key in product(previous, variants, (Key.IDLE, Key.A, Key.X)):
            revoked = self.expect(step(s, changed, key), Phase.REVOKE, "context-changed")
            self.expect(step(revoked, changed, Key.X), Phase.REVOKE)
            self.expect(step(revoked, c, Key.A), Phase.REVOKE)
        none = fixture(Kind.NONE, 0)
        self.expect(step(begin(none), c, Key.A), Phase.REVOKE)
        # Selection can only be rebuilt in a fresh attempt after release.
        fresh = variants[2]
        self.expect(step(begin(fresh), fresh, Key.X), Phase.WAIT)
        self.expect(step(armed(fresh), fresh, Key.A), Phase.ORDINARY)

    def test_cancel_error_and_explicit_retry(self):
        c = fixture()
        no_space = replace(c, layout=Proof(c.binding, Verdict.NO_SPACE, Role.LAYOUT))
        for key in (Key.A, Key.X, Key.IDLE):
            s = step(armed(c), c, key)
            cancelled = self.expect(step(s, c, Key.A|Key.X|Key.B), Phase.CANCEL)
            for press in (Key.IDLE, Key.A, Key.X):
                self.expect(step(cancelled, c, press), Phase.CANCEL)
            revoked = self.expect(step(s, c, failed=True), Phase.REVOKE, "failed")
            self.expect(step(revoked, c, Key.A), Phase.REVOKE)
        s = self.expect(step(armed(no_space), no_space, Key.X),
                        Phase.BLOCK, "layout:no-space")
        self.expect(step(s, no_space, Key.A), Phase.BLOCK, "layout:no-space")
        new_attempt = rebind(no_space, replace(c.binding, attempt=2))
        self.expect(begin(new_attempt), Phase.WAIT)
        self.expect(step(begin(new_attempt), new_attempt, Key.A), Phase.WAIT)
        self.expect(step(armed(new_attempt), new_attempt, Key.A), Phase.ORDINARY)
        self.expect(step(armed(new_attempt), new_attempt, Key.X), Phase.BLOCK, "layout:no-space")


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(ModeTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    print(f"M06-09b: {ModeTests.checked} checked state transitions; "
          f"{len(result.failures)+len(result.errors)} failed test groups")
    raise SystemExit(not result.wasSuccessful())
