# SPDX-License-Identifier: GPL-3.0-or-later
"""M06-07a #110: standalone contract for a prepared image on SD.

Run: python3 tests/test_prepared_image_spec.py
Synthetic byte strings and observations ONLY. No real ROM parsing, adaptation,
filesystem operations, cartridge access or permission to erase/write. Receipt
and identity tokens are assumed to be obtained by a trusted implementation,
not authenticated here. CRC32 + length detects sampled accidental changes,
not intentional collisions. Model names are single ASCII basenames in one
directory; actual FAT aliases/object identity, space and recent observations
must be established separately. Chunked CRC models bounded reads; actual RAM
use, SD durability and M06-05b/c safety gates remain integration requirements.
"""
from dataclasses import dataclass, replace
import re
import unittest
import zlib

KIB = 1024
MAX_ROM = 32*1024*KIB
MAX_SPACE = (1 << 64)-1
CHUNK = 4096
# Illustrative identifier, not a supported real transformation.
VERSION = "synthetic-v1"


@dataclass(frozen=True)
class Fingerprint:
    length: int
    crc: int


def fingerprint(data):
    crc = 0
    for offset in range(0, len(data), CHUNK):
        crc = zlib.crc32(data[offset:offset+CHUNK], crc)
    return Fingerprint(len(data), crc)


@dataclass(frozen=True)
class Observation:
    name: str
    object_id: str
    data: bytes
    declared_length: int
    opened: bool = True
    read_ok: bool = True
    eof: bool = True
    closed: bool = True
    stable: bool = True


@dataclass(frozen=True)
class Target:
    identity: str = "synthetic-board-A"
    session: str = "attempt-1"
    capacity: int = 16*1024*KIB
    usable: int = 16*1024*KIB
    sector: int = 128*KIB
    verified: bool = True


@dataclass(frozen=True)
class Request:
    source_name: str
    source_id: str
    source: Fingerprint
    output_name: str
    expected_output: Fingerprint
    version: str
    target: Target


@dataclass(frozen=True)
class Preparation:
    free_before: int
    overhead: int
    existing_names: tuple = ()
    exclusive_create: bool = True
    write_complete: bool = True
    write_closed: bool = True
    reopened: bool = True
    cancelled: bool = False
    error: bool = False


@dataclass(frozen=True)
class Receipt:
    request: Request
    output_id: str
    output: Fingerprint


@dataclass(frozen=True)
class Result:
    status: str
    receipt: Receipt = None


def name_key(name):
    # Conservative synthetic FAT basename model; no paths or aliases.
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,32}\.[A-Za-z0-9]{1,3}", name):
        return None
    return name.upper()


def valid_fp(fp):
    return (type(fp.length) is int and 0 < fp.length <= MAX_ROM
            and type(fp.crc) is int and 0 <= fp.crc <= 0xffffffff)


def observed_fp(obs):
    if (obs is None or not obs.object_id or not obs.opened or not obs.read_ok
            or not obs.eof or not obs.closed or not obs.stable
            or type(obs.declared_length) is not int
            or not 0 < obs.declared_length <= MAX_ROM
            or len(obs.data) != obs.declared_length):
        return None
    return fingerprint(obs.data)


def matches(obs, name, object_id, expected):
    return (obs is not None and name_key(obs.name) == name_key(name)
            and obs.object_id == object_id and observed_fp(obs) == expected)


def request_check(req, current):
    a, b = name_key(req.source_name), name_key(req.output_name)
    if not a or not b or a == b or not req.source_id:
        return "name-refused"
    if req.version != VERSION or not valid_fp(req.source) or not valid_fp(req.expected_output):
        return "image-refused"
    if (current != req.target or not current.verified
            or not current.identity or not current.session
            or type(current.capacity) is not int or type(current.usable) is not int
            or not 0 < current.usable <= current.capacity <= MAX_ROM
            or type(current.sector) is not int
            or current.sector not in tuple(2**n for n in range(12, 20))
            or current.capacity % current.sector):
        return "target-refused"
    size = req.expected_output.length
    # Include final sector padding, using subtraction before addition.
    padding = (-size) % current.sector
    if size > current.usable or padding > current.usable-size:
        return "nor-space-refused"
    return "checked"


def preflight(req, current, p):
    status = request_check(req, current)
    if status != "checked":
        return status
    if p.cancelled or p.error:
        return "stopped"
    if (type(p.free_before) is not int or type(p.overhead) is not int
            or not 0 <= p.free_before <= MAX_SPACE
            or not 0 <= p.overhead <= p.free_before
            or req.expected_output.length > p.free_before-p.overhead):
        return "sd-space-refused"
    reserved = tuple(name_key(name) for name in p.existing_names)
    if None in reserved or name_key(req.output_name) in reserved or not p.exclusive_create:
        return "existing-refused"
    return "checked"


def prepare(req, current, p, source_before, source_after, output):
    """Issue model receipt only from successful close/reopen and full reads."""
    status = preflight(req, current, p)
    if status != "checked":
        return Result(status)
    if not (p.write_complete and p.write_closed and p.reopened):
        return Result("temporary-refused")
    if not all(matches(s, req.source_name, req.source_id, req.source)
               for s in (source_before, source_after)):
        return Result("source-refused")
    if (output is None or not output.object_id or output.object_id == req.source_id
            or name_key(output.name) != name_key(req.output_name)
            or observed_fp(output) != req.expected_output):
        return Result("output-refused")
    return Result("receipt", Receipt(req, output.object_id, req.expected_output))


def review(req, current, receipt, source_now, output_now, cancelled=False, error=False):
    """Recheck receipt and current observations before later integration gates."""
    if cancelled or error:
        return Result("stopped")
    status = request_check(req, current)
    if status != "checked":
        return Result(status)
    if (receipt is None or receipt.request != req or receipt.output != req.expected_output
            or not receipt.output_id or receipt.output_id == req.source_id):
        return Result("receipt-refused")
    if not matches(source_now, req.source_name, req.source_id, req.source):
        return Result("source-refused")
    if not matches(output_now, req.output_name, receipt.output_id, receipt.output):
        return Result("output-refused")
    return Result("prepared-candidate", receipt)


def obs(name, object_id, data):
    return Observation(name, object_id, data, len(data))


def fixture():
    # Arbitrary arrays, not ROM header, library or patch data.
    source = obs("original.gba", "A", bytes(range(256))*17+b"\x01")
    output = obs("prepared.tmp", "B", bytes(range(255, -1, -1))*19+b"\x02")
    target = Target()
    req = Request(source.name, source.object_id, fingerprint(source.data),
                  output.name, fingerprint(output.data), VERSION, target)
    p = Preparation(len(output.data)+64, 64, (source.name,))
    return req, target, p, source, output


def changed_byte(o, offset):
    data = o.data
    return replace(o, data=data[:offset]+bytes([data[offset]^1])+data[offset+1:])


class PreparedImage(unittest.TestCase):
    def test_control_and_chunk_boundaries(self):
        req, target, p, source, output = fixture()
        for length in (1, CHUNK-1, CHUNK, CHUNK+1, 2*CHUNK-1, 2*CHUNK, 2*CHUNK+1):
            data = bytes((i*13+7)%256 for i in range(length))
            self.assertEqual(fingerprint(data), Fingerprint(length, zlib.crc32(data)))
        good = prepare(req, target, p, source, source, output)
        self.assertEqual(good, Result("receipt", Receipt(req, "B", req.expected_output)))
        self.assertEqual(review(req, target, good.receipt, source, output),
                         Result("prepared-candidate", good.receipt))
        # Case variation of the same observed basename, not a distinct output.
        same = replace(output, name="PREPARED.TMP")
        self.assertEqual(review(req, target, good.receipt, source, same).status,
                         "prepared-candidate")

    def test_preflight_space_and_rounding(self):
        req, target, p, _, _ = fixture()
        # Exact SD capacity, one byte short, one byte spare.
        for delta, want in ((-1, "sd-space-refused"), (0, "checked"), (1, "checked")):
            self.assertEqual(preflight(req, target, replace(p, free_before=p.free_before+delta)), want)
        for free, overhead in ((-1, 0), (0, 1), (MAX_SPACE+1, 0), (MAX_SPACE, -1),
                               (MAX_SPACE, MAX_SPACE), (100, 101)):
            self.assertEqual(preflight(req, target, replace(p, free_before=free, overhead=overhead)),
                             "sd-space-refused")
        # Matrix uses metadata only; no huge allocation. Last full sector
        # fits exactly, one byte over is refused even with ample SD space.
        for cap in (8, 16, 32):
            for sector in (4*KIB, 64*KIB, 128*KIB, 512*KIB):
                board = replace(target, capacity=cap*1024*KIB, usable=cap*1024*KIB,
                                sector=sector)
                for delta in (-1, 0, 1):
                    length = board.capacity+delta
                    q = replace(req, target=board, expected_output=Fingerprint(length, 1))
                    expected = "checked" if delta <= 0 else (
                        "image-refused" if length > MAX_ROM else "nor-space-refused")
                    self.assertEqual(preflight(q, board, replace(p, free_before=MAX_SPACE)), expected)
                # Image bytes alone fit, but a padded final sector would not.
                limited = replace(board, usable=board.capacity-1)
                q = replace(req, target=limited,
                            expected_output=Fingerprint(limited.usable, 1))
                self.assertEqual(preflight(q, limited, replace(p, free_before=MAX_SPACE)),
                                 "nor-space-refused")
        for length in (0, -1, MAX_ROM+1, 2**32+1):
            self.assertEqual(request_check(replace(req, expected_output=Fingerprint(length, 1)),
                                           target), "image-refused")
            self.assertEqual(request_check(replace(req, source=Fingerprint(length, 1)),
                                           target), "image-refused")

    def test_separate_file_and_exclusive_creation(self):
        req, target, p, source, output = fixture()
        for name in ("original.gba", "ORIGINAL.GBA", "../ORIGINAL.GBA",
                     "prepared.tmp/", "", "folder/prepared.tmp"):
            q = replace(req, output_name=name)
            self.assertEqual(preflight(q, target, p), "name-refused")
        for names in ((output.name,), ("PREPARED.TMP",), ("unverified/path",)):
            self.assertEqual(preflight(req, target, replace(p, existing_names=names)),
                             "existing-refused")
        self.assertEqual(preflight(req, target, replace(p, exclusive_create=False)),
                         "existing-refused")
        self.assertEqual(prepare(req, target, p, source, source,
                                 replace(output, object_id=source.object_id)).status, "output-refused")

    def test_io_and_temporary_failures(self):
        req, target, p, source, output = fixture()
        receipt = prepare(req, target, p, source, source, output).receipt
        for field in ("write_complete", "write_closed", "reopened"):
            self.assertEqual(prepare(req, target, replace(p, **{field: False}),
                                     source, source, output), Result("temporary-refused"))
        for field in ("opened", "read_ok", "eof", "closed", "stable"):
            bad = replace(output, **{field: False})
            self.assertEqual(prepare(req, target, p, source, source, bad), Result("output-refused"))
            self.assertEqual(review(req, target, receipt, source, bad), Result("output-refused"))
            bad_source = replace(source, **{field: False})
            self.assertEqual(prepare(req, target, p, source, bad_source, output),
                             Result("source-refused"))
            self.assertEqual(review(req, target, receipt, bad_source, output), Result("source-refused"))
        self.assertEqual(prepare(req, target, p, source, source, None), Result("output-refused"))
        self.assertEqual(review(req, target, receipt, source, None), Result("output-refused"))
        self.assertEqual(review(req, target, receipt, source,
                                replace(output, declared_length=float(len(output.data)))),
                         Result("output-refused"))
        for field in ("cancelled", "error"):
            self.assertEqual(prepare(req, target, replace(p, **{field: True}),
                                     source, source, output), Result("stopped"))
            self.assertEqual(review(req, target, receipt, source, output, **{field: True}),
                             Result("stopped"))

    def test_length_crc_eof_and_substitution(self):
        req, target, p, source, output = fixture()
        receipt = prepare(req, target, p, source, source, output).receipt
        for original, name in ((source, "source"), (output, "output")):
            # Include both sides of stream chunk boundary, first and last.
            for at in (0, CHUNK-1, CHUNK, len(original.data)-1):
                changed = changed_byte(original, at)
                if name == "source":
                    self.assertEqual(prepare(req, target, p, changed, source, output),
                                     Result("source-refused"))
                    self.assertEqual(prepare(req, target, p, source, changed, output),
                                     Result("source-refused"))
                    self.assertEqual(review(req, target, receipt, changed, output),
                                     Result("source-refused"))
                else:
                    self.assertEqual(prepare(req, target, p, source, source, changed),
                                     Result("output-refused"))
                    self.assertEqual(review(req, target, receipt, source, changed),
                                     Result("output-refused"))
            # Correct byte content but inconsistent reported size must also
            # fail; checksum alone cannot corroborate metadata/read length.
            for size in (original.declared_length-1, original.declared_length+1):
                mismatch = replace(original, declared_length=size)
                current = (mismatch, output) if name == "source" else (source, mismatch)
                self.assertEqual(prepare(req, target, p, source, *current),
                                 Result(name+"-refused"))
                self.assertEqual(review(req, target, receipt, *current),
                                 Result(name+"-refused"))
            # Same declared length despite truncation or bytes after EOF; and
            # coherent changed stat length cannot match original fingerprint.
            for data in (original.data[:-1], original.data+b"\x00", b""):
                for size in (original.declared_length, len(data)):
                    changed = replace(original, data=data, declared_length=size)
                    current = (changed, output) if name == "source" else (source, changed)
                    self.assertEqual(review(req, target, receipt, *current),
                                     Result(name+"-refused"))
        for change in (replace(output, object_id="new-object"),
                       replace(output, name="other.tmp")):
            self.assertEqual(review(req, target, receipt, source, change), Result("output-refused"))
        self.assertEqual(review(req, target, receipt, replace(source, object_id="new-object"),
                                output), Result("source-refused"))

    def test_receipt_target_and_version_binding(self):
        req, target, p, source, output = fixture()
        receipt = prepare(req, target, p, source, source, output).receipt
        for bad in (None, replace(receipt, output_id=""),
                    replace(receipt, output_id=req.source_id),
                    replace(receipt, output=replace(receipt.output, crc=receipt.output.crc^1)),
                    replace(receipt, request=replace(req, version="other")),
                    replace(receipt, request=replace(req, source_id="other")),
                    replace(receipt, request=replace(req, target=replace(target, session="old")))):
            self.assertEqual(review(req, target, bad, source, output), Result("receipt-refused"))
        for board in (replace(target, identity="other"), replace(target, session="attempt-2"),
                      replace(target, verified=False), replace(target, usable=target.usable-1),
                      replace(target, sector=64*KIB), replace(target, capacity=64*1024*KIB)):
            self.assertEqual(review(req, board, receipt, source, output), Result("target-refused"))
        for board in (replace(target, identity=""), replace(target, session=""),
                      replace(target, verified=False), replace(target, usable=0),
                      replace(target, capacity=MAX_ROM+1), replace(target, sector=0),
                      replace(target, sector=float(target.sector))):
            self.assertEqual(request_check(replace(req, target=board), board), "target-refused")
        self.assertEqual(request_check(replace(req, version="unknown"), target), "image-refused")
        self.assertEqual(request_check(replace(req, source=Fingerprint(1, 2**32)), target),
                         "image-refused")
        # A new explicit request cannot reuse the old receipt, even if bytes
        # and names are unchanged; it needs a fresh target/session binding.
        next_target = replace(target, session="attempt-2")
        next_req = replace(req, target=next_target)
        self.assertEqual(review(next_req, next_target, receipt, source, output),
                         Result("receipt-refused"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
