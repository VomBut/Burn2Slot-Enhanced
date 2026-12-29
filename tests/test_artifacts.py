#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Negative tests of the static release gate, using two actual built artifacts."""
import hashlib
import struct
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from check_artifacts import ArtifactError, DLDI_MAGIC, check_nds, check_gba, crc16, u32


def patch(data, offset, replacement):
    result = bytearray(data)
    result[offset:offset + len(replacement)] = replacement
    return bytes(result)


def p32(data, offset, value):
    return patch(data, offset, struct.pack("<I", value))


def nds_header(data, offset, value):
    changed = p32(data, offset, value)
    return patch(changed, 0x15e, struct.pack("<H", crc16(changed[:0x15e])))


def seal_banner(data, offset):
    return patch(data, offset + 2, struct.pack("<H", crc16(data[offset + 0x20:offset + 0x840])))


def seal_gba(data):
    return patch(data, 0xbd, bytes(((-sum(data[0xa0:0xbd]) - 0x19) & 255,)))


def rejected(fn, data, expected, label):
    try:
        fn(data)
    except ArtifactError as error:
        if expected not in str(error):
            raise AssertionError((label, str(error), expected)) from error
    else:
        raise AssertionError(label + " accepted")


def run(nds_path, gba_path, version):
    nds = nds_path.read_bytes()
    gba = gba_path.read_bytes()
    validate_nds = lambda data: check_nds(data, version)
    info = validate_nds(nds)
    check_gba(gba)
    banner, dldi = info["banner_offset"], info["dldi_offset"]
    arm9, arm9size = info["arms"]["ARM9"]
    arm7, _ = info["arms"]["ARM7"]
    cases = [
        (b"", "size", "empty NDS"),
        (nds[:0x100], "size", "short NDS header"),
        (nds[:arm9 + 16], "size", "truncated NDS"),
        (patch(nds,0,b"X"), "header CRC", "header mutation"),
        (patch(nds,0xc0,b"X"), "header CRC", "logo header mutation"),
        (nds_header(nds,0x80,len(nds)+1), "used size", "used size overflow"),
        (nds_header(nds,0x84,0x100), "used size", "short header declaration"),
        (nds_header(nds,0x20,0), "ARM9 outside", "ARM9 in header"),
        (nds_header(nds,0x20,arm9+1), "ARM9 outside", "unaligned ARM9"),
        (nds_header(nds,0x2c,0xffffffff), "ARM9 outside", "ARM9 overflow"),
        (nds_header(nds,0x24,0x12345678), "entry/RAM", "ARM9 entry outside"),
        (nds_header(nds,0x24,u32(nds,0x28)+arm9size-2), "entry/RAM", "incomplete ARM9 entry"),
        (nds_header(nds,0x30,arm9), "overlaps ARM9", "ARM7 overlaps ARM9"),
        (nds_header(nds,0x34,0xffffffff), "entry/RAM", "ARM7 entry outside"),
        (nds_header(nds,0x40,arm7), "overlaps ARM7", "FNT overlaps ARM7"),
        (nds_header(nds,0x68,arm9), "overlaps ARM9", "banner overlaps ARM9"),
        (nds_header(nds,0x68,len(nds)-4), "banner outside", "banner truncated or outside used size"),
        (patch(nds,banner,b"\x02"), "banner version", "unknown banner format"),
        (patch(nds,banner+0x20,bytes((nds[banner+0x20]^1,))), "banner CRC", "banner icon CRC"),
        (seal_banner(patch(nds,banner+0x240,b"X\0"),banner), "title/version", "wrong first title, resealed CRC"),
        (seal_banner(patch(nds,banner+0x740,b"X\0"),banner), "title/version", "wrong sixth title, resealed CRC"),
        (patch(nds,dldi,b"\0"*len(DLDI_MAGIC)), "DLDI placeholder", "missing DLDI"),
        (patch(nds,len(nds)-0x100,DLDI_MAGIC), "duplicated DLDI", "second magic in padding"),
        (patch(patch(nds,dldi,b"\0"*len(DLDI_MAGIC)),len(nds)-0x100,DLDI_MAGIC), "not inside ARM9", "DLDI decoy in padding"),
        (patch(nds,dldi+0x0c,b"\x02"), "DLDI header/size", "DLDI version"),
        (patch(nds,dldi+0x0d,b"\xff"), "DLDI header/size", "DLDI exponent overflow"),
        (patch(nds,dldi+0x0f,b"\x0a"), "DLDI header/size", "DLDI allocation smaller than driver"),
        (patch(nds,dldi+0x0e,b"\x80"), "DLDI header/size", "DLDI unknown flags"),
        (patch(nds,dldi+0x10,b"X"), "unpatched DLDI", "DLDI patched name"),
        (patch(nds,dldi+0x60,b"XXXX"), "unpatched DLDI", "DLDI io type"),
        (p32(nds,dldi+0x64,1), "unpatched DLDI", "DLDI features"),
        (p32(nds,dldi+0x44,0), "DLDI text range", "DLDI reversed text"),
        (p32(nds,dldi+0x68,0), "DLDI function pointer", "DLDI broken entry"),
    ]
    # Move the original placeholder header to the end of ARM9 to make its
    # allocation go out of bounds, keeping the normal header CRC and valid magic.
    relocated = patch(nds,dldi,b"\0"*len(DLDI_MAGIC))
    relocated = patch(relocated,arm9+arm9size-0x80,nds[dldi:dldi+0x80])
    cases.append((relocated,"truncated DLDI","DLDI allocation goes past ARM9"))
    changed_logo=patch(nds,0xc0,bytes((nds[0xc0]^1,)))
    changed_logo=patch(changed_logo,0x15c,struct.pack("<H",crc16(changed_logo[0xc0:0x15c])))
    changed_logo=patch(changed_logo,0x15e,struct.pack("<H",crc16(changed_logo[:0x15e])))
    cases.append((changed_logo,"logo CRC","wrong logo, both CRCs resealed"))
    for data, expected, label in cases:
        rejected(validate_nds,data,expected,label)
    rejected(lambda d: check_nds(d,"0.0.0"),nds,"title/version","wrong expected version")
    marker = gba.find(b"SRAM_V113",0xc0)
    no_marker = gba.replace(b"SRAM_V113",b"XXXXXXXXX")
    assert marker >= 0
    gba_cases = [
        (b"", "size", "empty GBA"),
        (gba[:0xc0], "size", "truncated GBA"),
        (patch(gba,4,bytes((gba[4]^1,))),"logo digest","GBA damaged logo"),
        (seal_gba(patch(gba,0xb2,b"\0")), "fixed header", "fixed byte"),
        (patch(gba,0xa0,b"X"), "checksum", "wrong checksum"),
        (seal_gba(patch(gba,0xa0,b"X")), "title", "wrong title sealed"),
        (p32(gba,0,0), "ARM branch", "no boot branch"),
        (p32(gba,0,0xea7fffff), "entry outside", "boot beyond ROM"),
        (p32(gba,0,0xeafffffe), "entry outside", "boot inside header"),
        (no_marker, "SRAM marker", "missing save marker"),
    ]
    for data, expected, label in gba_cases:
        rejected(check_gba,data,expected,label)

    cli = str(Path(__file__).with_name("check_artifacts.py"))
    with TemporaryDirectory() as tmp:
        p = Path(tmp)/"renamed.nds"
        p.write_bytes(nds)
        good = [sys.executable,"-O",cli,str(p),str(gba_path),"--version",version,
                "--nds-sha256",hashlib.sha256(nds).hexdigest(),"--gba-sha256",hashlib.sha256(gba).hexdigest()]
        def invoke(cmd,code,expected):
            r = subprocess.run(cmd,capture_output=True,text=True)
            if r.returncode != code or expected not in (r.stdout+r.stderr):
                raise AssertionError((r.returncode,r.stdout,r.stderr,cmd))
        invoke(good,0,"PASS NDS")
        invoke([sys.executable,"-O",cli,str(p),str(gba_path)],1,"version required")
        # Payload corruption with header and section structure still valid:
        # expected SHA256 must catch it.
        p.write_bytes(patch(nds,arm9+0x100,bytes((nds[arm9+0x100]^1,))))
        invoke(good,1,"NDS: expected SHA256")
        p.write_bytes(cases[18][0])
        invoke(good,1,"banner CRC")
        p.write_bytes(nds)
        wrong = good.copy()
        wrong[-1] = "0"*64
        invoke(wrong,1,"GBA: expected SHA256")
        invoke(good[:-4]+["--nds-sha256","short"],1,"NDS: expected SHA256")
        canonical = Path(tmp)/("Burn2Slot_Enhanced_v"+version+".nds")
        canonical.write_bytes(nds)
        invoke([sys.executable,"-O",cli,str(canonical),str(gba_path),"--version","0.0.0"],1,"filename/expected")
        invoke([sys.executable,"-O",cli,str(canonical),str(gba_path)],0,"PASS NDS")
        p.write_bytes(b"")
        invoke(good,1,"invalid file size")
    assert nds_path.read_bytes()==nds and gba_path.read_bytes()==gba
    print("PASS BUILD-02: %d NDS negative, %d GBA negative, 9 CLI cases incl. -O and SHA256, input unchanged"
          %(len(cases)+1,len(gba_cases)))


if __name__ == "__main__":
    run(Path(sys.argv[1]),Path(sys.argv[2]),sys.argv[3])
