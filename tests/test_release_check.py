#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""INT-02 orchestration tests. Fake commands are explicitly synthetic;
actual host/ARM runs are executed separately by release_check.py."""
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch
import warnings
import zipfile

from release_check import (CheckError, PHYSICAL, ROOT, Run, STAGES, digest, execute,
                           fingerprint, read_source, result_status, sdk_paths, unpack, check_source_tree)

VERSION = "0.3.35"
TARGET = "Burn2Slot_Enhanced_v"+VERSION

def require(ok,message):
    if not ok: raise AssertionError(message)

def rejected(fn, text):
    try: fn()
    except (CheckError,zipfile.BadZipFile,OSError) as error:
        require(text in str(error),(text,str(error)))
    else: raise AssertionError("accepted invalid input: "+text)

def make_source():
    files={k:b"fixture" for k in (
        "LICENSE","gba_test/Makefile","tests/run.sh","tests/run_sd_check.sh","tests/run_save_confidence.sh",
        "tests/check_ui_syntax.sh","tests/check_artifacts.py","tests/test_artifacts.py","tests/check_sd_sdk.py",
        "tests/test_release_check.py")}
    files["tests/release_check.py"]=Path(__file__).with_name("release_check.py").read_bytes()
    files["Makefile"]=("TARGET := "+TARGET+"\nexport GAME_SUBTITLE1 := Experimental "+VERSION+"\n").encode()
    return files

def archive(path, files, extra=()):
    with warnings.catch_warnings():
        warnings.simplefilter("ignore",UserWarning)
        with zipfile.ZipFile(path,"w") as z:
            for k,v in files.items(): z.writestr(ROOT+"/"+k,v)
            for k,v in extra: z.writestr(k,v)
    return digest(path.read_bytes())

class SyntheticRun(Run):
    """Mock compiler/test process only, while testing actual runner orchestration."""
    def __init__(self,*args,fail=None,different=False,mutate=False,**kwargs):
        super().__init__(*args,**kwargs)
        self.message_prefix="SYNTHETIC UNIT ONLY — "
        self.fail_stage=fail
        self.different=different
        self.mutate=mutate
        self.calls=[]
    def cmd_step(self,name,command,cwd):
        self.calls.append(name)
        def work():
            if name==self.fail_stage: raise CheckError("synthetic command failure")
            if name.startswith("arm_build_"):
                (cwd/(TARGET+".nds")).write_bytes(b"different" if self.different and name.endswith("_b") else b"mock NDS")
                (cwd/(TARGET+".elf")).write_bytes(b"mock ELF")
            if name.startswith("gba_build_"):
                (cwd/"gba_test/B2SE_SaveTest.gba").write_bytes(b"mock GBA")
            if self.mutate and name=="host_save": (cwd/"Makefile").write_bytes(b"modified")
            return {"synthetic":True}
        return self.step(name,work)

def run_tests():
    with TemporaryDirectory() as tmp:
        root=Path(tmp)
        z=root/"source.zip"
        src=make_source()
        base_hash=archive(z,src)
        files,meta=read_source(z,base_hash,VERSION)
        require(files==src and meta["members"]==len(src),"good archive")
        unpack(files,root/"unpack")
        check_source_tree(files,root/"unpack")
        (root/"unpack/Makefile").write_bytes(b"broken")
        rejected(lambda:check_source_tree(files,root/"unpack"),"source file changed")
        rejected(lambda:read_source(z,"0"*64,VERSION),"SHA-256 mismatch")
        rejected(lambda:read_source(z,base_hash,"0.0.0"),"version differs")
        broken={**src,"tests/release_check.py":b"different runner"}
        h=archive(z,broken)
        rejected(lambda:read_source(z,h,VERSION),"runner differs")
        broken={k:v for k,v in src.items() if k!="LICENSE"}
        h=archive(z,broken)
        rejected(lambda:read_source(z,h,VERSION),"missing required")
        symlink=zipfile.ZipInfo(ROOT+"/symlink")
        symlink.create_system=3
        symlink.external_attr=(stat.S_IFLNK|0o777)<<16
        cases=[
            ("../escape","unexpected ZIP path"),
            (ROOT+"/../escape","unexpected ZIP path"),
            ("/"+ROOT+"/absolute","unexpected ZIP path"),
            (ROOT+"/x\\bad","unsafe ZIP name"),
            (ROOT+"/C:bad","unsafe ZIP name"),
            (ROOT+"/x//a","unexpected ZIP path"),
            (ROOT+"/LICENSE","duplicate ZIP member"),
            (ROOT+"/license","duplicate ZIP member"),
            (ROOT+"/TESTS/extra","case-conflicting"),
            (ROOT+"/build/o","generated or repository"),
            (ROOT+"/.git/config","generated or repository"),
            (ROOT+"/old.nds","generated artifact"),
            (ROOT+"/LICENSE/extra","file/directory conflict"),
            (symlink,"nonregular ZIP member")
        ]
        for member,error in cases:
            h=archive(z,src,[(member,b"x")])
            rejected(lambda:read_source(z,h,VERSION),error)
        h=archive(z,src,[(ROOT+"/large",b"x"*(16*1024*1024+1))])
        rejected(lambda:read_source(z,h,VERSION),"expands beyond")
        z.write_bytes(b"not a zip")
        rejected(lambda:read_source(z,digest(z.read_bytes()),VERSION),"File is not a zip")
        h=archive(z,src)
        original=z.read_bytes()

        # Actual child process with 'PASS' text and nonzero exit must fail.
        real=Run(root/"real",VERSION,h,timeout=1)
        real.message_prefix="UNIT CHILD PROCESS — "
        require(not real.cmd_step("host_runner_tests",[sys.executable,"-c","print('PASS fake');raise SystemExit(7)"],root),"nonzero rejected")
        record=real.manifest["stages"]["host_runner_tests"]
        require(record["exit_code"]==7 and record["status"]=="FAIL","exit code authoritative")
        require(record["log_fingerprint"]==fingerprint(real.out/record["log"]),"log fingerprint")
        require(not real.cmd_step("host_regression",[sys.executable,"-c","import time;time.sleep(10)"],root),"timeout rejected")
        require(real.manifest["stages"]["host_regression"]["error"]=="stage timeout","timeout recorded")
        rejected(lambda:Run(real.out,VERSION,h),"File exists")
        require(sdk_paths({}) is None,"missing SDK")
        with patch("release_check.sdk_paths",return_value=None):
            blocked=SyntheticRun(root/"blocked",VERSION,h)
            execute(blocked,z,VERSION,h,None,None)
            require(blocked.manifest["overall"]=="BLOCKED","SDK blocked")
            require(blocked.manifest["stages"]["host_save"]["status"]=="PASS","host completed")
            require(blocked.manifest["stages"]["arm_build_a"]["status"]=="NOT_RUN","no ARM attempted")
        # Fake SDK files and compiler stages: only exercise orchestration decisions.
        fake=root/"fake_sdk"
        fake.mkdir()
        tool=fake/"tool";tool.write_bytes(b"mock tool")
        libfat=fake/"libfat.a";libfat.write_bytes(b"mock libfat")
        with patch("release_check.sdk_paths",return_value=(fake,fake,[tool],libfat)):
            for label,options,expected_stage in (
                ("fail_host",{"fail":"host_sd"},"host_sd"),
                ("mutate",{"mutate":True},"source_after_host"),
                ("fail_arm",{"fail":"arm_build_b"},"arm_build_b"),
                ("different",{"different":True},"reproducibility"),
            ):
                r=SyntheticRun(root/label,VERSION,h,**options)
                execute(r,z,VERSION,h,None,None)
                require(r.manifest["overall"]=="FAIL" and r.manifest["stages"][expected_stage]["status"]=="FAIL",label)
                require(not r.manifest["artifacts"] and not (r.out/"artifacts").exists(),"no output for "+label)
                remaining=STAGES[STAGES.index(expected_stage)+1:]
                require(all(r.manifest["stages"][k]["status"]=="NOT_RUN" for k in remaining),"no later stages")
            good=SyntheticRun(root/"synthetic_pass",VERSION,h)
            execute(good,z,VERSION,h,None,None)
            require(good.manifest["overall"]=="HOST_ARM_PASS_DS_BLOCKED","synthetic overall")
            require(set(good.manifest["physical"])==set(PHYSICAL) and all(v["status"]=="BLOCKED" for v in good.manifest["physical"].values()),"DS remains blocked")
            require(good.manifest["artifacts"][TARGET+".nds"]["sha256"]==digest(b"mock NDS"),"exact copied bytes")
            require(json.loads((good.out/"manifest.json").read_text())==good.manifest,"manifest current")
        require(z.read_bytes()==original,"input unchanged")
        # Actual CLI wrong source hash and collision; never execute fixture commands.
        cli=Path(__file__).with_name("release_check.py")
        cmd=[sys.executable,"-B",str(cli),str(z),"--source-sha256","0"*64,"--version",VERSION,"--out",str(root/"cli")]
        r=subprocess.run(cmd,capture_output=True,text=True)
        require(r.returncode==1 and "source SHA-256 mismatch" in r.stdout,"CLI hash failure")
        manifest=json.loads((root/"cli/manifest.json").read_text())
        require(manifest["stages"]["host_runner_tests"]["status"]=="NOT_RUN","CLI no test after source failure")
        before=(root/"cli/manifest.json").read_bytes()
        r=subprocess.run(cmd,capture_output=True,text=True)
        require(r.returncode==2 and (root/"cli/manifest.json").read_bytes()==before,"CLI output collision")
    print("PASS INT-02 unit: archive identity/path/size, source immutability, nonzero exit, timeout, SDK blocked, fail-fast, two-build mismatch, output collision and physical statuses (synthetic orchestration only)")

if __name__=="__main__":
    run_tests()
