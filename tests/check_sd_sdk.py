#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""SD-10: check the storage implementation linked into the ARM9 ELF.

Read-only static inspection, deliberately tied to the pinned SDK. Never
interprets successful readback or unmount as proof of durable storage.
"""
import argparse
import hashlib
import re
import struct
import subprocess
from pathlib import Path

EXPECTED_LIBFAT = "479b063888e12238413b35ecf62658675190f4fa519a1ef519a50f5e43c3e280"

def check(elf, libfat, prefix):
    digest=hashlib.sha256(libfat.read_bytes()).hexdigest()
    if digest!=EXPECTED_LIBFAT:
        raise ValueError("libfat changed; review the implementation again")
    def run(tool,*args):
        return subprocess.check_output([prefix+tool,*map(str,args)],text=True)
    dis=run("objdump","-dC",elf)
    symbols=run("nm","-C",elf)
    def body(name, listing=dis):
        m=re.search(r"(?m)^[0-9a-f]+ <"+re.escape(name)+r">:\n(.*?)(?=\n\n|\Z)",listing,re.S)
        if not m: raise ValueError("missing linked function "+name)
        return m.group(1)
    def word(name):
        hit=re.search(r"(?m)^([0-9a-f]+) [VvDdRr] "+re.escape(name)+r"$",symbols)
        if not hit: raise ValueError("missing data symbol "+name)
        addr=int(hit[1],16)
        dump=run("objdump","-s","--start-address="+hex(addr),"--stop-address="+hex(addr+4),elf)
        match=re.search(r"(?m)^\s+"+f"{addr:x}"+r"\s+([0-9a-f]{8})\b",dump)
        if not match: raise ValueError("cannot read "+name)
        return struct.unpack("<I",bytes.fromhex(match[1]))[0]
    def require(name,*ordered,listing=dis):
        source=body(name,listing)
        for token in ordered:
            match=re.search(token,source)
            if not match: raise ValueError("implementation changed: "+name+" missing "+token)
            source=source[match.end():]
    pages=word("g_dvmDefaultCachePages")
    sectors=word("g_dvmDefaultSectorsPerPage")
    if (pages,sectors)!=(16,8): raise ValueError("default cache changed")
    require("fatInitDefault",r"<dvmInit>")
    require("dvmInit",r"<dvmDiscCacheCreate>",r"<dvmProbeMountDisc>")
    require("_FAT_fsync_r",r"<f_sync>")
    require("_FAT_close_r",r"<f_close>")
    require("f_close",r"<f_sync>")
    require("f_sync",r"<sync_fs>")
    require("sync_fs",r"<disk_ioctl>")
    # Pinned ARM implementation for CTRL_SYNC: save command 0, call the
    # void flush callback, return saved 0 regardless of callback registers.
    require("disk_ioctl",r"cmp\s+r1, #0",r"str\s+r1, \[sp, #4\]",r"ldr\s+r3, \[r3, #12\]",
            r"blx\s+r3",r"ldr\s+r0, \[sp, #4\]",r"ldr\s+pc")
    require("_dvmDiscCacheFlush",r"ldr\s+sl, \[lr, #8\]",r"blx\s+sl",r"cmp\s+r0, #0",
            r"strhne",r"strhne",r"<____libc_lock_release_from_arm>")
    require("_dvmDiscCacheReadSectors",r"<_dvmDiscCacheReadWrite>")
    require("_dvmDiscCacheWriteSectors",r"<_dvmDiscCacheReadWrite>")
    require("_dvmDiscCacheReadWrite",r"<_dvmCacheCopy>")
    require("dvmUnmountVolume",r"<GetDeviceOpTab>",r"<RemoveDevice>",r"blx\s+r2",r"<__free_from_arm>")
    require("_FAT_umount",r"<f_umount>",r"<dvmDiscRemoveUser>")
    require("_dvmDiscCacheDestroy",r"<_dvmDiscCacheFlush>",r"<dvmDiscRemoveUser>",r"<free>")
    # The public fatInit(0,true) wrapper is not linked by the app yet.
    # Confirm its parameter forwarding in the pinned archive separately.
    archive=run("objdump","-drC",libfat)
    require("fatInit",r"mov\s+r3, r1",r"mov\s+r1, r0",r"mov\s+r0, r3",r"R_ARM_JUMP24\s+dvmInit",listing=archive)
    require("dvmDiscCacheCreate",r"cmp\s+r2, #0",r"cmpne\s+r1, #0",r"mov\s+r7, r0",r"beq\s+\S+ <dvmDiscCacheCreate\+0x30>",
            r"mov\s+r0, r7")
    print(f"PASS SD-10 linked SDK: {pages} x {sectors} x 512 = {pages*sectors*512} byte default cache")
    print("PASS SD-10 sync/close reach FAT; CTRL_SYNC return does not carry cache flush errors")
    print("PASS SD-10 cache read/write and unmount path; public fatInit(0,true) can bypass SDK cache")
    print("Static inspection only. Card, flashcart firmware and DLDI runtime not tested.")

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf",type=Path)
    parser.add_argument("libfat",type=Path)
    parser.add_argument("--prefix",default="arm-none-eabi-")
    args=parser.parse_args()
    try: check(args.elf,args.libfat,args.prefix)
    except (ValueError,OSError,subprocess.CalledProcessError) as e: parser.exit(1,f"SD-10 verification failed: {e}\n")
