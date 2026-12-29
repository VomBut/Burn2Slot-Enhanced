# SPDX-License-Identifier: GPL-3.0-or-later
"""Run with a directory containing a known good S/B/R/T host session."""
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZIP_DEFLATED
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from B2S_SD_Check import audit,crc,render

def sealed(data):
    body=data.split(b"BODY_CRC32=")[0]
    return body+b"BODY_CRC32="+crc(body).encode()+b"\nREPORT_END\n"

def run(folder):
    src={p.name:p.read_bytes() for p in folder.glob("*.TXT")}
    b="B3530001.TXT";r="R3530001.TXT";s="S3530002.TXT";t="T3530015.TXT"
    assert not audit(folder)["errors"] and len(src)==13
    with TemporaryDirectory() as tmp:
        z=Path(tmp)/"test.zip"
        def check(mods,expected=None,*receipt):
            with ZipFile(z,"w",ZIP_DEFLATED) as archive:
                for k,v in {**src,**mods}.items():
                    if v is not None:archive.writestr("reports/"+k,v)
            return audit(z,expected,*receipt)
        assert not check({})["errors"]
        assert check({})["reports"][s]["sd_cache_mode"]=="default"
        assert "обычный кэш" in render(check({}))
        for value in (b"invalid",b""):
            bad=sealed(src[s].replace(b"SD_cache_mode=default",b"SD_cache_mode="+value))
            assert s in check({s:bad})["errors"]
        cross=sealed(src[b].replace(b"\nSD_cache_mode=default",b"\nSD_cache_mode=bypass"))
        changed=check({b:cross,r:cross})
        assert not changed["errors"] and changed["reports"][b]["sd_cache_mode"]=="bypass"
        assert any("разным режимом" in n for n in changed["notes"])
        bad=sealed(cross.replace(b"PREVIOUS_SD_cache_mode=default",b"PREVIOUS_SD_cache_mode=bypass"))
        assert b in check({b:bad,r:bad})["errors"]
        bypass_s=sealed(src[s].replace(b"SD_cache_mode=default",b"SD_cache_mode=bypass"))
        assert not check({s:bypass_s,b:bad,r:bad})["errors"]
        write=sealed(bypass_s.replace(b"SESSION_mode=suite_read",b"SESSION_mode=suite_write"))
        assert "запись в диагностическом режиме" in check({s:write})["errors"][s]
        print("PASS SD-11 provenance: cached/bypass, cross-mode, invalid or contradictory")
        receipt=(s.lower(),len(src[s]),crc(src[s]).lower())
        assert not audit(folder,b,*receipt)["errors"]
        other="S3530009.TXT"
        mixed={other:src[s]}
        assert b in check(mixed)["errors"]
        good=check(mixed,b,*receipt)
        assert not good["errors"] and good["suite"]==s and good["highest_suite"]==other
        assert crc(src[s]) in render(good)
        absent="S3530008.TXT"
        for data in (None,b"",src[s][:-1]):
            lost=check({absent:data},b,absent)
            assert {absent,b,r}<=lost["errors"].keys()
        assert b in check(mixed,b,other)["errors"]
        assert r in check({**mixed,b:None},b,other)["errors"]
        assert "размер" in check({},b,s,len(src[s])+1)["errors"][s]
        wrong="%08X"%(int(crc(src[s]),16)^1)
        assert "CRC32" in check({},b,s,None,wrong)["errors"][s]
        assert check({b:None,r:None},b,s)["highest"]==""
        for bad in [(b,),("S3310002.TXT",),("",1),(s,"-1"),(s,None,"abcd"),(s,None,"GGGGGGGG")]:
            try: check({},b,*bad)
            except ValueError: pass
            else: raise AssertionError(bad)
        print("PASS SD-05 screen A receipt, gaps, old pair, missing S, R fallback, size, CRC and invalid input")
        y=(len(src[b]),crc(src[b]).lower())
        def compare(mods):
            return check(mods,b,*receipt,*y)
        assert compare({})["y_checks"]=={b:"match",r:"match"}
        changed=sealed(src[b].replace(b"ui_russian=0",b"ui_russian=1"))
        assert len(changed)==y[0] and crc(changed)!=y[1].upper()
        assert not check({b:changed,r:changed})["errors"]
        for bad_key,good_key in [(b,r),(r,b)]:
            for data in (None,b"",src[b][:-1],changed):
                outcome=compare({bad_key:data})
                assert outcome["y_checks"]=={bad_key:"missing" if data is None else "mismatch",good_key:"match"}
                assert bad_key in outcome["errors"]
                assert good_key+" — размер и CRC32 совпали" in render(outcome)
        neither=compare({b:changed,r:changed})
        assert set(neither["errors"])=={b,r} and set(neither["y_checks"].values())=={"mismatch"}
        assert compare({b:None,r:None})["y_checks"]=={b:"missing",r:"missing"}
        assert compare({r:b"0"*32769})["y_checks"][r]=="unreadable"
        broken=src[b][:-1]
        outcome=check({b:broken,r:broken},b,*receipt,len(broken),crc(broken))
        assert outcome["y_checks"][b]=="match" and b in outcome["errors"]
        for name,n,c in [(None,*y),(b,0,y[1]),(b,None,y[1]),(b,y[0],""),(b,y[0],"Z"*8)]:
            try: check({},name,*receipt,n,c)
            except ValueError: pass
            else: raise AssertionError("invalid Y accepted")
        assert not check({},b)["y_checks"]
        print("PASS SD-06 B/R receipt, conflicts, missing, damaged, invalid and legacy input")
        partial=(folder/"partial.dat").read_bytes()
        extra="B3530003.TXT"
        result=check({extra:partial,"R3530003.TXT":partial})
        assert result["reports"][extra]["nor_prep"]["total_ms"]==20
        assert render(result).count("подготовка NOR (отменена)")==1
        for bad in (b"21",b"-1",b"no"):
            x=sealed(partial.replace(b"NOR_PREP_total_ms=20",b"NOR_PREP_total_ms="+bad))
            assert "замеры NOR" in check({extra:x})["errors"][extra]
        # Real manual/quick outcomes, kept outside the Y pair selected above.
        for mode in ("manual","quick"):
            for outcome in ("done","cancel","error","error_cancel"):
                raw=(folder/(mode+"_"+outcome+".dat")).read_bytes()
                k="B3530098.TXT"; copy="R3530098.TXT"
                result=check({k:raw,copy:raw},b)
                if outcome=="done":
                    assert k not in result["errors"] and copy not in result["errors"],result["errors"]
                else:
                    msg="ошибка очистки SAVE" if "error" in outcome else "отмена после очистки SAVE"
                    assert msg in result["errors"][k] and msg in result["errors"][copy]
        print("PASS QA-06 analyzer: 8 real manual/quick outcomes, both copies, error priority")
        # QA-08: real UI reports for 512 B and 8 KiB, including final
        # successful verification with B, interrupted init, and error+B.
        for i in range(30):
            raw=(folder/f"ee_{i}.dat").read_bytes()
            k="B3530097.TXT";copy="R3530097.TXT"
            result=check({k:raw,copy:raw},b)
            fields=dict(line.split("=",1) for line in raw.decode().splitlines() if "=" in line)
            status,stop=fields["SAVE_INIT_result"],fields["SAVE_INIT_stop"]
            assert fields["SAVE_type"]==("EEPROM 512 B" if i<15 else "EEPROM 8 KiB")
            msg=("ошибка очистки SAVE" if status=="FAIL" else "очистка EEPROM остановлена" if status=="CANCELLED" else
                 "отмена после очистки SAVE" if stop=="1" else None)
            if msg is None:
                assert k not in result["errors"] and copy not in result["errors"],result["errors"]
            else:
                assert msg in result["errors"][k] and msg in result["errors"][copy]
            assert "некорректные счётчики" not in result["errors"].get(k,"")
        healthy=(folder/"ee_0.dat").read_bytes()
        for field,value in ((b"EEPROM_INIT_written_bytes",b"7"),(b"EEPROM_INIT_verified_bytes",b"0"),
                            (b"EEPROM_INIT_verified_bytes",b"520"),(b"EEPROM_INIT_written_bytes",b"0512")):
            import re
            broken=sealed(re.sub(rb"(?m)^"+field+rb"=[^\n]*",field+b"="+value,healthy))
            assert "некорректные счётчики" in check({k:broken,copy:broken},b)["errors"][k]
        print("PASS QA-08 analyzer: 30 real EEPROM outcomes + 4 malformed counters")
        # QA-09: real manual pre-init outcomes outside the selected A/Y
        # pair and as standalone reports (no S/Y expected).
        k,copy="B3530096.TXT","R3530096.TXT"
        outcomes=("PASS","FAIL","FAIL","FAIL","CANCELLED","FAIL","FAIL","CANCELLED")*2
        for i,expected_result in enumerate(outcomes+("PASS",)):
            raw=(folder/(f"manual_pre_{i}.dat" if i<16 else "manual_no_save.dat")).read_bytes()
            result=check({k:raw,copy:raw},b)
            for name in (k,copy):
                info=result["reports"][name]
                assert info["txt_integrity"]=="PASS" and info["manual_result"]==expected_result and info["manual_consistent"],(i,result)
                assert (name not in result["errors"])==(expected_result=="PASS")
            solo=Path(tmp)/"manual.zip"
            with ZipFile(solo,"w") as archive:
                archive.writestr(k,raw);archive.writestr(copy,raw)
            alone=audit(solo)
            assert not alone["suite"] and not alone["y_checks"] and "S353" not in alone["errors"]
            assert (not alone["errors"])==(expected_result=="PASS")
            assert "CRC тела TXT совпала" in render(alone)
            explicit=audit(solo,k,y_bytes=len(raw),y_crc=crc(raw))
            assert explicit["y_checks"]=={k:"match",copy:"match"} and k in explicit["errors"] and copy in explicit["errors"]
        healthy=(folder/"manual_pre_0.dat").read_bytes()
        for field,value in ((b"MANUAL_result",b"CANCELLED"),(b"MANUAL_ROM_result",b"FAIL"),(b"MANUAL_stop",b"1"),
                             (b"ROM_program_verified",b"0"),(b"SAVE_INIT_result",b"SKIP"),(b"MANUAL_result",None),
                             (b"SESSION_SOURCE_CLOSE",b"SKIP"),(b"MANUAL_ROM_result",b"SKIP")):
            prefix=field+b"="
            body=healthy.split(b"BODY_CRC32=")[0]
            broken=sealed(b"".join(l for l in body.splitlines(True) if not l.startswith(prefix))+
                          (prefix+value+b"\n" if value is not None else b""))
            assert "противоречивый результат ручной записи" in check({k:broken,copy:broken},b)["errors"][k]
        with ZipFile(solo,"w") as archive:archive.writestr(copy,healthy)
        assert k in audit(solo)["errors"] and not ("S353" in audit(solo)["errors"])
        with ZipFile(solo,"w") as archive:archive.writestr(k,healthy[:-1]);archive.writestr(copy,healthy)
        assert k in audit(solo)["errors"] and copy not in audit(solo)["errors"]
        print("PASS QA-09 analyzer: 17 actual manual outcomes, standalone/mixed/Y receipts, 8 contradictory fields, missing/truncated pair")
        # QA-10: actual QuickWrite reports captured via the production UI.
        # No-SAVE cases have identical policy with or without a SAVE chip.
        k,copy="B3530098.TXT","R3530098.TXT"
        solo=Path(tmp)/"quick.zip"
        def quick_only(raw,other=None,expected=None):
            with ZipFile(solo,"w") as archive:
                archive.writestr(k,raw)
                if other is not None:archive.writestr(copy,other)
            return audit(solo,expected,y_bytes=len(raw) if expected else None,y_crc=crc(raw) if expected else None)
        controls=("quick_done","quick_none_chip","quick_none_nochip")
        for name in controls+("quick_cancel","quick_error","quick_error_cancel"):
            raw=(folder/(name+".dat")).read_bytes()
            healthy=name in controls
            alone=quick_only(raw,raw)
            mixed=check({k:raw,copy:raw},b)
            for result in (alone,mixed):
                assert "S353" not in result["errors"]
                for key in (k,copy):
                    info=result["reports"][key]
                    assert info["txt_integrity"]=="PASS" and info["quick_result"]==("PASS" if healthy else "FAIL"),(name,result)
                    assert info["quick_consistent"]==healthy and (key not in result["errors"])==healthy
                assert "CRC тела TXT совпала, автоматическая запись:" in render(result)
            explicit=quick_only(raw,raw,k)
            assert explicit["y_checks"]=={k:"match",copy:"match"} and k in explicit["errors"] and copy in explicit["errors"]
        mutations={
            "quick_done":(("ROM_program_verified",0),("ROM_test_passed",0),("ROM_test_attempted",0),
                ("ROM_test_bad_bytes",1),("ROM_test_bytes",0),("ROM_limit",1),("capacity_uncertain",1),
                ("ROM_RTC_hint",1),("SAVE_type","Unknown"),("SAVE_test_passed",0),("SAVE_tested",0),
                ("SAVE_test_bad_bits",1),("SAVE_bytes",0),("SAVE_test_bytes",0),("ROM_save","Unknown"),
                ("ROM_save_bytes",65536)),
            "quick_none_nochip":(("SAVE_type","SRAM/FRAM"),("SAVE_bytes",32768),("SAVE_test_bytes",32768),
                ("ROM_test_passed",0),("ROM_test_bad_bits",1),("ROM_test_bytes",0))}
        import re
        def mutate(raw,field,value):
            body=raw.split(b"BODY_CRC32=")[0]
            pat=field.encode()+b"="
            updated=re.sub(rb"(?m)^"+pat+rb"[^\n]*",pat+str(value).encode(),body)
            assert updated!=body,field
            return sealed(updated)
        for name,changes in mutations.items():
            raw=(folder/(name+".dat")).read_bytes()
            for field,value in changes:
                broken=mutate(raw,field,value)
                for result in (quick_only(broken,broken),check({k:broken,copy:broken},b)):
                    assert {k,copy}<=result["errors"].keys(),(field,result)
                    assert result["reports"][k]["txt_integrity"]=="PASS" and not result["reports"][k]["quick_consistent"]
                    assert "успех не подтверждён" in render(result)
        healthy=(folder/"quick_done.dat").read_bytes()
        # Chip bigger than the ROM requirement remains permitted.
        larger=mutate(mutate(healthy,"SAVE_bytes",65536),"SAVE_test_bytes",65536)
        assert not quick_only(larger,larger)["errors"]
        assert copy in quick_only(healthy)["errors"]
        assert k in quick_only(healthy[:-1],healthy)["errors"]
        diff=quick_only(healthy,larger)
        assert {k,copy}<=diff["errors"].keys() and "автоматическая запись: завершена" not in render(diff)
        manual=(folder/"manual_pre_0.dat").read_bytes()
        assert {k,copy}<=quick_only(healthy,manual)["errors"].keys()
        print("PASS QA-10 analyzer: 6 actual quick outcomes, 22 contradictory fields, standalone/mixed/Y, larger SRAM, missing/truncated/different/mixed-role pair")
        # QA-11: actual independent comparisons, separate from A/Y.
        k,copy="B3530095.TXT","R3530095.TXT"
        solo=Path(tmp)/"compare.zip"
        def compare_only(raw,other=None,expected=None,*receipt):
            with ZipFile(solo,"w") as archive:
                if raw is not None:archive.writestr(k,raw)
                if other is not None:archive.writestr(copy,other)
            return audit(solo,expected,*receipt,y_bytes=len(raw) if expected else None,y_crc=crc(raw) if expected else None)
        cases=(("ok",None),("diff","different"),("close","source_close"),("missing","source_read"),("bound","incomplete"))
        for kind,detail in cases:
            raw=(folder/f"compare_{kind}.dat").read_bytes()
            for result in (compare_only(raw,raw),check({k:raw,copy:raw},b)):
                assert "S353" not in result["errors"]
                for key in (k,copy):
                    info=result["reports"][key]
                    assert info["txt_integrity"]=="PASS" and info["compare_result"]==("PASS" if detail is None else "FAIL")
                    assert info["compare_consistent"]==(detail is None) and (key not in result["errors"])==(detail is None),(kind,result)
                    assert info.get("compare_detail")==detail and info["compare_pair_confirmed"]==(detail is None),(kind,info)
                    if detail=="different":assert info["compare_bad_bytes"]==1 and info["compare_first_bad"]=="007FFFFF"
                assert "CRC тела TXT совпала, сверка ROM:" in render(result)
                assert ("сверка ROM: совпадение ROM" in render(result))==(detail is None)
            explicit=compare_only(raw,raw,k)
            assert explicit["y_checks"]=={k:"match",copy:"match"} and {k,copy}<=explicit["errors"].keys()
        healthy=(folder/"compare_ok.dat").read_bytes()
        mutations=(("ROM_program_verified","1"),("SESSION_SD_attempted","1"),("SESSION_SD_passed","1"),
                   ("SESSION_SD_created","10"),("SESSION_SD_rechecked","10"),("SESSION_SD_ms","1"),
                   ("SESSION_SD_last","T3530009.TXT"),("SESSION_SD_stage","verified"),("SESSION_SD_error","5"),
                   ("SESSION_REPORT","PASS"),("READBACK_reason","ROM differs"),("EEPROM_INIT_written_bytes","8"),
                   ("PREVIOUS_valid","1"))
        def compare_mutate(raw,key,value):
            body=raw.split(b"BODY_CRC32=")[0]
            prefix=key.encode()+b"="
            assert any(l.startswith(prefix) for l in body.splitlines()) or key in ("EEPROM_INIT_written_bytes","PREVIOUS_valid")
            return sealed(b"".join(l for l in body.splitlines(True) if not l.startswith(prefix))+prefix+value.encode()+b"\n")
        for field,value in mutations:
            broken=compare_mutate(healthy,field,value)
            for result in (compare_only(broken,broken),check({k:broken,copy:broken},b)):
                assert {k,copy}<=result["errors"].keys(),(field,result)
                assert result["reports"][k]["txt_integrity"]=="PASS" and not result["reports"][k]["compare_consistent"]
                assert "сверка ROM: совпадение ROM" not in render(result)
        # A retained diagnostic test does not imply writes in this comparison.
        # These are historical Cart fields, not operation stage flags.
        prior=mutate(healthy,"ROM_test_passed",1)
        assert not compare_only(prior,prior)["errors"]
        for pair in ((healthy,None),(None,healthy),(healthy[:-1],healthy),(healthy,(folder/"quick_done.dat").read_bytes()),(healthy,prior)):
            result=compare_only(*pair)
            assert result["errors"] and "сверка ROM: совпадение ROM" not in render(result)
            assert not any(info.get("compare_pair_confirmed") for info in result["reports"].values())
        latest_with_history=check({k:healthy,copy:healthy})
        assert not latest_with_history["errors"] and latest_with_history["suite"]=="" and latest_with_history["highest_suite"]==s
        mismatch=(folder/"compare_diff.dat").read_bytes()
        for field,value in (("READBACK_bad_bytes","2"),("READBACK_first_bad","00800000"),
                            ("READBACK_file_crc","00000000"),("READBACK_complete","0"),("READBACK_bad_bytes","0")):
            broken=compare_mutate(mismatch,field,value)
            result=compare_only(broken,broken)
            assert result["errors"] and result["reports"][k]["compare_detail"]=="incomplete"
        # CRC collisions do not override a factual byte mismatch.
        collision=compare_mutate(mismatch,"READBACK_cart_crc",result["reports"][k]["ROM_crc"])
        assert compare_only(collision,collision)["reports"][k]["compare_detail"]=="different"
        print("PASS QA-11 analyzer: 5 actual comparisons, 13 contradictory fields, 5 invalid mismatch details, CRC collision, standalone/mixed/Y and pair checks")
        prefix=src[b][:len(src[s])]
        assert len(prefix)==len(src[s]) and len(src[b])>len(prefix)
        msg=check({s:prefix,b:None,r:None})["errors"][s]
        assert "сверки Y" in msg and "этот же S" in msg and "обрыв" in msg
        assert "сверки Y" not in check({s:src[s][:-1]})["errors"][s]
        earlier={"B3530000.TXT":src[b],"R3530000.TXT":src[r]}
        for data in [None,b"",src[b][:-1],src[b]+b"x",src[b].replace(b"PASS",b"FAIL",1)]:
            result=check({**earlier,b:data})
            assert result["pair"]==b and b in result["errors"] and r not in result["errors"]
            assert any(r in note for note in result["notes"])
        assert r in check({r:None})["errors"]
        assert b in check({**earlier,b:None,r:None},b)["errors"]
        assert s in check({s:b""})["errors"]
        assert t in check({t:None})["errors"]
        assert t in check({t:src["T3530016.TXT"]})["errors"]
        assert b in check({b:sealed(src[b].replace(b"PREVIOUS_report=S3530002",b"PREVIOUS_report=S3530000"))})["errors"]
        assert s in check({s:sealed(src[s].replace(b"READBACK_passed=1",b"READBACK_passed=0"))})["errors"]
        assert s in check({s:sealed(src[s].replace(b"SESSION_checks=PASS",b"SESSION_checks=PASS\nSESSION_checks=PASS"))})["errors"]
        assert b in check({r:sealed(src[r].replace(b"ui_russian=0",b"ui_russian=1"))})["errors"]
        assert "B3530002.TMP" in check({"B3530002.TMP":b""})["errors"]
        for extra in [{b.lower():src[b]},{"other/"+b:src[b]}]:
            try: check(extra)
            except ValueError: pass
            else: raise AssertionError("ambiguous input accepted")
        assert not check({"game.gba":b"ignored","B3220000.TXT":b""})["errors"]
    assert src=={p.name:p.read_bytes() for p in folder.glob("*.TXT")}
    print("PASS SD-03 folder/ZIP, empty, missing, stale, corrupt, duplicate, conflicting and foreign reports, unchanged input")

def repeat_reports(folder):
    from B2S_SD_Check import parse
    import shutil
    sources=sorted(folder.glob("report_copy_*"))
    assert len(sources)==13
    for d in sources:
        original,first,latest=(d/"names.dat").read_text().split()
        initial="FAIL" if d.name.endswith("_fail") else "PASS"
        operation="FAIL" if d.name.endswith("_bad") else "PASS"
        outcome=audit(d)
        assert outcome["suite"]=="" and outcome["pair"]==latest and "S353" not in outcome["errors"],(d,outcome)
        for pair in {first,latest}:
            for k in (pair,"R"+pair[1:]):
                info=outcome["reports"][k]
                assert info["txt_integrity"]=="PASS" and info["report_copy_valid"] and info["report_copy_pair_intact"]
                assert info["report_initial"]==initial and info["report_operation"]==operation
                assert (k not in outcome["errors"])==(operation==initial=="PASS"),(d,k,outcome["errors"])
        body=(d/latest).read_bytes();other="R"+latest[1:]
        explicit=audit(d,latest,y_bytes=len(body),y_crc=crc(body))
        assert explicit["y_checks"]=={latest:"match",other:"match"} and {latest,other}<=explicit["errors"].keys()
        if d.name=="report_copy_y_ok":
            original_body=(d/original).read_bytes()
            assert not audit(d,original,y_bytes=len(original_body),y_crc=crc(original_body))["errors"]
        if original!="-":assert "REPORT_export" not in parse((d/original).read_bytes())
        assert "повторный TXT: пара B/R совпала" in render(outcome)
        assert ("первичное сохранение: ошибка" in render(outcome))==(initial=="FAIL")
        assert "результат операции: "+operation in render(outcome)
    # Mutate both copies with CRC-resealed, contradictory role evidence.
    source=folder/"report_copy_compare_ok"
    original,first,latest=(source/"names.dat").read_text().split()
    other="R"+latest[1:]
    body=(source/latest).read_bytes()
    with TemporaryDirectory() as tmp:
        p=Path(tmp)
        def run(raw,backup):
            for k,v in ((latest,raw),(other,backup)):
                f=p/k
                if v is None:f.unlink(missing_ok=True)
                else:f.write_bytes(v)
            return audit(p)
        changes=((b"REPORT_export=copy\n",b""),(b"REPORT_initial=PASS\n",b""),
                 (b"REPORT_export=copy",b"REPORT_export=original"),(b"REPORT_initial=PASS",b"REPORT_initial=FAIL"),
                 (b"REPORT_initial=PASS",b"REPORT_initial=UNKNOWN"),
                 (b"SESSION_REPORT=PASS",b"SESSION_REPORT=RUNNING"))
        for old,new in changes:
            assert old in body;broken=sealed(body.replace(old,new))
            result=run(broken,broken)
            assert {latest,other}<=result["errors"].keys(),result
            assert not result["reports"][latest]["report_copy_pair_intact"]
        for raw,backup in ((body,None),(body,body[:-1]),(body,sealed(body.replace(b"ui_russian=0",b"ui_russian=1")))):
            result=run(raw,backup)
            assert result["errors"] and not result["reports"][latest]["report_copy_pair_intact"]
        # A normal original receipt still works after re-export.
        first_body=(source/original).read_bytes()
        result=run(first_body,first_body)
        assert not result["errors"] and "report_copy" not in result["reports"][latest]
        result=run(body,first_body)
        assert {latest,other}<=result["errors"].keys()
    print("PASS QA-13 analyzer: 13 real re-save scenarios, first TXT failure retained, explicit Y rejects copies, 6 malformed markers and damaged/mixed pair cases")

def mixed_receipts(folder, verify=True):
    source=folder/"report_copy_y_ok"
    y,first,latest=(source/"names.dat").read_text().split()
    r="R"+y[1:]
    copy_mate="R"+latest[1:]
    a=next(p.name for p in source.glob("S*.TXT"))
    new_a=next(p.name for p in folder.glob("S*.TXT"))
    new_y=next(p.name for p in folder.glob("B*.TXT"))
    # All intact files are actual host-generated files. The next A exists
    # in the same archive, but its Y need not have been run.
    old={p.name:p.read_bytes() for p in source.glob("*.TXT")}
    newer={p.name:p.read_bytes() for p in folder.glob("*.TXT") if p.name.startswith(("S","T"))}
    assert a<new_a and not (old.keys()&newer.keys())
    src={**old,**newer}
    new_y_body=(folder/new_y).read_bytes()
    assert y!=latest and old[y]==old[r] and src[latest]==src[copy_mate]
    assert b"PREVIOUS_report="+a.encode()+b"\n" in src[y]
    assert b"PREVIOUS_report="+new_a.encode()+b"\n" in new_y_body
    cases=[]
    def add(name,mods=None,*,selected=y,screen=True,explicit_a=None,chosen=a,
            required=(),clean=False,unaffected=(),source_kind="linked_y",receipt=None):
        cases.append((name,mods or {},selected,screen,explicit_a,chosen,set(required),clean,set(unaffected),source_kind,receipt))
    add("original_y_with_newer_A_and_copies",clean=True)
    add("original_y_name_only",screen=False,clean=True)
    add("explicit_original_A",explicit_a=a,source_kind="explicit_a",clean=True)
    add("explicit_wrong_A_never_overridden",explicit_a=new_a,chosen=new_a,required=(y,r),source_kind="explicit_a")
    add("automatic_latest_copy",selected=None,screen=False,chosen="",source_kind="standalone",clean=True)
    for bad,good in ((y,r),(r,y)):
        for suffix,data in (("missing",None),("truncated",src[bad][:-1]),("empty",b""),("oversize",b"x"*32769)):
            add(bad[0]+"_"+suffix,{bad:data},required=(bad,),unaffected=(good,))
    add("both_original_Y_missing",{y:None,r:None},chosen="",required=(y,r),source_kind="unresolved_y")
    add("both_original_Y_truncated",{y:src[y][:-1],r:src[r][:-1]},chosen="",required=(y,r),source_kind="unresolved_y")
    add("copies_are_not_original_Y",selected=latest,chosen="",required=(latest,copy_mate),source_kind="unresolved_y")
    add("copy_replaces_original_Y",{y:src[latest],r:src[copy_mate]},chosen="",required=(y,r),source_kind="unresolved_y")
    add("original_A_missing",{a:None},required=(a,y,r))
    add("original_A_truncated",{a:src[a][:-1]},required=(a,y,r))
    add("latest_A_truncated",{new_a:src[new_a][:-1]},required=(new_a,),unaffected=(y,r))
    add("latest_copy_missing_one",{copy_mate:None},required=(copy_mate,),unaffected=(y,r))
    add("latest_copy_pair_missing",{latest:None,copy_mate:None},clean=True)
    add("both_Y_disagree_name_only",{r:new_y_body},screen=False,chosen="",required=(y,r),source_kind="unresolved_y")
    add("both_Y_disagree_screen_selects_B",{r:new_y_body},required=(y,r))
    add("both_Y_disagree_screen_selects_R",{y:new_y_body},required=(y,r))
    add("Y_screen_no_match",chosen="",required=(y,r),source_kind="unresolved_y",receipt=(len(src[y])+1,crc(src[y])))
    bad_cases=[]
    with TemporaryDirectory() as tmp:
        z=Path(tmp)/"mixed.zip"
        for name,mods,selected,screen,explicit_a,chosen,required,clean,unaffected,source_kind,receipt in cases:
            with ZipFile(z,"w",ZIP_DEFLATED) as archive:
                for k,v in {**src,**mods}.items():
                    if v is not None:archive.writestr("reports/"+k,v)
            before=z.read_bytes()
            kwargs={}
            if screen and selected:
                n,c=receipt or (len(src[selected]),crc(src[selected]))
                kwargs.update(y_bytes=n,y_crc=c)
            if explicit_a:kwargs.update(expected_suite=explicit_a,suite_bytes=len(src[explicit_a]),suite_crc=crc(src[explicit_a]))
            result=audit(z,selected,**kwargs)
            assert z.read_bytes()==before
            expected_pair=selected or latest
            err=set(result["errors"])
            ok=(result["suite"]==chosen and result["pair"]==expected_pair and required<=err and not(err&unaffected)
                and (not clean or not err) and result["highest_suite"]==(new_a if new_a in src else a))
            if not ok:bad_cases.append(name)
            print(f"QA-14 {name}: S={result['suite'] or '-'} B={result['pair'] or '-'} errors={','.join(sorted(err)) or '-'} {'OK' if ok else 'BUG'}")
            if verify:
                assert ok,(name,result)
                assert result["suite_selection"]==source_kind,(name,result)
                if source_kind=="linked_y":assert "PREVIOUS_report" in render(result)
                if source_kind=="unresolved_y":assert "не удалось определить серию A" in render(result)
                if screen and selected:
                    assert result["y_checks"][selected] in ("match","missing","mismatch","unreadable")
                    if name=="copies_are_not_original_Y":assert set(result["y_checks"].values())=={"match"}
    print(f"QA-14 mixed archives: {len(cases)} cases; {len(bad_cases)} unexpected results")
    if verify:assert not bad_cases
    return bad_cases

def temporary_attempts(folder, verify=True):
    src={p.name:p.read_bytes() for p in folder.glob("*.TXT")}
    b=next(k for k in src if k.startswith("B"));r="R"+b[1:]
    s=next(k for k in src if k.startswith("S"))
    tmp=lambda k:k[:-3]+"TMP"
    nb="B3530007.TXT";nr="R"+nb[1:];ns="S3530007.TXT";nt="T3530035.TXT"
    t="T3530015.TXT"
    old_s="S3530000.TXT"
    cases=[]
    def add(label,mods,*,base=src,pair=b,suite=s,required=(),clean=False,explicit=None,highest=b,highest_suite=s,
            attempt=None,suite_attempt=None):
        cases.append((label,base,mods,pair,suite,set(required),clean,explicit,highest,highest_suite,
                      pair if attempt is None else attempt,suite if suite_attempt is None else suite_attempt))
    add("clean TXT control",{},clean=True)
    add("higher B TMP",{tmp(nb):src[b]},pair=nb,required=(nb,nr,tmp(nb)))
    add("higher R TMP",{tmp(nr):src[r]},pair=nb,required=(nb,nr,tmp(nr)))
    add("both higher TMP",{tmp(nb):src[b],tmp(nr):src[r]},pair=nb,required=(nb,nr,tmp(nb),tmp(nr)))
    add("higher lowercase TMP",{tmp(nb).lower():src[b]},pair=nb,required=(nb,nr,tmp(nb)))
    add("higher S TMP",{tmp(ns):src[s]},suite=ns,required=(ns,tmp(ns),b,r))
    add("older S TMP",{tmp(old_s):src[s]},required=(tmp(old_s),old_s))
    add("same S TXT and TMP",{tmp(s):src[s]},required=(s,tmp(s),b,r))
    add("same B TXT and TMP",{tmp(b):src[b]},required=(b,tmp(b)))
    add("same R TXT and TMP",{tmp(r):src[r]},required=(r,tmp(r)))
    add("higher T TMP",{tmp(nt):src[t]},required=(tmp(nt),*["T353%04d.TXT"%i for i in range(30,40)]))
    add("same T TXT and TMP",{tmp(t):src[t]},required=(t,tmp(t)))
    add("explicit original A/Y, higher TMP",{tmp(nb):src[b],tmp(ns):src[s]},required=(nb,nr,ns,tmp(nb),tmp(ns)),
        explicit="both",attempt=nb,suite_attempt=ns)
    add("explicit Y linked original, higher TMP",{tmp(nb):src[b],tmp(ns):src[s]},required=(nb,nr,ns,tmp(nb),tmp(ns)),
        explicit="y",attempt=nb,suite_attempt=ns)
    # Real UI re-export after Y. Newer TMP must not turn the older copy
    # into the automatically selected receipt.
    copydir=folder/"report_copy_y_ok"
    y,first,last=(copydir/"names.dat").read_text().split()
    copies={p.name:p.read_bytes() for p in copydir.glob("*.TXT")}
    cs=next(k for k in copies if k.startswith("S"))
    add("new TMP after real re-export",{tmp(nb):copies[last]},base=copies,pair=nb,suite=cs,
        highest=last,highest_suite=cs,required=(nb,nr,tmp(nb)))
    add("TMP-only archive",{},base={tmp(nb):src[b],tmp(ns):src[s]},pair=nb,suite=ns,
        highest="",highest_suite="",required=(nb,nr,ns,tmp(nb),tmp(ns)))
    bad=[]
    with TemporaryDirectory() as temp:
        path=Path(temp)/"reports.zip"
        for label,base,mods,pair,suite,required,clean,explicit,highest,highest_suite,attempt,suite_attempt in cases:
            with ZipFile(path,"w",ZIP_DEFLATED) as z:
                for k,v in {**base,**mods}.items():z.writestr("reports/"+k,v)
            before=path.read_bytes()
            kwargs={}
            if explicit:
                kwargs.update(expected=b,y_bytes=len(src[b]),y_crc=crc(src[b]))
                if explicit=="both":kwargs.update(expected_suite=s,suite_bytes=len(src[s]),suite_crc=crc(src[s]))
            result=audit(path,**kwargs)
            assert path.read_bytes()==before
            errors=set(result["errors"])
            ok=(result["pair"]==pair and result["suite"]==suite and result["highest"]==highest and
                result["highest_suite"]==highest_suite and required<=errors and (not clean or not errors))
            if not ok:bad.append(label)
            print(f"QA-15 PC {label}: S={result['suite'] or '-'} B={result['pair'] or '-'} errors={','.join(sorted(errors)) or '-'} {'OK' if ok else 'BUG'}")
            if verify:
                assert ok,(label,result)
                assert result["highest_attempt"]==attempt and result["highest_suite_attempt"]==suite_attempt,(label,result)
                assert not any(k.endswith(".TMP") for k in result["reports"])
                assert "Видимая попытка" in render(result)
                if explicit:
                    assert result["y_checks"]=={b:"match",r:"match"} and not ({b,r,s}&errors)
    print(f"QA-15 PC: {len(cases)} cases; {len(bad)} unexpected results")
    if verify:assert not bad
    return bad

if __name__=="__main__":
    run(Path(sys.argv[1]))
    repeat_reports(Path(sys.argv[1]))
    mixed_receipts(Path(sys.argv[1]))
    temporary_attempts(Path(sys.argv[1]))
