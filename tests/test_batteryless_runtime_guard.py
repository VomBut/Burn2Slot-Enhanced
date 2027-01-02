# SPDX-License-Identifier: GPL-3.0-or-later
"""#281 / M06-10: synthetic evidence gate, not a runtime or write permission.

Run: python3 -B tests/test_batteryless_runtime_guard.py
R05/R06/R07 of #147; separate from key/dirty scheduling (#217/#280).
A caller must establish unique current candidate/session/attempt identity,
the truth and freshness of each report, and independent readback. This
model does NOT collect evidence, infer physical safety, or operate hardware.
One immutable attempt; after a refusal/uncertainty no event can restart it.
A new attempt needs a separately established current identity and decision.
"""
from dataclasses import dataclass, replace
from enum import Enum, auto
from itertools import product
import unittest


class Kind(Enum):
    RUNTIME_IDENTITY = auto()
    RAM_INDEPENDENT = auto()
    IRQ_INDEPENDENT = auto()
    DMA_INDEPENDENT = auto()
    BOUNDED_WAIT_INDEPENDENT = auto()
    READBACK = auto()
    READ_MODE_RESTORED = auto()
    CONTEXT_RESTORED = auto()


PRE = (Kind.RUNTIME_IDENTITY, Kind.RAM_INDEPENDENT, Kind.IRQ_INDEPENDENT,
       Kind.DMA_INDEPENDENT, Kind.BOUNDED_WAIT_INDEPENDENT)
POST = (Kind.READBACK, Kind.READ_MODE_RESTORED, Kind.CONTEXT_RESTORED)


class Verdict(Enum):
    PROVEN = auto()
    FAILED = auto()
    UNKNOWN = auto()


class Completion(Enum):
    COMPLETED = auto()
    TIMEOUT = auto()
    FAILED = auto()
    UNKNOWN = auto()


class Phase(Enum):
    NEW = auto()
    REFUSED = auto()
    IN_PROGRESS = auto()
    VERIFIED = auto()
    RECOVERY_REQUIRED = auto()


@dataclass(frozen=True)
class Scope:
    candidate: str  # opaque synthetic identity, not a hash format
    session: int
    attempt: int


def valid_scope(s):
    return (type(s) is Scope and type(s.candidate) is str and bool(s.candidate)
            and type(s.session) is int and s.session > 0
            and type(s.attempt) is int and s.attempt > 0)


@dataclass(frozen=True)
class Proof:
    kind: Kind
    scope: Scope
    verdict: Verdict


@dataclass(frozen=True)
class State:
    scope: Scope
    phase: Phase = Phase.NEW
    reasons: tuple = ()

    @property
    def review_required(self):
        return self.phase in (Phase.REFUSED, Phase.RECOVERY_REQUIRED)


def initialize(scope):
    if not valid_scope(scope):
        raise ValueError("current unique scope required")
    return State(scope)


def reasons_for(expected, required, reports):
    """Accept exactly one current report per required kind, fail closed.

    Report verdicts refer to externally supplied evidence only. A PROVEN
    wait report includes independence of the time source and an established
    finite bound; it does not select a clock or a timeout for hardware.
    """
    if type(reports) is not tuple:
        return ("malformed-bundle",)
    reasons = []
    seen = set()
    for p in reports:
        if (type(p) is not Proof or type(p.kind) is not Kind
                or type(p.verdict) is not Verdict or not valid_scope(p.scope)):
            reasons.append("malformed-proof")
            continue
        name = p.kind.name
        if p.kind not in required:
            reasons.append("unexpected:" + name)
            continue
        if p.kind in seen:
            reasons.append("duplicate:" + name)
        seen.add(p.kind)
        if p.scope != expected:
            reasons.append("stale:" + name)
        if p.verdict is not Verdict.PROVEN:
            reasons.append(p.verdict.name.lower() + ":" + name)
    for kind in required:
        if kind not in seen:
            reasons.append("missing:" + kind.name)
    return tuple(reasons)


def begin(s, scope, reports, explicit):
    """One supplied request; IN_PROGRESS is a symbolic state only."""
    if s.phase is not Phase.NEW:
        return s
    reasons = []
    if not valid_scope(scope) or scope != s.scope:
        reasons.append("stale-request")
    if explicit is not True:
        reasons.append("no-explicit-request")
    reasons.extend(reasons_for(s.scope, PRE, reports))
    if reasons:
        return replace(s, phase=Phase.REFUSED, reasons=tuple(reasons))
    return replace(s, phase=Phase.IN_PROGRESS)


def finish(s, scope, completion, reports):
    """Only a single active attempt can become VERIFIED.

    An acknowledgement or readback alone is not completion. A timeout,
    uncertain outcome, missing read-mode proof or context restoration
    blocks VERIFIED and requires external manual recovery assessment.
    """
    if s.phase is not Phase.IN_PROGRESS:
        return s
    reasons = []
    if not valid_scope(scope) or scope != s.scope:
        reasons.append("stale-result")
    if type(completion) is not Completion:
        reasons.append("malformed-completion")
    elif completion is not Completion.COMPLETED:
        reasons.append("completion:" + completion.name.lower())
    reasons.extend(reasons_for(s.scope, POST, reports))
    if reasons:
        return replace(s, phase=Phase.RECOVERY_REQUIRED, reasons=tuple(reasons))
    return replace(s, phase=Phase.VERIFIED)


CURRENT = Scope("synthetic-A", 1, 1)
OTHERS = (Scope("synthetic-B", 1, 1), Scope("synthetic-A", 2, 1),
          Scope("synthetic-A", 1, 2))


def bundle(kinds, verdicts=None, scope=CURRENT):
    if verdicts is None:
        verdicts = (Verdict.PROVEN,) * len(kinds)
    return tuple(Proof(k, scope, v) for k, v in zip(kinds, verdicts))


class GuardTests(unittest.TestCase):
    def new(self):
        return initialize(CURRENT)

    def active(self):
        s = begin(self.new(), CURRENT, bundle(PRE), True)
        self.assertIs(s.phase, Phase.IN_PROGRESS)
        return s

    def test_required_kinds(self):
        # Expected contract independent of the bundles used by the model.
        self.assertCountEqual(PRE, (
            Kind.RUNTIME_IDENTITY, Kind.RAM_INDEPENDENT, Kind.IRQ_INDEPENDENT,
            Kind.DMA_INDEPENDENT, Kind.BOUNDED_WAIT_INDEPENDENT))
        self.assertCountEqual(POST, (
            Kind.READBACK, Kind.READ_MODE_RESTORED, Kind.CONTEXT_RESTORED))
        active = begin(self.new(), CURRENT, tuple(reversed(bundle(PRE))), True)
        self.assertIs(active.phase, Phase.IN_PROGRESS)
        self.assertIs(finish(active, CURRENT, Completion.COMPLETED,
                             tuple(reversed(bundle(POST)))).phase, Phase.VERIFIED)

    def test_positive_and_no_replay(self):
        s = self.active()
        self.assertEqual(begin(s, CURRENT, bundle(PRE), True), s)
        self.assertEqual(begin(s, OTHERS[2], bundle(PRE), True), s)
        s = finish(s, CURRENT, Completion.COMPLETED, bundle(POST))
        self.assertIs(s.phase, Phase.VERIFIED)
        self.assertFalse(s.review_required)
        self.assertEqual(s.reasons, ())
        self.assertEqual(begin(s, CURRENT, bundle(PRE), True), s)
        self.assertEqual(finish(s, CURRENT, Completion.TIMEOUT, ()), s)
        # An unsolicited completion cannot make NEW verified.
        self.assertEqual(finish(self.new(), CURRENT, Completion.COMPLETED,
                                bundle(POST)), self.new())

    def test_pre_truth_table(self):
        for verdicts in product(Verdict, repeat=len(PRE)):
            with self.subTest(verdicts=verdicts):
                s = begin(self.new(), CURRENT, bundle(PRE, verdicts), True)
                ok = all(v is Verdict.PROVEN for v in verdicts)
                self.assertIs(s.phase, Phase.IN_PROGRESS if ok else Phase.REFUSED)
                self.assertEqual(s.review_required, not ok)
                for k, v in zip(PRE, verdicts):
                    if v is not Verdict.PROVEN:
                        self.assertIn(v.name.lower() + ":" + k.name, s.reasons)
                if not ok:
                    self.assertEqual(begin(s, CURRENT, bundle(PRE), True), s)
                    self.assertEqual(finish(s, CURRENT, Completion.COMPLETED,
                                            bundle(POST)), s)

    def test_post_truth_table(self):
        active = self.active()
        for completion, *verdicts in product(Completion, *([Verdict] * len(POST))):
            with self.subTest(completion=completion, verdicts=verdicts):
                s = finish(active, CURRENT, completion, bundle(POST, verdicts))
                ok = (completion is Completion.COMPLETED
                      and all(v is Verdict.PROVEN for v in verdicts))
                self.assertIs(s.phase, Phase.VERIFIED if ok else Phase.RECOVERY_REQUIRED)
                self.assertEqual(s.review_required, not ok)
                if completion is not Completion.COMPLETED:
                    self.assertIn("completion:" + completion.name.lower(), s.reasons)
                for k, v in zip(POST, verdicts):
                    if v is not Verdict.PROVEN:
                        self.assertIn(v.name.lower() + ":" + k.name, s.reasons)
                self.assertEqual(begin(s, CURRENT, bundle(PRE), True), s)
                self.assertEqual(finish(s, CURRENT, Completion.COMPLETED,
                                        bundle(POST)), s)

    def test_individual_scope_and_missing_duplicate(self):
        for kinds, run, rejected in (
                (PRE, lambda b: begin(self.new(), CURRENT, b, True), Phase.REFUSED),
                (POST, lambda b: finish(self.active(), CURRENT, Completion.COMPLETED, b),
                 Phase.RECOVERY_REQUIRED)):
            good = bundle(kinds)
            for i, p in enumerate(good):
                without = good[:i] + good[i+1:]
                cases = [(without, "missing:" + p.kind.name),
                         (good + (p,), "duplicate:" + p.kind.name),
                         (good + (replace(p, verdict=Verdict.FAILED),),
                          "duplicate:" + p.kind.name)]
                cases += [(without + (replace(p, scope=old),),
                           "stale:" + p.kind.name) for old in OTHERS]
                for reports, reason in cases:
                    with self.subTest(kind=p.kind, reason=reason):
                        s = run(reports)
                        self.assertIs(s.phase, rejected)
                        self.assertIn(reason, s.reasons)
                        self.assertTrue(s.review_required)
            self.assertIs(run(good + (Proof(
                POST[0] if kinds == PRE else PRE[0], CURRENT, Verdict.PROVEN),)).phase,
                rejected)

    def test_stale_request_result_and_manual_review(self):
        for other in OTHERS:
            rejected = begin(self.new(), other, bundle(PRE), True)
            self.assertIs(rejected.phase, Phase.REFUSED)
            self.assertIn("stale-request", rejected.reasons)
            uncertain = finish(self.active(), other, Completion.COMPLETED, bundle(POST))
            self.assertIs(uncertain.phase, Phase.RECOVERY_REQUIRED)
            self.assertIn("stale-result", uncertain.reasons)
            self.assertEqual(begin(uncertain, other, bundle(PRE, scope=other), True),
                             uncertain)
        for explicit in (False, None, 1):
            s = begin(self.new(), CURRENT, bundle(PRE), explicit)
            self.assertIs(s.phase, Phase.REFUSED)
            self.assertIn("no-explicit-request", s.reasons)

    def test_malformed(self):
        for scope in (None, Scope("", 1, 1), Scope("x", True, 1),
                      Scope("x", 1, False), Scope("x", 0, 1), Scope("x", 1, -1)):
            with self.assertRaises(ValueError):
                initialize(scope)
            self.assertIs(begin(self.new(), scope, bundle(PRE), True).phase,
                          Phase.REFUSED)
            self.assertIs(finish(self.active(), scope, Completion.COMPLETED,
                                 bundle(POST)).phase, Phase.RECOVERY_REQUIRED)
        for kinds, run, rejected in (
                (PRE, lambda b: begin(self.new(), CURRENT, b, True), Phase.REFUSED),
                (POST, lambda b: finish(self.active(), CURRENT, Completion.COMPLETED, b),
                 Phase.RECOVERY_REQUIRED)):
            good = bundle(kinds)
            for invalid in (None, list(good), good + (None,),
                            good + (Proof(kinds[0], CURRENT, True),),
                            good + (Proof("not-kind", CURRENT, Verdict.PROVEN),),
                            good + (Proof(kinds[0], None, Verdict.PROVEN),)):
                self.assertIs(run(invalid).phase, rejected)
        self.assertIs(finish(self.active(), CURRENT, True, bundle(POST)).phase,
                      Phase.RECOVERY_REQUIRED)


if __name__ == "__main__":
    unittest.main(verbosity=2)
