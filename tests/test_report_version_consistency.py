#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""M09-03a: check the source-to-PC report namespace, without an SDK.

release_check/check_artifacts already verify archive identity, Makefile
version and the actual NDS banner. test_report_contract and test_ds_packet
exercise full host-generated sessions. This independent check couples the
report identifiers to the Makefile version and exercises the PC boundary
with tiny synthetic files. Only current instructions are inspected; old
report families and old documentation may remain on disk.
"""
import ast
import importlib.util
import re
from pathlib import Path
import shutil
import sys
import tempfile
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
MAKE = "Makefile"
UI = "arm9/source/main.cpp"
FORMAT = "arm9/source/diagnostics.cpp"
REPORT = "arm9/source/report.cpp"
COLLECT = "tools/B2S_DS_Collect.py"
CHECK = "tools/B2S_SD_Check.py"
ROLES = "BRST"
VERSION = re.compile(r"(?<![0-9])v?([0-9]+\.[0-9]+\.[0-9]+)(?![0-9])")
PREFIX = re.compile(r"(?<![A-Za-z0-9])(?:\[BRST\]|[BRST])([0-9]{3})")
ROLE = re.compile(r"(?<![A-Za-z0-9])([BRST])([0-9]{3})")
# Skip comments and character literals, keeping the string literals used
# by the present C++ implementation. This is not a general C++ parser.
C_TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', re.S)


class Mismatch(ValueError):
    def __init__(self, field, detail):
        self.field = field
        super().__init__(field + ": " + detail)


def require(condition, field, detail):
    if not condition:
        raise Mismatch(field, detail)


def read(root, name):
    try:
        return (root / name).read_text(encoding="utf-8")
    except (OSError, UnicodeError) as exc:
        raise Mismatch(name, str(exc)) from exc


def derive(root):
    make = read(root, MAKE)
    targets = re.findall(r"(?m)^TARGET\s*:=\s*Burn2Slot_Enhanced_v([0-9]+\.[0-9]+\.[0-9]+)\s*$", make)
    require(len(targets) == 1, "make.target", "expected one canonical TARGET")
    version = targets[0]
    major, minor, patch = map(int, version.split("."))
    require(version == f"{major}.{minor}.{patch}", "make.target", "noncanonical version")
    require(re.findall(r"(?m)^export GAME_SUBTITLE1\s*:=\s*(.*?)\s*$", make)
            == ["Experimental " + version], "make.subtitle", "differs from TARGET")
    # WORK_PLAN.md reserves 0.4.x–0.9.x: minor + two-digit PATCH.
    # 1.0, PATCH > 99, or any unassigned family needs an explicit new rule,
    # not a guessed report identifier or a silent historical collision.
    require(major == 0 and 4 <= minor <= 9 and 0 <= patch <= 99,
            "report.mapping", "report code needs explicit roadmap decision")
    return version, f"{minor}{patch:02d}"


def c_strings(text):
    return "\n".join(m.group()[1:-1] for m in C_TOKEN.finditer(text)
                     if m.group().startswith('"'))


def py_strings(text, field):
    try:
        nodes = ast.walk(ast.parse(text))
        return "\n".join(n.value.decode("ascii", "backslashreplace")
                         if isinstance(n.value, bytes) else n.value
                         for n in nodes if isinstance(n, ast.Constant)
                         and isinstance(n.value, (str, bytes)))
    except SyntaxError as exc:
        raise Mismatch(field, str(exc)) from exc


def check_version(text, expected, field):
    found = VERSION.findall(text)
    require(bool(found) and set(found) == {expected}, field,
            f"expected only {expected}, got {sorted(set(found))}")


def check_prefixes(text, expected, field, roles=""):
    found = PREFIX.findall(text)
    require(bool(found) and set(found) == {expected}, field,
            f"expected only report code {expected}, got {sorted(set(found))}")
    if roles:
        present = {m[0] for m in ROLE.findall(text)}
        require(set(roles) <= present, field, "missing report role(s): "
                + "".join(sorted(set(roles) - present)))


def instruction_paths(code):
    return f"docs/DS_TEST_{code}_RU.txt", f"docs/DS_RECEIPTS_{code}.txt"


def check_source(root):
    version, code = derive(root)
    ui = c_strings(read(root, UI))
    formatted = c_strings(read(root, FORMAT))
    report = c_strings(read(root, REPORT))
    check_version(ui, version, "ui.version")
    check_version(formatted, version, "report.header")
    check_version(report, version, "report.review_header")
    require("Burn2Slot Enhanced v" + version + r" EXPERIMENTAL\n" in formatted,
            "report.header", "missing producer header")
    require("Burn2Slot Enhanced v" + version + r" EXPERIMENTAL\n" in report,
            "report.review_header", "missing review header")
    check_prefixes(report, code, "report.prefixes", ROLES)
    for path, field in ((COLLECT, "collector"), (CHECK, "analyzer")):
        literals = py_strings(read(root, path), field)
        check_version(literals, version, field + ".version")
        check_prefixes(literals, code, field + ".prefixes", ROLES)
        require(f"[BRST]{code}[0-9]{{4}}" in literals,
                field + ".prefixes", "missing current B/R/S/T name pattern")
        if path == CHECK:
            require(f"B2S_SD_{code}_summary.json" in literals,
                    "analyzer.summary", "wrong summary filename")
    test_name, receipt_name = instruction_paths(code)
    guide = read(root, test_name)
    receipts = read(root, receipt_name)
    # The guide deliberately lists historical versions in a paragraph.
    # Only its header and active named prefixes/receipt filenames belong
    # to this version. Do not scan all historical docs or plain numbers.
    check_version(guide.splitlines()[0] if guide else "", version, "guide.version")
    check_prefixes(guide, code, "guide.prefixes", ROLES)
    refs = re.findall(r"DS_RECEIPTS_([0-9]{3})\.txt", guide)
    require(bool(refs) and set(refs) == {code}, "guide.receipt_ref",
            "receipt filename does not match current code")
    check_version(receipts.splitlines()[0] if receipts else "", version, "receipts.version")
    return version, code


def module_from(root, path, name):
    spec = importlib.util.spec_from_file_location(name, root / path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def seal(header, mode):
    # A small valid parse fixture; not a whole session or hardware verdict.
    body = (header + "\nSESSION_mode=" + mode + "\n").encode("ascii")
    return body + f"BODY_CRC32={zlib.crc32(body) & 0xffffffff:08X}\nREPORT_END\n".encode()


def pc_boundary(root, temp, version, code):
    collector = module_from(root, COLLECT, "_b2s_version_collector")
    analyzer = module_from(root, CHECK, "_b2s_version_analyzer")
    source = temp / "mixed"
    source.mkdir()
    current = {}
    for role in ROLES:
        # All four namespaces and both FAT extensions; one lower-case
        # name exercises the existing case-insensitive collection behavior.
        for ext in ("TXT", "TMP"):
            name = f"{role}{code}0001.{ext}"
            current[name] = b"synthetic " + name.encode()
    lower = f"b{code}0002.txt"
    current[lower] = b"lowercase"
    old_code = "500" if code != "500" else "401"
    previous = {f"{role}{old_code}0001.{ext}": b"historical"
                for role in ROLES for ext in ("TXT", "TMP")}
    for name, raw in {**current, **previous}.items():
        (source / name).write_bytes(raw)
    output = temp / "packet.zip"
    manifest = collector.capture(source, output)
    fields = {row["name"] for row in manifest["files"]}
    require(fields == set(current), "pc.collect_names", "wrong report namespace")
    require(manifest["firmware"] == version, "pc.manifest_version", "wrong manifest firmware")
    require(manifest["capture_status"] == "CAPTURED", "pc.capture", "unexpected partial synthetic collection")
    with zipfile.ZipFile(output) as packet:
        require(set(packet.namelist()) == set(current) | {"intake_manifest.json"},
                "pc.zip_names", "wrong packet membership")
    collected, faults = analyzer.collect(output)
    require(not faults and collected == {k.upper(): v for k, v in current.items()},
            "pc.analyzer_names", "collector/analyzer disagree on names or manifest")
    mixed, faults = analyzer.collect(source)
    require(not faults and mixed == collected, "pc.mixed", "previous reports affect current namespace")
    require(all((source / k).read_bytes() == v for k, v in previous.items()),
            "pc.history", "previous reports changed")

    header = f"Burn2Slot Enhanced v{version} EXPERIMENTAL"
    good = analyzer.parse(seal(header, "analysis"))
    require(good.get("SESSION_mode") == "analysis", "pc.header", "current header rejected")
    old_version = "0.5.0" if version != "0.5.0" else "0.4.1"
    try:
        analyzer.parse(seal(f"Burn2Slot Enhanced v{old_version} EXPERIMENTAL", "analysis"))
    except ValueError as exc:
        require("заголовок" in str(exc), "pc.header", "old header rejected for wrong reason")
    else:
        raise Mismatch("pc.header", "old version header accepted by current parser")
    for i in range(10):
        expected = f"B2S SD test T{code}{i:04d}.TXT\n".encode()
        require(analyzer.sample(i).startswith(expected), "pc.sd_sample",
                "T sample generator uses different namespace")


def replace_once(path, before, after):
    original = path.read_text(encoding="utf-8")
    require(before in original, "test.fixture", f"{path.name}: mutation target missing: {before!r}")
    path.write_text(original.replace(before, after, 1), encoding="utf-8")
    return original


def run():
    version, code = check_source(ROOT)
    print(f"PASS source namespace: {version} / B,R,S,T{code}, active guide and receipts")
    test_name, receipt_name = instruction_paths(code)
    stale_version = "0.5.0" if version != "0.5.0" else "0.4.1"
    stale_code = "500" if code != "500" else "401"
    files = (MAKE, UI, FORMAT, REPORT, COLLECT, CHECK, test_name, receipt_name)
    # Each mutation is one field in a temporary copy. No modification of
    # the real source tree, shared test runner, or firmware.
    mutations = [
        ("make target", MAKE, "Burn2Slot_Enhanced_v" + version,
         "Burn2Slot_Enhanced_v" + stale_version, "make.subtitle"),
        ("make subtitle", MAKE, "Experimental " + version, "Experimental " + stale_version, "make.subtitle"),
        ("UI version", UI, "v" + version, "v" + stale_version, "ui.version"),
        ("TXT producer header", FORMAT, "v" + version, "v" + stale_version, "report.header"),
        ("TXT review header", REPORT, "v" + version, "v" + stale_version, "report.review_header"),
    ]
    for role in ROLES:
        mutations.append((f"firmware {role} prefix", REPORT, f'"{role}{code}"',
                          f'"{role}{stale_code}"', "report.prefixes"))
    mutations += [
        ("collector regex", COLLECT, f"[BRST]{code}", f"[BRST]{stale_code}", "collector.prefixes"),
        ("collector manifest", COLLECT, f'"firmware": "{version}"',
         f'"firmware": "{stale_version}"', "collector.version"),
        ("analyzer regex", CHECK, f"[BRST]{code}", f"[BRST]{stale_code}", "analyzer.prefixes"),
        ("analyzer report header", CHECK, f"v{version} EXPERIMENTAL",
         f"v{stale_version} EXPERIMENTAL", "analyzer.version"),
        ("analyzer manifest", CHECK, f'm.get("firmware") != "{version}"',
         f'm.get("firmware") != "{stale_version}"', "analyzer.version"),
        ("analyzer T sample", CHECK, f"T{code}%04d", f"T{stale_code}%04d", "analyzer.prefixes"),
        ("analyzer summary", CHECK, f"B2S_SD_{code}_summary.json",
         f"B2S_SD_{stale_code}_summary.json", "analyzer.summary"),
        ("guide header", test_name, "ENHANCED " + version, "ENHANCED " + stale_version, "guide.version"),
        ("guide report prefix", test_name, f"S{code}", f"S{stale_code}", "guide.prefixes"),
        ("guide receipt filename", test_name, f"DS_RECEIPTS_{code}.txt",
         f"DS_RECEIPTS_{stale_code}.txt", "guide.receipt_ref"),
        ("receipt header", receipt_name, "B2S " + version, "B2S " + stale_version, "receipts.version"),
    ]
    with tempfile.TemporaryDirectory(prefix="b2s-version-") as directory:
        temp = Path(directory)
        pc_boundary(ROOT, temp, version, code)
        print("PASS PC namespace: all B/R/S/T TXT/TMP, mixed history, manifest, header, T samples")
        copy = temp / "source"
        for name in files:
            target = copy / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        require(check_source(copy) == (version, code), "test.fixture", "baseline copy differs")
        for label, name, before, after, field in mutations:
            target = copy / name
            original = replace_once(target, before, after)
            try:
                try:
                    check_source(copy)
                except Mismatch as exc:
                    require(exc.field == field, "test.mutation", f"{label}: wrong rejection: {exc}")
                    print(f"PASS mutation {label}: {exc.field}")
                else:
                    raise Mismatch("test.mutation", f"{label}: stale field accepted")
            finally:
                target.write_text(original, encoding="utf-8")
        # Missing current instructions must not be replaced by history.
        current_guide = copy / test_name
        old_guide = copy / instruction_paths(stale_code)[0]
        current_guide.rename(old_guide)
        try:
            check_source(copy)
        except Mismatch as exc:
            require(exc.field == test_name, "test.mutation", "wrong missing guide rejection")
        else:
            raise Mismatch("test.mutation", "historical filename accepted as current")
        old_guide.rename(current_guide)
        print("PASS mutation missing current guide: historical guide not substituted")
        # Boundary of the roadmap mapping: demand an explicit decision for
        # 1.0 rather than deriving a code that may collide with history.
        make = copy / MAKE
        before = make.read_text(encoding="utf-8")
        make.write_text(before.replace("Burn2Slot_Enhanced_v" + version, "Burn2Slot_Enhanced_v1.0.0", 1)
                        .replace("Experimental " + version, "Experimental 1.0.0", 1), encoding="utf-8")
        try:
            check_source(copy)
        except Mismatch as exc:
            require(exc.field == "report.mapping", "test.mutation", "wrong 1.0 rejection")
        else:
            raise Mismatch("test.mutation", "unassigned 1.0 code silently derived")
        print("PASS mapping boundary: explicit 1.0 code decision required")
        make.write_text(before, encoding="utf-8")

        # Positive control: a fully coordinated future PATCH migration.
        # Change only selected test-copy surfaces. Old guide and receipt
        # remain beside the new files, so history is not mistaken for a
        # current report family. No version is changed in the repository.
        major, minor, patch = map(int, version.split("."))
        next_patch = patch + 1 if patch < 99 else patch - 1
        future = f"{major}.{minor}.{next_patch}"
        future_code = f"{minor}{next_patch:02d}"
        namespace = re.compile(r"(\[BRST\]|[BRST]|DS_RECEIPTS_|B2S_SD_)" + code)
        new_guide, new_receipts = instruction_paths(future_code)
        for name in files:
            dest = {test_name: new_guide, receipt_name: new_receipts}.get(name, name)
            old_text = (copy / name).read_text(encoding="utf-8")
            updated = namespace.sub(lambda m: m.group(1) + future_code,
                                    old_text.replace(version, future))
            (copy / dest).write_text(updated, encoding="utf-8")
        require(check_source(copy) == (future, future_code),
                "test.migration", "coordinated PATCH migration rejected")
        migrated = temp / "migrated"
        migrated.mkdir()
        pc_boundary(copy, migrated, future, future_code)
        require((copy / test_name).is_file() and (copy / receipt_name).is_file(),
                "test.migration", "old instructions lost")
        print(f"PASS coordinated temporary migration: {future} / {future_code}; old files coexist")
    print(f"PASS M09-03a: {len(mutations) + 2} independent negative controls; no hardware assertions")


if __name__ == "__main__":
    try:
        run()
    except (Mismatch, OSError, ValueError) as error:
        print("FAIL M09-03a:", error, file=sys.stderr)
        raise SystemExit(1)
