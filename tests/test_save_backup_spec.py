"""M06-05b (#84): executable HOST contract for the old SAVE backup.

Pure synthetic model, independent of B2S firmware and the shared test runners.
Old-game identity, safe read route, session/attempt IDs and exact SAVE size
are inputs from future trusted discovery (#96/#98). No physical discovery,
cartridge access, file format, FAT durability or general write authorization.
The model assumes coherent reads of an unchanged source and no concurrent SD
or cartridge changes between checking evidence and consuming the decision.
CRC32 detects ordinary corruption; it is not authentication. A partial file
may remain after failure but is never accepted as a verified new backup.
Run: python3 tests/test_save_backup_spec.py
"""

from dataclasses import dataclass, replace
from enum import Enum, auto
import unittest
import zlib


class Medium(Enum):
    SEPARATE = auto()
    BATTERYLESS_NOR = auto()
    NONE = auto()
    UNKNOWN = auto()


@dataclass(frozen=True)
class Identity:
    rom_crc: int
    rom_size: int
    profile: str
    layout: str  # includes encoding, banks/order and patch/slot mapping
    medium: Medium
    length: int


@dataclass(frozen=True)
class Attempt:
    old: Identity
    session: str
    generation: int  # changes when old contents or source evidence change
    operation: str  # changes on ROM selection, retry, cancel or error
    safe_read: bool
    absence_proven: bool = False
    current: bool = True


@dataclass(frozen=True)
class Record:
    old: Identity
    session: str
    generation: int
    operation: str
    crc: int
    data: bytes


@dataclass(frozen=True)
class Receipt:
    path: str
    attempt: Attempt
    crc: int


class Fault(Enum):
    READ = auto()
    SHORT_SOURCE = auto()
    LONG_SOURCE = auto()
    NO_SPACE = auto()
    WRITE = auto()
    CLOSE = auto()
    REOPEN = auto()
    SHORT_FILE = auto()
    LONG_FILE = auto()
    CORRUPT = auto()
    WRONG_METADATA = auto()
    CANCEL_BEFORE = auto()
    CANCEL_PARTIAL = auto()
    CANCEL_AFTER_CLOSE = auto()
    CANCEL_AFTER_VERIFY = auto()


def crc(data):
    return zlib.crc32(data)


def valid_identity(identity):
    return (0 <= identity.rom_crc <= 0xffffffff and identity.rom_size > 0
            and bool(identity.profile) and bool(identity.layout))


def can_capture(attempt):
    return (attempt.current and bool(attempt.session)
            and bool(attempt.operation) and valid_identity(attempt.old)
            and attempt.safe_read and not attempt.absence_proven
            and attempt.old.medium in (Medium.SEPARATE, Medium.BATTERYLESS_NOR)
            and attempt.old.length > 0)


def record_matches(record, identity, expected_crc):
    # Length means exact EOF as well as no short read. Metadata is checked
    # against independently known identity and CRC, not merely self-consistent.
    return (record is not None and record.old == identity
            and identity.length > 0 and len(record.data) == identity.length
            and record.crc == expected_crc and crc(record.data) == expected_crc)


def capture(sd, path, attempt, source, fault=None):
    """sd maps synthetic file names to records. Never replace an existing file."""
    if (not can_capture(attempt) or not path or path in sd
            or fault in (Fault.READ, Fault.NO_SPACE, Fault.CANCEL_BEFORE)):
        return None
    if fault is Fault.SHORT_SOURCE:
        source = source[:-1]
    if fault is Fault.LONG_SOURCE:
        source += b"\x00"
    if len(source) != attempt.old.length:
        return None
    expected_crc = crc(source)
    record = Record(attempt.old, attempt.session, attempt.generation,
                    attempt.operation, expected_crc, source)
    if fault in (Fault.WRITE, Fault.CANCEL_PARTIAL):
        sd[path] = replace(record, data=source[:len(source) // 2])
        return None
    sd[path] = record
    # A successful write alone cannot produce a receipt.
    if fault in (Fault.CLOSE, Fault.REOPEN, Fault.CANCEL_AFTER_CLOSE):
        return None
    if fault is Fault.SHORT_FILE:
        sd[path] = replace(record, data=source[:-1])
    if fault is Fault.LONG_FILE:
        sd[path] = replace(record, data=source + b"\xff")
    if fault is Fault.CORRUPT:
        sd[path] = replace(record, data=bytes([source[0] ^ 1]) + source[1:])
    if fault is Fault.WRONG_METADATA:
        sd[path] = replace(record, old=replace(attempt.old, profile="other"))
    reopened = sd.get(path)
    if (not record_matches(reopened, attempt.old, expected_crc)
            or (reopened.session, reopened.generation, reopened.operation)
            != (attempt.session, attempt.generation, attempt.operation)
            or reopened.data != source or fault is Fault.CANCEL_AFTER_VERIFY):
        return None
    return Receipt(path, attempt, expected_crc)


def backup_prerequisite(sd, attempt, receipt):
    """Only backup prerequisite; caller still needs all other write gates.

    This concerns the OLD game even if the selected new ROM has no SAVE.
    A proven old None/0 is distinct from Unknown or empty-looking data.
    """
    if (not attempt.current or not attempt.session or not attempt.operation
            or not valid_identity(attempt.old)):
        return False
    if attempt.old.medium is Medium.NONE:
        return attempt.absence_proven and attempt.old.length == 0
    if not can_capture(attempt) or receipt is None or receipt.attempt != attempt:
        return False
    record = sd.get(receipt.path)
    return (record_matches(record, attempt.old, receipt.crc)
            and (record.session, record.generation, record.operation)
            == (attempt.session, attempt.generation, attempt.operation))


@dataclass(frozen=True)
class RestoreResult:
    writes: int
    passed: bool
    contents: bytes


def restore(sd, path, expected_crc, target, target_backup, before,
            cancel=False, bad_readback=False, cancel_after_write=False):
    """Separate same-identity restore scenario, after backing up destination.

    expected_crc comes from the selected backup evidence, not from the file
    just read. Cross-profile/format conversion belongs to #81. The synthetic
    write counter does not model hardware commands or imply rollback.
    """
    record = sd.get(path)
    if (cancel or not can_capture(target)
            or len(before) != target.old.length
            or not record_matches(record, target.old, expected_crc)
            or not backup_prerequisite(sd, target, target_backup)
            or sd[target_backup.path].data != before):
        return RestoreResult(0, False, before)
    contents = record.data
    readback = (bytes([contents[0] ^ 1]) + contents[1:]
                if bad_readback else contents)
    return RestoreResult(1, not cancel_after_write and readback == record.data,
                         contents)


class SaveBackupSpec(unittest.TestCase):
    def setUp(self):
        self.identity = Identity(0x12345678, 1024, "synthetic-rev-a",
                                 "EEPROM512/raw", Medium.SEPARATE, 512)
        self.attempt = Attempt(self.identity, "cart-session-1", 1,
                               "operation-1", True)
        self.old = bytes(range(256)) * 2
        self.sd = {}

    def backup(self, attempt=None, source=None, path="old"):
        attempt = self.attempt if attempt is None else attempt
        source = self.old if source is None else source
        receipt = capture(self.sd, path, attempt, source)
        self.assertIsNotNone(receipt)
        return receipt

    def test_exact_capture_multiple_layouts(self):
        for layout, size, medium in (
            ("SRAM/raw", 32768, Medium.SEPARATE),
            ("Flash/bank0+1", 131072, Medium.SEPARATE),
            ("EEPROM512/raw", 512, Medium.SEPARATE),
            ("EEPROM8K/raw", 8192, Medium.SEPARATE),
            ("Batteryless/v1/slot-map-a", 32768, Medium.BATTERYLESS_NOR),
        ):
            with self.subTest(layout=layout):
                identity = replace(self.identity, layout=layout, length=size,
                                   medium=medium)
                attempt = replace(self.attempt, old=identity)
                data = bytes(range(256)) * (size // 256)
                self.assertFalse(backup_prerequisite(self.sd, attempt, None))
                receipt = self.backup(attempt, data, layout)
                self.assertEqual(self.sd[layout].data, data)
                self.assertEqual(receipt.crc, crc(data))
                self.assertTrue(backup_prerequisite(self.sd, attempt, receipt))

    def test_faults_never_grant_backup_receipt(self):
        for fault in Fault:
            with self.subTest(fault=fault):
                previous = self.backup(path="previous-" + fault.name)
                saved = self.sd[previous.path]
                attempt = replace(self.attempt, operation=fault.name)
                receipt = capture(self.sd, fault.name, attempt, self.old, fault)
                self.assertIsNone(receipt)
                self.assertFalse(backup_prerequisite(self.sd, attempt, receipt))
                self.assertFalse(backup_prerequisite(self.sd, attempt, previous))
                self.assertEqual(self.sd[previous.path], saved)

    def _assert_reopen_metadata_refused(self, **changed):
        class ReopenFault(dict):
            def get(self, key, default=None):
                record = super().get(key, default)
                if key == "new" and record is not None:
                    return replace(record, **changed)
                return record

        previous = self.backup(path="previous")
        old = self.sd[previous.path]
        sd = ReopenFault(self.sd)
        attempt = replace(self.attempt, operation="fresh-operation")
        receipt = capture(sd, "new", attempt, self.old)
        self.assertIsNone(receipt)
        self.assertFalse(backup_prerequisite(sd, attempt, receipt))
        self.assertFalse(backup_prerequisite(sd, attempt, previous))
        self.assertEqual(sd["previous"], old)
        self.assertEqual(sd["new"].data, self.old)
        self.assertEqual(sd.get("new"), replace(sd["new"], **changed))
        self.assertNotEqual(sd.get("new"), sd["new"])

    def test_reopen_wrong_session_refused(self):
        self._assert_reopen_metadata_refused(session="other-cart")

    def test_reopen_wrong_generation_refused(self):
        self._assert_reopen_metadata_refused(generation=2)

    def test_reopen_wrong_operation_refused(self):
        self._assert_reopen_metadata_refused(operation="another-operation")

    def test_reopen_matching_metadata_receipt(self):
        previous = self.backup(path="previous")
        old = self.sd[previous.path]
        attempt = replace(self.attempt, session="new-cart", generation=7,
                          operation="fresh-operation")
        receipt = capture(self.sd, "new", attempt, self.old)
        self.assertEqual(receipt, Receipt("new", attempt, crc(self.old)))
        self.assertEqual(self.sd["new"], Record(
            attempt.old, attempt.session, attempt.generation,
            attempt.operation, crc(self.old), self.old))
        self.assertTrue(backup_prerequisite(self.sd, attempt, receipt))
        self.assertFalse(backup_prerequisite(self.sd, attempt, previous))
        self.assertEqual(self.sd["previous"], old)

    def test_exclusive_new_file_and_retry(self):
        first = self.backup()
        original = self.sd[first.path]
        retry = replace(self.attempt, operation="retry")
        self.assertIsNone(capture(self.sd, first.path, retry, b"X" * 512))
        self.assertEqual(self.sd[first.path], original)
        self.assertFalse(backup_prerequisite(self.sd, retry, first))
        self.assertIsNone(capture(self.sd, "partial", retry, self.old, Fault.WRITE))
        partial = self.sd["partial"]
        self.assertIsNone(capture(self.sd, "partial", retry, self.old))
        self.assertEqual(self.sd["partial"], partial)
        new = self.backup(retry, path="fresh")
        self.assertTrue(backup_prerequisite(self.sd, retry, new))

    def test_untrusted_source_and_exact_size(self):
        for invalid in (
            replace(self.attempt, safe_read=False),
            replace(self.attempt, current=False),
            replace(self.attempt, session=""),
            replace(self.attempt, operation=""),
            replace(self.attempt, old=replace(self.identity, medium=Medium.UNKNOWN)),
            replace(self.attempt, old=replace(self.identity, profile="")),
            replace(self.attempt, old=replace(self.identity, layout="")),
            replace(self.attempt, old=replace(self.identity, rom_size=0)),
            replace(self.attempt, old=replace(self.identity, length=0)),
            replace(self.attempt, absence_proven=True),
        ):
            with self.subTest(invalid=invalid):
                self.assertIsNone(capture(self.sd, "old", invalid, self.old))
                self.assertFalse(backup_prerequisite(self.sd, invalid, None))
        for data in (b"", self.old[:-1], self.old + b"\xff"):
            self.assertIsNone(capture(self.sd, "old", self.attempt, data))
        self.assertEqual(self.sd, {})

    def test_no_save_requires_old_absence_evidence(self):
        absent = replace(self.attempt,
                         old=replace(self.identity, medium=Medium.NONE, length=0),
                         safe_read=False, absence_proven=True)
        self.assertTrue(backup_prerequisite(self.sd, absent, None))
        self.assertFalse(backup_prerequisite(
            self.sd, replace(absent, absence_proven=False), None))
        self.assertFalse(backup_prerequisite(
            self.sd, replace(absent, old=replace(absent.old, length=512)), None))
        self.assertFalse(backup_prerequisite(
            self.sd, replace(absent, old=replace(absent.old, medium=Medium.UNKNOWN)), None))
        self.assertFalse(backup_prerequisite(
            self.sd, replace(absent, current=False), None))
        self.assertIsNone(capture(self.sd, "none", absent, b""))
        self.assertEqual(self.sd, {})

    def test_old_batteryless_even_when_new_game_needs_no_save(self):
        old = replace(self.identity, medium=Medium.BATTERYLESS_NOR,
                      layout="Batteryless/v1/slot-map-a")
        attempt = replace(self.attempt, old=old, operation="new-ROM-None")
        self.assertFalse(backup_prerequisite(self.sd, attempt, None))
        receipt = self.backup(attempt)
        self.assertTrue(backup_prerequisite(self.sd, attempt, receipt))
        self.assertFalse(backup_prerequisite(
            self.sd, replace(attempt, safe_read=False), receipt))

    def test_uniform_saved_data_is_not_absence_proof(self):
        for byte in (0x00, 0xff):
            with self.subTest(byte=byte):
                receipt = self.backup(source=bytes([byte]) * 512, path=str(byte))
                self.assertFalse(backup_prerequisite(self.sd, self.attempt, None))
                self.assertTrue(backup_prerequisite(self.sd, self.attempt, receipt))

    def test_freshness_and_old_identity(self):
        receipt = self.backup()
        for changed in (
            replace(self.attempt, session="cart-session-2"),
            replace(self.attempt, generation=2),
            replace(self.attempt, operation="new-ROM"),
            replace(self.attempt, current=False),
            replace(self.attempt, safe_read=False),
            replace(self.attempt, old=replace(self.identity, rom_crc=0)),
            replace(self.attempt, old=replace(self.identity, rom_size=2048)),
            replace(self.attempt, old=replace(self.identity, profile="rev-b")),
            replace(self.attempt, old=replace(self.identity, layout="other-format")),
            replace(self.attempt, old=replace(self.identity, length=8192)),
        ):
            with self.subTest(changed=changed):
                self.assertFalse(backup_prerequisite(self.sd, changed, receipt))

    def test_file_changes_after_receipt(self):
        receipt = self.backup()
        record = self.sd["old"]
        for changed in (
            None,
            replace(record, data=b""),
            replace(record, data=self.old[:-1]),
            replace(record, data=self.old + b"\xff"),
            replace(record, data=b"X" * 512),
            replace(record, data=b"X" * 512, crc=crc(b"X" * 512)),
            replace(record, crc=record.crc ^ 1),
            replace(record, old=replace(self.identity, rom_crc=0)),
            replace(record, old=replace(self.identity, profile="rev-b")),
            replace(record, old=replace(self.identity, layout="other-format")),
            replace(record, session="other"),
            replace(record, generation=2),
            replace(record, operation="other"),
        ):
            with self.subTest(changed=changed is not None):
                if changed is None:
                    self.sd.pop("old", None)
                else:
                    self.sd["old"] = changed
                self.assertFalse(backup_prerequisite(self.sd, self.attempt, receipt))
        self.sd["old"] = record
        self.assertTrue(backup_prerequisite(self.sd, self.attempt, receipt))

    def restore_fixture(self):
        saved = self.backup()
        target = replace(self.attempt, session="restore-cart", operation="restore")
        before = b"\x5a" * 512
        target_backup = self.backup(target, before, "destination")
        return saved, target, before, target_backup

    def test_restore_same_identity_positive_and_readback_failure(self):
        saved, target, before, target_backup = self.restore_fixture()
        result = restore(self.sd, saved.path, saved.crc, target, target_backup, before)
        self.assertEqual(result, RestoreResult(1, True, self.old))
        failed = restore(self.sd, saved.path, saved.crc, target, target_backup,
                         before, bad_readback=True)
        self.assertEqual(failed, RestoreResult(1, False, self.old))
        cancelled = restore(self.sd, saved.path, saved.crc, target, target_backup,
                            before, cancel_after_write=True)
        self.assertEqual(cancelled, RestoreResult(1, False, self.old))

    def test_restore_refuses_bad_source_or_wrong_destination(self):
        saved, target, before, target_backup = self.restore_fixture()
        original = self.sd["old"]
        for record in (
            None,
            replace(original, data=b""),
            replace(original, data=self.old + b"\x00"),
            replace(original, data=b"X" * 512),
            replace(original, data=b"X" * 512, crc=crc(b"X" * 512)),
            replace(original, old=replace(self.identity, rom_crc=0)),
            replace(original, old=replace(self.identity, profile="rev-b")),
            replace(original, old=replace(self.identity, layout="other-format")),
        ):
            with self.subTest(record=record is not None):
                if record is None:
                    self.sd.pop("old", None)
                else:
                    self.sd["old"] = record
                result = restore(self.sd, saved.path, saved.crc, target,
                                 target_backup, before)
                self.assertEqual(result, RestoreResult(0, False, before))
        self.sd["old"] = original
        for receipt in (None, saved):
            result = restore(self.sd, saved.path, saved.crc, target, receipt, before)
            self.assertEqual(result, RestoreResult(0, False, before))
        self.assertEqual(restore(self.sd, saved.path, saved.crc, target,
                                 target_backup, before, cancel=True),
                         RestoreResult(0, False, before))
        changed_before = b"\x33" * 512
        self.assertEqual(restore(self.sd, saved.path, saved.crc, target,
                                 target_backup, changed_before),
                         RestoreResult(0, False, changed_before))
        # Even a valid backup for the new destination cannot justify a
        # restore of a different old game's data.
        wrong = replace(target, old=replace(target.old, rom_crc=0))
        other_backup = self.backup(wrong, before, "other-destination")
        self.assertEqual(restore(self.sd, saved.path, saved.crc, wrong,
                                 other_backup, before),
                         RestoreResult(0, False, before))


if __name__ == "__main__":
    unittest.main(verbosity=2)
