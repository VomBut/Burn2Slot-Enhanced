# SPDX-License-Identifier: GPL-3.0-or-later
"""#282 / M06-07: pure synthetic catalog and receipt lifecycle.

Run: python3 -B tests/test_prepared_rom_lifecycle.py
No real paths, ROM, SAVE, filesystem operations or write permission.
Names/objects/content are tokens; a caller must establish real FAT alias
resolution, stable object and source identity, exclusive ownership, close,
publication and independent readback. The model does not acquire that
evidence or assert crash durability. The trusted non-reused attempt
watermark and observation epoch are supplied/preserved by the abstract
caller, not by a disk file.
A restart conservatively revokes the receipt; a surviving object is not
automatically reused or removed. Cleanup changes only a fictional tuple.
"""
from dataclasses import dataclass, replace
from enum import Enum, auto
import unittest


class Role(Enum):
    SOURCE = auto()
    BACKUP = auto()
    FOREIGN = auto()
    TEMP = auto()
    PUBLISHED = auto()


class Phase(Enum):
    IDLE = auto()
    WRITING = auto()
    CLOSED = auto()
    PUBLISHED = auto()
    READY = auto()
    ABANDONED = auto()


@dataclass(frozen=True)
class Entry:
    name: str
    object_id: int
    role: Role
    content: str
    owner: int = 0


@dataclass(frozen=True)
class Request:
    number: int
    source: Entry
    temp_name: str
    final_name: str
    object_id: int
    expected_content: str


@dataclass(frozen=True)
class Receipt:
    request: Request
    final: Entry


@dataclass(frozen=True)
class State:
    last: int = 0
    phase: Phase = Phase.IDLE
    request: Request | None = None
    receipt: Receipt | None = None
    epoch: int = 0


@dataclass(frozen=True)
class Result:
    state: State
    catalog: tuple
    reason: str


def token(v):
    return type(v) is int and v > 0


def label(s):
    return type(s) is str and bool(s)


def name(s):
    # Deliberately tiny canonical name alphabet, not a FAT path parser.
    return (label(s) and len(s) <= 12 and s not in (".", "..")
            and all(c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_." for c in s))


def valid_entry(e):
    return (type(e) is Entry and name(e.name) and token(e.object_id)
            and label(e.content) and type(e.role) is Role
            and (token(e.owner) if e.role in (Role.TEMP, Role.PUBLISHED)
                 else type(e.owner) is int and e.owner == 0))


def valid_catalog(cat):
    return (type(cat) is tuple and all(valid_entry(e) for e in cat)
            and len({e.name for e in cat}) == len(cat)
            and len({e.object_id for e in cat}) == len(cat))


def valid_request(r):
    return (type(r) is Request and token(r.number) and token(r.object_id)
            and valid_entry(r.source) and r.source.role is Role.SOURCE
            and name(r.temp_name) and name(r.final_name)
            and len({r.temp_name, r.final_name, r.source.name}) == 3
            and r.object_id != r.source.object_id and label(r.expected_content))


def at(cat, n):
    return next((e for e in cat if e.name == n), None)


def temp(r):
    return Entry(r.temp_name, r.object_id, Role.TEMP, r.expected_content, r.number)


def final(r):
    return replace(temp(r), name=r.final_name, role=Role.PUBLISHED)


def abandon(s, cat, reason):
    return Result(replace(s, phase=Phase.ABANDONED, receipt=None), cat, reason)


def begin(s, cat, r, exclusive):
    if s.phase in (Phase.WRITING, Phase.CLOSED, Phase.PUBLISHED):
        return Result(s, cat, "busy")
    if not valid_request(r) or r.number <= s.last:
        return Result(s, cat, "invalid-or-stale-request")
    # Consume a fresh attempt number even if the name is already occupied.
    # No old receipt survives explicit entry into a different attempt.
    s = State(last=r.number, phase=Phase.ABANDONED, request=s.request,
              epoch=s.epoch + 1)
    if not valid_catalog(cat) or at(cat, r.source.name) != r.source:
        return Result(s, cat, "source-or-catalog")
    if exclusive is not True:
        return Result(s, cat, "exclusive-unproven")
    if (at(cat, r.temp_name) is not None or at(cat, r.final_name) is not None
            or any(e.object_id == r.object_id for e in cat)):
        return Result(s, cat, "collision")
    # This represents the reserved object and expected symbolic content,
    # not proof that a stream has been successfully written or closed.
    return Result(State(r.number, Phase.WRITING, r, epoch=s.epoch), cat + (temp(r),), "reserved")


def owns_temp(s, cat, r):
    return (valid_request(r) and s.request == r and valid_catalog(cat)
            and at(cat, r.source.name) == r.source
            and at(cat, r.temp_name) == temp(r))


def close(s, cat, r, complete_and_closed):
    if s.phase is not Phase.WRITING or s.request != r:
        return Result(s, cat, "stale-close")
    if not owns_temp(s, cat, r) or complete_and_closed is not True:
        return abandon(s, cat, "close-unproven")
    return Result(replace(s, phase=Phase.CLOSED), cat, "closed")


def publish(s, cat, r, exclusive_publication):
    if s.phase is not Phase.CLOSED or s.request != r:
        return Result(s, cat, "stale-publish")
    if (not owns_temp(s, cat, r) or at(cat, r.final_name) is not None
            or exclusive_publication is not True):
        return abandon(s, cat, "publication-unproven")
    # Synthetic exclusive publication; no rename/overwrite of real files.
    catalog = tuple(final(r) if e == temp(r) else e for e in cat)
    return Result(replace(s, phase=Phase.PUBLISHED), catalog, "published")


def current_final(cat, r):
    return (valid_catalog(cat) and at(cat, r.source.name) == r.source
            and at(cat, r.temp_name) is None and at(cat, r.final_name) == final(r))


def confirm(s, cat, r, independent_readback):
    if s.phase is not Phase.PUBLISHED or s.request != r:
        return Result(s, cat, "stale-confirm")
    if not current_final(cat, r) or independent_readback is not True:
        return abandon(s, cat, "readback-unproven")
    return Result(replace(s, phase=Phase.READY, receipt=Receipt(r, final(r))),
                  cat, "receipt")


def accepted(s, cat, r, receipt):
    return (s.phase is Phase.READY and valid_request(r) and s.last == r.number
            and s.request == r and s.receipt == receipt
            and receipt == Receipt(r, final(r)) and current_final(cat, r))


def crash(s, cat):
    # The prior receipt is not a current-session authorization after reset.
    return abandon(replace(s, epoch=s.epoch + 1), cat, "interrupted")


@dataclass(frozen=True)
class OwnershipProof:
    request: Request
    object: Entry
    verified: bool
    epoch: int


def cleanup(s, cat, r, proof):
    """Optional *symbolic* removal after independently proven ownership.

    Never remove a published object, a source, backup, foreign file, alias,
    or an object whose identity has been lost/reused. No automatic cleanup.
    """
    if (s.phase is not Phase.ABANDONED or s.request != r
            or not owns_temp(s, cat, r) or at(cat, r.final_name) is not None
            or type(proof) is not OwnershipProof or proof.verified is not True
            or proof.request != r or proof.object != temp(r)
            or not token(proof.epoch) or proof.epoch != s.epoch):
        return Result(s, cat, "cleanup-refused")
    return Result(s, tuple(e for e in cat if e != temp(r)), "owned-temp-only")


SRC = Entry("SOURCE.GBA", 1, Role.SOURCE, "source-A")
BACKUP = Entry("OLD.SAV", 2, Role.BACKUP, "save")
FOREIGN = Entry("OTHER.GBA", 3, Role.FOREIGN, "someone-else")
BASE = (SRC, BACKUP, FOREIGN)
R1 = Request(1, SRC, "WORK.TMP", "READY.GBA", 4, "prepared-A")
R2 = replace(R1, number=2)


class LifecycleTests(unittest.TestCase):
    def reserve(self, r=R1, s=State(), cat=BASE):
        result = begin(s, cat, r, True)
        self.assertEqual(result.reason, "reserved")
        self.assertIs(result.state.phase, Phase.WRITING)
        self.assertEqual(result.catalog, cat + (temp(r),))
        return result.state, result.catalog

    def stages(self):
        s, cat = self.reserve()
        results = [Result(s, cat, "reserved")]
        results.append(close(s, cat, R1, True))
        results.append(publish(results[-1].state, cat, R1, True))
        results.append(confirm(results[-1].state, results[-1].catalog, R1, True))
        self.assertEqual([t.state.phase for t in results],
                         [Phase.WRITING, Phase.CLOSED, Phase.PUBLISHED, Phase.READY])
        return results

    def safe_base(self, cat):
        self.assertEqual(tuple(e for e in cat if e.role not in
                               (Role.TEMP, Role.PUBLISHED)), BASE)

    def test_positive_and_order(self):
        a, b, c, d = self.stages()
        self.assertEqual(b.catalog, a.catalog)
        self.assertEqual(c.catalog, BASE + (final(R1),))
        self.assertEqual(d.catalog, c.catalog)
        self.assertTrue(accepted(d.state, d.catalog, R1, d.state.receipt))
        for t in (a, b, c):
            self.assertFalse(accepted(t.state, t.catalog, R1, d.state.receipt))
        self.assertEqual(publish(a.state, a.catalog, R1, True).state, a.state)
        self.assertEqual(confirm(b.state, b.catalog, R1, True).state, b.state)
        for t in (a, b, c):
            self.assertEqual(begin(t.state, t.catalog, R2, True).reason, "busy")
        for t in (a, b, c, d):
            self.safe_base(t.catalog)

    def test_crash_every_boundary_and_retry(self):
        for t in self.stages():
            broken = crash(t.state, t.catalog)
            self.assertEqual(broken.catalog, t.catalog)
            self.assertIs(broken.state.phase, Phase.ABANDONED)
            self.assertIsNone(broken.state.receipt)
            self.assertFalse(accepted(broken.state, broken.catalog, R1, t.state.receipt))
            self.assertEqual(close(broken.state, broken.catalog, R1, True).reason, "stale-close")
            self.assertEqual(publish(broken.state, broken.catalog, R1, True).reason, "stale-publish")
            self.assertEqual(confirm(broken.state, broken.catalog, R1, True).reason, "stale-confirm")
            self.assertEqual(begin(broken.state, broken.catalog, R1, True).reason,
                             "invalid-or-stale-request")
            retry = begin(broken.state, broken.catalog, R2, True)
            self.assertEqual(retry.reason, "collision")
            self.assertEqual(retry.catalog, broken.catalog)
            self.assertEqual(retry.state.last, 2)
            self.assertEqual(begin(retry.state, BASE, R2, True).reason,
                             "invalid-or-stale-request")

    def test_reused_name_object_and_receipt(self):
        old = self.stages()[-1]
        lost = crash(old.state, old.catalog)
        # External catalog says the old published object no longer exists.
        s, cat = self.reserve(R2, lost.state, BASE)
        self.assertFalse(accepted(s, cat, R2, old.state.receipt))
        a = close(s, cat, R2, True)
        b = publish(a.state, cat, R2, True)
        c = confirm(b.state, b.catalog, R2, True)
        self.assertTrue(accepted(c.state, c.catalog, R2, c.state.receipt))
        self.assertFalse(accepted(c.state, c.catalog, R2, old.state.receipt))
        self.assertFalse(accepted(c.state, c.catalog, R1, old.state.receipt))
        self.assertFalse(accepted(old.state, c.catalog, R1, old.state.receipt))
        self.assertFalse(accepted(c.state, old.catalog, R2, c.state.receipt))
        self.assertEqual(cleanup(crash(s, cat).state, cat, R2,
                                 OwnershipProof(R1, temp(R1), True, s.epoch)).catalog, cat)
        self.assertEqual(close(s, cat, R1, True).reason, "stale-close")
        self.assertEqual(publish(a.state, cat, R1, True).reason, "stale-publish")

    def test_collision_and_bad_inputs(self):
        extra = [Entry(R1.temp_name, 5, Role.FOREIGN, "foreign"),
                 Entry(R1.final_name, 5, Role.BACKUP, "backup"),
                 Entry("ALIAS.GBA", 4, Role.FOREIGN, "foreign")]
        for entry in extra:
            cat = BASE + (entry,)
            r = begin(State(), cat, R1, True)
            self.assertEqual(r.reason, "collision")
            self.assertEqual(r.catalog, cat)
        for request in (replace(R1, number=True), replace(R1, object_id=0),
                        replace(R1, temp_name=SRC.name), replace(R1, final_name=R1.temp_name),
                        replace(R1, temp_name="source.gba"), replace(R1, final_name="../X"),
                        replace(R1, source=BACKUP), replace(R1, object_id=SRC.object_id),
                        replace(R1, expected_content="")):
            r = begin(State(), BASE, request, True)
            self.assertEqual(r.reason, "invalid-or-stale-request")
            self.assertEqual(r.catalog, BASE)
        for cat in (BASE + (SRC,), BASE + (replace(FOREIGN, name="ALIAS.GBA"),),
                    BASE + (replace(FOREIGN, name="source.gba"),), (BACKUP, FOREIGN)):
            r = begin(State(), cat, R1, True)
            self.assertEqual(r.reason, "source-or-catalog")
            self.assertEqual(r.catalog, cat)
        self.assertEqual(begin(State(), BASE, R1, 1).reason, "exclusive-unproven")

    def test_source_change_and_faults(self):
        a, b, c, d = self.stages()
        for changed in (replace(SRC, content="source-B"), replace(SRC, object_id=9)):
            def altered(cat):
                return (changed,) + cat[1:]
            for t, event in ((a, close), (b, publish), (c, confirm)):
                cat = altered(t.catalog)
                r = event(t.state, cat, R1, True)
                self.assertIs(r.state.phase, Phase.ABANDONED)
                self.assertEqual(r.catalog, cat)
                self.assertIsNone(r.state.receipt)
            self.assertFalse(accepted(d.state, altered(d.catalog), R1, d.state.receipt))
        for t, event in ((a, close), (b, publish), (c, confirm)):
            for verdict in (False, None, 1):
                r = event(t.state, t.catalog, R1, verdict)
                self.assertIs(r.state.phase, Phase.ABANDONED)
                self.assertEqual(r.catalog, t.catalog)
                self.assertIsNone(r.state.receipt)
        occupied = b.catalog + (Entry(R1.final_name, 9, Role.FOREIGN, "x"),)
        r = publish(b.state, occupied, R1, True)
        self.assertEqual(r.reason, "publication-unproven")
        self.assertEqual(r.catalog, occupied)
        missing = BASE
        self.assertFalse(accepted(d.state, missing, R1, d.state.receipt))
        self.assertFalse(accepted(d.state, d.catalog + (temp(replace(R1, object_id=9)),),
                                  R1, d.state.receipt))
        self.assertFalse(accepted(d.state, d.catalog, R1, None))
        self.assertFalse(accepted(d.state, d.catalog, R1, replace(d.state.receipt,
                                  final=replace(final(R1), content="changed"))))

    def test_cleanup_without_attempt(self):
        # After reset before any attempt, None == None is not ownership.
        s = crash(State(), BASE).state
        result = cleanup(s, BASE, None, None)
        self.assertEqual(result.reason, "cleanup-refused")
        self.assertEqual(result.catalog, BASE)
        self.assertEqual(result.state, s)
        self.assertEqual(cleanup(s, BASE, R1, None).reason, "cleanup-refused")

    def test_cleanup_only_proven_temp(self):
        a, b, c, d = self.stages()
        for t in (a, b):
            proof = OwnershipProof(R1, temp(R1), True, t.state.epoch)
            self.assertEqual(cleanup(t.state, t.catalog, R1, proof).reason,
                             "cleanup-refused")
            s = crash(t.state, t.catalog).state
            self.assertEqual(cleanup(s, t.catalog, R1, proof).reason, "cleanup-refused")
            proof = replace(proof, epoch=s.epoch)
            ok = cleanup(s, t.catalog, R1, proof)
            self.assertEqual(ok.reason, "owned-temp-only")
            self.assertEqual(ok.catalog, BASE)
            self.assertEqual(cleanup(s, ok.catalog, R1, proof).reason, "cleanup-refused")
            for bad in (None, replace(proof, verified=False), replace(proof, verified=1),
                        replace(proof, request=R2), replace(proof, object=final(R1)),
                        replace(proof, epoch=0), replace(proof, epoch=True)):
                r = cleanup(s, t.catalog, R1, bad)
                self.assertEqual(r.reason, "cleanup-refused")
                self.assertEqual(r.catalog, t.catalog)
            for substitute in (Entry(R1.temp_name, 4, Role.FOREIGN, "prepared-A"),
                               Entry(R1.temp_name, 4, Role.BACKUP, "prepared-A"),
                               replace(temp(R1), owner=2), replace(temp(R1), object_id=9),
                               replace(temp(R1), content="different")):
                cat = BASE + (substitute,)
                r = cleanup(s, cat, R1, proof)
                self.assertEqual(r.reason, "cleanup-refused")
                self.assertEqual(r.catalog, cat)
            cat = t.catalog + (Entry(R1.final_name, 9, Role.FOREIGN, "occupied"),)
            self.assertEqual(cleanup(s, cat, R1, proof).catalog, cat)
            # A refused new attempt changes the observation epoch: a proof
            # from before that entry cannot be replayed even for the old TMP.
            retry = begin(s, t.catalog, R2, True)
            self.assertEqual(retry.reason, "collision")
            self.assertEqual(cleanup(retry.state, retry.catalog, R1, proof).reason,
                             "cleanup-refused")
            fresh = replace(proof, epoch=retry.state.epoch)
            self.assertEqual(cleanup(retry.state, retry.catalog, R1, fresh).catalog,
                             BASE)
        for t in (c, d):
            s = crash(t.state, t.catalog).state
            proof = OwnershipProof(R1, temp(R1), True, s.epoch)
            r = cleanup(s, t.catalog, R1, proof)
            self.assertEqual(r.reason, "cleanup-refused")
            self.assertEqual(r.catalog, t.catalog)


if __name__ == "__main__":
    unittest.main(verbosity=2)
