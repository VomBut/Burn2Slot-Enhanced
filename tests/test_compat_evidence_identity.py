# SPDX-License-Identifier: GPL-3.0-or-later
"""M08-01b: synthetic model for assembling a hardware evidence row.

All records are already independently established; this model checks their
consistency, not authenticity, electrical support or permission to write.
No files, console access, report-format changes or real ROM/SAVE.
"""
from dataclasses import dataclass, replace
from hashlib import sha256
import re
import unittest

MIB = 1024**2
KIB = 1024
HASH = re.compile(r"[0-9a-f]{64}")


@dataclass(frozen=True)
class Identity:
    version: str
    nds: str
    board: str
    revision: str
    physical_nor: int
    window: int
    sector: int
    command: str
    physical_save: str
    physical_save_size: int
    rom: str
    rom_size: int
    game_save: str
    game_save_size: int
    route: str
    source_rom: str  # original digest even when the output ROM is adapted


@dataclass(frozen=True)
class Receipt:
    identity: Identity
    kind: str
    evidence_id: str
    run: str
    environment: str = "DS"
    result: str = "PASS"
    # For dependent stages: exact write/boot receipt, respectively.
    parent: str = ""
    cold: bool = False


def save_known(kind, size):
    if kind == "None":
        return size == 0
    if kind == "SRAM/FRAM":
        return 256 <= size <= 65536 and size & (size - 1) == 0
    if kind == "EEPROM":
        return size in (512, 8192)
    if kind == "Flash":
        return size in (65536, 131072)
    return False


def identity_known(i):
    return (bool(i.version and i.board and i.revision and i.command)
            and i.board != "Unknown" and i.revision != "Unknown"
            and i.command != "Unknown"
            and all(HASH.fullmatch(h) for h in (i.nds, i.rom, i.source_rom))
            and 0 < i.rom_size <= i.window <= i.physical_nor <= 32 * MIB
            and 4096 <= i.sector <= 512 * KIB and i.sector & (i.sector - 1) == 0
            and i.physical_nor % i.sector == i.window % i.sector == 0
            and save_known(i.physical_save, i.physical_save_size)
            and save_known(i.game_save, i.game_save_size)
            and (i.game_save == "None" or
                 (i.physical_save == i.game_save and i.physical_save_size >= i.game_save_size))
            and ((i.route == "native" and i.source_rom == i.rom)
                 or (i.route == "adapted" and i.source_rom != i.rom)))


def evaluate(row, receipts):
    if not identity_known(row):
        return "UNKNOWN_IDENTITY"
    terminal = "NONE" if row.game_save == "None" else "SAVE"
    required = {"READ", "WRITE", "BOOT", terminal}
    selected = {}
    ids = set()
    for r in receipts:
        # Separate HOST and ARM columns never supply physical evidence.
        if r.environment in ("HOST", "ARM"):
            continue
        if r.environment != "DS" or not r.evidence_id or not r.run:
            return "UNPROVEN"
        if r.identity != row:
            return "IDENTITY_MISMATCH"
        if r.kind not in required or r.kind in selected or r.evidence_id in ids:
            return "CONFLICT"
        if r.result != "PASS":
            return "UNPROVEN"
        selected[r.kind] = r
        ids.add(r.evidence_id)
    if selected.keys() != required:
        return "MISSING"
    read, write, boot, last = (selected[k] for k in ("READ", "WRITE", "BOOT", terminal))
    # READ and WRITE receipts are roots; BOOT links to exact written image.
    # SAVE/NONE must be observed on the same chain after a true cold boot.
    # Deliberately conservative: all DS records belong to one validation run.
    if (len({r.run for r in selected.values()}) != 1 or read.parent or write.parent
            or boot.parent != write.evidence_id or last.parent != boot.evidence_id):
        return "CHAIN_MISMATCH"
    if not boot.cold:
        return "NO_COLD_BOOT"
    return "ROW_EVIDENCE_MATCHED"


def fake(label):
    return sha256(("synthetic:" + label).encode("ascii")).hexdigest()


def chain(i):
    terminal = "NONE" if i.game_save == "None" else "SAVE"
    return [Receipt(i, "READ", "read-1", "run-1"),
            Receipt(i, "WRITE", "write-1", "run-1"),
            Receipt(i, "BOOT", "boot-1", "run-1", parent="write-1", cold=True),
            Receipt(i, terminal, "terminal-1", "run-1", parent="boot-1")]


class Evidence(unittest.TestCase):
    def setUp(self):
        self.row = Identity("0.6.4", fake("nds604"), "P1", "R1", 16*MIB, 16*MIB,
                            128*KIB, "AMD direct", "SRAM/FRAM", 32*KIB,
                            fake("rom-A"), 8*MIB, "SRAM/FRAM", 32*KIB,
                            "native", fake("rom-A"))
        self.proof = chain(self.row)

    def test_positive(self):
        self.assertEqual(evaluate(self.row, self.proof), "ROW_EVIDENCE_MATCHED")
        # Order in which receipts are submitted is immaterial.
        self.assertEqual(evaluate(self.row, self.proof[::-1]), "ROW_EVIDENCE_MATCHED")
        adapted = replace(self.row, route="adapted", rom=fake("adapted-A"))
        self.assertEqual(evaluate(adapted, chain(adapted)), "ROW_EVIDENCE_MATCHED")

    def test_cross_identity(self):
        changes = [
            dict(version="0.3.15", nds=fake("nds315")), dict(version="0.6.3"),
            dict(nds=fake("other NDS")), dict(board="P2"), dict(revision="R2"),
            dict(physical_nor=32*MIB), dict(window=8*MIB), dict(sector=64*KIB),
            dict(command="AMD swap"), dict(physical_save="Flash", physical_save_size=65536),
            dict(physical_save_size=65536), dict(rom=fake("other ROM")),
            dict(rom_size=4*MIB), dict(game_save_size=16384),
            dict(route="adapted"), dict(source_rom=fake("other source")),
        ]
        for change in changes:
            for index in range(len(self.proof)):
                bad = self.proof.copy()
                bad[index] = replace(bad[index], identity=replace(self.row, **change))
                with self.subTest(change=change, stage=index):
                    self.assertEqual(evaluate(self.row, bad), "IDENTITY_MISMATCH")

    def test_missing_or_wrong_chain(self):
        for i in range(4):
            self.assertEqual(evaluate(self.row, self.proof[:i]+self.proof[i+1:]), "MISSING")
            for env in ("HOST", "ARM"):
                bad = self.proof.copy()
                bad[i] = replace(bad[i], environment=env)
                self.assertEqual(evaluate(self.row, bad), "MISSING")
            for outcome in ("FAIL", "BLOCKED", "SKIP"):
                bad = self.proof.copy()
                bad[i] = replace(bad[i], result=outcome)
                self.assertEqual(evaluate(self.row, bad), "UNPROVEN")
        for index, change, status in (
                (1, dict(evidence_id=""), "UNPROVEN"),
                (1, dict(evidence_id="read-1"), "CONFLICT"),
                (2, dict(run="old-run"), "CHAIN_MISMATCH"),
                (2, dict(parent="old-write"), "CHAIN_MISMATCH"),
                (2, dict(cold=False), "NO_COLD_BOOT"),
                (3, dict(parent="old-boot"), "CHAIN_MISMATCH")):
            bad = self.proof.copy()
            bad[index] = replace(bad[index], **change)
            self.assertEqual(evaluate(self.row, bad), status)
        self.assertEqual(evaluate(self.row, self.proof+[self.proof[0]]), "CONFLICT")

    def test_eeprom_sizes_and_unknown(self):
        small = replace(self.row, physical_save="EEPROM", physical_save_size=512,
                        game_save="EEPROM", game_save_size=512)
        large = replace(small, physical_save_size=8192, game_save_size=8192)
        self.assertEqual(evaluate(small, chain(small)), "ROW_EVIDENCE_MATCHED")
        self.assertEqual(evaluate(large, chain(large)), "ROW_EVIDENCE_MATCHED")
        self.assertEqual(evaluate(small, chain(large)), "IDENTITY_MISMATCH")
        for unknown in (replace(self.row, physical_save="Unknown"),
                        replace(self.row, physical_save_size=0),
                        replace(self.row, revision="Unknown"),
                        replace(self.row, nds=""), replace(self.row, window=0)):
            self.assertEqual(evaluate(unknown, chain(unknown)), "UNKNOWN_IDENTITY")

    def test_none_is_game_requirement(self):
        no_save = replace(self.row, game_save="None", game_save_size=0)
        absent = replace(no_save, physical_save="None", physical_save_size=0)
        unknown = replace(no_save, physical_save="Unknown", physical_save_size=0)
        self.assertEqual(evaluate(no_save, chain(no_save)), "ROW_EVIDENCE_MATCHED")
        self.assertEqual(evaluate(absent, chain(absent)), "ROW_EVIDENCE_MATCHED")
        self.assertEqual(evaluate(no_save, chain(absent)), "IDENTITY_MISMATCH")
        self.assertEqual(evaluate(unknown, chain(unknown)), "UNKNOWN_IDENTITY")
        self.assertEqual(evaluate(no_save, chain(no_save)[:-1]), "MISSING")
        wrong = chain(no_save)
        wrong[-1] = replace(wrong[-1], kind="SAVE")
        self.assertEqual(evaluate(no_save, wrong), "CONFLICT")


if __name__ == "__main__":
    unittest.main()
