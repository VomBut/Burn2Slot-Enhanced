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
from B2S_SD_Check import audit, collect, compare_modes, crc
import B2S_DS_Collect as collector


def run(folder):
    src = {p.name: p.read_bytes() for d in (folder, folder / "bypass") for p in d.glob("*.TXT")}
    assert len(src) == 26
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        sd = root / "sd"
        sd.mkdir()
        ignored = {"game.gba": b"rom", "game.sav": b"save", "S3410000.TXT": b"old", "S3530000.TXT": b"previous version", "S4000000.TXT": b"previous v0.4.0", "S4010000.TXT": b"previous v0.4.1", "S5000000.TXT": b"previous v0.5.0", "secret.txt": b"private"}
        for name, data in {**src, **ignored}.items():
            (sd / name).write_bytes(data)
        (sd / "nested").mkdir()
        (sd / "nested" / "S6099990.TXT").write_bytes(b"nested")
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
        assert compare_modes(z, rec("S6090002.TXT", "B6090001.TXT"),
                             rec("S6090000.TXT", "B6090000.TXT"))["comparable"]
        # QA-19: a collector read failure must not disappear from the
        # analyzer, especially for the latest TMP reservation.
        def comparison(path):
            return compare_modes(path, rec("S6090002.TXT", "B6090001.TXT"),
                                 rec("S6090000.TXT", "B6090000.TXT"))
        bad_name = "B6090002.TMP"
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
        assert r["highest_attempt"] == "B6090002.TXT"
        assert r["pair"] == "B6090002.TXT" and bad_name in r["errors"]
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
                    meta = m if metadata is None else metadata
                    out.writestr("intake_manifest.json", json.dumps(meta))
                    if meta.get("receipts_included") is True:
                        out.writestr("receipts.txt", note.read_bytes())
            return target
        def altered():
            return json.loads(json.dumps(m))
        assert comparison(variant("qa19_legacy", with_manifest=False))["comparable"]
        assert comparison(z)["comparable"]
        missing = variant("qa19_missing", omitted=("B6090001.TXT",))
        r = audit(missing)
        assert r["manifest"]["B6090001.TXT"]["status"] == "unreadable"
        assert "B6090001.TXT" in r["errors"] and not comparison(missing)["comparable"]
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
        wrong["files"].append({"name": "../B6099999.TMP", "status": "not_captured"})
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
        receipt = extracted / "receipts.txt"
        receipt.write_bytes(note.read_bytes())
        assert comparison(extracted)["comparable"]

        # The same receipt contract applies to extracted packets, without
        # taking receipt text for a report or following its target.
        def check_receipt_fault():
            files, faults = collect(extracted)
            assert files == src and set(faults) == {"receipts.txt"}
            result = audit(extracted)
            assert "receipts.txt" in result["errors"]
            compared = comparison(extracted)
            assert not compared["comparable"] and "receipts.txt" in compared["errors"]
            assert all(not g["passed"] and "receipts.txt" in g["errors"]
                       for g in compared["groups"].values())
            assert "receipts.txt" not in result["manifest"]

        receipt.unlink()
        check_receipt_fault()
        receipt.write_bytes(note.read_bytes())
        no_receipt = altered()
        no_receipt["receipts_included"] = False
        info.write_text(json.dumps(no_receipt), encoding="utf-8")
        check_receipt_fault()
        receipt.unlink()
        assert comparison(extracted)["comparable"]
        info.write_text(json.dumps(m), encoding="utf-8")
        receipt.mkdir()
        check_receipt_fault()
        receipt.rmdir()
        receipt.symlink_to(note)
        check_receipt_fault()
        assert receipt.is_symlink()
        receipt.unlink()
        receipt.write_bytes(b"x" * (collector.RECEIPTS_LIMIT + 1))
        check_receipt_fault()
        receipt.write_bytes(b"x" * collector.RECEIPTS_LIMIT)
        assert comparison(extracted)["comparable"]
        receipt.write_bytes(note.read_bytes())
        other = extracted / "RECEIPTS.TXT"
        other.write_bytes(note.read_bytes())
        check_receipt_fault()
        other.unlink()
        assert comparison(extracted)["comparable"]
        assert receipt.read_bytes() == note.read_bytes()
        assert all((extracted / k).read_bytes() == v for k, v in src.items())
        print("PASS M09-02b: extracted receipt missing/extra/directory/link/oversize/case duplicate, exact limit and controls, no report loss")

        info.write_text("{", encoding="utf-8")
        assert not comparison(extracted)["comparable"]
        with info.open("wb") as f:
            f.truncate(4 * 1024 * 1024 + 1)
        assert not comparison(extracted)["comparable"]
        print("PASS QA-19: latest unavailable TMP, incomplete capture, missing TXT, hash, duplicate, unlisted, path, status/schema, extracted/oversized and legacy controls")

        # QA-23: single-file snapshots do not prove that the directory
        # membership and metadata stayed unchanged over the whole capture.
        newest = "B6099999.TMP"
        for action in ("new", "delete", "change", "replace", "rename", "stat", "enumerate", "folder_swap", "cap_new", "unrelated", "stable"):
            changing = root / ("qa23_" + action)
            changing.mkdir()
            for k, v in src.items():
                (changing / k).write_bytes(v)
            target = root / ("qa23_" + action + ".zip")
            first = sorted(src, key=lambda k:(k.upper(),k))[0]
            state={"reads":0,"ready":False}
            real_lstat=Path.lstat
            real_iterdir=Path.iterdir

            def mutate(path, limit):
                data = real_snapshot(path, limit)
                state["reads"] += 1
                if state["reads"] == 1:
                    assert path.name == first
                    # Mutate only after snapshot has verified these bytes.
                    if action in ("new","cap_new"):
                        (changing / newest).write_bytes(b"new reservation")
                    elif action == "delete":
                        path.unlink()
                    elif action == "change":
                        path.write_bytes(data+b"changed")
                    elif action == "replace":
                        # Same length and bytes, distinct inode.
                        replacement=changing/"replacement.tmp"
                        replacement.write_bytes(data)
                        replacement.replace(path)
                    elif action == "rename":
                        path.rename(changing / newest)
                    elif action == "unrelated":
                        (changing/"unrelated.sav").write_bytes(b"not a report")
                if state["reads"] == len(src):
                    state["ready"]=True
                    if action=="folder_swap":
                        changed_folder=root/"qa23_old_folder"
                        changing.rename(changed_folder)
                        changing.mkdir()
                        for k,v in src.items():(changing/k).write_bytes(v)
                return data

            def late_stat(path,*args,**kwargs):
                if action=="stat" and state["ready"] and path==changing/first:
                    raise OSError("injected final stat failure")
                return real_lstat(path,*args,**kwargs)

            def late_listing(path):
                if action=="enumerate" and state["ready"] and path==changing:
                    raise OSError("injected final directory failure")
                return real_iterdir(path)

            with patch.object(collector,"snapshot",mutate), patch.object(Path,"lstat",late_stat), patch.object(Path,"iterdir",late_listing):
                with patch.object(collector,"MAX_FILES",len(src) if action=="cap_new" else collector.MAX_FILES):
                    late = capture(changing,target)
            result = audit(target)
            if action in ("stable","unrelated"):
                assert late["capture_status"]=="CAPTURED" and not late["issues"]
                assert comparison(target)["comparable"]
            else:
                assert late["capture_status"]=="PARTIAL", (action,late["capture_status"],late["issues"])
                assert late["issues"] and not comparison(target)["comparable"], action
                assert "intake_manifest.json" in result["errors"]
            # No new file can be silently added to a completed capture;
            # when there is capacity it is represented as an unreadable name.
            if action in ("new","rename"):
                assert result["highest_attempt"]==newest[:-3]+"TXT"
                assert result["manifest"][newest]["status"]=="unreadable"
                assert {"name":newest,"status":"not_captured"} in late["files"]
            if action=="cap_new":
                assert len(late["files"])==len(src)
            with ZipFile(target) as a:
                assert a.read(first)==src[first], action
                assert json.loads(a.read("intake_manifest.json"))==late
                assert newest not in a.namelist()  # preserve the original snapshot bytes only
                if action in ("new","cap_new","rename"):
                    assert (changing/newest).exists()
        # A failed initial stat is explicitly recorded, even if later reads
        # would be successful. Do not accidentally capture bytes in that case.
        initial_folder=root/"qa23_initial_stat"
        initial_folder.mkdir()
        for k,v in src.items():(initial_folder/k).write_bytes(v)
        initial_target=root/"qa23_initial_stat.zip"
        def fail_initial(path,*args,**kwargs):
            if path==initial_folder/first:raise OSError("injected initial stat failure")
            return real_lstat(path,*args,**kwargs)
        with patch.object(Path,"lstat",fail_initial):
            initial_bad=capture(initial_folder,initial_target)
        assert initial_bad["capture_status"]=="PARTIAL"
        assert {"name":first,"status":"not_captured"} in initial_bad["files"]
        assert not comparison(initial_target)["comparable"]
        print("PASS QA-23: new/deleted/changed/replaced/renamed report, initial/final stat and final listing failures, folder replacement, cap, unrelated and stable controls")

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
        extra = {"R6099990.TXT": b"", "S6099991.TMP": b"broken\x00", "B6099992.TXT": b"x" * 32769}
        for k, v in extra.items():
            (sd / k).write_bytes(v)
        (sd / "B6099993.TXT").mkdir()
        (sd / "R6099994.TXT").symlink_to(sd / "game.sav")
        bad = root / "partial.zip"
        m = capture(sd, bad)
        assert m["capture_status"] == "PARTIAL" and len(m["issues"]) == 2
        with ZipFile(bad) as a:
            assert set(a.namelist()) == set(src) | set(extra) | {"intake_manifest.json"}
            for k, v in extra.items():
                assert a.read(k) == v
            assert {x["name"] for x in m["files"] if x["status"] == "not_captured"} == {"B6099993.TXT", "R6099994.TXT"}
        for k,v in {**src, **ignored, **extra}.items():
            assert (sd / k).read_bytes() == v
        assert (sd / "nested" / "S6099990.TXT").read_bytes() == b"nested"
        # Case-only collision is retained but warned, not silently overwritten (POSIX).
        small = root / "small"
        small.mkdir()
        (small / "s6091234.txt").write_bytes(b"lower")
        (small / "S6091234.TXT").write_bytes(b"upper")
        casezip = root / "case.zip"
        assert capture(small, casezip)["capture_status"] == "PARTIAL"
        with ZipFile(casezip) as a:
            assert a.read("s6091234.txt") == b"lower" and a.read("S6091234.TXT") == b"upper"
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
        with (huge/"S6090000.TXT").open("wb") as f:
            f.truncate(32*1024*1024+1)
        m=capture(huge,root/"huge.zip")
        assert m["capture_status"]=="PARTIAL" and m["files"]==[{"name":"S6090000.TXT","status":"not_captured"}]
        # Successful CLI with no notes.
        clean = root/"clean"
        clean.mkdir()
        (clean/"S6091234.TXT").write_bytes(b"")
        r=subprocess.run(cmd[:3]+[str(clean),str(root/"clean.zip")],capture_output=True)
        assert r.returncode==0
    print("PASS REL-02: 26 exact host reports + analyzer compatibility, empty/TMP/oversized, partial/no files, links, duplicate names, no overwrite/source edits, CLI 0/1/2")


if __name__ == "__main__":
    run(Path(sys.argv[1]))
