#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""INT-02: offline, clean-source B2S release check (Linux, Python 3.9+).

Source must be a trusted ZIP with an independently supplied SHA-256.
Exit 0 means HOST+ARM passed only; physical DS always remains separate.
"""
import argparse
import datetime as dt
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import signal
import stat
import subprocess
import sys
import time
import zipfile

ROOT = "Burn2Slot_Enhanced"
SHA = re.compile(r"[0-9a-fA-F]{64}")
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")
MAX_ZIP = 32 * 1024 * 1024
MAX_CONTENT = 64 * 1024 * 1024
MAX_MEMBER = 16 * 1024 * 1024
MAX_MEMBERS = 4000
STAGES = ("source", "host_runner_tests", "host_regression", "host_sd", "host_save",
          "source_after_host", "sdk", "arm_build_a", "gba_build_a", "artifact_a",
          "sdk_audit_a", "arm_build_b", "gba_build_b", "artifact_b", "sdk_audit_b",
          "artifact_negative", "reproducibility", "source_after_build", "publish_artifacts")
PHYSICAL = ("DS_runtime", "microSD_DLDI", "ROM_readback_on_DS", "cold_boot", "in_game_SAVE")


class CheckError(ValueError):
    pass


def require(ok, message):
    if not ok:
        raise CheckError(message)


def utc_now():
    return dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fingerprint(path):
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
            size += len(block)
    return {"bytes": size, "sha256": h.hexdigest()}


def read_source(path, expected, version):
    """Read once after validating exact archive identity; no untrusted extraction."""
    with path.open("rb") as f:
        raw = f.read(MAX_ZIP + 1)
    require(len(raw) <= MAX_ZIP, "source ZIP exceeds size limit")
    require(digest(raw) == expected.lower(), "source SHA-256 mismatch")
    files = {}
    names = set()
    canonical_paths = {}
    total = 0
    with zipfile.ZipFile(io.BytesIO(raw)) as z:
        require(0 < len(z.infolist()) <= MAX_MEMBERS, "invalid source ZIP member count")
        for info in z.infolist():
            name = info.filename
            # Reject both POSIX and Windows ambiguity, including case collisions.
            require(info.orig_filename == name and name.isascii() and "\\" not in name and ":" not in name
                    and all(32 <= ord(c) < 127 for c in name), "unsafe ZIP name")
            parts = (name[:-1] if info.is_dir() else name).split("/")
            require(parts[0] == ROOT and len(parts) >= 1
                    and all(p not in ("", ".", "..") and not p.endswith((" ", ".")) for p in parts),
                    "unexpected ZIP path: " + name)
            key = name.rstrip("/").lower()
            require(key not in names, "duplicate ZIP member: " + name)
            names.add(key)
            for i in range(1,len(parts)+1):
                path="/".join(parts[:i])
                previous=canonical_paths.setdefault(path.lower(),path)
                require(previous==path,"case-conflicting ZIP path: "+name)
            file_type = stat.S_IFMT(info.external_attr >> 16)
            require(file_type in (0, stat.S_IFDIR if info.is_dir() else stat.S_IFREG),
                    "nonregular ZIP member: " + name)
            require(not any(p.lower() in (".git", "build", "__pycache__") for p in parts[1:]),
                    "generated or repository path in source: " + name)
            if info.is_dir():
                continue
            require(len(parts) > 1 and not name.lower().endswith((".nds",".gba",".elf",".sav",".o",".map",".pyc")),
                    "generated artifact in source: " + name)
            total += info.file_size
            require(0 <= info.file_size <= MAX_MEMBER and total <= MAX_CONTENT, "source ZIP expands beyond limit")
            with z.open(info) as f:
                data = f.read(MAX_MEMBER + 1)
            require(len(data) == info.file_size, "ZIP member length mismatch: " + name)
            files["/".join(parts[1:])] = data
    file_keys = {k.lower() for k in files}
    for k in files:
        require(not any(str(p).lower() in file_keys for p in PurePosixPath(k).parents),
                "ZIP file/directory conflict: " + k)
    required = ["LICENSE","Makefile","gba_test/Makefile","tests/run.sh","tests/run_sd_check.sh",
                "tests/run_save_confidence.sh","tests/check_ui_syntax.sh","tests/check_artifacts.py",
                "tests/test_artifacts.py","tests/check_sd_sdk.py","tests/test_release_check.py",
                "tests/release_check.py"]
    require(all(k in files for k in required), "source missing required release files")
    # The runner used for this invocation must be identical to the tested one.
    require(files["tests/release_check.py"] == Path(__file__).read_bytes(), "runner differs from supplied ZIP")
    makefile = files["Makefile"].decode("utf-8")
    expected_target = "Burn2Slot_Enhanced_v" + version
    require(re.findall(r"(?m)^TARGET\s*:=\s*(\S+)\s*$",makefile) == [expected_target]
            and re.findall(r"(?m)^export GAME_SUBTITLE1\s*:=\s*(.*?)\s*$",makefile) == ["Experimental "+version],
            "source Makefile version differs from requested version")
    return files, {"bytes": len(raw), "sha256": digest(raw), "members": len(files)}


def unpack(files, folder):
    folder.mkdir()
    for name, data in files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as f:
            f.write(data)


def build_output_paths(files, version):
    """Allow only the output layout of the current two Makefiles.

    Sources are direct children of their SOURCES directories; no binary
    data/music/graphics inputs are configured in this source baseline.
    New build layouts need an explicit update here rather than a broad
    extension-based exception anywhere in the source tree.
    """
    target = "Burn2Slot_Enhanced_v" + version
    outputs = {target + ".nds", target + ".elf",
               "gba_test/B2SE_SaveTest.gba", "gba_test/B2SE_SaveTest.elf",
               "build/" + target + ".map", "gba_test/build/B2SE_SaveTest.map"}
    for source_dir, build_dir in (("arm9/source", "build"),
                                  ("gba_test/source", "gba_test/build")):
        for name in files:
            path = PurePosixPath(name)
            if str(path.parent) == source_dir and path.suffix in (".c", ".cpp", ".s"):
                # The DS Makefile currently excludes staged save_backup.cpp;
                # the path policy is based on declared source inputs, not
                # on a second implementation of its compilation rules.
                outputs.update(build_dir + "/" + path.stem + suffix for suffix in (".o", ".d"))
    return outputs


def check_source_tree(files, folder, build_version=None):
    """Check the complete tree, without following links or deleting entries."""
    outputs = build_output_paths(files, build_version) if build_version is not None else set()
    directories = {str(parent) for name in files.keys() | outputs
                   for parent in PurePosixPath(name).parents if str(parent) != "."}
    require(stat.S_ISDIR(folder.lstat().st_mode), "nonregular source root: " + str(folder))
    seen = set()
    pending = [folder]
    while pending:
        directory = pending.pop()
        for path in sorted(directory.iterdir()):
            name = path.relative_to(folder).as_posix()
            metadata = path.lstat()
            if stat.S_ISDIR(metadata.st_mode):
                require(name in directories, "unexpected source directory: " + folder.name + "/" + name)
                pending.append(path)
            else:
                require(stat.S_ISREG(metadata.st_mode) and metadata.st_nlink == 1,
                        "nonregular or linked source entry: " + folder.name + "/" + name)
                if name in files:
                    require(path.read_bytes() == files[name], "source file changed: " + folder.name + "/" + name)
                    seen.add(name)
                else:
                    require(name in outputs, "unexpected source file: " + folder.name + "/" + name)
    missing = files.keys() - seen
    require(not missing, "source file changed: " + ", ".join(folder.name + "/" + name for name in sorted(missing)))


def result_status(stages):
    statuses = {s["status"] for s in stages.values()}
    if statuses & {"FAIL", "INTERRUPTED"}:
        return "FAIL"
    if "BLOCKED" in statuses:
        return "BLOCKED"
    if statuses == {"PASS"}:
        return "HOST_ARM_PASS_DS_BLOCKED"
    return "INCOMPLETE"


class Run:
    def __init__(self, output, version, expected, expected_nds=None, expected_gba=None, timeout=600):
        self.out = output
        # Must be a new directory; never reuse logs or a previous build.
        self.out.mkdir(parents=False, exist_ok=False)
        (self.out / "logs").mkdir()
        self.timeout = timeout
        self.env = dict(os.environ, LC_ALL="C", PYTHONDONTWRITEBYTECODE="1")
        self.active = None
        self.message_prefix = ""
        self.manifest = dict(schema="B2S-release-check-1", version=version, started_utc=utc_now(),
                             source_expected_sha256=expected.lower(), expected_nds_sha256=expected_nds,
                             expected_gba_sha256=expected_gba,
                             stages={k:{"status":"NOT_RUN"} for k in STAGES},
                             physical={k:{"status":"BLOCKED","reason":"No physical DS evidence in this host run"}
                                       for k in PHYSICAL}, artifacts={})
        self.write()

    def write(self):
        self.manifest["overall"] = result_status(self.manifest["stages"])
        # An interrupted run can leave a temporary file but never a false PASS.
        tmp = self.out / ".manifest.tmp"
        with tmp.open("w", encoding="utf-8", newline="\n") as f:
            json.dump(self.manifest, f, indent=2, ensure_ascii=False)
            f.write("\n")
        os.replace(tmp, self.out / "manifest.json")

    def step(self, name, action):
        require(self.manifest["stages"][name]["status"] == "NOT_RUN", "stage already executed")
        record = self.manifest["stages"][name]
        self.active = name
        record.update(status="RUNNING", started_utc=utc_now())
        self.write()
        start = time.monotonic()
        print(self.message_prefix+"RUN", name, flush=True)
        try:
            detail = action()
            if detail is not None:
                record["detail"] = detail
            record["status"] = "PASS"
        except KeyboardInterrupt:
            record.update(status="INTERRUPTED", error="user interrupted")
            raise
        except (CheckError, OSError, ValueError, zipfile.BadZipFile, RuntimeError) as exc:
            record.update(status="FAIL", error=str(exc))
        finally:
            record["duration_s"] = round(time.monotonic() - start, 3)
            self.active = None
            self.write()
            print(self.message_prefix+record["status"], name, record.get("error",""), flush=True)
        return record["status"] == "PASS"

    def block(self, name, reason):
        self.manifest["stages"][name] = {"status":"BLOCKED","reason":reason}
        self.write()
        print(self.message_prefix+"BLOCKED", name, reason, flush=True)

    def command(self, name, command, cwd):
        path = self.out/"logs"/(name+".log")
        record = self.manifest["stages"][name]
        record.update(command=list(map(str,command)), log="logs/"+path.name)
        self.write()
        with path.open("xb") as log:
            proc = subprocess.Popen(command, cwd=cwd, env=self.env, stdout=log, stderr=subprocess.STDOUT,
                                    start_new_session=True)
            try:
                code = proc.wait(timeout=self.timeout)
            except (subprocess.TimeoutExpired, KeyboardInterrupt) as exc:
                # Stop the shell and all build/test descendants in its process group.
                try:
                    os.killpg(proc.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                proc.wait()
                record["exit_code"] = proc.returncode
                if isinstance(exc, KeyboardInterrupt):
                    raise
                raise CheckError("stage timeout") from exc
            finally:
                log.flush()
                record["log_fingerprint"] = fingerprint(path)
            record["exit_code"] = code
        require(code == 0, "command exit %d (see %s)" % (code, path.name))

    def cmd_step(self,name,command,cwd):
        return self.step(name,lambda:self.command(name,command,cwd))


def sdk_paths(env):
    devkitpro = env.get("DEVKITPRO")
    devkitarm = env.get("DEVKITARM")
    if not devkitpro or not devkitarm:
        return None
    pro, arm = Path(devkitpro).resolve(), Path(devkitarm).resolve()
    tools = [arm/"bin"/("arm-none-eabi-"+n) for n in ("gcc","g++","objdump","nm")]
    tools += [pro/"tools"/"bin"/"ndstool",pro/"tools"/"bin"/"gbafix"]
    libfat = pro/"libnds"/"lib"/"libfat.a"
    if not all(p.is_file() and os.access(p,os.X_OK) for p in tools) or not libfat.is_file():
        return None
    return pro,arm,tools,libfat


def execute(run, source, version, expected, expected_nds, expected_gba):
    a, b = run.out/"work_a", run.out/"work_b"
    files = None
    def prepare():
        nonlocal files
        files,meta = read_source(source,expected,version)
        run.manifest["source"] = meta
        unpack(files,a)
        unpack(files,b)
        run.manifest["source_file_hashes"] = {k:digest(v) for k,v in sorted(files.items())}
        check_source_tree(files,a)
        check_source_tree(files,b)
        return {"identical_clean_copies":True}
    if not run.step("source",prepare):
        return
    for name,cmd in (
        ("host_runner_tests",[sys.executable,"-B","tests/test_release_check.py"]),
        ("host_regression",["sh","tests/run.sh"]),
        ("host_sd",["sh","tests/run_sd_check.sh"]),
        ("host_save",["sh","tests/run_save_confidence.sh"]),
    ):
        if not run.cmd_step(name,cmd,a):
            return
    def unchanged(build_version=None):
        check_source_tree(files,a,build_version)
        check_source_tree(files,b,build_version)
    if not run.step("source_after_host",unchanged):
        return
    paths = sdk_paths(run.env)
    if paths is None:
        run.block("sdk","Set DEVKITPRO and DEVKITARM to the pinned SDK (docs/BUILD_REPRO.md).")
        return
    pro,arm,tools,libfat = paths
    run.env.update(DEVKITPRO=str(pro),DEVKITARM=str(arm),
                   PATH=str(arm/"bin")+os.pathsep+str(pro/"tools"/"bin")+os.pathsep+run.env.get("PATH",""))
    if not run.step("sdk",lambda:{"tools":{p.name:fingerprint(p) for p in tools},
                                  "libfat":fingerprint(libfat)}):
        return
    target = "Burn2Slot_Enhanced_v" + version
    nds_name = target + ".nds"
    gba_name = "gba_test/B2SE_SaveTest.gba"
    args = ["--version",version]
    if expected_nds:
        args += ["--nds-sha256",expected_nds]
    if expected_gba:
        args += ["--gba-sha256",expected_gba]
    for label,folder in (("a",a),("b",b)):
        for name,cmd in (
            ("arm_build_"+label,["sh","tests/check_ui_syntax.sh"]),
            ("gba_build_"+label,["make","-C","gba_test","-j4"]),
            ("artifact_"+label,[sys.executable,"-B","tests/check_artifacts.py",nds_name,gba_name]+args),
            ("sdk_audit_"+label,[sys.executable,"-B","tests/check_sd_sdk.py",target+".elf",str(libfat)]),
        ):
            if not run.cmd_step(name,cmd,folder):
                return
    if not run.cmd_step("artifact_negative",[sys.executable,"-B","tests/test_artifacts.py",nds_name,gba_name,version],a):
        return
    def reproducible():
        result = {}
        for name in (nds_name,gba_name):
            fa,fb = a/name,b/name
            require(fa.read_bytes() == fb.read_bytes(),"independent builds differ: "+name)
            result[name] = fingerprint(fa)
        return result
    if not run.step("reproducibility",reproducible):
        return
    if not run.step("source_after_build",lambda:unchanged(version)):
        return
    def publish():
        out = run.out/"artifacts"
        out.mkdir()
        artifacts = {}
        for name in (nds_name,gba_name):
            dest = out/Path(name).name
            with dest.open("xb") as f:
                f.write((a/name).read_bytes())
            artifacts[dest.name] = fingerprint(dest)
            require(artifacts[dest.name] == fingerprint(a/name),"published copy mismatch")
        run.manifest["artifacts"] = artifacts
        return artifacts
    run.step("publish_artifacts",publish)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("source",type=Path)
    ap.add_argument("--source-sha256",required=True)
    ap.add_argument("--version",required=True)
    ap.add_argument("--out",type=Path,required=True,help="new output directory on PC")
    ap.add_argument("--nds-sha256")
    ap.add_argument("--gba-sha256")
    args=ap.parse_args(argv)
    if not VERSION.fullmatch(args.version) or any(h is not None and not SHA.fullmatch(h)
        for h in (args.source_sha256,args.nds_sha256,args.gba_sha256)):
        ap.error("invalid version or SHA-256")
    try:
        run=Run(args.out.resolve(),args.version,args.source_sha256,args.nds_sha256,args.gba_sha256)
    except OSError as exc:
        print("Cannot create new output directory:",exc,file=sys.stderr)
        return 2
    try:
        execute(run,args.source.resolve(),args.version,args.source_sha256,args.nds_sha256,args.gba_sha256)
    except KeyboardInterrupt:
        print("Interrupted; no successful release claimed.",file=sys.stderr)
    finally:
        run.manifest["finished_utc"]=utc_now()
        run.write()
    overall=run.manifest["overall"]
    print(overall,"— physical DS checks BLOCKED; see manifest.json",flush=True)
    return 0 if overall=="HOST_ARM_PASS_DS_BLOCKED" else 3 if overall=="BLOCKED" else 1


if __name__=="__main__":
    sys.exit(main())
