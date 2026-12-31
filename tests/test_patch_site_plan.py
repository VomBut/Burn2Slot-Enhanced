# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-06b (#132): all-or-nothing patch-site planning, synthetic HOST only.

Run: python3 -B tests/test_patch_site_plan.py

#81 checks adaptation eligibility; this model assumes independently approved
source identity and a versioned recipe with exact original/replacement bytes
and disjoint allowed code/data ranges. It verifies geometry and the entire
plan before any result is constructed. No disassembly, real game patches,
ARM/Thumb instruction encoding, signature search, library detection, ROM
growth, streaming or device/filesystem access. #133 applies a ready plan;
#110 verifies the resulting separate file. No permission to write a cart.

The relative-transfer descriptor is a *synthetic* range contract: the
recipe supplies the destination entry and the base bias, alignment, unit
and inclusive signed displacement limits. This checks arithmetic only; it
does not prove control-flow validity or that any replacement bytes encode a
valid instruction. Real descriptors require separate verified evidence.
Independent source identity/recipe approval cannot be inferred from a
candidate's self-declared metadata or invented by this model.
"""
from dataclasses import dataclass, replace
from enum import Enum
from hashlib import sha256
import unittest

MAX_ROM = 32 * 1024 * 1024
U32_MAX = (1 << 32) - 1
S32_MIN = -(1 << 31)
S32_MAX = (1 << 31) - 1


class Kind(Enum):
    CODE = "synthetic-code"
    DATA = "synthetic-data"


@dataclass(frozen=True)
class Identity:
    version: str
    size: int
    digest: bytes


@dataclass(frozen=True)
class Evidence:
    identity: Identity
    independently_verified: bool = False
    already_patched: bool = False


@dataclass(frozen=True)
class Region:
    name: str
    kind: Kind
    offset: int
    size: int


@dataclass(frozen=True)
class Transfer:
    target_region: str
    target: int
    target_size: int
    pc_bias: int
    unit: int
    min_units: int
    max_units: int


@dataclass(frozen=True)
class Site:
    name: str
    region: str
    kind: Kind
    offset: int
    alignment: int
    before: bytes
    after: bytes
    transfer: Transfer | None = None


@dataclass(frozen=True)
class Recipe:
    name: str
    identity: Identity
    transform: str
    regions: tuple
    sites: tuple
    independently_verified: bool = False


@dataclass(frozen=True)
class Edit:
    offset: int
    before: bytes
    after: bytes


@dataclass(frozen=True)
class Plan:
    source: Identity
    recipe: str
    transform: str
    edits: tuple  # immutable, ascending, non-overlapping


class PlanError(ValueError):
    pass


def tag(value):
    return type(value) is str and bool(value.strip())


def uint(value):
    return type(value) is int and 0 <= value <= U32_MAX


def signed(value):
    return type(value) is int and S32_MIN <= value <= S32_MAX


def checked_add(a, b):
    if not uint(a) or not uint(b) or b > U32_MAX-a:
        raise PlanError("unsigned 32-bit overflow or invalid offset")
    return a+b


def span_end(offset, length, bound):
    if not uint(length) or length == 0:
        raise PlanError("empty or invalid span")
    end = checked_add(offset, length)
    if end > bound:
        raise PlanError("span outside complete source")
    return end


def inside(region, offset, length, bound):
    end = span_end(offset, length, bound)
    if offset < region.offset or end > checked_add(region.offset, region.size):
        raise PlanError("span crosses allowed region")
    return end


def aligned(kind, offset, length, alignment):
    if (type(alignment) is not int or alignment not in (1, 2, 4)
            or (kind is Kind.CODE and alignment == 1)
            or offset % alignment or length % alignment):
        raise PlanError("invalid site alignment")


def select_recipe(evidence, candidates, transform):
    if type(candidates) is not tuple or any(type(r) is not Recipe for r in candidates):
        raise PlanError("no explicit recipe set")
    if not tag(transform):
        raise PlanError("unknown transform version")
    # Count ALL matches before filtering on approval; duplicate/conflicting
    # records are ambiguous, even if only one claims to be verified.
    matches = [r for r in candidates
               if r.identity == evidence.identity and r.transform == transform]
    if len(matches) != 1:
        raise PlanError("unknown or ambiguous recipe")
    r = matches[0]
    if r.independently_verified is not True or not tag(r.name):
        raise PlanError("recipe not independently verified")
    return r


def validated_regions(regions, bound):
    if type(regions) is not tuple or not regions:
        raise PlanError("missing allowed regions")
    by_name = {}
    for r in regions:
        if (type(r) is not Region or not tag(r.name) or r.name in by_name
                or type(r.kind) is not Kind):
            raise PlanError("invalid or duplicate region")
        span_end(r.offset, r.size, bound)
        by_name[r.name] = r
    last_end = 0
    for r in sorted(regions, key=lambda v: v.offset):
        if r.offset < last_end:
            raise PlanError("overlapping allowed regions")
        last_end = checked_add(r.offset, r.size)
    return by_name


def checked_transfer(site, by_name, bound):
    x = site.transfer
    if x is None:
        return
    if (type(x) is not Transfer or site.kind is not Kind.CODE
            or not tag(x.target_region) or x.target_region not in by_name
            or by_name[x.target_region].kind is not Kind.CODE):
        raise PlanError("invalid transfer or target kind")
    if (type(x.unit) is not int or x.unit not in (2, 4)
            or not signed(x.min_units) or not signed(x.max_units)
            or x.min_units > x.max_units):
        raise PlanError("invalid transfer range descriptor")
    target_region = by_name[x.target_region]
    inside(target_region, x.target, x.target_size, bound)
    aligned(Kind.CODE, x.target, x.target_size, x.unit)
    base = checked_add(site.offset, x.pc_bias)
    if base > bound or base % x.unit:
        raise PlanError("transfer base outside source or misaligned")
    # Do not unsigned-wrap a backwards transfer.
    delta = x.target-base
    if delta % x.unit:
        raise PlanError("unaligned transfer displacement")
    units = delta//x.unit
    if not x.min_units <= units <= x.max_units:
        raise PlanError("transfer outside declared range")


def plan_sites(source, evidence, candidates, transform):
    """Return a complete immutable plan or raise; never modify the source."""
    if (type(source) not in (bytes, bytearray) or not 0 < len(source) <= MAX_ROM
            or type(evidence) is not Evidence
            or evidence.independently_verified is not True
            or evidence.already_patched is not False):
        raise PlanError("unverified, already patched or invalid source")
    snapshot = bytes(source)
    identity = evidence.identity
    if (type(identity) is not Identity or not tag(identity.version)
            or not uint(identity.size) or identity.size != len(snapshot)
            or type(identity.digest) is not bytes or len(identity.digest) != 32
            or sha256(snapshot).digest() != identity.digest):
        raise PlanError("source identity changed or invalid")
    recipe = select_recipe(evidence, candidates, transform)
    by_name = validated_regions(recipe.regions, identity.size)
    if type(recipe.sites) is not tuple or not recipe.sites:
        raise PlanError("empty or invalid site set")
    names = set()
    edits = []
    for s in recipe.sites:
        if (type(s) is not Site or not tag(s.name) or s.name in names
                or type(s.kind) is not Kind or not tag(s.region)
                or s.region not in by_name or by_name[s.region].kind is not s.kind):
            raise PlanError("unknown, duplicate or incompatible site")
        names.add(s.name)
        if (type(s.before) is not bytes or type(s.after) is not bytes
                or not s.before or len(s.before) != len(s.after)
                or s.before == s.after):
            raise PlanError("empty, resizing or no-op edit")
        end = inside(by_name[s.region], s.offset, len(s.before), identity.size)
        aligned(s.kind, s.offset, len(s.before), s.alignment)
        if snapshot[s.offset:end] != s.before:
            raise PlanError("expected original bytes differ")
        checked_transfer(s, by_name, identity.size)
        edits.append(Edit(s.offset, s.before, s.after))
    edits.sort(key=lambda e: e.offset)
    last_end = 0
    for edit in edits:
        # Reject ALL overlaps, even identical writes. Adjacent is fine.
        if edit.offset < last_end:
            raise PlanError("intersecting edits")
        last_end = checked_add(edit.offset, len(edit.before))
    return Plan(identity, recipe.name, recipe.transform, tuple(edits))


# Only a synthetic fixture and test oracle. No game data or real opcodes.
def fixture():
    data = bytes((i*37+11) & 255 for i in range(256))
    identity = Identity("artificial-source-v1", len(data), sha256(data).digest())
    evidence = Evidence(identity, True)
    regions = (
        Region("prior", Kind.CODE, 0, 16),
        Region("origin", Kind.CODE, 24, 24),
        Region("destination", Kind.CODE, 64, 64),
        Region("data", Kind.DATA, 160, 64),
        Region("tail", Kind.DATA, 224, 32),
    )
    # Toy displacement domain: base 36, unit 2, inclusive -12..30 units.
    transfer = Transfer("destination", 80, 2, 4, 2, -12, 30)
    sites = (
        Site("data-cell", "data", Kind.DATA, 168, 1, data[168:173], b"hello"),
        Site("toy-jump", "origin", Kind.CODE, 32, 2, data[32:36], b"JUMP", transfer),
        Site("toy-code", "origin", Kind.CODE, 40, 4, data[40:44], b"CODE"),
    )
    recipe = Recipe("artificial-recipe", identity, "transform-v3", regions, sites, True)
    return data, evidence, recipe


def reference_copy(source, plan):
    """Test-only whole-buffer oracle, not #133's streaming implementation."""
    image = bytes(source)
    if len(image) != plan.source.size or sha256(image).digest() != plan.source.digest:
        raise PlanError("test consumer source changed")
    result = bytearray(image)
    for edit in plan.edits:
        assert image[edit.offset:edit.offset+len(edit.before)] == edit.before
        result[edit.offset:edit.offset+len(edit.before)] = edit.after
    return bytes(result)


class PlanTests(unittest.TestCase):
    accepted = rejected = 0

    def setUp(self):
        self.data, self.evidence, self.recipe = fixture()
        self.source = bytearray(self.data)

    def run_plan(self, recipe=None, *, evidence=None, candidates=None,
                 transform="transform-v3", source=None):
        if source is None:
            source = self.source
        if candidates is None:
            candidates = (recipe if recipe is not None else self.recipe,)
        if evidence is None:
            evidence = self.evidence
        return plan_sites(source, evidence, candidates, transform)

    def reject(self, recipe=None, **kwargs):
        source = kwargs.get("source", self.source)
        if source is None:
            source = self.source
        before = bytes(source)  # all refusal cases hold bytes/bytearray input
        with self.assertRaises(PlanError):
            self.run_plan(recipe, **kwargs)
        self.assertEqual(bytes(source), before, "refusal modified original")
        type(self).rejected += 1

    def accept(self, recipe=None, **kwargs):
        source = kwargs.get("source", self.source)
        if source is None:
            source = self.source
        before = bytes(source)
        plan = self.run_plan(recipe, **kwargs)
        self.assertEqual(bytes(source), before, "planning modified original")
        self.assertIs(type(plan.edits), tuple)
        self.assertEqual(plan.edits, tuple(sorted(plan.edits, key=lambda e: e.offset)))
        self.assertEqual(plan.source.digest, sha256(before).digest())
        type(self).accepted += 1
        return plan

    def edit_site(self, index, **changes):
        sites = list(self.recipe.sites)
        sites[index] = replace(sites[index], **changes)
        return replace(self.recipe, sites=tuple(sites))

    def with_transfer(self, **changes):
        s = self.recipe.sites[1]
        return self.edit_site(1, transfer=replace(s.transfer, **changes))

    def one_site(self, offset, size, region="data"):
        before = self.data[offset:offset+size]
        after = bytes(x ^ 255 for x in before)
        return Site("one", region, Kind.DATA, offset, 1, before, after)

    def test_complete_copy_original_unchanged_and_repeated_application(self):
        p = self.accept()
        self.assertEqual(p.recipe, self.recipe.name)
        self.assertEqual(p.transform, self.recipe.transform)
        self.assertEqual(p.edits, (Edit(32, self.data[32:36], b"JUMP"),
                                  Edit(40, self.data[40:44], b"CODE"),
                                  Edit(168, self.data[168:173], b"hello")))
        result = reference_copy(self.source, p)
        oracle = self.data[:32]+b"JUMP"+self.data[36:40]+b"CODE"+self.data[44:168]+b"hello"+self.data[173:]
        self.assertEqual(result, oracle)
        self.assertEqual(len(result), len(self.data))
        self.assertEqual(self.source, self.data)
        # Unsorted identical set makes the same plan, never a partial output.
        self.assertEqual(self.accept(replace(self.recipe, sites=self.recipe.sites[::-1])), p)
        self.reject(source=bytearray(result))
        self.reject(evidence=replace(self.evidence, already_patched=True))
        # Stale source changed outside all edited spans must still be rejected.
        changed = self.source.copy()
        changed[255] ^= 1
        self.reject(source=changed)
        with self.assertRaises(PlanError):
            reference_copy(changed, p)

    def test_identity_version_and_recipe_ambiguity(self):
        for e in (replace(self.evidence, independently_verified=False),
                  replace(self.evidence, independently_verified=1),
                  replace(self.evidence, already_patched=True),
                  replace(self.evidence, identity=replace(self.evidence.identity, version="")),
                  replace(self.evidence, identity=replace(self.evidence.identity, size=255)),
                  replace(self.evidence, identity=replace(self.evidence.identity, digest=b"\0"*32)),
                  replace(self.evidence, identity=replace(self.evidence.identity, digest=b"")),
                  replace(self.evidence, identity=replace(self.evidence.identity, version="v2"))):
            self.reject(evidence=e)
        for recipe in (replace(self.recipe, independently_verified=False),
                       replace(self.recipe, name=""),
                       replace(self.recipe, transform="wrong-version")):
            self.reject(recipe)
        for transform in ("", "unknown", None):
            self.reject(transform=transform)
        self.reject(candidates=())
        self.reject(candidates=[self.recipe])
        self.reject(candidates=(self.recipe, self.recipe))
        self.reject(candidates=(self.recipe, replace(self.recipe, name="duplicate", independently_verified=False)))
        self.reject(candidates=(self.recipe, self.edit_site(0, after=b"other")))
        self.accept(candidates=(replace(self.recipe, transform="unrelated"), self.recipe))
        self.accept(source=self.data)
        self.reject(source=b"")
        self.reject(source=self.data[:-1])
        self.reject(source=self.data+b"\0")

    def test_bad_regions_sites_and_atomic_late_failure(self):
        regs = self.recipe.regions
        for region in (replace(regs[-1], name="data"),
                       replace(regs[-1], offset=220),  # overlap four bytes
                       replace(regs[-1], offset=225),  # crosses EOF
                       replace(regs[-1], size=0),
                       replace(regs[-1], offset=-1),
                       replace(regs[-1], offset=U32_MAX, size=2),
                       replace(regs[-1], kind="data")):
            self.reject(replace(self.recipe, regions=regs[:-1]+(region,)))
        self.reject(replace(self.recipe, regions=()))
        self.reject(replace(self.recipe, sites=()))
        # Last site fails after two valid sites were inspected. No plan
        # escapes, and not a single source byte changes.
        for change in (dict(before=b"bad!"), dict(after=b"\x01"),
                       dict(before=b"", after=b""), dict(after=self.recipe.sites[2].before),
                       dict(offset=42), dict(offset=U32_MAX), dict(offset=True),
                       dict(alignment=1), dict(kind=Kind.DATA),
                       dict(region="data"), dict(name="toy-jump")):
            self.reject(self.edit_site(2, **change))
        # Independently matching code bytes and alignment, but the last
        # two bytes leave the approved code region.
        self.reject(self.edit_site(2, offset=46, alignment=2,
                                   before=self.data[46:50], after=b"edge"))
        # Even with a new independent image digest, recipe's original-byte
        # expectation at the changed site must be checked.
        changed = self.source.copy()
        changed[40] ^= 1
        ident = replace(self.evidence.identity, digest=sha256(changed).digest())
        self.reject(replace(self.recipe, identity=ident),
                    evidence=replace(self.evidence, identity=ident), source=changed)
        # Region ending at EOF is legal and exact final byte is included.
        tail = self.one_site(255, 1, "tail")
        p = self.accept(replace(self.recipe, sites=(tail,)))
        self.assertEqual(reference_copy(self.source, p)[-1], self.data[-1] ^ 255)
        self.reject(replace(self.recipe, sites=(replace(tail, before=tail.before+b"\0", after=b"ab"),)))

    def test_all_near_region_boundaries(self):
        for offset in range(156, 229):
            for width in range(1, 9):
                recipe = replace(self.recipe, sites=(self.one_site(offset, width),))
                with self.subTest(offset=offset, width=width):
                    if 160 <= offset and offset+width <= 224:
                        p = self.accept(recipe)
                        self.assertEqual(p.edits[0].offset, offset)
                        result = reference_copy(self.source, p)
                        self.assertEqual(result[:offset], self.data[:offset])
                        self.assertEqual(result[offset+width:], self.data[offset+width:])
                    else:
                        self.reject(recipe)

    def test_intersections_and_conflicts(self):
        # Both writes entirely inside the allowlisted data region; isolate
        # overlap independently from identity/bounds/original validation.
        first = self.recipe.sites[0]  # [168,173)
        for offset in range(160, 181):
            second = self.one_site(offset, 3)
            for sites in ((first, second), (second, first)):
                r = replace(self.recipe, sites=sites)
                if offset+3 <= 168 or offset >= 173:
                    self.accept(r)
                else:
                    self.reject(r)
        self.reject(replace(self.recipe, sites=(first, replace(first, name="same-bytes"))))
        self.reject(replace(self.recipe, sites=(first, replace(first, name="conflict", after=b"world"))))

    def test_transfer_boundaries_and_signed_displacement(self):
        # Check target *span*, not only first byte, and signed limits. The
        # preceding target region supplies the legal backwards boundary.
        for target in range(0, 130):
            region = "prior" if target < 16 else "destination"
            recipe = self.with_transfer(target=target, target_region=region)
            inside_code = 0 <= target and target+2 <= 16 or 64 <= target and target+2 <= 128
            good = inside_code and target % 2 == 0 and -12 <= (target-36)//2 <= 30
            with self.subTest(target=target):
                (self.accept if good else self.reject)(recipe)
        for change in (dict(target=80, target_size=3),
                       dict(target=126, target_size=4, max_units=100),
                       dict(target_region="data", target=168, max_units=100),
                       dict(target_region="missing"),
                       dict(target=U32_MAX, target_size=2),
                       dict(pc_bias=U32_MAX), dict(pc_bias=226),
                       dict(pc_bias=3), dict(unit=0), dict(unit=1),
                       dict(min_units=1, max_units=0),
                       dict(min_units=S32_MIN-1), dict(max_units=S32_MAX+1)):
            self.reject(self.with_transfer(**change))
        self.reject(self.edit_site(0, transfer=self.recipe.sites[1].transfer))
        # Explicit positive endpoints, not merely matrix counts.
        self.accept(self.with_transfer(target_region="prior", target=12))
        self.accept(self.with_transfer(target=96))

    def test_uint32_arithmetic_independent_of_small_image(self):
        self.assertEqual(checked_add(U32_MAX-1, 1), U32_MAX)
        for a, b in ((U32_MAX, 1), (U32_MAX-1, 2), (1 << 32, 0), (0, 1 << 32),
                     (-1, 1), (1, -1), (True, 1), (1, False)):
            with self.subTest(a=a, b=b), self.assertRaises(PlanError):
                checked_add(a, b)
        self.assertEqual(span_end(MAX_ROM-1, 1, MAX_ROM), MAX_ROM)
        with self.assertRaises(PlanError):
            span_end(MAX_ROM-1, 2, MAX_ROM)


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(PlanTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    print(f"M06-06b: {PlanTests.accepted} complete plans, {PlanTests.rejected} refusals; "
          f"{len(result.failures)+len(result.errors)} failed groups")
    raise SystemExit(not result.wasSuccessful())
