# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-05c-04: synthetic completion contract, no file, cartridge or firmware I/O.

Input is already identified and mapped (#130/#131). The receipt and current
operation are supplied by the trusted backup gate (#84), never by the SAVE.
"""
from dataclasses import dataclass, replace
import unittest


@dataclass(frozen=True)
class Receipt:
    operation: int
    old: bytes


@dataclass(frozen=True)
class Event:
    kind: str
    offset: int = 0
    data: bytes = b""


@dataclass(frozen=True)
class Result:
    status: str
    written: int
    verified: int
    target: bytes
    backup: bytes


def replay(payload, initial, receipt, operation, events):
    """Validate observed successful chunks. Stop before any forbidden action.

    A failed chunk is not credited. Counts describe confirmed work, not a
    guarantee that a failing device left all remaining bytes untouched.
    Completion is provisional until the entire trace is consumed.
    """
    target = bytearray(initial)
    size = len(payload)
    written = verified = 0
    finished = False

    def result(status):
        return Result(status, written, verified, bytes(target), receipt.old)

    if (not operation or receipt.operation != operation or receipt.old != initial
            or not size or size != len(initial)):
        return result("BLOCKED")

    for event in events:
        kind, offset, data = event.kind, event.offset, event.data
        if kind in ("ERROR", "CANCEL", "STALE"):
            return result(kind)
        if finished:
            return result("UNEXPECTED")
        if kind == "FINISH":
            if written != size or verified != size or offset or data:
                return result("INCOMPLETE")
            finished = True
            continue

        phase = "WRITE" if written < size else "READ"
        expected = written if phase == "WRITE" else verified
        end = offset + len(data)
        if kind != phase or offset != expected or not data or end > size:
            return result("UNEXPECTED")
        if data != payload[offset:end]:
            return result("MISMATCH")
        if phase == "WRITE":
            target[offset:end] = data
            written = end
        else:
            verified = end

    return result("PASS" if finished else "INCOMPLETE")


def chunks(kind, payload, step):
    return [Event(kind, i, payload[i:i+step]) for i in range(0, len(payload), step)]


class Completion(unittest.TestCase):
    def setUp(self):
        self.payload = bytes((i * 17 + 5) % 256 for i in range(512))
        self.old = bytes(x ^ 255 for x in self.payload)
        self.receipt = Receipt(17, self.old)
        self.writes = chunks("WRITE", self.payload, 127)
        self.reads = chunks("READ", self.payload, 91)
        self.trace = self.writes + self.reads + [Event("FINISH")]

    def check(self, events, status, operation=17):
        out = replay(self.payload, self.old, self.receipt, operation, events)
        self.assertEqual(out.status, status)
        self.assertEqual(out.backup, self.old)
        self.assertEqual(out.target, self.payload[:out.written] + self.old[out.written:])
        self.assertLessEqual(out.verified, out.written)
        return out

    def test_independent_boundaries_and_short_tail(self):
        for w, r in ((1, 512), (512, 1), (127, 91), (128, 128)):
            with self.subTest(write=w, read=r):
                events = chunks("WRITE", self.payload, w) + chunks("READ", self.payload, r)
                out = self.check(events + [Event("FINISH")], "PASS")
                self.assertEqual((out.written, out.verified), (512, 512))

    def test_no_reuse_of_previous_operation(self):
        out = self.check(self.trace, "BLOCKED", operation=18)
        self.assertEqual((out.written, out.verified), (0, 0))

    def test_interrupt_every_boundary_including_after_finish(self):
        for i in range(len(self.trace) + 1):
            before, after = self.trace[:i], self.trace[i:]
            for kind in ("CANCEL", "ERROR", "STALE"):
                with self.subTest(boundary=i, stop=kind):
                    out = self.check(before + [Event(kind)] + after, kind)
                    for phase, count in (("WRITE", out.written), ("READ", out.verified)):
                        self.assertEqual(count, sum(len(e.data) for e in before if e.kind == phase))
            if after:
                self.check(before, "INCOMPLETE")
                self.check(before + [Event("FINISH")] + after, "INCOMPLETE"
                           if i < len(self.trace) - 1 else "UNEXPECTED")

    def test_no_initialization_clear_or_backup_replacement(self):
        for i in range(len(self.trace) + 1):
            for kind in ("SAVE_INIT", "CLEAR", "REPLACE_BACKUP"):
                with self.subTest(boundary=i, action=kind):
                    self.check(self.trace[:i] + [Event(kind)] + self.trace[i:], "UNEXPECTED")

    def test_missing_repeated_reordered_and_malformed_chunks(self):
        for i, event in enumerate(self.trace[:-1]):
            before, after = self.trace[:i], self.trace[i+1:]
            with self.subTest(chunk=i):
                self.check(before + after, "INCOMPLETE" if i == len(self.trace)-2 else "UNEXPECTED")
                self.check(before + [event, event] + after, "UNEXPECTED")
                self.check(before + [after[0], event] + after[1:],
                           "INCOMPLETE" if after[0].kind == "FINISH" else "UNEXPECTED")
                for bad in (replace(event, offset=event.offset+1), replace(event, data=b""),
                            replace(event, data=event.data[:-1] + bytes([event.data[-1] ^ 1]))):
                    self.check(before + [bad] + after,
                               "MISMATCH" if bad.offset == event.offset and bad.data else "UNEXPECTED")
        for i in (len(self.writes)-1, len(self.trace)-2):
            bad = replace(self.trace[i], data=self.trace[i].data + b"x")
            self.check(self.trace[:i] + [bad] + self.trace[i+1:], "UNEXPECTED")

    def test_every_readback_byte_matters(self):
        for i in range(len(self.payload)):
            with self.subTest(byte=i):
                observed = bytearray(self.payload)
                observed[i] ^= 1
                events = self.writes + chunks("READ", bytes(observed), 91) + [Event("FINISH")]
                out = self.check(events, "MISMATCH")
                self.assertEqual(out.verified, i // 91 * 91)
                self.assertEqual(out.written, len(self.payload))


if __name__ == "__main__":
    unittest.main()
