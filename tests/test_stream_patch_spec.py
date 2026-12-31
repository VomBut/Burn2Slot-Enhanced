# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-07b (#133): bounded streaming of an already checked synthetic plan.

Run: python3 -B tests/test_stream_patch_spec.py

No game data, real patch recipes, instruction encoding, discovery, cart
access, restore or write authorization. #132 plans exact sites; this model
consumes its size/digest and ascending same-length before/after edits with
defensive shape checks. #110 owns separate-file identity/exclusive creation,
flush/close/reopen/readback and the final verified receipt. These are not
reimplemented here. The caller must provide distinct, independently
confirmed read-only source and fresh *private/discardable* sink; the model
never opens or publishes a path. Failed/cancelled output can be partial or
even full-length, and must not be published or reused. No rollback promise.

STREAM_COMPLETE means exact source EOF/identity, every expected site
matched, and byte counts/CRC for bytes acknowledged by the sink. A lying
sink or later SD mutation is NOT excluded by a streaming checksum; the
independent readback in #110 is mandatory. RAM measurement is Python
tracemalloc peak for the streaming phase with unbuffered HOST files, not
DS hardware memory consumption. The whole-buffer oracle is outside that
measurement. Resident plan bytes and caller-owned streams are separate.
"""
from dataclasses import dataclass, replace
from enum import Enum
from hashlib import sha256
from pathlib import Path
import tempfile
import tracemalloc
import unittest
import zlib

MAX_ROM = 32 * 1024 * 1024
MAX_CHUNK = 64 * 1024
CHUNK = 4096


@dataclass(frozen=True)
class Edit:
    offset: int
    before: bytes
    after: bytes


@dataclass(frozen=True)
class StreamPlan:
    size: int
    source_digest: bytes
    edits: tuple


class Status(Enum):
    STREAM_COMPLETE = "stream complete; separate verification required"
    INVALID_PLAN = "invalid plan or stream setup"
    CANCELLED = "cancelled; discard candidate"
    SOURCE_SHORT = "unexpected source EOF"
    SOURCE_LONG = "extra source bytes"
    SOURCE_CHANGED = "source identity differs"
    ORIGINAL_MISMATCH = "expected original bytes differ"
    READ_ERROR = "source read failed"
    WRITE_ERROR = "candidate write failed"


@dataclass(frozen=True)
class Result:
    status: Status
    source_bytes: int = 0
    output_bytes: int = 0
    source_crc: int | None = None
    output_crc: int | None = None
    source_digest: bytes | None = None
    output_digest: bytes | None = None


def valid_plan(plan):
    if (type(plan) is not StreamPlan or type(plan.size) is not int
            or not 0 < plan.size <= MAX_ROM
            or type(plan.source_digest) is not bytes or len(plan.source_digest) != 32
            or type(plan.edits) is not tuple):
        return False
    last = 0
    for edit in plan.edits:
        if (type(edit) is not Edit or type(edit.offset) is not int
                or edit.offset < last or edit.offset >= plan.size
                or type(edit.before) is not bytes or type(edit.after) is not bytes
                or not edit.before or len(edit.before) != len(edit.after)
                or edit.before == edit.after
                or len(edit.before) > plan.size-edit.offset):
            return False
        last = edit.offset+len(edit.before)
    return True


def count_ok(value, capacity):
    return type(value) is int and 0 <= value <= capacity


def stream_apply(source, sink, plan, block_size=CHUNK, cancelled=lambda: False):
    if (source is sink or not valid_plan(plan) or type(block_size) is not int
            or not 0 < block_size <= MAX_CHUNK or not callable(cancelled)):
        return Result(Status.INVALID_PLAN)
    # One reusable payload buffer. Slices below are memoryviews, not copies.
    buffer = bytearray(block_size)
    view = memoryview(buffer)
    read_bytes = written_bytes = cursor = 0
    source_crc = output_crc = 0
    source_hash, output_hash = sha256(), sha256()

    def fail(status):
        # No final CRC or digest for any failed/cancelled candidate.
        return Result(status, read_bytes, written_bytes)

    while read_bytes < plan.size:
        pos = read_bytes
        wanted = min(block_size, plan.size-pos)
        received = 0
        while received < wanted:
            if cancelled():
                return fail(Status.CANCELLED)
            capacity = wanted-received
            try:
                n = source.readinto(view[received:wanted])
            except (OSError, ValueError):
                return fail(Status.READ_ERROR)
            if not count_ok(n, capacity):
                return fail(Status.READ_ERROR)
            if n == 0:
                return fail(Status.SOURCE_SHORT)
            received += n
            read_bytes += n

        data = view[:wanted]
        # Source evidence must describe bytes BEFORE replacement.
        source_crc = zlib.crc32(data, source_crc)
        source_hash.update(data)
        end = pos+wanted
        # Only touch the intersection of a site with this block. A site can
        # start in one block and continue across arbitrarily many others.
        while cursor < len(plan.edits):
            edit = plan.edits[cursor]
            if edit.offset >= end:
                break
            edit_end = edit.offset+len(edit.before)
            lo, hi = max(pos, edit.offset), min(end, edit_end)
            local_lo, local_hi = lo-pos, hi-pos
            relative_lo, relative_hi = lo-edit.offset, hi-edit.offset
            if data[local_lo:local_hi] != memoryview(edit.before)[relative_lo:relative_hi]:
                return fail(Status.ORIGINAL_MISMATCH)
            data[local_lo:local_hi] = memoryview(edit.after)[relative_lo:relative_hi]
            if edit_end <= end:
                cursor += 1
            else:
                break  # resume THIS edit in next block, not next edit

        sent = 0
        while sent < wanted:
            if cancelled():
                return fail(Status.CANCELLED)
            capacity = wanted-sent
            try:
                n = sink.write(data[sent:wanted].toreadonly())
            except (OSError, ValueError):
                return fail(Status.WRITE_ERROR)
            if not count_ok(n, capacity) or n == 0:
                return fail(Status.WRITE_ERROR)
            # Account only for bytes acknowledged by this write, including
            # a short positive write; never silently skip its suffix.
            output_crc = zlib.crc32(data[sent:sent+n], output_crc)
            output_hash.update(data[sent:sent+n])
            sent += n
            written_bytes += n

    # Even after the last write, EOF, actual source identity and cancellation
    # still matter. A source read error/append already observed wins over B.
    try:
        n = source.readinto(view[:1])
    except (OSError, ValueError):
        return fail(Status.READ_ERROR)
    if not count_ok(n, 1):
        return fail(Status.READ_ERROR)
    if n:
        read_bytes += n
        return fail(Status.SOURCE_LONG)
    if source_hash.digest() != plan.source_digest:
        return fail(Status.SOURCE_CHANGED)
    if cursor != len(plan.edits) or written_bytes != plan.size:
        return fail(Status.INVALID_PLAN)
    if cancelled():
        return fail(Status.CANCELLED)
    return Result(Status.STREAM_COMPLETE, read_bytes, written_bytes,
                  source_crc, output_crc, source_hash.digest(), output_hash.digest())


# The fixture and oracle are wholly artificial and stay outside the core.
def pattern(size):
    base = bytes((a*37 ^ (a >> 8) ^ 0x73) & 255 for a in range(65536))
    image = bytearray((base * (size//len(base)+1))[:size])
    # Distinguish every 64 KiB range of even the 32 MiB fixture. Repeating
    # one input region at another location cannot pass the full oracle.
    for off in range(0, size, len(base)):
        n = min(4, size-off)
        image[off:off+n] = (off//len(base)).to_bytes(4, "little")[:n]
    return bytes(image)


def fixture(size, ranges):
    original = pattern(size)
    edits = []
    for offset, length in ranges:
        before = original[offset:offset+length]
        after = bytes(v ^ 0xa7 for v in before)
        edits.append(Edit(offset, before, after))
    return original, StreamPlan(len(original), sha256(original).digest(), tuple(edits))


def oracle(original, plan):
    result = bytearray(original)
    for edit in plan.edits:
        assert original[edit.offset:edit.offset+len(edit.before)] == edit.before
        result[edit.offset:edit.offset+len(edit.before)] = edit.after
    return bytes(result)


class ReadSource:
    """Read-only artificial source, with optional partial/failed operations."""
    def __init__(self, data, *, limit=None, fault_at=None, fault="zero"):
        self.data = data
        self.pos = 0
        self.calls = 0
        self.eof_calls = 0
        self.limit = limit
        self.fault_at = fault_at
        self.fault = fault

    def readinto(self, dest):
        self.calls += 1
        if self.pos == len(self.data):
            self.eof_calls += 1
        if self.fault_at is not None and self.pos >= self.fault_at:
            if self.fault == "raise":
                raise OSError("synthetic source failure")
            return {"zero": 0, "none": None, "negative": -1,
                    "oversized": len(dest)+1, "bool": True}[self.fault]
        cap = len(dest) if self.limit is None else min(len(dest), self.limit)
        if self.fault_at is not None:
            cap = min(cap, self.fault_at-self.pos)
        n = min(cap, len(self.data)-self.pos)
        dest[:n] = memoryview(self.data)[self.pos:self.pos+n]
        self.pos += n
        return n


class PrivateSink:
    """Artificial sink; output is never a published image."""
    def __init__(self, *, limit=None, fault_at=None, fault="zero"):
        self.data = bytearray()
        self.calls = 0
        self.limit = limit
        self.fault_at = fault_at
        self.fault = fault

    def write(self, data):
        assert data.readonly, "candidate sink received a mutable source buffer"
        self.calls += 1
        pos = len(self.data)
        if self.fault_at is not None and pos >= self.fault_at:
            if self.fault == "raise":
                raise OSError("synthetic write failure")
            return {"zero": 0, "none": None, "negative": -1,
                    "oversized": len(data)+1, "bool": True}[self.fault]
        n = len(data) if self.limit is None else min(len(data), self.limit)
        if self.fault_at is not None:
            n = min(n, self.fault_at-pos)
        self.data.extend(data[:n])
        return n


class StreamTests(unittest.TestCase):
    complete = refused = 0

    def success(self, original, plan, block, *, source=None, sink=None):
        if source is None:
            source = ReadSource(original)
        if sink is None:
            sink = PrivateSink()
        before = bytes(original)
        expected = oracle(before, plan)
        result = stream_apply(source, sink, plan, block)
        self.assertEqual(result, Result(Status.STREAM_COMPLETE, len(before), len(expected),
                                       zlib.crc32(before), zlib.crc32(expected),
                                       sha256(before).digest(), sha256(expected).digest()))
        self.assertEqual(bytes(sink.data), expected)
        self.assertEqual(bytes(original), before)
        self.assertEqual(source.eof_calls, 1)
        type(self).complete += 1
        return result

    def reject(self, original, plan, expected, *, source=None, sink=None,
               block=CHUNK, cancelled=lambda: False, counts=None):
        if source is None:
            source = ReadSource(original)
        if sink is None:
            sink = PrivateSink()
        before = bytes(original)
        result = stream_apply(source, sink, plan, block, cancelled)
        self.assertEqual(result.status, expected)
        self.assertIsNone(result.source_crc)
        self.assertIsNone(result.output_crc)
        self.assertIsNone(result.source_digest)
        self.assertIsNone(result.output_digest)
        self.assertEqual(result.output_bytes, len(sink.data))
        if counts is not None:
            self.assertEqual((result.source_bytes, result.output_bytes), counts)
        self.assertEqual(bytes(original), before)
        self.assertEqual(bytes(source.data), before)
        type(self).refused += 1
        return result

    def test_cross_chunk_adjacent_and_odd_tail(self):
        for block in (1, 2, 3, 7, 64, 4096, 8192, MAX_CHUNK):
            # Several edits, exact adjacency, one edit longer than the
            # processing block, a crossing at 4095, and an odd final byte.
            original, p = fixture(8193, ((0, 1), (3, 10), (13, 1), (51, 87),
                                        (4095, 11), (8190, 3)))
            with self.subTest(block=block):
                self.success(bytearray(original), p, block)
                self.success(original, p, block,
                             source=ReadSource(original, limit=5),
                             sink=PrivateSink(limit=3))
                # Unchanged stream is a negative control for patch edits.
                self.success(original, replace(p, edits=()), block)
        # Sweep offsets/lengths around a small boundary, not merely one
        # hand-picked example. Also exercise multiple edits within one block.
        for off in range(4, 12):
            for size in range(1, 12):
                original, p = fixture(25, ((off, size),))
                self.success(original, p, 7)

    def test_invalid_plan_rejected_before_io(self):
        data, p = fixture(33, ((5, 3), (11, 4)))
        a, b = p.edits
        bad = (
            replace(p, size=0), replace(p, size=True), replace(p, size=MAX_ROM+1),
            replace(p, source_digest=b""), replace(p, edits=list(p.edits)),
            replace(p, edits=(b, a)), replace(p, edits=(a, a)),
            replace(p, edits=(a, replace(b, offset=7))),
            replace(p, edits=(a, replace(b, offset=32))),
            replace(p, edits=(replace(a, offset=-1),)),
            replace(p, edits=(replace(a, offset=1 << 32),)),
            replace(p, edits=(replace(a, offset=True),)),
            replace(p, edits=(replace(a, before=b"", after=b""),)),
            replace(p, edits=(replace(a, after=a.before),)),
            replace(p, edits=(replace(a, after=b"x"),)),
            replace(p, edits=(replace(a, before=bytearray(a.before)),)),
        )
        for item in bad:
            reader, writer = ReadSource(data), PrivateSink()
            self.reject(data, item, Status.INVALID_PLAN, source=reader, sink=writer, counts=(0, 0))
            self.assertEqual((reader.calls, writer.calls), (0, 0))
        for block in (0, -1, True, MAX_CHUNK+1):
            reader, writer = ReadSource(data), PrivateSink()
            self.reject(data, p, Status.INVALID_PLAN, source=reader, sink=writer, block=block, counts=(0, 0))
            self.assertEqual((reader.calls, writer.calls), (0, 0))
        reader = ReadSource(data)
        self.assertEqual(stream_apply(reader, reader, p), Result(Status.INVALID_PLAN))
        self.assertEqual(reader.calls, 0)

    def test_source_length_identity_and_late_site(self):
        data, p = fixture(33, ((3, 4), (28, 4)))
        for cut in (0, 1, 8, 16, 32):
            self.reject(data[:cut], p, Status.SOURCE_SHORT, block=8,
                        counts=(cut, cut//8*8))
        self.reject(data+b"\x00", p, Status.SOURCE_LONG, block=8, counts=(34, 33))
        # Modified outside edits: only complete stream identity detects it.
        changed = bytearray(data)
        changed[20] ^= 1
        self.reject(changed, p, Status.SOURCE_CHANGED, block=8, counts=(33, 33))
        # Modified INSIDE the late site. Even with a newly matching digest,
        # before-byte proof fails, and already-written prefix stays private.
        changed = bytearray(data)
        changed[30] ^= 1
        self.reject(changed, replace(p, source_digest=sha256(changed).digest()),
                    Status.ORIGINAL_MISMATCH, block=8, counts=(32, 24))
        # Late expected-byte mismatch across the boundary after partial
        # application of one long site (we don't silently trust its prefix).
        data, p = fixture(33, ((7, 20),))
        changed = bytearray(data)
        changed[25] ^= 1
        self.reject(changed, replace(p, source_digest=sha256(changed).digest()),
                    Status.ORIGINAL_MISMATCH, block=8, counts=(32, 24))

    def test_short_progress_and_io_failures(self):
        data, p = fixture(33, ((7, 12), (25, 8)))
        for r in (1, 3, 7):
            for w in (1, 2, 5):
                self.success(data, p, 8, source=ReadSource(data, limit=r),
                             sink=PrivateSink(limit=w))
        for fault in ("zero", "raise", "none", "negative", "oversized", "bool"):
            for at in (0, 3, 8, 31, 33):
                reader = ReadSource(data, limit=3, fault_at=at, fault=fault)
                if at == len(data) and fault == "zero":
                    self.success(data, p, 8, source=reader)
                    continue
                expected = Status.SOURCE_SHORT if fault == "zero" else Status.READ_ERROR
                self.reject(data, p, expected, source=reader, block=8,
                            counts=(at, at//8*8 if at < len(data) else len(data)))
            for at in (0, 3, 8, 31, 32):
                sink = PrivateSink(limit=3, fault_at=at, fault=fault)
                self.reject(data, p, Status.WRITE_ERROR, sink=sink, block=8,
                            counts=(min((at//8+1)*8, len(data)), at))

    def test_cancel_at_every_boundary_and_error_priority(self):
        data, p = fixture(33, ((7, 12), (28, 5)))
        self.reject(data, p, Status.CANCELLED, cancelled=lambda: True, block=8, counts=(0, 0))
        for at in (1, 7, 8, 9, 16, 31, 32):
            reader = ReadSource(data, limit=1)
            self.reject(data, p, Status.CANCELLED, source=reader, block=8,
                        cancelled=lambda: reader.pos >= at,
                        counts=(at, (at-1)//8*8))
        for at in (1, 7, 8, 9, 16, 31, 32, 33):
            writer = PrivateSink(limit=1)
            # Final acknowledged byte still needs EOF and B check.
            self.reject(data, p, Status.CANCELLED, sink=writer, block=8,
                        cancelled=lambda: len(writer.data) >= at,
                        counts=(min(((at+7)//8)*8, len(data)), at))
        reader = ReadSource(data)
        self.reject(data, p, Status.CANCELLED, source=reader, block=8,
                    cancelled=lambda: reader.eof_calls > 0, counts=(33, 33))
        # B becomes visible during the EOF probe that detects appended data.
        appended = data+b"!"
        reader = ReadSource(appended)
        self.reject(appended, p, Status.SOURCE_LONG, source=reader, block=8,
                    cancelled=lambda: reader.pos > len(data), counts=(34, 33))

    def test_stream_acknowledgement_is_not_a_verified_disk_receipt(self):
        data, p = fixture(65, ((7, 12),))
        class LyingSink(PrivateSink):
            def write(self, buf):
                # Deliberately corrupt one byte while acknowledging the write.
                n = super().write(buf)
                if len(self.data) == n:
                    self.data[0] ^= 1
                return n
        sink = LyingSink()
        result = stream_apply(ReadSource(data), sink, p, 8)
        self.assertEqual(result.status, Status.STREAM_COMPLETE)
        self.assertEqual(result.output_crc, zlib.crc32(oracle(data, p)))
        self.assertNotEqual(zlib.crc32(sink.data), result.output_crc)
        self.assertNotEqual(bytes(sink.data), oracle(data, p))
        # #110's independent readback must refuse this candidate. This test
        # deliberately demonstrates the *limit* of the streaming contract.

    def test_full_32mib_reference_and_peak_memory(self):
        original, p = fixture(MAX_ROM, ((0, 1), (CHUNK-1, 13), (CHUNK*2-4, CHUNK+19),
                                       (MAX_ROM//2-2, 9), (MAX_ROM-7, 7)))
        expected = oracle(original, p)  # independent whole-buffer reference
        resident_payload = sum(len(e.before)+len(e.after) for e in p.edits)
        with tempfile.TemporaryDirectory() as root:
            src = Path(root)/"synthetic-input.bin"
            dst = Path(root)/"private-output.tmp"
            src.write_bytes(original)
            # Both streams unbuffered; known distinct paths, exclusive
            # private sink in a fresh temp dir. Not a production publisher.
            with src.open("rb", buffering=0) as r, dst.open("xb", buffering=0) as w:
                tracemalloc.start()
                try:
                    result = stream_apply(r, w, p, CHUNK)
                    _, peak = tracemalloc.get_traced_memory()
                finally:
                    tracemalloc.stop()
            self.assertEqual(result, Result(Status.STREAM_COMPLETE, MAX_ROM, MAX_ROM,
                                           zlib.crc32(original), zlib.crc32(expected),
                                           sha256(original).digest(), sha256(expected).digest()))
            # Outside measured streaming phase: full-length and exact bytes.
            self.assertEqual(src.read_bytes(), original)
            self.assertEqual(dst.read_bytes(), expected)
            # Tolerant Python allocation ceiling, NOT an ARM memory figure.
            self.assertLessEqual(peak, 4*CHUNK+64*1024)
            type(self).complete += 1
            print(f"32 MiB exact reference: bytes={MAX_ROM}, "
                  f"CRC source={result.source_crc:08x} output={result.output_crc:08x}, "
                  f"block={CHUNK} B, stream Python allocation peak={peak} B, "
                  f"pre-existing plan before/after payload={resident_payload} B")


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(StreamTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    print(f"M06-07b: {StreamTests.complete} exact completions, "
          f"{StreamTests.refused} expected refusals; "
          f"{len(result.failures)+len(result.errors)} failed test groups")
    raise SystemExit(not result.wasSuccessful())
