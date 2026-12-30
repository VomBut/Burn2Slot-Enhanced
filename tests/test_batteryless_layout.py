# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-09 #80: executable, read-only Batteryless NOR layout contract.

Run: python3 tests/test_batteryless_layout.py
All addresses are synthetic byte offsets, with half-open intervals [start,end).
No ROM, SAVE, files, hardware commands or write authorization. The model
validates a proposed layout, does not find free space or prove physical
geometry. A complete current occupancy map, independently verified geometry,
non-aliasing erase units and GBA-mode NOR access are supplied prerequisites.
Uniform and mixed erase regions are hypothetical; current firmware support
for a geometry must be established separately. Metadata length is a synthetic
input, NOT the on-disk format or a guarantee of atomicity (#83 / M06-11).
"""
from dataclasses import dataclass, replace
from itertools import product
import unittest

KIB = 1024
MIB = 1024*KIB
CAPACITIES = (8*MIB, 16*MIB, 32*MIB)
SRAM_SIZES = tuple(2**n for n in range(8, 17))
ERASE_SIZES = tuple(2**n for n in range(12, 20))


@dataclass(frozen=True)
class Span:
    start: int
    length: int

    @property
    def end(self):
        return self.start + self.length


@dataclass(frozen=True)
class Profile:
    capacity: int
    addressed: int
    # Tuple of (number of consecutive erase units, bytes per unit).
    regions: tuple
    confirmed: bool = True
    fresh: bool = True
    independent: bool = True
    gba_access: bool = True
    occupancy_complete: bool = True
    sram_verified: bool = True
    sram_bytes: int = 64*KIB


@dataclass(frozen=True)
class Layout:
    rom: Span
    patch: Span
    slots: tuple
    occupied: tuple = ()
    save_bytes: int = 32*KIB
    metadata_bytes: int = 64
    mode: str = "batteryless"
    game_certain: bool = True


def bounded(span, limit):
    # Check by subtraction before computing an end; transferable to fixed-
    # width arithmetic without wrapped addition. bool is not an address.
    return (type(span.start) is int and type(span.length) is int
            and 0 <= span.start < limit and 0 < span.length <= limit-span.start)


def boundaries(p):
    """Exact byte boundaries of independently erasable units or None."""
    if (type(p.capacity) is not int or type(p.addressed) is not int
            or p.capacity not in CAPACITIES or p.addressed != p.capacity):
        return None
    if not p.regions:
        return None
    cuts = {0}
    cursor = 0
    for count, size in p.regions:
        if (type(count) is not int or type(size) is not int
                or size not in ERASE_SIZES or not 0 < count <= (p.capacity-cursor)//size):
            return None
        # count bounded before expansion, including hostile large integers.
        for _ in range(count):
            cursor += size
            cuts.add(cursor)
    return cuts if cursor == p.capacity else None


def check_layout(p, l):
    """A candidate for further review, or an explicit refusal reason."""
    if l.mode != "batteryless":
        return "mode-refused"
    if not l.game_certain or l.save_bytes not in SRAM_SIZES:
        return "save-refused"
    if not (p.sram_verified and p.sram_bytes in SRAM_SIZES
            and l.save_bytes <= p.sram_bytes):
        return "sram-refused"
    if not (p.confirmed and p.fresh and p.independent and p.gba_access
            and p.occupancy_complete):
        return "profile-refused"
    cuts = boundaries(p)
    if cuts is None:
        return "geometry-refused"
    if l.rom.start != 0 or len(l.slots) != 2:
        return "shape-refused"
    all_spans = (l.rom, l.patch) + l.slots + l.occupied
    if not all(bounded(s, p.capacity) for s in all_spans):
        return "bounds-refused"
    # Entire mutable slots must consist of whole erase units, not merely
    # byte-disjoint payloads. Immutable ROM/patch may share a sector.
    if any(s.start not in cuts or s.end not in cuts for s in l.slots):
        return "erase-refused"
    if type(l.metadata_bytes) is not int or not 0 < l.metadata_bytes <= p.capacity:
        return "metadata-refused"
    if any(l.save_bytes > s.length or l.metadata_bytes > s.length-l.save_bytes
           for s in l.slots):
        return "capacity-refused"
    # Compare half-open intervals including reservations and the *full*
    # mutable erase areas, not only data length. Adjacent ranges are fine.
    ordered = sorted(all_spans, key=lambda s: s.start)
    if any(a.end > b.start for a, b in zip(ordered, ordered[1:])):
        return "overlap-refused"
    return "layout-candidate"


def uniform(capacity, sector):
    return Profile(capacity, capacity, ((capacity//sector, sector),))


def tail_fixture(p, sector, save_bytes, metadata=64):
    """Synthetic exact-fit fixture; not a production placement algorithm."""
    unit_count = (save_bytes+metadata+sector-1)//sector
    slot_bytes = unit_count*sector
    a = p.capacity-2*slot_bytes
    b = p.capacity-slot_bytes
    return Layout(Span(0, a-1024), Span(a-1024, 1024),
                  (Span(a, slot_bytes), Span(b, slot_bytes)),
                  save_bytes=save_bytes, metadata_bytes=metadata)


class BatterylessLayout(unittest.TestCase):
    def test_uniform_exact_fit_matrix(self):
        # 3 capacities × 5 sector sizes × 4 SAVE sizes × 3 boundaries.
        for cap, sector, save in product(CAPACITIES,
                                         (4*KIB, 32*KIB, 64*KIB, 128*KIB, 512*KIB),
                                         (256, 512, 8*KIB, 64*KIB)):
            p = uniform(cap, sector)
            l = tail_fixture(p, sector, save)
            for delta, expected in ((-1, "layout-candidate"),
                                    (0, "layout-candidate"),
                                    (1, "overlap-refused")):
                with self.subTest(cap=cap, sector=sector, save=save, delta=delta):
                    changed = replace(l, patch=replace(l.patch, length=l.patch.length+delta))
                    self.assertEqual(check_layout(p, changed), expected)
            self.assertEqual(l.slots[1].end, cap)

    def test_mixed_geometry_and_exact_boundary(self):
        cap = 8*MIB
        # 64 KiB of small units, then large units. Both regions participate.
        p = Profile(cap, cap, ((8, 8*KIB), (127, 64*KIB)))
        l = Layout(Span(0, 46*KIB), Span(46*KIB, 2*KIB),
                   (Span(48*KIB, 8*KIB), Span(56*KIB, 8*KIB+64*KIB)),
                   save_bytes=512)
        self.assertEqual(check_layout(p, l), "layout-candidate")
        # A 64 KiB boundary formula alone would discard real small boundaries;
        # conversely 72 KiB is not a valid boundary in the large region.
        wrong = replace(l, slots=(l.slots[0], Span(56*KIB, 16*KIB)))
        self.assertEqual(check_layout(p, wrong), "erase-refused")
        # Missing or extra erase unit makes the profile invalid.
        for regions in (((8, 8*KIB), (126, 64*KIB)),
                        ((8, 8*KIB), (128, 64*KIB))):
            self.assertEqual(check_layout(replace(p, regions=regions), l), "geometry-refused")

    def test_no_two_independent_erase_units(self):
        p = uniform(8*MIB, 64*KIB)
        l = tail_fixture(p, 64*KIB, 512)
        # Two disjoint byte ranges in one erase unit cannot coexist safely.
        last = 8*MIB-64*KIB
        tiny = replace(l, slots=(Span(last, 1024), Span(last+1024, 1024)))
        self.assertEqual(check_layout(p, tiny), "erase-refused")
        a, b = l.slots
        self.assertEqual(check_layout(p, replace(l, slots=(a, a))), "overlap-refused")
        for partial in (Span(a.start+1, a.length-1), Span(a.start, a.length-1)):
            self.assertEqual(check_layout(p, replace(l, slots=(partial, b))), "erase-refused")
        self.assertEqual(check_layout(p, replace(l, slots=(b, a))), "layout-candidate")
        # The game plus code leaves exactly ONE sector, not two.
        one_free = replace(l, patch=Span(l.patch.start, l.patch.length+a.length))
        self.assertEqual(check_layout(p, one_free), "overlap-refused")
        full = replace(l, patch=Span(l.patch.start, p.capacity-l.patch.start))
        self.assertEqual(check_layout(p, full), "overlap-refused")
        self.assertEqual(check_layout(p, replace(l, slots=(b,))), "shape-refused")
        self.assertEqual(check_layout(p, replace(l, slots=(a, b, b))), "shape-refused")

    def test_occupied_and_immutable_regions(self):
        p = uniform(16*MIB, 128*KIB)
        l = tail_fixture(p, 128*KIB, 8*KIB)
        a, b = l.slots
        # A single occupied byte anywhere in a slot blocks its entire erase.
        for location in (a.start, a.end-1, b.start, b.end-1):
            self.assertEqual(check_layout(p, replace(l, occupied=(Span(location, 1),))),
                             "overlap-refused")
        self.assertEqual(check_layout(p, replace(l, rom=Span(0, l.rom.length+1))),
                         "overlap-refused")
        self.assertEqual(check_layout(p, replace(l, patch=Span(a.start, 1))),
                         "overlap-refused")
        # A reservation in a genuine gap is not a conflict.
        gap = replace(l, rom=Span(0, l.rom.length-1),
                      occupied=(Span(l.rom.end-1, 1),))
        self.assertEqual(check_layout(p, gap), "layout-candidate")
        self.assertEqual(check_layout(p, replace(l, occupied=(Span(l.rom.end-1, 1),))),
                         "overlap-refused")

    def test_metadata_and_payload_capacity(self):
        p = uniform(8*MIB, 64*KIB)
        l = tail_fixture(p, 64*KIB, 64*KIB)
        # 64 KiB SAVE plus metadata does not fit in one 64 KiB erase unit.
        a, b = l.slots
        for slots in ((Span(a.start, 64*KIB), b), (a, Span(b.start, 64*KIB))):
            self.assertEqual(check_layout(p, replace(l, slots=slots)), "capacity-refused")
        self.assertEqual(check_layout(p, replace(l, metadata_bytes=64*KIB)),
                         "layout-candidate")
        self.assertEqual(check_layout(p, replace(l, metadata_bytes=64*KIB+1)),
                         "capacity-refused")
        for meta in (0, -1, 2**32):
            self.assertEqual(check_layout(p, replace(l, metadata_bytes=meta)),
                             "metadata-refused")

    def test_unverified_mirrored_or_stale_profile(self):
        p = uniform(32*MIB, 128*KIB)
        l = tail_fixture(p, 128*KIB, 32*KIB)
        for field in ("confirmed", "fresh", "independent", "gba_access", "occupancy_complete"):
            with self.subTest(field=field):
                self.assertEqual(check_layout(replace(p, **{field: False}), l),
                                 "profile-refused")
        # 32 MiB advertised, 16 MiB actually addressable: no modulo aliasing.
        for addressed in (16*MIB, 32*MIB+1, float(32*MIB)):
            self.assertEqual(check_layout(replace(p, addressed=addressed), l), "geometry-refused")
        self.assertEqual(check_layout(replace(p, sram_verified=False), l), "sram-refused")
        self.assertEqual(check_layout(replace(p, sram_bytes=16*KIB), l), "sram-refused")
        for g in (replace(l, game_certain=False), replace(l, save_bytes=0),
                  replace(l, save_bytes=128*KIB)):
            self.assertEqual(check_layout(p, g), "save-refused")
        for mode in ("ordinary", "back", "auto-battery"):
            self.assertEqual(check_layout(p, replace(l, mode=mode)), "mode-refused")

    def test_bounds_and_overflow(self):
        p = uniform(32*MIB, 128*KIB)
        l = tail_fixture(p, 128*KIB, 512)
        a, b = l.slots
        for bad in (Span(-1, 1), Span(p.capacity, 1), Span(p.capacity-1, 2),
                    Span(2**32-1, 2), Span(0, 2**32+1),
                    Span(0, 0), Span(0, -1), Span(True, 1)):
            with self.subTest(bad=bad):
                self.assertEqual(check_layout(p, replace(l, patch=bad)), "bounds-refused")
                self.assertEqual(check_layout(p, replace(l, slots=(a, bad))), "bounds-refused")
                self.assertEqual(check_layout(p, replace(l, occupied=(bad,))), "bounds-refused")
        self.assertEqual(check_layout(p, replace(l, rom=Span(1, l.rom.length))),
                         "shape-refused")
        for regions in ((), ((0, 128*KIB),), ((1, 0),), ((1, -1),),
                        ((1, 3*KIB),), ((2**32, 128*KIB),),
                        ((-1, 128*KIB),), ((256, 128*KIB), (1, 4*KIB))):
            self.assertEqual(check_layout(replace(p, regions=regions), l), "geometry-refused")
        oversized = uniform(64*MIB, 128*KIB)
        self.assertEqual(check_layout(oversized, l), "geometry-refused")


if __name__ == "__main__":
    unittest.main(verbosity=2)
