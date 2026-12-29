# SPDX-License-Identifier: GPL-3.0-or-later
"""M09-02a: receipt/member consistency on synthetic, read-only ZIP intake.

From the repository root:
  python3 -B tests/test_intake_receipts.py               # strict contract
  python3 -B tests/test_intake_receipts.py --reproduce   # known RED on QA-23

Optionally pass --fixtures with the S/B/R/T directory produced by
run_sd_check.sh (including its bypass subdirectory) to also exercise
compare_modes with two actual model-generated sessions. The standalone
matrix needs no such directory. Neither mode writes to those fixtures.

The reproduction mode requires the exact known missing warnings as well
as the passing controls. Do not add it to the permanent regression
suite; after the analyzer fix, the strict contract should pass.
"""
import argparse
import hashlib
from pathlib import Path
import stat
import struct
import sys
from tempfile import TemporaryDirectory
from warnings import catch_warnings, filterwarnings
from zipfile import BadZipFile, ZipFile, ZipInfo, ZIP_STORED

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import B2S_DS_Collect as collector
import B2S_SD_Check as analyzer


NOTE = "Квитанция для синтетического HOST-теста\n".encode("utf-8")
RECEIPT = "receipts.txt"
INTAKE = "intake_manifest.json"
LIMIT = collector.RECEIPTS_LIMIT


def report_name(role, index):
    # Reuse the current firmware's naming from the public test generator
    # so this test has no 353-specific identifiers to migrate.
    name = analyzer.sample(0).splitlines()[0].rsplit(b" ", 1)[-1].decode("ascii")
    result = f"{role}{name[1:4]}{index:04d}.TXT"
    assert collector.NAME.fullmatch(result), result
    return result


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def archive_entries(path):
    with ZipFile(path) as archive:
        return [(member.filename, archive.read(member)) for member in archive.infolist()]


def write_zip(path, entries):
    # Keep members stored so a corruption case can flip exactly one byte
    # without changing the CRC in the local and central headers.
    with catch_warnings():
        filterwarnings("ignore", message="Duplicate name: 'receipts.txt'", category=UserWarning)
        with ZipFile(path, "x", compression=ZIP_STORED) as archive:
            for name, data in entries:
                archive.writestr(name, data)


def corrupt_receipt_crc(path):
    with ZipFile(path) as archive:
        info = archive.getinfo(RECEIPT)
        assert info.compress_type == ZIP_STORED and info.file_size > 0
    with path.open("r+b") as file:
        file.seek(info.header_offset)
        header = file.read(30)
        assert header[:4] == b"PK\x03\x04"
        name_size, extra_size = struct.unpack_from("<HH", header, 26)
        pos = info.header_offset + 30 + name_size + extra_size
        file.seek(pos)
        value = file.read(1)
        assert len(value) == 1
        file.seek(pos)
        file.write(bytes([value[0] ^ 1]))
    with ZipFile(path) as archive:
        try:
            archive.read(RECEIPT)
        except BadZipFile:
            pass
        else:
            raise AssertionError("fixture must have a bad receipt CRC")


def receipt_warning(errors):
    return any(key.lower() in (INTAKE, RECEIPT) for key in errors)


def mode_inputs(reports):
    def row(s_index, b_index):
        sn, bn = report_name("S", s_index), report_name("B", b_index)
        return sn, len(reports[sn]), analyzer.crc(reports[sn]), bn, len(reports[bn]), analyzer.crc(reports[bn])
    # Same genuine host sessions as test_ds_packet.py.
    return row(2, 1), row(0, 0)


def analyze(path, expected_reports, inputs):
    before = digest(path)
    files, faults = analyzer.collect(path)
    assert files == expected_reports, (path.name, "report bytes were not preserved")
    audited = analyzer.audit(path)
    compared = analyzer.compare_modes(path, *inputs) if inputs else None
    assert digest(path) == before, (path.name, "analysis modified the ZIP")
    return faults, audited["errors"], compared


def cases(root, reports, inputs=None):
    root.mkdir()
    source = root / "sd"
    source.mkdir()
    for name, data in reports.items():
        (source / name).write_bytes(data)
    note = root / "note.txt"
    note.write_bytes(NOTE)
    max_note = root / "max-note.txt"
    max_note.write_bytes(b"x" * LIMIT)

    with_note, without_note, at_limit = (root / name for name in ("with.zip", "without.zip", "limit.zip"))
    for archive, receipt in ((with_note, note), (without_note, None), (at_limit, max_note)):
        meta = collector.capture(source, archive, receipt)
        assert meta["capture_status"] == "CAPTURED" and not meta["issues"]
        assert meta["hardware_verdict"] == "UNTESTED_BY_COLLECTOR"
        assert meta["receipts_included"] == (receipt is not None)
        with ZipFile(archive) as incoming:
            assert incoming.testzip() is None
            assert set(incoming.namelist()) == set(reports) | {INTAKE} | ({RECEIPT} if receipt else set())
            if receipt:
                assert incoming.read(RECEIPT) == receipt.read_bytes()

    originals = {path: digest(path) for path in (with_note, without_note, at_limit)}
    entries = archive_entries(with_note)
    no_note_entries = archive_entries(without_note)
    note_free = [(name, data) for name, data in entries if name != RECEIPT]

    passed, red, unexpected = 0, [], []

    def run(name, archive, kind, expected_reports=None, missing_name=None):
        nonlocal passed
        expected_reports = reports if expected_reports is None else expected_reports
        faults, audit_errors, modes = analyze(archive, expected_reports, inputs)
        cw, aw = receipt_warning(faults), receipt_warning(audit_errors)
        comparable = modes["comparable"] if modes is not None else None
        mw = receipt_warning(modes["errors"]) if modes is not None else None
        if kind == "clean":
            ok = not faults and not aw and (modes is None or comparable)
            observed_gap = False
        elif kind == "missing-report":
            ok = missing_name in faults and missing_name in audit_errors and (
                modes is None or not comparable)
            observed_gap = False
        else:
            assert kind == "receipt-fault"
            ok = cw and aw and (modes is None or (mw and not comparable))
            # Only the established gap qualifies for the baseline reproduction.
            # Partial fixes, new errors or other unexpected outcomes do not.
            observed_gap = not faults and not aw and (modes is None or (not mw and comparable))
        status = "PASS" if ok else "RED" if observed_gap else "UNEXPECTED"
        print(f"{root.name}/{name}: {status} collect_receipt_warning={cw} "
              f"audit_receipt_warning={aw} compare_modes={comparable}", flush=True)
        if ok:
            passed += 1
        elif observed_gap:
            red.append(name)
        else:
            unexpected.append(name)
        if kind == "receipt-fault" and ok:
            # A warning about the receipt should not turn genuine report bytes
            # into unreadable or changed report entries.
            assert not (set(faults) & set(reports)), faults

    def variant(name, members, kind="receipt-fault", **kwargs):
        archive = root / (name + ".zip")
        write_zip(archive, members)
        run(name, archive, kind, **kwargs)

    run("with-receipt", with_note, "clean")
    run("without-receipt", without_note, "clean")
    run("at-limit", at_limit, "clean")
    variant("nested-same-folder", [("reports/" + name, data) for name, data in entries], "clean")
    variant("legacy-with-receipt", [(name, data) for name, data in entries if name != INTAKE], "clean")
    variant("legacy-without-receipt", [(name, data) for name, data in no_note_entries if name != INTAKE], "clean")
    missing_report = report_name("T", 0)
    variant("missing-report", [(name, data) for name, data in entries if name != missing_report],
            "missing-report", expected_reports={**reports, missing_report: None}, missing_name=missing_report)

    variant("receipt-missing", note_free)
    variant("receipt-extra", no_note_entries + [(RECEIPT, NOTE)])
    variant("receipt-directory", note_free + [(RECEIPT + "/", b"")])
    symlink = ZipInfo(RECEIPT)
    symlink.create_system = 3
    symlink.external_attr = (stat.S_IFLNK | 0o777) << 16
    variant("receipt-symlink", note_free + [(symlink, b"unused-target")])
    variant("receipt-duplicate", entries + [(RECEIPT, NOTE)])
    variant("receipt-duplicate-case", entries + [(RECEIPT.upper(), NOTE)])
    variant("receipt-other-folder", note_free + [("unrelated/" + RECEIPT, NOTE)])
    variant("receipt-oversize", note_free + [(RECEIPT, b"x" * (LIMIT + 1))])
    bad_crc = root / "receipt-bad-crc.zip"
    write_zip(bad_crc, entries)
    corrupt_receipt_crc(bad_crc)
    run("receipt-bad-crc", bad_crc, "receipt-fault")

    # Not a strict acceptance test: legacy opisi only indicate presence,
    # not the receipt's content hash. ZIP CRC can be recalculated when a
    # member is replaced. Record the observation without requiring legacy
    # content authentication or treating its absence as hardware PASS.
    replaced = root / "receipt-replaced.zip"
    changed = bytes([NOTE[0] ^ 1]) + NOTE[1:]
    assert len(changed) == len(NOTE)
    write_zip(replaced, note_free + [(RECEIPT, changed)])
    faults, audit_errors, _ = analyze(replaced, reports, inputs)
    print(f"{root.name}/receipt-replaced: observation only "
          f"collect_receipt_warning={receipt_warning(faults)} "
          f"audit_receipt_warning={receipt_warning(audit_errors)}", flush=True)

    assert all(digest(path) == value for path, value in originals.items())
    assert note.read_bytes() == NOTE and max_note.read_bytes() == b"x" * LIMIT
    assert {p.name: p.read_bytes() for p in source.iterdir()} == reports
    return passed, red, unexpected


KNOWN_RED = {
    "receipt-missing", "receipt-extra", "receipt-directory", "receipt-symlink",
    "receipt-duplicate", "receipt-duplicate-case", "receipt-other-folder",
    "receipt-oversize", "receipt-bad-crc",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reproduce", action="store_true", help="require the exact RED set on the original baseline")
    parser.add_argument("--fixtures", type=Path, help="optional model-generated reports from run_sd_check.sh")
    args = parser.parse_args()
    suites = [("synthetic", {report_name("T", i): analyzer.sample(i) for i in range(10)}, None)]
    original_fixtures = {}
    if args.fixtures:
        actual = {}
        for folder in (args.fixtures, args.fixtures / "bypass"):
            for path in folder.glob("*.TXT"):
                if not collector.NAME.fullmatch(path.name):
                    continue
                assert path.name not in actual
                actual[path.name] = path.read_bytes()
                original_fixtures[path] = digest(path)
        assert len(actual) == 26, "expected both host sessions"
        suites.append(("session", actual, mode_inputs(actual)))

    total_passed, total_red, total_unexpected = 0, 0, 0
    exact_baseline = True
    with TemporaryDirectory(prefix="b2s-intake-receipts-") as tmp:
        for name, reports, inputs in suites:
            passed, red, unexpected = cases(Path(tmp) / name, reports, inputs)
            total_passed += passed
            total_red += len(red)
            total_unexpected += len(unexpected)
            exact_baseline &= passed == 7 and set(red) == KNOWN_RED and not unexpected

    assert all(digest(path) == value for path, value in original_fixtures.items())
    print(f"M09-02a: {total_passed} PASS, {total_red} RED, {total_unexpected} UNEXPECTED; "
          f"suites={len(suites)}", flush=True)
    if args.reproduce:
        if exact_baseline:
            print("REPRODUCED: all known missing receipt warnings and passing controls; NOT FIXED")
            return 0
        print("Baseline changed: inspect results and run the strict contract")
        return 1
    if total_red or total_unexpected:
        print("FAIL: strict receipt consistency contract")
        return 1
    print("PASS: strict receipt consistency contract")
    return 0


if __name__ == "__main__":
    sys.exit(main())
