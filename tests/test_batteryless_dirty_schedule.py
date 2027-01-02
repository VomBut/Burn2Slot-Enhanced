# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-10 / #280: standalone synthetic queue contract, R09/R11 (#147).

Run: python3 -B tests/test_batteryless_dirty_schedule.py
No ROM/SAVE, persistence, bus, interrupt, DMA, hardware or write permission.
Four-byte symbolic content tokens stand for exact equality of a complete
immutable snapshot, NOT CRC or a runtime format. The caller must establish
game identity, the completed-save event, coherent snapshot, previous verified
copy, safe execution and independent completion/read-mode evidence. This
model does not acquire any of that evidence. Runtime generation and request
tokens are session-local, non-reused, non-wrapping; unrelated to #111's
persisted adjacent-generation sequence. Session IDs must not be reused.
"""
from dataclasses import dataclass, replace
from enum import Enum, auto
import unittest


MAX_TOKEN = (1 << 32) - 1


@dataclass(frozen=True)
class Snapshot:
    generation: int
    content: bytes


@dataclass(frozen=True)
class Ticket:
    request: int
    snapshot: Snapshot


@dataclass(frozen=True)
class State:
    session: int
    confirmed: Snapshot
    latest: Snapshot
    partial: bool = False
    flight: Ticket | None = None
    last_request: int = 0
    retry_required: bool = False
    recovery_required: bool = False

    @property
    def dirty(self):
        # A newer completion can revert to the old persisted bytes while an
        # older different snapshot is in flight. That still must be pending.
        return (self.partial or self.latest.content != self.confirmed.content
                or (self.flight is not None
                    and self.flight.snapshot.content != self.latest.content))

    @property
    def settled(self):
        # This is UI/model state only, not a real persistence assertion.
        return (not self.dirty and self.flight is None
                and not self.retry_required and not self.recovery_required)


@dataclass(frozen=True)
class Partial:
    pass


@dataclass(frozen=True)
class Complete:
    snapshot: Snapshot
    proven: bool


@dataclass(frozen=True)
class Request:
    number: int
    snapshot: Snapshot
    manual: bool = False


@dataclass(frozen=True)
class Verified:
    ticket: Ticket
    observed: Snapshot
    independent: bool
    restored: bool


@dataclass(frozen=True)
class Failed:
    ticket: Ticket
    previous_preserved: bool
    cancelled: bool = False


@dataclass(frozen=True)
class Reset:
    pass


class Outcome(Enum):
    INVALID = auto()
    STALE = auto()
    PARTIAL = auto()
    COMPLETED = auto()
    CONFLICT = auto()
    BUSY = auto()
    UNCHANGED = auto()
    SNAPSHOT_MISMATCH = auto()
    RETRY_REQUIRED = auto()
    RECOVERY_REQUIRED = auto()
    PREPARED = auto()
    VERIFIED = auto()
    FAILED = auto()
    CANCELLED = auto()


@dataclass(frozen=True)
class Result:
    state: State
    outcome: Outcome


def token(value, minimum=1):
    return type(value) is int and minimum <= value <= MAX_TOKEN


def snapshot_valid(s):
    return (type(s) is Snapshot and token(s.generation, 0)
            and type(s.content) is bytes and len(s.content) == 4)


def ticket_valid(t):
    return (type(t) is Ticket and token(t.request)
            and snapshot_valid(t.snapshot))


def initialize(session, previous, verified):
    """Start only with independent evidence of the previous content.

    A new session must be initialized externally after reset or uncertainty.
    No implicit blank/default SAVE, no carry-over of an old request.
    """
    if not token(session) or not snapshot_valid(previous) or verified is not True:
        raise ValueError("verified current baseline required")
    return State(session, previous, previous)


def finish_uncertain(s):
    return replace(s, flight=None, retry_required=True, recovery_required=True)


def step(s, session, event):
    """Pure transition. Only a fresh request can prepare a single transfer.

    A matching verified result updates exactly the frozen ticket, not the
    newest game state. A missing/ambiguous physical result never permits
    another transfer within this model. An independently confirmed failure
    retaining the previous copy permits a *new* explicit manual request only.
    Syntactically valid requests consume their non-reused number even while
    busy/partial/clean; no held/replayed request starts later.
    """
    if not token(session):
        return Result(s, Outcome.INVALID)
    if session != s.session:
        return Result(s, Outcome.STALE)
    if s.recovery_required:
        return Result(s, Outcome.RECOVERY_REQUIRED)
    if type(event) is Reset:
        # Reset is never a completed SAVE. The new session must be proven.
        return Result(finish_uncertain(s), Outcome.RECOVERY_REQUIRED)
    if type(event) is Partial:
        return Result(replace(s, partial=True), Outcome.PARTIAL)
    if type(event) is Complete:
        snap = event.snapshot
        if not snapshot_valid(snap) or type(event.proven) is not bool:
            return Result(s, Outcome.INVALID)
        if snap.generation < s.latest.generation:
            return Result(s, Outcome.STALE)
        if snap.generation == s.latest.generation:
            if snap.content != s.latest.content:
                return Result(replace(s, partial=True), Outcome.CONFLICT)
            return Result(s, Outcome.STALE)  # replay: cannot clear partial
        if not event.proven:
            return Result(replace(s, partial=True), Outcome.PARTIAL)
        return Result(replace(s, latest=snap, partial=False), Outcome.COMPLETED)
    if type(event) is Request:
        if (not token(event.number) or not snapshot_valid(event.snapshot)
                or type(event.manual) is not bool):
            return Result(s, Outcome.INVALID)
        if event.number <= s.last_request:
            return Result(s, Outcome.STALE)
        s = replace(s, last_request=event.number)
        if s.flight is not None:
            return Result(s, Outcome.BUSY)
        if s.retry_required and not event.manual:
            return Result(s, Outcome.RETRY_REQUIRED)
        if s.partial:
            return Result(s, Outcome.PARTIAL)
        if event.snapshot != s.latest:
            return Result(s, Outcome.SNAPSHOT_MISMATCH)
        if s.latest.content == s.confirmed.content:
            # A fresh explicit manual request may acknowledge a known failure
            # only when complete current content already equals the baseline.
            return Result(replace(s, retry_required=False), Outcome.UNCHANGED)
        ticket = Ticket(event.number, s.latest)
        return Result(replace(s, flight=ticket, retry_required=False), Outcome.PREPARED)
    if type(event) is Verified:
        if (not ticket_valid(event.ticket) or not snapshot_valid(event.observed)
                or type(event.independent) is not bool or type(event.restored) is not bool):
            return Result(s, Outcome.INVALID)
        if event.ticket != s.flight:
            return Result(s, Outcome.STALE)
        if (event.observed != s.flight.snapshot
                or not event.independent or not event.restored):
            return Result(finish_uncertain(s), Outcome.RECOVERY_REQUIRED)
        return Result(replace(s, confirmed=s.flight.snapshot, flight=None), Outcome.VERIFIED)
    if type(event) is Failed:
        if (not ticket_valid(event.ticket) or type(event.previous_preserved) is not bool
                or type(event.cancelled) is not bool):
            return Result(s, Outcome.INVALID)
        if event.ticket != s.flight:
            return Result(s, Outcome.STALE)
        if not event.previous_preserved:
            return Result(finish_uncertain(s), Outcome.RECOVERY_REQUIRED)
        outcome = Outcome.CANCELLED if event.cancelled else Outcome.FAILED
        return Result(replace(s, flight=None, retry_required=True), outcome)
    return Result(s, Outcome.INVALID)


# Independent synthetic checks. No hardware or production implementation.
A, B, C = b"AAAA", b"BBBB", b"CCCC"
S0, S1, S2 = Snapshot(0, A), Snapshot(1, B), Snapshot(2, C)


class Schedule(unittest.TestCase):
    def change(self, s, event, outcome, session=1):
        r = step(s, session, event)
        self.assertIs(r.outcome, outcome)
        return r.state

    def start(self):
        return initialize(1, S0, True)

    def prepare(self):
        s = self.change(self.start(), Complete(S1, True), Outcome.COMPLETED)
        return self.change(s, Request(1, S1), Outcome.PREPARED)

    def verify(self, s):
        return self.change(s, Verified(s.flight, s.flight.snapshot, True, True), Outcome.VERIFIED)

    def test_new_dirty_survives_verification(self):
        s = self.prepare()
        t = s.flight
        s = self.change(s, Complete(S2, True), Outcome.COMPLETED)
        self.assertEqual(s.flight, t)
        s = self.change(s, Request(2, S2), Outcome.BUSY)
        self.assertEqual(s.flight, t)
        s = self.verify(s)
        self.assertEqual(s.confirmed, S1)
        self.assertEqual(s.latest, S2)
        self.assertTrue(s.dirty)
        self.assertFalse(s.settled)
        self.assertEqual(self.change(s, Request(2, S2), Outcome.STALE), s)
        s = self.change(s, Request(3, S2), Outcome.PREPARED)
        self.assertEqual(s.flight, Ticket(3, S2))
        s = self.verify(s)
        self.assertEqual(s.confirmed, S2)
        self.assertTrue(s.settled)

    def test_content_equality_and_reversion(self):
        s = self.start()
        same = Snapshot(1, A)
        s = self.change(s, Complete(same, True), Outcome.COMPLETED)
        s = self.change(s, Request(1, same), Outcome.UNCHANGED)
        self.assertIsNone(s.flight)
        self.assertEqual(s.confirmed, S0)  # no fictitious verified generation
        self.assertTrue(s.settled)
        # Content identical to the in-flight snapshot, newer generation.
        s = self.prepare()
        newer = Snapshot(2, B)
        s = self.change(s, Complete(newer, True), Outcome.COMPLETED)
        s = self.verify(s)
        self.assertEqual(s.confirmed, S1)
        self.assertTrue(s.settled)
        s = self.change(s, Request(2, newer), Outcome.UNCHANGED)
        self.assertIsNone(s.flight)
        # Revert to the OLD confirmed bytes during transfer. Cannot be clean
        # merely because latest matches confirmed before the older commit.
        s = self.prepare()
        revert = Snapshot(2, A)
        s = self.change(s, Complete(revert, True), Outcome.COMPLETED)
        self.assertTrue(s.dirty)
        s = self.verify(s)
        self.assertEqual(s.confirmed.content, B)
        self.assertTrue(s.dirty)
        s = self.change(s, Request(2, revert), Outcome.PREPARED)
        self.assertTrue(self.verify(s).settled)

    def test_partial_and_replayed_completion(self):
        s = self.start()
        s = self.change(s, Partial(), Outcome.PARTIAL)
        s = self.change(s, Request(1, S0), Outcome.PARTIAL)
        self.assertEqual(s.latest, S0)
        s = self.change(s, Complete(S1, False), Outcome.PARTIAL)
        self.assertEqual(s.latest, S0)
        s = self.change(s, Complete(S1, True), Outcome.COMPLETED)
        self.assertFalse(s.partial)
        self.assertEqual(self.change(s, Request(1, S1), Outcome.STALE), s)
        s = self.change(s, Request(2, S0), Outcome.SNAPSHOT_MISMATCH)
        self.assertIsNone(s.flight)
        s = self.change(s, Request(3, S1), Outcome.PREPARED)
        s = self.change(s, Partial(), Outcome.PARTIAL)
        s = self.change(s, Complete(S1, True), Outcome.STALE)
        self.assertTrue(s.partial)
        s = self.verify(s)
        self.assertTrue(s.partial)
        self.assertFalse(s.settled)
        s = self.change(s, Request(4, S1), Outcome.PARTIAL)
        s = self.change(s, Complete(S2, True), Outcome.COMPLETED)
        self.assertFalse(s.partial)
        s = self.change(s, Complete(Snapshot(2, A), True), Outcome.CONFLICT)
        self.assertEqual(s.latest, S2)
        self.assertTrue(s.partial)
        s = self.change(s, Request(5, S2), Outcome.PARTIAL)
        self.assertIsNone(s.flight)

    def test_failure_cancel_and_explicit_retry(self):
        for cancelled in (False, True):
            s = self.prepare()
            t = s.flight
            s = self.change(s, Complete(S2, True), Outcome.COMPLETED)
            s = self.change(s, Failed(t, True, cancelled),
                            Outcome.CANCELLED if cancelled else Outcome.FAILED)
            self.assertEqual(s.confirmed, S0)
            self.assertEqual(s.latest, S2)
            self.assertTrue(s.dirty)
            self.assertIsNone(s.flight)
            s = self.change(s, Request(2, S2), Outcome.RETRY_REQUIRED)
            self.assertEqual(self.change(s, Request(2, S2, True), Outcome.STALE), s)
            s = self.change(s, Request(3, S2, True), Outcome.PREPARED)
            self.assertEqual(s.flight, Ticket(3, S2))
            self.assertEqual(self.change(s, Verified(t, S1, True, True), Outcome.STALE), s)
            s = self.verify(s)
            self.assertEqual(s.confirmed, S2)
            self.assertTrue(s.settled)
        # If bytes revert, an explicit request acknowledges without transfer.
        s = self.prepare()
        s = self.change(s, Complete(Snapshot(2, A), True), Outcome.COMPLETED)
        s = self.change(s, Failed(s.flight, True), Outcome.FAILED)
        self.assertFalse(s.settled)
        s = self.change(s, Request(2, s.latest), Outcome.RETRY_REQUIRED)
        s = self.change(s, Request(3, s.latest, True), Outcome.UNCHANGED)
        self.assertTrue(s.settled)

    def test_uncertainty_and_session(self):
        for event in (
                lambda t: Verified(t, S2, True, True),
                lambda t: Verified(t, Snapshot(1, C), True, True),
                lambda t: Verified(t, S1, False, True),
                lambda t: Verified(t, S1, True, False),
                lambda t: Failed(t, False),
                lambda t: Failed(t, False, True),
                lambda t: Reset()):
            s = self.prepare()
            t = s.flight
            s = self.change(s, event(t), Outcome.RECOVERY_REQUIRED)
            self.assertEqual(s.confirmed, S0)
            self.assertIsNone(s.flight)
            self.assertTrue(s.recovery_required)
            self.assertFalse(s.settled)
            self.assertEqual(self.change(s, Request(2, S1, True), Outcome.RECOVERY_REQUIRED), s)
            self.assertEqual(self.change(s, Verified(t, S1, True, True), Outcome.RECOVERY_REQUIRED), s)
        s = self.change(self.start(), Reset(), Outcome.RECOVERY_REQUIRED)
        self.assertFalse(s.settled)
        new = initialize(2, S0, True)
        self.assertEqual(self.change(new, Complete(S1, True), Outcome.STALE), new)
        self.assertEqual(self.change(new, Request(1, S1), Outcome.STALE), new)

    def test_invalid_and_boundary_tokens(self):
        s = self.prepare()
        t = s.flight
        for bad in (None, {}, Complete(Snapshot(-1, A), True),
                    Complete(Snapshot(MAX_TOKEN+1, B), True),
                    Complete(Snapshot(True, B), True),
                    Complete(Snapshot(2, bytearray(B)), True),
                    Complete(Snapshot(2, b""), True),
                    Complete(S2, 1), Request(0, S1), Request(True, S1),
                    Request(MAX_TOKEN+1, S1), Request(2, S1, 1),
                    Verified(t, S1, 1, True), Verified(t, S1, True, 1),
                    Verified(Ticket(0, S1), S1, True, True),
                    Failed(t, 1), Failed(t, True, 1)):
            self.assertEqual(self.change(s, bad, Outcome.INVALID), s)
        self.assertEqual(self.change(s, Partial(), Outcome.INVALID, session=True), s)
        self.assertEqual(self.change(s, Verified(Ticket(1, S2), S1, True, True), Outcome.STALE), s)
        self.assertEqual(self.change(s, Verified(Ticket(2, S1), S1, True, True), Outcome.STALE), s)
        for session, previous, verified in ((0, S0, True), (True, S0, True),
                                            (1, Snapshot(-1, A), True), (1, S0, False)):
            with self.assertRaises(ValueError):
                initialize(session, previous, verified)
        latest = Snapshot(MAX_TOKEN, C)
        s = self.change(self.start(), Complete(latest, True), Outcome.COMPLETED)
        s = self.change(s, Request(MAX_TOKEN, latest), Outcome.PREPARED)
        s = self.verify(s)
        self.assertEqual(self.change(s, Complete(Snapshot(0, B), True), Outcome.STALE), s)
        self.assertEqual(self.change(s, Request(1, latest), Outcome.STALE), s)
        self.assertTrue(s.settled)

    def test_bounded_interleavings(self):
        # Exhaustively expand distinct states through six steps over a small
        # event alphabet. Check invariants independently of outcome names.
        level = {self.start()}
        visited = set(level)
        transitions = 0
        for _ in range(6):
            next_level = set()
            for s in level:
                events = [Partial(), Reset(), Complete(S1, True), Complete(S2, True),
                          Complete(Snapshot(2, A), True), Complete(S2, False),
                          *[Request(n, snap, manual) for n in (1, 2, 3)
                            for snap in (S0, S1, S2, s.latest) for manual in (False, True)]]
                if s.flight:
                    t = s.flight
                    events += [Verified(t, t.snapshot, True, True),
                               Verified(t, t.snapshot, False, True),
                               Failed(t, True), Failed(t, False), Failed(t, True, True),
                               Verified(Ticket(1 if t.request != 1 else 2, t.snapshot),
                                        t.snapshot, True, True)]
                else:
                    events += [Verified(Ticket(1, S1), S1, True, True), Failed(Ticket(1, S1), True)]
                for event in events:
                    r = step(s, 1, event)
                    n = r.state
                    transitions += 1
                    self.assertEqual(n.session, s.session)
                    self.assertGreaterEqual(n.last_request, s.last_request)
                    self.assertGreaterEqual(n.latest.generation, s.latest.generation)
                    matched = (type(event) is Verified and s.flight is not None
                               and event.ticket == s.flight
                               and event.observed == s.flight.snapshot
                               and event.independent and event.restored
                               and not s.recovery_required)
                    self.assertEqual(n.confirmed, s.flight.snapshot if matched else s.confirmed)
                    if n.flight is not None and n.flight != s.flight:
                        self.assertIsNone(s.flight)
                        self.assertIs(type(event), Request)
                        self.assertGreater(event.number, s.last_request)
                        self.assertFalse(s.partial)
                        self.assertFalse(s.recovery_required)
                        self.assertFalse(s.retry_required and not event.manual)
                        self.assertEqual(event.snapshot, s.latest)
                        self.assertNotEqual(s.latest.content, s.confirmed.content)
                        self.assertEqual(n.flight, Ticket(event.number, s.latest))
                    if s.recovery_required:
                        self.assertEqual(n, s)
                    if n.settled:
                        self.assertFalse(n.partial)
                        self.assertIsNone(n.flight)
                        self.assertEqual(n.latest.content, n.confirmed.content)
                        self.assertFalse(n.retry_required or n.recovery_required)
                    if matched:
                        self.assertIsNone(n.flight)
                        self.assertEqual(n.latest, s.latest)
                        self.assertEqual(n.partial, s.partial)
                    if n not in visited:
                        next_level.add(n)
            visited.update(next_level)
            level = next_level
        self.assertGreater(len(visited), 100)
        self.assertGreater(transitions, 1000)
        print(f"Interleaving matrix: {transitions} transitions, {len(visited)} reachable states")


if __name__ == "__main__":
    unittest.main(verbosity=2)
