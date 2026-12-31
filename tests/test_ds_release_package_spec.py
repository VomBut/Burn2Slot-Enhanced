# SPDX-License-Identifier: GPL-3.0-or-later
"""M09-03b: proposed user-facing RC package contract (synthetic ZIP only).

Current naming reference: Makefile, docs/DS_TEST_604_RU.txt,
docs/DS_RECEIPTS_604.txt, tools/B2S_DS_Collect.py and B2S_SD_Check.py,
LICENSE, docs/SOURCES.md, upstream/sdk-notices. The separate source package
and build verification belong to release_check and #176. Future RC file
names and manifest schema here are proposals, not an implemented packager.
"""
from dataclasses import dataclass, replace
import hashlib
import io
import json
import re
import stat
import unittest
import warnings
import zipfile

MANIFEST = "release_manifest.json"
NOTICES = (
    "LICENSE", "docs/SOURCES.md", "upstream/sdk-notices/COPYING",
    "upstream/sdk-notices/calico-COPYING.txt",
    "upstream/sdk-notices/dswifi_license.txt",
    "upstream/sdk-notices/libgba_license.txt",
    "upstream/sdk-notices/libnds_license.txt",
    "upstream/sdk-notices/maxmod_license.txt",
)
PHYSICAL = ("DS_runtime", "microSD_DLDI", "ROM_readback_on_DS",
            "cold_boot", "in_game_SAVE")
MAX_ZIP = 32 * 1024**2
MAX_TOTAL = 64 * 1024**2
MAX_MANIFEST = 65536


class Reject(ValueError):
    pass


def require(ok, reason):
    if not ok:
        raise Reject(reason)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def expected_paths(version, code, gba):
    require(re.fullmatch(r"0\.[4-9]\.(?:0|[1-9][0-9]?)", version) is not None,
            "version outside proposed series")
    series, patch = version.split(".")[1:]
    require(code == series + f"{int(patch):02d}", "report code")
    return {
        "Burn2Slot_Enhanced_v" + version + ".nds",
        "DS_TEST_" + code + "_RU.txt", "DS_RECEIPTS_" + code + ".txt",
        "B2S_DS_Collect.py", "B2S_SD_Check.py", *NOTICES,
    } | ({"B2SE_SaveTest.gba"} if gba else set())


@dataclass(frozen=True)
class Plan:
    git: str
    version: str
    code: str
    include_gba: bool
    # Independently established build and source hashes, including tools,
    # guides and licenses. A self-consistent candidate manifest is insufficient.
    hashes: dict


def pairs_unique(pairs):
    obj = {}
    for key, value in pairs:
        require(key not in obj, "duplicate JSON key: " + key)
        obj[key] = value
    return obj


def manifest_for(plan):
    return dict(schema=1, git=plan.git, version=plan.version, report_code=plan.code,
                gba=plan.include_gba, status="RC", physical={p: "BLOCKED" for p in PHYSICAL},
                files=plan.hashes)


def check(raw, plan):
    required = expected_paths(plan.version, plan.code, plan.include_gba)
    require(type(plan.include_gba) is bool and
            re.fullmatch(r"[0-9a-f]{40}", plan.git) is not None and
            plan.hashes.keys() == required and all(
                re.fullmatch(r"[0-9a-f]{64}", h) for h in plan.hashes.values()),
            "invalid trusted plan")
    require(len(raw) <= MAX_ZIP, "ZIP size")
    files, spelling, total = {}, {}, 0
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        require(len(z.infolist()) <= len(required) + 1, "member count")
        for info in z.infolist():
            name = info.filename
            require(name == info.orig_filename and name.isascii()
                    and "\\" not in name and ":" not in name
                    and all(32 <= ord(c) < 127 for c in name)
                    and all(p not in ("", ".", "..") and not p.endswith((" ", "."))
                            for p in name.split("/")), "ambiguous name")
            require(name.lower() not in spelling, "duplicate or case alias")
            spelling[name.lower()] = name
            require(stat.S_IFMT(info.external_attr >> 16) in (0, stat.S_IFREG)
                    and not info.is_dir(), "nonregular file")
            # No arbitrary files, even if an incoming manifest says they are allowed.
            require(name in required | {MANIFEST}, "unexpected file: " + name)
            total += info.file_size
            limit = MAX_MANIFEST if name == MANIFEST else MAX_ZIP
            require(0 <= info.file_size <= limit and total <= MAX_TOTAL, "member size")
            with z.open(info) as f:
                data = f.read(limit + 1)
            require(len(data) == info.file_size, "member length")
            files[name] = data
    require(files.keys() == required | {MANIFEST}, "missing required file")
    try:
        manifest = json.loads(files[MANIFEST].decode("utf-8"), object_pairs_hook=pairs_unique)
    except (UnicodeError, json.JSONDecodeError) as e:
        raise Reject("manifest syntax") from e
    expected = manifest_for(plan)
    require(isinstance(manifest, dict) and manifest.keys() == expected.keys(),
            "manifest fields")
    for field in ("schema", "git", "version", "report_code", "gba", "status",
                  "physical", "files"):
        require(type(manifest[field]) is type(expected[field])
                and manifest[field] == expected[field], "manifest " + field)
    for path in required:
        require(digest(files[path]) == plan.hashes[path], "artifact hash: " + path)
    return "RC_PACKAGE_MATCHED"


def packed(entries):
    out = io.BytesIO()
    with warnings.catch_warnings():
        warnings.filterwarnings("ignore", message="Duplicate name:")
        with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
            for path, data in entries:
                z.writestr(path, data)
    return out.getvalue()


class Package(unittest.TestCase):
    def setUp(self):
        # Nothing in the synthetic ZIP is executable firmware or third-party ROM.
        self.files = {p: ("fixture " + p).encode() for p in
                      expected_paths("0.9.0", "900", True)}
        self.plan = Plan("a"*40, "0.9.0", "900", True,
                         {p: digest(b) for p, b in self.files.items()})

    def entries(self, files=None, manifest=None):
        if files is None:
            files = self.files
        if manifest is None:
            manifest = manifest_for(self.plan)
        return list(files.items()) + [(MANIFEST, json.dumps(manifest).encode())]

    def rejected(self, entries, reason, plan=None):
        with self.assertRaisesRegex(Reject, reason):
            check(packed(entries), self.plan if plan is None else plan)

    def test_positive(self):
        self.assertEqual(check(packed(self.entries()), self.plan), "RC_PACKAGE_MATCHED")
        files = {p: b for p, b in self.files.items() if p != "B2SE_SaveTest.gba"}
        plan = replace(self.plan, include_gba=False,
                       hashes={p: digest(b) for p, b in files.items()})
        self.assertEqual(check(packed(self.entries(files, manifest_for(plan))), plan),
                         "RC_PACKAGE_MATCHED")
        self.rejected(self.entries(), "member count", plan)

    def test_artifact_and_composition(self):
        for path in self.files:
            with self.subTest(path=path):
                changed = self.files.copy()
                changed[path] += b"x"
                self.rejected(self.entries(changed), "artifact hash")
                changed.pop(path)
                self.rejected(self.entries(changed), "missing required")
        # An extra file replacing a required one tests names independently of count.
        for name in ("private.gba", "private.sav", "old.nds", "report.TXT",
                     "B2S_SD_Check_old.py", "DS_TEST_603_RU.txt",
                     "LICENSE ", "./LICENSE", "docs/../LICENSE", "docs\\SOURCES.md"):
            changed = self.files.copy()
            changed.pop("LICENSE")
            changed[name] = b"fixture"
            self.rejected(self.entries(changed), "ambiguous name|unexpected file")
        entries = self.entries()
        self.rejected(entries[:-2]+[entries[0], entries[-1]], "duplicate")
        self.rejected(entries[:-2]+[(entries[0][0].lower(), b"alias"), entries[-1]],
                      "duplicate")
        self.rejected(entries[:-1], "missing required")
        self.rejected(entries+[("private.sav", b"fixture")], "member count")

    def test_manifest_identity_and_status(self):
        for field, value in (("schema", True), ("git", "b"*40), ("version", "0.9.1"),
                             ("report_code", "901"), ("gba", False), ("status", "stable"),
                             ("physical", {p: "PASS" for p in PHYSICAL}),
                             ("files", {**self.plan.hashes, "private.sav": digest(b"x")})):
            m = manifest_for(self.plan)
            m[field] = value
            self.rejected(self.entries(manifest=m), "manifest " + field)
        # Candidate replaces a tool and its self-reported hash together.
        files = self.files.copy()
        files["B2S_SD_Check.py"] = b"another revision"
        m = manifest_for(replace(self.plan, hashes={p: digest(b) for p, b in files.items()}))
        self.rejected(self.entries(files, m), "manifest files")
        raw = json.dumps(manifest_for(self.plan)).encode()
        self.rejected(self.entries()[:-1]+[(MANIFEST,b'{"schema": 1,'+raw[1:])],
                      "duplicate JSON key")
        self.rejected(self.entries(), "report code", replace(self.plan, code="901"))


if __name__ == "__main__":
    unittest.main()
