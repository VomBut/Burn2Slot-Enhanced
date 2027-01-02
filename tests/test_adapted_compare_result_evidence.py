#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-08 (#294): executable result-evidence contract, synthetic HOST only.

#112/#253 define the comparison scopes; #225 concerns separate read-only
SAVE slot selection; #135 R15 distinguishes these results from physical persistence.
No byte/range calculation, slot selection, device access or write permission.
Identity and attempt tokens are independently established caller inputs,
not proof of authenticity or hardware identity. A historical initial VERIFY
is bound to its original attempt and programming epoch; each new readback
has its own expected attempt. SAVE PASS here means readback of the full SAVE,
not survival through power loss.
"""
from dataclasses import dataclass, replace
from enum import Enum, auto
from itertools import product
import unittest


class Scope(Enum):
    FULL_ROM_AND_TAIL = auto()
    IMMUTABLE_ROM_AND_TAIL = auto()
    FULL_SAVE = auto()


class Observation(Enum):
    MATCH = auto()
    MISMATCH = auto()
    PARTIAL = auto()
    CANCELLED = auto()
    ERROR = auto()


class Status(Enum):
    NOT_RUN = auto()
    PASS = auto()
    FAIL = auto()
    PARTIAL = auto()
    CANCELLED = auto()
    ERROR = auto()
    STALE = auto()
    INVALID = auto()


@dataclass(frozen=True)
class Identity:
    image: str
    target: str
    programming_epoch: str


@dataclass(frozen=True)
class Context:
    identity: Identity
    layout: str
    verify_attempt: str
    compare_attempt: str
    save_attempt: str


@dataclass(frozen=True)
class Evidence:
    identity: Identity
    scope: Scope
    attempt: str
    observation: Observation
    # Initial exact VERIFY does not require or consult a SAVE layout.
    layout: str = None


@dataclass(frozen=True)
class Result:
    initial_verify: Status
    immutable_compare: Status
    save_readback: Status

    @property
    def mismatch_reported(self):
        return Status.FAIL in (self.initial_verify, self.immutable_compare, self.save_readback)

    @property
    def save_persistence_proven(self):
        return False


def valid_identity(identity):
    return isinstance(identity, Identity) and all(
        isinstance(token, str) and bool(token.strip())
        for token in (identity.image, identity.target, identity.programming_epoch)
    )


def evaluate(identity, scope, attempt, evidence, layout=None):
    if not valid_identity(identity) or not isinstance(attempt, str) or not attempt.strip():
        return Status.INVALID
    needs_layout = scope is not Scope.FULL_ROM_AND_TAIL
    if needs_layout and (not isinstance(layout, str) or not layout.strip()):
        return Status.INVALID
    if evidence is None:
        return Status.NOT_RUN
    if (not isinstance(evidence, Evidence) or not valid_identity(evidence.identity)
            or not isinstance(evidence.scope, Scope)
            or not isinstance(evidence.attempt, str) or not evidence.attempt.strip()
            or not isinstance(evidence.observation, Observation)):
        return Status.INVALID
    if evidence.identity != identity or evidence.attempt != attempt:
        return Status.STALE
    if evidence.scope is not scope:
        return Status.INVALID
    if needs_layout:
        if not isinstance(evidence.layout, str) or not evidence.layout.strip():
            return Status.INVALID
        if evidence.layout != layout:
            return Status.STALE
    return {
        Observation.MATCH: Status.PASS,
        Observation.MISMATCH: Status.FAIL,
        Observation.PARTIAL: Status.PARTIAL,
        Observation.CANCELLED: Status.CANCELLED,
        Observation.ERROR: Status.ERROR,
    }[evidence.observation]


def summarize(context, initial=None, after_play=None, save=None):
    """No aggregate PASS: preserve each check's own identity, scope and status."""
    if not isinstance(context, Context):
        return Result(Status.INVALID, Status.INVALID, Status.INVALID)
    return Result(
        evaluate(context.identity, Scope.FULL_ROM_AND_TAIL, context.verify_attempt, initial),
        evaluate(context.identity, Scope.IMMUTABLE_ROM_AND_TAIL, context.compare_attempt, after_play,
                 context.layout),
        evaluate(context.identity, Scope.FULL_SAVE, context.save_attempt, save, context.layout),
    )


class ResultEvidenceTest(unittest.TestCase):
    identity = Identity("synthetic-image-A", "target-A", "program-1")
    context = Context(identity, "layout-1", "verify-1", "compare-2", "save-2")
    scopes = (Scope.FULL_ROM_AND_TAIL, Scope.IMMUTABLE_ROM_AND_TAIL, Scope.FULL_SAVE)
    attempts = ("verify-1", "compare-2", "save-2")

    def evidence(self, field, observation=Observation.MATCH):
        return Evidence(self.identity, self.scopes[field], self.attempts[field], observation,
                        None if field == 0 else self.context.layout)

    def options(self, field):
        # Independent oracle: explicit expected result for every input,
        # including absent, incomplete, wrong attempt and wrong scope.
        return (
            (None, Status.NOT_RUN),
            (self.evidence(field), Status.PASS),
            (self.evidence(field, Observation.MISMATCH), Status.FAIL),
            (self.evidence(field, Observation.PARTIAL), Status.PARTIAL),
            (self.evidence(field, Observation.CANCELLED), Status.CANCELLED),
            (self.evidence(field, Observation.ERROR), Status.ERROR),
            (replace(self.evidence(field), attempt="previous-attempt"), Status.STALE),
            (replace(self.evidence(field), scope=self.scopes[(field + 1) % 3]), Status.INVALID),
        )

    def assert_table(self, implementation):
        for row in product(*(self.options(i) for i in range(3))):
            inputs, expected = zip(*row)
            result = implementation(self.context, *inputs)
            self.assertEqual((result.initial_verify, result.immutable_compare, result.save_readback),
                             expected, row)
            self.assertEqual(result.mismatch_reported, Status.FAIL in expected, row)
            self.assertFalse(result.save_persistence_proven, row)

    def test_independent_outcome_table(self):
        # 8 x 8 x 8 = 512 combinations; no kind may substitute for another.
        self.assert_table(summarize)

    def test_identity_mismatch_each_component(self):
        for field in range(3):
            for changed in (
                replace(self.identity, image="synthetic-image-B"),
                replace(self.identity, target="target-B"),
                replace(self.identity, programming_epoch="program-0"),
            ):
                with self.subTest(field=field, changed=changed):
                    inputs = [self.evidence(i) for i in range(3)]
                    inputs[field] = replace(inputs[field], identity=changed)
                    expected = [Status.PASS] * 3
                    expected[field] = Status.STALE
                    result = summarize(self.context, *inputs)
                    self.assertEqual(result, Result(*expected))
                    self.assertFalse(result.save_persistence_proven)

    def test_layout_only_binds_post_play_and_save_evidence(self):
        good = [self.evidence(i) for i in range(3)]
        for label in (None, "", " "):
            self.assertEqual(summarize(replace(self.context, layout=label), *good),
                             Result(Status.PASS, Status.INVALID, Status.INVALID))
        self.assertEqual(summarize(replace(self.context, layout="layout-2"), *good),
                         Result(Status.PASS, Status.STALE, Status.STALE))
        for field in (1, 2):
            for layout, status in (("layout-0", Status.STALE), (None, Status.INVALID)):
                inputs = list(good)
                inputs[field] = replace(inputs[field], layout=layout)
                expected = [Status.PASS] * 3
                expected[field] = status
                self.assertEqual(summarize(self.context, *inputs), Result(*expected))

    def test_missing_or_malformed_context_and_evidence(self):
        good = [self.evidence(i) for i in range(3)]
        all_invalid = Result(Status.INVALID, Status.INVALID, Status.INVALID)
        self.assertEqual(summarize(None, *good), all_invalid)
        for context in (replace(self.context, identity=None),
                        replace(self.context, identity=replace(self.identity, target=" "))):
            self.assertEqual(summarize(context, *good), all_invalid)
        for field, attempt_name in enumerate(("verify_attempt", "compare_attempt", "save_attempt")):
            for malformed in (False, "", None):
                expected = [Status.PASS] * 3
                expected[field] = Status.INVALID
                with self.subTest(field=field, malformed=malformed):
                    self.assertEqual(summarize(replace(self.context, **{attempt_name: malformed}), *good),
                                     Result(*expected))
                    for bad in (False, replace(good[field], observation=malformed),
                                replace(good[field], identity=None)):
                        inputs = list(good)
                        inputs[field] = bad
                        self.assertEqual(summarize(self.context, *inputs), Result(*expected))

    def test_previous_compare_cannot_confirm_new_attempt(self):
        good = [self.evidence(i) for i in range(3)]
        context = replace(self.context, compare_attempt="compare-3", save_attempt="save-3")
        self.assertEqual(summarize(context, *good), Result(Status.PASS, Status.STALE, Status.STALE))
        current = [good[0], replace(good[1], attempt="compare-3", observation=Observation.MISMATCH),
                   replace(good[2], attempt="save-3")]
        self.assertEqual(summarize(context, *current), Result(Status.PASS, Status.FAIL, Status.PASS))

    def test_mutations_are_detected(self):
        def mask_rom_mismatch(context, *inputs):
            result = summarize(context, *inputs)
            if result.save_readback is Status.PASS and result.immutable_compare is Status.FAIL:
                return replace(result, immutable_compare=Status.PASS)
            return result

        def promote_compare_to_verify(context, *inputs):
            result = summarize(context, *inputs)
            if result.immutable_compare is Status.PASS:
                return replace(result, initial_verify=Status.PASS)
            return result

        def accept_stale(context, *inputs):
            result = summarize(context, *inputs)
            if result.save_readback is Status.STALE:
                return replace(result, save_readback=Status.PASS)
            return result

        for mutant in (mask_rom_mismatch, promote_compare_to_verify, accept_stale):
            with self.subTest(mutant=mutant.__name__), self.assertRaises(AssertionError):
                self.assert_table(mutant)


if __name__ == "__main__":
    unittest.main()
