# SPDX-License-Identifier: GPL-3.0-or-later
"""QA-02 differential test: actual host-emitted A report, CRC-resealed faults,
same files passed to production DS review parser and Python analyzer."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
import sys

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from B2S_SD_Check import audit,crc,parse

def seal(body):
    assert body.endswith(b"\n")
    return body+b"BODY_CRC32="+crc(body).encode()+b"\nREPORT_END\n"

def run(folder, binary):
    sn="S5000002.TXT"
    good=(folder/sn).read_bytes()
    d=parse(good)
    assert d["SESSION_mode"]=="suite_read" and d["SESSION_REPORT"]=="RUNNING"
    assert d["restored"]==d["CLOCK_ok"]=="1"
    raw=good[:good.rindex(b"BODY_CRC32=")]
    def replace(key,value):
        prefix=key.encode()+b"="
        lines=raw.splitlines(keepends=True)
        assert sum(l.startswith(prefix) for l in lines)==1,key
        return seal(b"".join((prefix+value+b"\n" if value is not None else b"") if l.startswith(prefix) else l for l in lines))
    def add(text): return seal(raw+text+b"\n")
    cases=[
       ("original",good,True),
       ("previous firmware header",seal(raw.replace(b"v0.5.0",b"v0.3.53",1)),False),
       ("previous stage candidate",seal(raw.replace(b"v0.5.0",b"v0.4.1",1)),False),
       ("unique extension",add(b"QA_future_field=known"),True),
       ("UTF-8 value",add("QA_comment=тест".encode()),True),
       ("timing zero",replace("SESSION_SD_ms",b"0"),True),
       ("timing uint32 max",replace("SESSION_SD_ms",b"4294967295"),True),
       ("duplicate UI key",add(b"ui_russian=0"),False),
       ("duplicate operation",add(b"operation=other"),False),
       ("duplicate unknown key",add(b"QA_extra=1\nQA_extra=2"),False),
       ("early end sentinel",add(b"REPORT_END"),False),
       ("extra footer key",add(b"BODY_CRC32=00000000"),False),
       ("NUL in value",replace("operation",b"ok\x00hidden"),False),
       ("CR in value",replace("operation",b"ok\rhidden"),False),
       ("TAB in value",replace("operation",b"ok\thidden"),False),
       ("ESC in value",replace("operation",b"ok\x1bhidden"),False),
       ("DEL in value",replace("operation",b"ok\x7fhidden"),False),
       ("clock failed",replace("CLOCK_ok",b"0"),False),
       ("bus not restored",replace("restored",b"0"),False)]
    for state in (b"FAIL",b"PASS",b"SKIP",b"PENDING",b"",None):
        cases.append(("S receipt state "+str(state),replace("SESSION_REPORT",state),False))
    cases.append(("duplicate S receipt state",add(b"SESSION_REPORT=RUNNING"),False))
    for value in (b"",b"bad",b"-1",b"4294967296",b"00000000000",None):
        cases.append(("timing "+str(value),replace("SESSION_SD_ms",value),False))
    cases.append(("duplicate timing",add(b"SESSION_SD_ms=1"),False))
    cases.append(("missing clock",replace("CLOCK_ok",None),False))
    cases.append(("missing restored",replace("restored",None),False))
    cases.append(("wrong checksum",good[:-12]+b"X"+good[-11:],False))
    for state in (b"FAIL",b"SKIP",b"",None):
        cases.append(("source close state "+str(state),replace("SESSION_SOURCE_CLOSE",state),False))
    for errno in (b"5",b"-1",b"00",b"2147483648",None):
        cases.append(("source close errno "+str(errno),replace("SESSION_SOURCE_CLOSE_errno",errno),False))
    cases.append(("duplicate source close",add(b"SESSION_SOURCE_CLOSE=PASS"),False))
    for state in (b"PASS",b"FAIL",b"CANCELLED",b"",None):
        cases.append(("read-only SAVE init "+str(state),replace("SAVE_INIT_result",state),False))
    for stop in (b"1",b"2",b"00",None):
        cases.append(("read-only SAVE init stop "+str(stop),replace("SAVE_INIT_stop",stop),False))
    failures=0
    with TemporaryDirectory() as temp:
        p=Path(temp)
        for t in folder.glob("T*.TXT"):(p/t.name).write_bytes(t.read_bytes())
        # An earlier valid S must not hide damage in the newest one.
        (p/"S5000000.TXT").write_bytes(good)
        for label,body,expected in cases:
            target=p/sn;target.write_bytes(body)
            r=subprocess.run([str(binary),str(p),sn],capture_output=True,text=True)
            assert r.returncode in (0,3),(label,r.returncode,r.stdout,r.stderr)
            ds_ok=r.returncode==0
            result=audit(p)
            pc_ok=sn not in result["errors"]
            assert target.read_bytes()==body
            if ds_ok!=expected or pc_ok!=expected:
                failures+=1
                print("FAIL QA-02:",label,"DS",ds_ok,"PC",pc_ok,"expected",expected)
        assert (p/"S5000000.TXT").read_bytes()==good
    if failures:
        print(f"QA-02 baseline: {failures} of {len(cases)} cases diverged from expected")
        raise SystemExit(1)
    print(f"PASS QA-02: {len(cases)} shared CRC-resealed/valid fixtures, DS and PC agree; no stale S fallback or writes")

def run_write(folder,binary):
    # Actual suite_write (not a modified read-only report). Check both
    # consumers against independently CRC-resealed init evidence.
    source=folder/"suite_write"
    (file,)=source.glob("S*.TXT")
    good=file.read_bytes()
    d=parse(good)
    assert d["SESSION_mode"]=="suite_write" and d["SAVE_INIT_result"]=="PASS" and d["SAVE_INIT_stop"]=="0"
    body=good[:good.rindex(b"BODY_CRC32=")]
    cases=[("valid written suite",good,True)]
    for field,original,values in (("SAVE_INIT_result",b"PASS",(b"SKIP",b"FAIL",b"CANCELLED",b"",None)),
                                   ("SAVE_INIT_stop",b"0",(b"1",b"2",b"00",None))):
        token=field.encode()+b"="+original+b"\n"
        assert body.count(token)==1
        for v in values:
            line=b"" if v is None else field.encode()+b"="+v+b"\n"
            cases.append((field+" "+str(v),seal(body.replace(token,line)),False))
    cases.append(("duplicate init result",seal(body+b"SAVE_INIT_result=PASS\n"),False))
    cases.append(("duplicate init stop",seal(body+b"SAVE_INIT_stop=0\n"),False))
    with TemporaryDirectory() as temp:
        p=Path(temp)
        for t in source.glob("T*.TXT"):(p/t.name).write_bytes(t.read_bytes())
        for label,raw,expected in cases:
            target=p/file.name;target.write_bytes(raw)
            r=subprocess.run([str(binary),str(p),file.name],capture_output=True,text=True)
            assert r.returncode==(0 if expected else 3),(label,r.returncode,r.stdout,r.stderr)
            assert (file.name not in audit(p)["errors"])==expected,label
            assert target.read_bytes()==raw
    print(f"PASS QA-06 contract: {len(cases)} real suite_write / resealed fixtures; DS and PC agree")

def run_nosave(folder,binary):
    source=folder/"suite_nosave"
    (file,)=source.glob("S*.TXT")
    good=file.read_bytes()
    d=parse(good)
    assert d["ROM_save"]=="None" and d["ROM_save_source"]=="CRC32+length database"
    assert d["SESSION_SAVE"]==d["SESSION_INIT"]==d["SAVE_INIT_result"]=="SKIP"
    body=good[:good.rindex(b"BODY_CRC32=")]
    cases=[("valid no-SAVE written suite",good,True)]
    for field,value in (
        ("ROM_save_bytes","32768"),("ROM_save_source","ROM library marker"),("ROM_save","Unknown"),
        ("ROM_save","SRAM/FRAM"),("ROM_RTC_hint","1"),("SAVE_test_attempted","1"),
        ("SAVE_test_passed","1"),("SAVE_tested","1"),("SAVE_INIT_result","PASS"),("SAVE_INIT_stop","1"),
        ("SESSION_SAVE","PASS"),("SESSION_INIT","PASS"),("capacity_uncertain","1"),("ROM_limit","33554432"),
        ("ROM_program_verified","0"),("SESSION_NOR","SKIP"),("SESSION_READBACK","SKIP")):
        token=(field+"="+d[field]+"\n").encode()
        assert body.count(token)==1
        cases.append((field,seal(body.replace(token,(field+"="+value+"\n").encode())),False))
    with TemporaryDirectory() as temp:
        p=Path(temp)
        for t in source.glob("T*.TXT"):(p/t.name).write_bytes(t.read_bytes())
        for label,raw,expected in cases:
            target=p/file.name;target.write_bytes(raw)
            r=subprocess.run([str(binary),str(p),file.name],capture_output=True,text=True)
            assert r.returncode==(0 if expected else 3),(label,r.returncode,r.stdout,r.stderr)
            assert (file.name not in audit(p)["errors"])==expected,label
            assert target.read_bytes()==raw
    print(f"PASS QA-07 contract: {len(cases)} no-SAVE suite fixtures; DS and PC agree")

if __name__=="__main__":
    run(Path(sys.argv[1]),Path(sys.argv[2]))
    run_write(Path(sys.argv[1]),Path(sys.argv[2]))
    run_nosave(Path(sys.argv[1]),Path(sys.argv[2]))

def rel04(folder,binary):
    checks=0
    for sub in ("","suite_write","suite_nosave"):
        source=folder/sub
        f=next(source.glob("S*.TXT"))
        raw=f.read_bytes().split(b"BODY_CRC32=")[0]
        cases=[("control",None,True),("EEPROM_INIT_written_bytes","8",False),
               ("EEPROM_INIT_verified_bytes","",False),
               ("MANUAL_ROM_result","PASS",False),("MANUAL_result","",False),("MANUAL_stop","0",False)]
        for key in ("ROM_program_verified","ROM_test_passed","ROM_test_attempted",
                    "SAVE_test_attempted","SAVE_test_passed","SAVE_tested"):
            cases.extend([(key,None,False),(key,str(1-int(parse(f.read_bytes())[key])),False)])
        if sub:
            cases.extend((key,val,False) for key,val in [
                ("ROM_limit","512"),("ROM_limit","33554433"),("capacity_uncertain","1"),
                ("ROM_RTC_hint","1"),("ROM_test_bytes","0"),("ROM_test_bad_bits","1"),("ROM_test_bad_bytes","1")])
        if sub=="suite_write":
            cases.extend((key,val,False) for key,val in [
                ("ROM_save","Unknown"),("ROM_save","EEPROM 512 B"),("ROM_save",None),
                ("SAVE_type","Unknown"),("SAVE_bytes","512"),("SAVE_test_bytes","512"),
                ("ROM_save_bytes","65536"),("ROM_save_bytes","0"),("ROM_save_bytes","513"),
                ("ROM_save_bytes","4294967296"),("SAVE_test_bad_bits","1"),("SAVE_test_bad_bytes","1")])
            cases.append(("ROM_save_bytes","512",True))
        else:
            cases.extend([(key,value,False) for key,value in [
                ("SAVE_bytes","512"),("SAVE_type","SRAM/FRAM"),("SAVE_test_bytes","512")]])
        with TemporaryDirectory() as tmp:
            p=Path(tmp)
            for t in source.glob("T*.TXT"):(p/t.name).write_bytes(t.read_bytes())
            for key,val,expected in cases:
                prefix=key.encode()+b"="
                body=b"".join(x for x in raw.splitlines(True) if not x.startswith(prefix))
                if val is not None:body+=prefix+val.encode()+b"\n"
                data=seal(body)
                target=p/f.name;target.write_bytes(data)
                result=subprocess.run([str(binary),tmp,f.name],capture_output=True)
                assert result.returncode==(0 if expected else 3),(sub,key,val,result.stdout)
                assert (f.name not in audit(p)["errors"])==expected,(sub,key,val)
                assert target.read_bytes()==data
                checks+=1
    print(f"PASS REL-04/QA-09: {checks} suite evidence cases, DS parser and PC agree")

if __name__=="__main__":
    rel04(Path(sys.argv[1]),Path(sys.argv[2]))

# QA-12. A read-only snapshot has no fresh active evidence. The linked X
# history can be nonzero in PREVIOUS_* only; the live Cart tests stay intact.
FRESH_MUTATIONS={
    "command_probe":"1","ROM_program_verified":"1","ROM_full_test":"1",
    "ROM_test_attempted":"1","ROM_test_passed":"1","ROM_test_bytes":"4096",
    "ROM_test_passes":"2","ROM_test_bad_bytes":"1","ROM_test_bad_bits":"1",
    "ROM_test_first_bad":"00000001","ROM_test_mirror":"4096","ROM_test_reason":"prior test",
    "ROM_elapsed_ms":"12","SAVE_type":"SRAM/FRAM","SAVE_bytes":"32768","SAVE_tested":"1",
    "SAVE_test_attempted":"1","SAVE_test_passed":"1","SAVE_test_bytes":"32768",
    "SAVE_test_passes":"2","SAVE_test_bad_bytes":"1","SAVE_test_bad_bits":"1",
    "SAVE_test_first_bad":"00000001","SAVE_test_mirror":"32768","SAVE_test_reason":"prior test",
    "SAVE_elapsed_ms":"12","WRITE_probe":"word","WRITE_mode":"buffered","WRITE_fallback":"slow",
    "WRITE_fallback_sector":"00000001","WRITE_elapsed_ms":"42",
    "SAVE_mode":"quick","SAVE_quick_bad_bytes":"1","SAVE_quick_first_bad":"00000001",
    "SAVE_full_attempted":"1","SAVE_repeat_passed":"1",
    "NOR_marker_base_word":"1","NOR_first_pass_skipped":"1","NOR_disjoint_markers":"1",
    "NOR_second_pass_no_erase":"1","ERASE_verified_count":"2","ERASE_verified_ms":"5",
    "ERASE_verified_KiBs":"20","WRITE_effective_KiBs":"20",
    **{"AUTO_"+k+"_ms":"10" for k in ("DETECT","CHECK","SAVE","NOR","WRITE","VERIFY","INIT")}
}

def fresh_contract(folder,binary,enforce=True):
    import shutil
    # Matrix generated from actual formatReport output, not synthetic PASS.
    read=(folder,folder/"history_nosave_read")
    write=(folder/"suite_write",folder/"suite_nosave")
    old_prep=b"".join(line for line in next(write[0].glob("S*.TXT")).read_bytes().splitlines(True)
                      if line.startswith(b"NOR_PREP_"))
    assert old_prep
    def mutated(raw,k,v):
        body=raw.split(b"BODY_CRC32=")[0];prefix=k.encode()+b"="
        assert sum(line.startswith(prefix) for line in body.splitlines())==1
        return seal(b"".join(line for line in body.splitlines(True) if not line.startswith(prefix))+
                    (prefix+v.encode()+b"\n" if v is not None else b""))
    def inserted(raw,suffix):
        return seal(raw.split(b"BODY_CRC32=")[0]+suffix)
    stats={"DS":0,"PC_A":0,"PC_Y":0}
    total={"DS":0,"PC_A":0,"PC_Y":0}
    controls=0
    for source in read+write:
        with TemporaryDirectory() as tmp:
            p=Path(tmp)
            for f in source.glob("*.TXT"):shutil.copyfile(f,p/f.name)
            s,=p.glob("S*.TXT");b,=p.glob("B*.TXT");r,=p.glob("R*.TXT")
            sr,br=s.read_bytes(),b.read_bytes()
            assert br==r.read_bytes() and not audit(p)["errors"],(source,audit(p)["errors"])
            run=subprocess.run([str(binary),tmp,s.name],capture_output=True,text=True)
            assert run.returncode==0,run.stdout
            fields=parse(br)
            assert fields["PREVIOUS_mode"]==("suite_read" if source in read else "suite_write")
            if source in write:
                assert int(fields["PREVIOUS_ROM_test_passes"])>0
                assert int(fields["PREVIOUS_SAVE_test_passes"])==(0 if source==write[1] else 2)
            assert fields["ROM_test_passes"]==fields["SAVE_test_passes"]=="0"
            controls+=1
            def check(consumer,label,accepted):
                total[consumer]+=1;stats[consumer]+=bool(accepted)
                if enforce:assert not accepted,(source,consumer,label)
            if source in read:
                cases=[(k,mutated(sr,k,v)) for k,v in FRESH_MUTATIONS.items()]
                cases += [(k+" absent",mutated(sr,k,None)) for k in ("ROM_test_bytes","SAVE_test_passes","WRITE_mode","ERASE_verified_count")]
                cases += [("old NOR prep",inserted(sr,old_prep)),("Y evidence in A",inserted(sr,b"PREVIOUS_valid=1\n"))]
                for label,raw in cases:
                    s.write_bytes(raw)
                    run=subprocess.run([str(binary),tmp,s.name],capture_output=True,text=True)
                    assert run.returncode in (0,3),(label,run.returncode,run.stdout,run.stderr)
                    check("DS",label,run.returncode==0)
                    check("PC_A",label,s.name not in audit(p)["errors"])
                    assert s.read_bytes()==raw
                s.write_bytes(sr)
            # Y must reject stale current evidence even if the linked X had
            # exactly those active test outcomes; PREVIOUS_* remains valid.
            cases=[(k,mutated(br,k,v)) for k,v in FRESH_MUTATIONS.items()]
            cases += [(k+" absent",mutated(br,k,None)) for k in ("ROM_test_bytes","SAVE_test_passes","WRITE_mode","ERASE_verified_count")]
            cases += [("old NOR prep",inserted(br,old_prep))]
            for label,raw in cases:
                b.write_bytes(raw);r.write_bytes(raw)
                outcome=audit(p)
                assert (b.name in outcome["errors"])==(r.name in outcome["errors"]),(source,label,outcome["errors"])
                check("PC_Y",label,b.name not in outcome["errors"])
                assert b.read_bytes()==r.read_bytes()==raw
            b.write_bytes(br);r.write_bytes(br)
            assert not audit(p)["errors"]
    print("QA-12 matrix:",controls,"real A/X-Y controls;",total,"contradictory cases;",stats,"accepted")
    if enforce:print("PASS QA-12 fresh read-only evidence: all stale A/Y matrix cases rejected, linked X history retained")
    return stats,total

if __name__=="__main__":
    fresh_contract(Path(sys.argv[1]),Path(sys.argv[2]))


def copy_contract(folder,binary):
    # A repeat export must not be reclassified as an S by changing its name
    # or by resetting its SESSION_REPORT field and resealing the body CRC.
    source=folder/"report_copy_a_ok"
    original,first,latest=(source/"names.dat").read_text().split()
    raw=(source/original).read_bytes()
    original_body=raw.split(b"BODY_CRC32=")[0]
    with TemporaryDirectory() as tmp:
        p=Path(tmp)
        for t in source.glob("T*.TXT"):(p/t.name).write_bytes(t.read_bytes())
        s=p/original
        s.write_bytes(raw)
        assert subprocess.run([str(binary),tmp,s.name],capture_output=True).returncode==0
        for marker in (b"REPORT_export=copy\n",b"REPORT_initial=PASS\n",b"REPORT_export=copy\nREPORT_initial=PASS\n"):
            broken=seal(original_body+marker);s.write_bytes(broken)
            result=subprocess.run([str(binary),tmp,s.name],capture_output=True,text=True)
            assert result.returncode==3,(marker,result.stdout)
            assert s.name in audit(p)["errors"]
    print("PASS QA-13 contract: 3 copy markers in S rejected by DS and PC")

if __name__=="__main__":
    copy_contract(Path(sys.argv[1]),Path(sys.argv[2]))
