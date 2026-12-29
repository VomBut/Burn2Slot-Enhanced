# SPDX-License-Identifier: GPL-3.0-or-later
"""REL-02: lossless single-folder intake of actual host-generated report fixtures."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from B2S_DS_Collect import capture
from B2S_SD_Check import audit, compare_modes, crc
import B2S_DS_Collect as collector


def run(folder):
    src = {p.name: p.read_bytes() for d in (folder, folder / "bypass") for p in d.glob("*.TXT")}
    assert len(src) == 26
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        sd = root / "sd"
        sd.mkdir()
        ignored = {"game.gba": b"rom", "game.sav": b"save", "S3410000.TXT": b"old", "secret.txt": b"private"}
        for name, data in {**src, **ignored}.items():
            (sd / name).write_bytes(data)
        (sd / "nested").mkdir()
        (sd / "nested" / "S3539990.TXT").write_bytes(b"nested")
        note = root / "note.txt"
        note.write_bytes("Квитанции — синтетический тест\n".encode())
        z = root / "result.zip"
        m = capture(sd, z, note)
        assert m["capture_status"] == "CAPTURED" and not m["issues"]
        assert m["hardware_verdict"] == "UNTESTED_BY_COLLECTOR"
        with ZipFile(z) as a:
            assert set(a.namelist()) == set(src) | {"receipts.txt", "intake_manifest.json"}
            for entry in m["files"]:
                k = entry["name"]
                assert a.read(k) == src[k]
                assert entry == {"name": k, "status": "captured", "bytes": len(src[k]),
                                 "sha256": hashlib.sha256(src[k]).hexdigest()}
            assert a.read("receipts.txt") == note.read_bytes()
            assert json.loads(a.read("intake_manifest.json")) == m
        def rec(s, b):
            return s, len(src[s]), crc(src[s]), b, len(src[b]), crc(src[b])
        assert compare_modes(z, rec("S3530002.TXT", "B3530001.TXT"),
                             rec("S3530000.TXT", "B3530000.TXT"))["comparable"]
        # QA-19: a collector read failure must not disappear from the
        # analyzer, especially for the latest TMP reservation.
        def comparison(path):
            return compare_modes(path, rec("S3530002.TXT", "B3530001.TXT"),
                                 rec("S3530000.TXT", "B3530000.TXT"))
        bad_name = "B3530002.TMP"
        (sd / bad_name).write_bytes(b"unreadable newest attempt")
        real_snapshot = collector.snapshot
        def fail_latest(path, limit):
            if path.name == bad_name:
                raise OSError("injected read failure")
            return real_snapshot(path, limit)
        partial = root / "qa19_partial.zip"
        with patch.object(collector, "snapshot", fail_latest):
            meta = capture(sd, partial)
        assert meta["capture_status"] == "PARTIAL"
        r = audit(partial)
        assert r["highest_attempt"] == "B3530002.TXT"
        assert r["pair"] == "B3530002.TXT" and bad_name in r["errors"]
        assert r["manifest"][bad_name]["status"] == "unreadable"
        assert "intake_manifest.json" in r["errors"]
        assert not comparison(partial)["comparable"]
        assert (sd / bad_name).read_bytes() == b"unreadable newest attempt"
        (sd / bad_name).unlink()  # synthetic fixture, not a user's SD

        # Legacy ZIP without metadata is still a valid manual intake.
        def variant(name, changes=None, omitted=(), metadata=None, with_manifest=True):
            target = root / (name + ".zip")
            entries = dict(src)
            entries.update(changes or {})
            for key in omitted:
                entries.pop(key)
            with ZipFile(target, "x") as out:
                for key, data in entries.items():
                    out.writestr(key, data)
                if with_manifest:
                    out.writestr("intake_manifest.json", json.dumps(m if metadata is None else metadata))
            return target
        def altered():
            return json.loads(json.dumps(m))
        assert comparison(variant("qa19_legacy", with_manifest=False))["comparable"]
        assert comparison(z)["comparable"]
        missing = variant("qa19_missing", omitted=("B3530001.TXT",))
        r = audit(missing)
        assert r["manifest"]["B3530001.TXT"]["status"] == "unreadable"
        assert "B3530001.TXT" in r["errors"] and not comparison(missing)["comparable"]
        bad_hash = altered()
        bad_hash["files"][0]["sha256"] = "0" * 64
        assert not comparison(variant("qa19_hash", metadata=bad_hash))["comparable"]
        unknown = altered()
        unknown["capture_status"] = "PARTIAL"
        unknown["issues"] = ["не удалось прочитать каталог"]
        assert "intake_manifest.json" in audit(variant("qa19_unknown", metadata=unknown))["errors"]
        assert not comparison(variant("qa19_unknown_modes", metadata=unknown))["comparable"]
        duplicate = altered()
        duplicate["files"].append(dict(duplicate["files"][0]))
        assert not comparison(variant("qa19_duplicate", metadata=duplicate))["comparable"]
        unlisted = altered()
        unlisted["files"].pop()
        assert not comparison(variant("qa19_unlisted", metadata=unlisted))["comparable"]
        wrong = altered()
        wrong["files"].append({"name": "../B3539999.TMP", "status": "not_captured"})
        assert "intake_manifest.json" in audit(variant("qa19_bad_name", metadata=wrong))["errors"]
        invalid_status = altered()
        invalid_status["files"][0]["status"] = "unknown"
        assert not comparison(variant("qa19_status", metadata=invalid_status))["comparable"]
        assert not comparison(variant("qa19_schema", metadata={"files": []}))["comparable"]
        # A valid extracted packet and malformed/oversized metadata.
        extracted = root / "qa19_extracted"
        extracted.mkdir()
        for key, data in src.items():
            (extracted / key).write_bytes(data)
        info = extracted / "intake_manifest.json"
        info.write_text(json.dumps(m), encoding="utf-8")
        assert comparison(extracted)["comparable"]
        info.write_text("{", encoding="utf-8")
        assert not comparison(extracted)["comparable"]
        with info.open("wb") as f:
            f.truncate(4 * 1024 * 1024 + 1)
        assert not comparison(extracted)["comparable"]
        print("PASS QA-19: latest unavailable TMP, incomplete capture, missing TXT, hash, duplicate, unlisted, path, status/schema, extracted/oversized and legacy controls")

        before = z.read_bytes()
        link = root / "dangling.zip"
        link.symlink_to(root / "target.zip")
        for target in (z, link, sd / "new.zip", sd / "nested" / "new.zip", root / "notzip.txt"):
            try:
                capture(sd, target)
            except (OSError, ValueError):
                pass
            else:
                raise AssertionError(target)
        assert link.is_symlink() and not (root / "target.zip").exists()
        assert before == z.read_bytes() and not (sd / "new.zip").exists() and not (sd / "nested" / "new.zip").exists()
        # Preserve empty TXT, truncated TMP, and report above analyzer's per-file limit.
        extra = {"R3539990.TXT": b"", "S3539991.TMP": b"broken\x00", "B3539992.TXT": b"x" * 32769}
        for k, v in extra.items():
            (sd / k).write_bytes(v)
        (sd / "B3539993.TXT").mkdir()
        (sd / "R3539994.TXT").symlink_to(sd / "game.sav")
        bad = root / "partial.zip"
        m = capture(sd, bad)
        assert m["capture_status"] == "PARTIAL" and len(m["issues"]) == 2
        with ZipFile(bad) as a:
            assert set(a.namelist()) == set(src) | set(extra) | {"intake_manifest.json"}
            for k, v in extra.items():
                assert a.read(k) == v
            assert {x["name"] for x in m["files"] if x["status"] == "not_captured"} == {"B3539993.TXT", "R3539994.TXT"}
        for k,v in {**src, **ignored, **extra}.items():
            assert (sd / k).read_bytes() == v
        assert (sd / "nested" / "S3539990.TXT").read_bytes() == b"nested"
        # Case-only collision is retained but warned, not silently overwritten (POSIX).
        small = root / "small"
        small.mkdir()
        (small / "s3531234.txt").write_bytes(b"lower")
        (small / "S3531234.TXT").write_bytes(b"upper")
        casezip = root / "case.zip"
        assert capture(small, casezip)["capture_status"] == "PARTIAL"
        with ZipFile(casezip) as a:
            assert a.read("s3531234.txt") == b"lower" and a.read("S3531234.TXT") == b"upper"
        # No reports is useful partial evidence, including a CLI exit code.
        empty = root / "empty"
        empty.mkdir()
        cmd = [sys.executable, "-B", str(Path(__file__).resolve().parents[1]/"tools"/"B2S_DS_Collect.py"),
               str(empty), str(root/"empty.zip"), "--receipts", str(note)]
        r = subprocess.run(cmd, capture_output=True)
        assert r.returncode == 1
        with ZipFile(root/"empty.zip") as a:
            assert set(a.namelist()) == {"receipts.txt", "intake_manifest.json"}
            assert json.loads(a.read("intake_manifest.json"))["capture_status"] == "PARTIAL"
        assert subprocess.run(cmd,capture_output=True).returncode==2
        # Oversized report is explicitly recorded as not captured without reading it.
        huge = root/"huge"
        huge.mkdir()
        with (huge/"S3530000.TXT").open("wb") as f:
            f.truncate(32*1024*1024+1)
        m=capture(huge,root/"huge.zip")
        assert m["capture_status"]=="PARTIAL" and m["files"]==[{"name":"S3530000.TXT","status":"not_captured"}]
        # Successful CLI with no notes.
        clean = root/"clean"
        clean.mkdir()
        (clean/"S3531234.TXT").write_bytes(b"")
        r=subprocess.run(cmd[:3]+[str(clean),str(root/"clean.zip")],capture_output=True)
        assert r.returncode==0
    print("PASS REL-02: 26 exact host reports + analyzer compatibility, empty/TMP/oversized, partial/no files, links, duplicate names, no overwrite/source edits, CLI 0/1/2")


if __name__ == "__main__":
    run(Path(sys.argv[1]))
