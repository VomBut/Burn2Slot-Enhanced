# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-08a (#112): executable HOST contract for adapted-image comparison.

Run: python3 tests/test_adapted_compare_spec.py
Only synthetic bytes and already trusted current image, target and layout
evidence. No parsing, patching, device I/O, SAVE validation or write permission.
Canonical ordered half-open byte ranges [start, start+length) refer to
the prepared image. At least one image byte must remain immutable.
All mutable slots must live inside that image; padding to the last touched
sector is immutable FF. The supplied dump is exactly that touched extent,
not an arbitrary full-chip dump. A future layout extending outside the
prepared image needs an explicit revised contract, not a wider mask.
The trusted slot manifest is independent of the receipt being checked.
SHA-256 binds synthetic reference bytes, not authenticity or physical identity.
Freshness/identity of observations and actual NOR geometry are caller inputs.
"""

from dataclasses import dataclass, replace
from enum import Enum, auto
import hashlib
import unittest

MAX_ROM = 32 * 1024 * 1024
MAX_U32 = (1 << 32) - 1
SCHEMA = 1


class Mode(Enum):
    VERIFY = auto()
    AFTER_PLAY = auto()


class Outcome(Enum):
    FULL_MATCH = auto()
    IMMUTABLE_MATCH = auto()
    MISMATCH = auto()
    INVALID = auto()
    CANCELLED = auto()


@dataclass(frozen=True)
class Slot:
    start: int
    length: int


@dataclass(frozen=True)
class Target:
    identity: str
    session: str
    generation: int
    capacity: int
    sector: int
    current: bool = True


@dataclass(frozen=True)
class Image:
    length: int
    sha256: str
    transform: str


@dataclass(frozen=True)
class Layout:
    version: str
    slots: tuple


@dataclass(frozen=True)
class Receipt:
    schema: int
    image: Image
    target: Target
    layout: Layout
    complete: bool = True


@dataclass(frozen=True)
class Result:
    outcome: Outcome
    checked: int = 0
    skipped: int = 0
    first_bad: int = None
    reason: str = ""
    # No comparison, even a full match, demonstrates SAVE persistence.
    @property
    def save_persistence_proven(self):
        return False


def image_identity(data, transform):
    return Image(len(data), hashlib.sha256(data).hexdigest(), transform)


def touched_extent(size, target):
    if (not target.current or not target.identity or not target.session
            or type(target.generation) is not int or target.generation < 0
            or type(target.capacity) is not int or type(target.sector) is not int
            or not 0 < size <= target.capacity <= MAX_ROM
            or not 0 < target.sector <= target.capacity
            or target.capacity % target.sector):
        return None
    tail = (-size) % target.sector
    if tail > target.capacity - size:
        return None
    return size + tail


def valid_layout(layout, size):
    if not isinstance(layout, Layout) or not layout.version or not isinstance(layout.slots, tuple):
        return False
    end = total = 0
    for slot in layout.slots:
        if not isinstance(slot, Slot):
            return False
        # Explicit subtraction guards the bounded address arithmetic even
        # though Python integers themselves do not wrap.
        if (type(slot.start) is not int or type(slot.length) is not int
                or not 0 <= slot.start <= MAX_U32
                or not 0 < slot.length <= MAX_U32
                or slot.length > MAX_U32 - slot.start
                or slot.start > size or slot.length > size - slot.start
                or slot.start < end):
            return False
        end = slot.start + slot.length
        total += slot.length
    return total < size


def compare(mode, prepared, dump, expected_image, target,
            trusted_layout=None, receipt=None, stop_at=None):
    """stop_at is a synthetic cancellation boundary in [0, touched extent]."""
    if not isinstance(mode, Mode):
        return Result(Outcome.INVALID, reason="mode")
    if (not isinstance(expected_image, Image) or not expected_image.transform
            or image_identity(prepared, expected_image.transform) != expected_image):
        return Result(Outcome.INVALID, reason="image identity")
    extent = touched_extent(len(prepared), target)
    if extent is None:
        return Result(Outcome.INVALID, reason="target or geometry")
    if len(dump) != extent:
        return Result(Outcome.INVALID, reason="dump length")
    if stop_at is not None and (type(stop_at) is not int or not 0 <= stop_at <= extent):
        return Result(Outcome.INVALID, reason="cancellation boundary")

    slots = ()
    if mode is Mode.AFTER_PLAY:
        if not valid_layout(trusted_layout, len(prepared)):
            return Result(Outcome.INVALID, reason="trusted layout")
        if (not isinstance(receipt, Receipt) or type(receipt.schema) is not int
                or receipt.schema != SCHEMA or receipt.complete is not True
                or receipt.image != expected_image
                or receipt.target != target or receipt.layout != trusted_layout):
            return Result(Outcome.INVALID, reason="receipt")
        slots = trusted_layout.slots

    checked = skipped = index = 0
    for offset in range(extent):
        if stop_at == offset:
            return Result(Outcome.CANCELLED, checked, skipped)
        while index < len(slots) and offset >= slots[index].start + slots[index].length:
            index += 1
        if index < len(slots) and slots[index].start <= offset:
            skipped += 1
            continue
        expected = prepared[offset] if offset < len(prepared) else 0xff
        checked += 1
        if dump[offset] != expected:
            return Result(Outcome.MISMATCH, checked, skipped, offset)
    if stop_at == extent:
        return Result(Outcome.CANCELLED, checked, skipped)
    outcome = Outcome.FULL_MATCH if mode is Mode.VERIFY else Outcome.IMMUTABLE_MATCH
    return Result(outcome, checked, skipped)


class AdaptedCompareSpec(unittest.TestCase):
    def setUp(self):
        # Odd length, partial final sector, disjoint mutable ranges. Bytes
        # before/after each slot (including added immutable code) are distinct.
        self.prepared = bytes((i * 17 + 3) % 256 for i in range(33))
        self.image = image_identity(self.prepared, "synthetic-transform-v1")
        self.target = Target("board-A", "session-1", 4, 64, 16)
        self.layout = Layout("layout-v1", (Slot(5, 4), Slot(19, 5)))
        self.receipt = Receipt(SCHEMA, self.image, self.target, self.layout)
        self.dump = self.prepared + b"\xff" * 15

    def run_compare(self, mode=Mode.AFTER_PLAY, **overrides):
        args = dict(prepared=self.prepared, dump=self.dump,
                    expected_image=self.image, target=self.target,
                    trusted_layout=self.layout, receipt=self.receipt)
        args.update(overrides)
        return compare(mode, **args)

    @staticmethod
    def flip(data, offset):
        return data[:offset] + bytes([data[offset] ^ 1]) + data[offset+1:]

    def test_verify_full_extent_despite_receipt(self):
        for receipt in (None, self.receipt, replace(self.receipt, complete=False)):
            with self.subTest(receipt=receipt):
                result = self.run_compare(Mode.VERIFY, receipt=receipt)
                self.assertEqual(result, Result(Outcome.FULL_MATCH, 48))
                self.assertFalse(result.save_persistence_proven)
        for offset in range(len(self.dump)):
            with self.subTest(offset=offset):
                result = self.run_compare(Mode.VERIFY, dump=self.flip(self.dump, offset))
                self.assertEqual(result.outcome, Outcome.MISMATCH)
                self.assertEqual(result.first_bad, offset)
                self.assertEqual(result.skipped, 0)

    def test_after_play_every_byte_and_exact_slot_edges(self):
        # Independent byte-set oracle: not derived from model slot iteration.
        mutable = {5, 6, 7, 8, 19, 20, 21, 22, 23}
        for offset in range(len(self.dump)):
            with self.subTest(offset=offset):
                result = self.run_compare(dump=self.flip(self.dump, offset))
                if offset in mutable:
                    self.assertEqual(result, Result(Outcome.IMMUTABLE_MATCH, 39, 9))
                else:
                    self.assertEqual(result.outcome, Outcome.MISMATCH)
                    self.assertEqual(result.first_bad, offset)
                self.assertFalse(result.save_persistence_proven)
        changed = bytes(b ^ 1 if i in mutable else b for i, b in enumerate(self.dump))
        self.assertEqual(self.run_compare(dump=changed),
                         Result(Outcome.IMMUTABLE_MATCH, 39, 9))
        # A change inside a slot cannot hide the next immutable mismatch.
        self.assertEqual(self.run_compare(dump=self.flip(changed, 9)).first_bad, 9)

    def test_manifest_boundaries_and_adjacent_slots(self):
        for slots, allowed in (
            ((Slot(0, 1), Slot(32, 1)), {0, 32}),
            ((Slot(5, 4), Slot(9, 2)), {5, 6, 7, 8, 9, 10}),
            ((), set()),
        ):
            layout = replace(self.layout, slots=slots)
            receipt = replace(self.receipt, layout=layout)
            for offset in range(len(self.dump)):
                with self.subTest(slots=slots, offset=offset):
                    result = self.run_compare(trusted_layout=layout, receipt=receipt,
                                              dump=self.flip(self.dump, offset))
                    self.assertEqual(result.outcome, Outcome.IMMUTABLE_MATCH
                                     if offset in allowed else Outcome.MISMATCH)
                    if offset in allowed:
                        self.assertEqual(result.skipped, len(allowed))
                        self.assertEqual(result.checked, len(self.dump) - len(allowed))
                    else:
                        self.assertEqual(result.first_bad, offset)

    def test_invalid_layout_even_if_receipt_matches(self):
        for slots in (
            (Slot(5, 0),), (Slot(-1, 1),), (Slot(5, -1),),
            (Slot(32, 2),), (Slot(33, 1),), (Slot(48, 1),),
            (Slot(MAX_U32, 2),), (Slot(1 << 32, 1),),
            (Slot(0, 1 << 32),), (Slot(1, MAX_U32),),
            (Slot(5, 4), Slot(8, 2)), (Slot(5, 4), Slot(5, 4)),
            (Slot(19, 5), Slot(5, 4)), (Slot(0, 33),),
            (Slot(0, 16), Slot(16, 17)), (Slot(True, 1),),
            (Slot(1, 1.0),), (None,),
        ):
            layout = replace(self.layout, slots=slots)
            with self.subTest(slots=slots):
                self.assertEqual(self.run_compare(
                    trusted_layout=layout, receipt=replace(self.receipt, layout=layout)),
                    Result(Outcome.INVALID, reason="trusted layout"))
        empty_version = replace(self.layout, version="")
        for layout in (None, empty_version):
            self.assertEqual(self.run_compare(trusted_layout=layout),
                             Result(Outcome.INVALID, reason="trusted layout"))

    def test_receipt_missing_incomplete_stale_or_wrong(self):
        wrong_target = (
            replace(self.target, identity="board-B"),
            replace(self.target, session="session-2"),
            replace(self.target, generation=5),
            replace(self.target, capacity=32),
            replace(self.target, sector=8),
            replace(self.target, current=False),
        )
        wrong_image = (
            replace(self.image, length=32),
            replace(self.image, sha256="0" * 64),
            replace(self.image, transform="synthetic-transform-v2"),
        )
        wrong_layout = (
            replace(self.layout, version="layout-v2"),
            replace(self.layout, slots=()),
            replace(self.layout, slots=self.layout.slots[:1]),
            replace(self.layout, slots=(Slot(4, 5), self.layout.slots[1])),
            replace(self.layout, slots=self.layout.slots + (Slot(28, 1),)),
        )
        receipts = [None, replace(self.receipt, schema=2),
                    replace(self.receipt, complete=False),
                    replace(self.receipt, schema=True),
                    replace(self.receipt, complete=1)]
        receipts += [replace(self.receipt, target=t) for t in wrong_target]
        receipts += [replace(self.receipt, image=i) for i in wrong_image]
        receipts += [replace(self.receipt, layout=l) for l in wrong_layout]
        for receipt in receipts:
            with self.subTest(receipt=receipt):
                self.assertEqual(self.run_compare(receipt=receipt),
                                 Result(Outcome.INVALID, reason="receipt"))

    def test_reference_and_target_must_be_current(self):
        changed = self.flip(self.prepared, 0)
        for mode in Mode:
            with self.subTest(mode=mode):
                self.assertEqual(self.run_compare(mode, prepared=changed),
                                 Result(Outcome.INVALID, reason="image identity"))
                self.assertEqual(self.run_compare(mode, expected_image=replace(self.image, transform="")),
                                 Result(Outcome.INVALID, reason="image identity"))
            for target in (
                replace(self.target, current=False),
                replace(self.target, identity=""),
                replace(self.target, session=""),
                replace(self.target, generation=-1),
                replace(self.target, capacity=32),
                replace(self.target, capacity=MAX_ROM+1),
                replace(self.target, sector=0),
                replace(self.target, sector=17),
            ):
                with self.subTest(mode=mode, target=target):
                    self.assertEqual(self.run_compare(mode, target=target),
                                     Result(Outcome.INVALID, reason="target or geometry"))

    def test_dump_exact_length_and_tail(self):
        for mode in Mode:
            for data in (b"", self.dump[:32], self.dump[:-1],
                         self.dump + b"\xff", self.dump + b"\x00"):
                with self.subTest(mode=mode, length=len(data)):
                    self.assertEqual(self.run_compare(mode, dump=data),
                                     Result(Outcome.INVALID, reason="dump length"))
            self.assertEqual(self.run_compare(mode, dump=self.flip(self.dump, 33)).first_bad, 33)
            self.assertEqual(self.run_compare(mode, dump=self.flip(self.dump, 47)).first_bad, 47)
        # Exact sector alignment must not invent an extra sector.
        prepared = self.prepared[:32]
        image = image_identity(prepared, self.image.transform)
        result = self.run_compare(Mode.VERIFY, prepared=prepared,
                                  expected_image=image, dump=prepared)
        self.assertEqual(result, Result(Outcome.FULL_MATCH, 32))

    def test_cancel_every_boundary_including_skipped_and_final(self):
        for mode in Mode:
            for boundary in range(len(self.dump)+1):
                with self.subTest(mode=mode, boundary=boundary):
                    result = self.run_compare(mode, stop_at=boundary)
                    self.assertEqual(result.outcome, Outcome.CANCELLED)
                    self.assertEqual(result.checked + result.skipped, boundary)
                    self.assertFalse(result.save_persistence_proven)
            self.assertEqual(self.run_compare(mode, stop_at=-1).outcome, Outcome.INVALID)
            self.assertEqual(self.run_compare(mode, stop_at=49).outcome, Outcome.INVALID)
        # A detected error remains an error; a later cancellation cannot
        # retroactively hide the first immutable mismatch.
        result = self.run_compare(dump=self.flip(self.dump, 9), stop_at=10)
        self.assertEqual(result.outcome, Outcome.MISMATCH)
        self.assertEqual(result.first_bad, 9)

    def test_geometry_and_checked_arithmetic_limits(self):
        maximum = Target("board-A", "session-1", 0, MAX_ROM, 128*1024)
        for size, expected in ((1, 128*1024), (MAX_ROM-1, MAX_ROM),
                               (MAX_ROM, MAX_ROM), (MAX_ROM+1, None), (0, None)):
            with self.subTest(size=size):
                self.assertEqual(touched_extent(size, maximum), expected)
        self.assertTrue(valid_layout(Layout("v1", (Slot(MAX_ROM-1, 1),)), MAX_ROM))
        self.assertFalse(valid_layout(Layout("v1", (Slot(MAX_ROM-1, 2),)), MAX_ROM))
        # Unsupported mode never silently behaves like an unmasked comparison.
        self.assertEqual(self.run_compare(mode="VERIFY").outcome, Outcome.INVALID)


if __name__ == "__main__":
    unittest.main(verbosity=2)
