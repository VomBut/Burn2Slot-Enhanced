# SPDX-License-Identifier: GPL-3.0-or-later
"""SD-12: actual host A/Y fixture pairs + deliberate corruption and receipt faults."""
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZipInfo
import stat
from unittest.mock import patch
import os
import subprocess
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from B2S_SD_Check import compare_modes,crc,render,save_summary,audit
from test_sd_check import sealed

def run(folder):
    src={p.name:p.read_bytes() for d in (folder,folder/"bypass") for p in d.glob("*.TXT")}
    assert len(src)==26,sorted(src)
    ds,db="S4000002.TXT","B4000001.TXT"
    bs,bb="S4000000.TXT","B4000000.TXT"
    dr,br="R"+db[1:],"R"+bb[1:]
    def receipt(s,b,files):
        return s,len(files[s]),crc(files[s]),b,len(files[b]),crc(files[b])
    receipts=(receipt(ds,db,src),receipt(bs,bb,src))
    with TemporaryDirectory() as tmp:
        z=Path(tmp)/"reports.zip"
        def check(mods=None,inputs=receipts):
            with ZipFile(z,"w") as archive:
                for k,v in {**src,**(mods or {})}.items():
                    if v is not None: archive.writestr("reports/"+k,v)
            return compare_modes(z,*inputs)
        good=check()
        assert good["comparable"],good
        assert good["same_rom"] and good["separate_batches"]
        assert all(g["passed"] for g in good["groups"].values())
        assert "Данные пригодны" in render(good)
        for k in (ds,db,dr,bs,bb,br,"T4000001.TXT","T4000019.TXT"):
            for v in (None,b"",src[k][:-1]):
                bad=check({k:v})
                assert not bad["comparable"] and k in bad["errors"],(k,bad)
        # Loss of both copies, or a complete absent group, is visible using receipts.
        assert not check({bb:None,br:None})["comparable"]
        missing=check({k:None for k in (bs,bb,br,*good["groups"]["bypass"]["t_files"])})
        assert not missing["comparable"] and missing["groups"]["default"]["passed"]
        assert not check({"B4000020.TMP":b""})["comparable"]
        assert not check(inputs=receipts[::-1])["comparable"]
        for at,x in [(0,bs),(3,bb),(1,"0"),(1,"32769"),(2,"GGGGGGGG"),(5,"123")]:
            rec=list(receipts[0]);rec[at]=x
            try: check(inputs=(rec,receipts[1]))
            except ValueError: pass
            else: raise AssertionError(rec)
        for i in (1,2,4,5):
            rec=list(receipts[0]);rec[i]=int(rec[i])+1 if i in (1,4) else "00000000"
            assert not check(inputs=(rec,receipts[1]))["comparable"]
        def replace_field(data,key,value):
            key=key.encode()+b"="
            lines=data.splitlines(keepends=True)
            assert sum(l.startswith(key) for l in lines)==1
            return sealed(b"".join(key+value+b"\n" if l.startswith(key) else l for l in lines))
        changed=replace_field(src[bs],"SD_cache_mode",b"default")
        revised={**src,bs:changed}
        assert not check({bs:changed},(receipts[0],receipt(bs,bb,revised)))["comparable"]
        for value in (b"garbage",b"4294967296",b"-1"):
            changed=replace_field(src[bb],"SESSION_SD_ms",value)
            modified={bb:changed,br:changed}
            assert not check(modified,(receipts[0],receipt(bs,bb,{**src,**modified})))["comparable"]
        # Construct an internally consistent different ROM in second fixture.
        different={}
        for k in (bs,bb,br):
            data=src[k]
            for field in ("ROM_crc","READBACK_expected_crc","READBACK_file_crc","READBACK_cart_crc"):
                data=replace_field(data,field,b"DEADBEEF")
            if k!=bs:data=replace_field(data,"PREVIOUS_rom_crc",b"DEADBEEF")
            different[k]=data
        bad=check(different,(receipts[0],receipt(bs,bb,{**src,**different})))
        assert all(g["passed"] for g in bad["groups"].values()) and not bad["same_rom"] and not bad["comparable"],bad
        # Same T batch, valid receipts and previous relationship, but not independent.
        overlap={k:replace_field(src[k],"SESSION_SD_last",b"T4000019.TXT") for k in (bs,bb,br)}
        bad=check(overlap,(receipts[0],receipt(bs,bb,{**src,**overlap})))
        assert not bad["separate_batches"] and not bad["comparable"]
        check()
        cmd=[sys.executable,str(Path(__file__).resolve().parents[1]/"tools/B2S_SD_Check.py"),str(z),
             "--compare-default",*map(str,receipts[0]),"--compare-bypass",*map(str,receipts[1]),"--json"]
        import json
        r=subprocess.run(cmd,capture_output=True,text=True)
        assert r.returncode==0 and json.loads(r.stdout)["comparable"],r.stderr
        r=subprocess.run(cmd+["--expected",db],capture_output=True,text=True)
        assert r.returncode==2
        # SD-13 fingerprints include corrupt and empty bytes, and explicitly
        # distinguish missing from unreadable. No writes to input archive.
        import hashlib
        assert good["analyzer_revision"]=="QA-21"
        assert set(good["manifest"])==set(src)
        for k,v in src.items():
            assert good["manifest"][k]==dict(status="read",bytes=len(v),crc32=crc(v),sha256=hashlib.sha256(v).hexdigest())
        for data,status in [(None,"missing"),(b"", "mismatch"),(b"x"*32769,"unreadable")]:
            result=check({br:data})
            assert result["groups"]["bypass"]["receipt_checks"][br]==status
            if data is None: assert br not in result["manifest"]
            elif status=="unreadable": assert "sha256" not in result["manifest"][br] and result["manifest"][br]["status"]=="unreadable"
            else: assert result["manifest"][br]["bytes"]==0 and result["manifest"][br]["sha256"]==hashlib.sha256(b"").hexdigest()
        # QA-21: direct/manual intake must retain invalid report entries.
        folder82=Path(tmp)/"direct"
        folder82.mkdir()
        for k,v in src.items(): (folder82/k).write_bytes(v)
        assert compare_modes(folder82,*receipts)["comparable"]
        def blocked(path,name):
            result=audit(path)
            assert result["highest_attempt"]==name[:-3]+"TXT",result["highest_attempt"]
            assert result["manifest"][name]["status"]=="unreadable",result["manifest"].get(name)
            assert name in result["errors"]
            assert not compare_modes(path,*receipts)["comparable"]
        newest="B4009999.TMP"
        entry=folder82/newest
        entry.mkdir()
        blocked(folder82,newest)
        entry.rmdir()
        for target in (folder82/db,folder82/"absent"):
            entry.symlink_to(target)
            blocked(folder82,newest)
            assert entry.is_symlink()
            entry.unlink()
        if hasattr(os,"mkfifo"):
            os.mkfifo(entry)
            blocked(folder82,newest)
            entry.unlink()
        # Detect stat/open failure for a named report, even when older pairs match.
        entry.write_bytes(b"latest attempt")
        real_lstat=Path.lstat
        def failed_lstat(path,*args,**kwargs):
            if path==entry: raise OSError("injected lstat failure")
            return real_lstat(path,*args,**kwargs)
        with patch.object(Path,"lstat",failed_lstat): blocked(folder82,newest)
        entry.unlink()
        # File replaced between metadata check and opening.
        real_open=os.open
        def changed_open(path,flags,*args,**kwargs):
            if Path(path)==folder82/db:
                (folder82/db).write_bytes(src[db]+b"changed")
            return real_open(path,flags,*args,**kwargs)
        with patch.object(os,"open",changed_open):
            changed=compare_modes(folder82,*receipts)
        assert changed["manifest"][db]["status"]=="unreadable"
        assert not changed["comparable"]
        (folder82/db).write_bytes(src[db])
        assert compare_modes(folder82,*receipts)["comparable"]
        # ZIP files support Unix entry types; never treat directory or link as a report.
        manual=Path(tmp)/"manual.zip"
        for kind in ("directory","unix_dir","symlink","fifo"):
            with ZipFile(manual,"w") as archive:
                for k,v in src.items(): archive.writestr("reports/"+k,v)
                if kind=="directory": archive.writestr("reports/"+newest+"/",b"")
                else:
                    item=ZipInfo("reports/"+newest)
                    item.create_system=3
                    item.external_attr=({"unix_dir":stat.S_IFDIR,"symlink":stat.S_IFLNK,"fifo":stat.S_IFIFO}[kind]|0o755)<<16
                    archive.writestr(item,src[db])
            baseline=manual.read_bytes()
            blocked(manual,newest)
            assert baseline==manual.read_bytes()
        # Link metadata must defeat even a byte-perfect B receipt.
        with ZipFile(manual,"w") as archive:
            for k,v in src.items():
                if k==db:
                    item=ZipInfo("reports/"+k)
                    item.create_system=3
                    item.external_attr=(stat.S_IFLNK|0o777)<<16
                    archive.writestr(item,v)
                else: archive.writestr("reports/"+k,v)
        link_receipt=compare_modes(manual,*receipts)
        assert link_receipt["groups"]["default"]["receipt_checks"][db]=="unreadable"
        assert not link_receipt["comparable"]
        # An unrelated file failing metadata lookup must not break report intake.
        irrelevant=folder82/"unrelated.sav"
        irrelevant.touch()
        def unrelated_lstat(path,*args,**kwargs):
            if path==irrelevant: raise OSError("unrelated file")
            return real_lstat(path,*args,**kwargs)
        with patch.object(Path,"lstat",unrelated_lstat):
            assert compare_modes(folder82,*receipts)["comparable"]
        print("PASS QA-21: direct directory/link/dangling-link/FIFO/stat failure, unstable open, ZIP directory/Unix directory/link/FIFO, byte-perfect link receipt, irrelevant file; intact controls")
        good=check()
        before=z.read_bytes()
        out=Path(tmp)/"summary.json"
        save_summary(out,good)
        assert json.loads(out.read_text(encoding="utf8"))==good
        original=out.read_bytes()
        for target in (out,z,Path(tmp)/"B4001234.TXT"):
            try: save_summary(target,good)
            except (FileExistsError,ValueError):pass
            else:raise AssertionError(target)
        assert not (Path(tmp)/"B4001234.TXT").exists()
        assert out.read_bytes()==original and z.read_bytes()==before
        out2=Path(tmp)/"summary2.json"
        r=subprocess.run(cmd+["--save-summary",str(out2)],capture_output=True,text=True)
        assert r.returncode==0 and out2.read_bytes()==original
        r=subprocess.run(cmd+["--save-summary",str(out2)],capture_output=True,text=True)
        assert r.returncode==2 and out2.read_bytes()==original
        # A failed comparison still exports evidence with nonzero exit.
        invalid=check({bs:None})
        out3=Path(tmp)/"failure.json"
        r=subprocess.run(cmd+["--save-summary",str(out3)],capture_output=True,text=True)
        assert r.returncode==1 and json.loads(out3.read_text(encoding="utf8"))==invalid
        assert audit(folder)["manifest"][ds]["sha256"]==hashlib.sha256(src[ds]).hexdigest()
        print("PASS SD-13: 26 exact SHA256 fingerprints, empty/missing/oversize, deterministic JSON, no overwrite, failure evidence, source archive unchanged")
        print("PASS SD-12: two real host-generated A/Y pairs, 24 file faults, absent pair/group, TMP, swapped/invalid/changed receipts, mode, time, ROM, batch and CLI")
if __name__=="__main__":run(Path(sys.argv[1]))
