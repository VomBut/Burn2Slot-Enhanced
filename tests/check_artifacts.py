#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Static release gate for the unpatched B2S Enhanced NDS and its SaveTest GBA.

No console I/O. Intentionally checks the project's ndstool banner v1 and
Calico's unpatched DLDI placeholder, not arbitrary NDS or patched cartridges.
"""
import argparse
import hashlib
import re
import struct
import sys
import zlib
from pathlib import Path

DLDI_MAGIC = b"\xed\xa5\x8d\xbf Chishm\0"
NDS_NAME = re.compile(r"Burn2Slot_Enhanced_v([0-9]+\.[0-9]+\.[0-9]+)\.nds")
VERSION = re.compile(r"[0-9]+\.[0-9]+\.[0-9]+")
BANNER_SIZE = 0x840
MAX_B2S_NDS = 16 * 1024 * 1024
MAX_GBA = 32 * 1024 * 1024
# Known header logo digest from the verified B2SE_SaveTest SDK output.
GBA_LOGO_SHA256 = "08a0153cfd6b0ea54b938f7d209933fa849da0d56f5a34c481060c9ff2fad818"


class ArtifactError(ValueError):
    pass


def require(condition, message):
    # Unlike assert, these checks remain enabled under python -O.
    if not condition:
        raise ArtifactError(message)


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


def crc16(data):
    c = 0xffff
    for byte in data:
        c ^= byte
        for _ in range(8):
            c = (c >> 1) ^ (0xa001 if c & 1 else 0)
    return c


def check_nds(nds, version):
    require(VERSION.fullmatch(version), "NDS: invalid expected version")
    require(0x200 <= len(nds) <= MAX_B2S_NDS, "NDS: invalid file size")
    require(crc16(nds[:0x15e]) == u16(nds, 0x15e), "NDS: header CRC mismatch")
    require(u16(nds, 0x15c) == 0xcf56 and crc16(nds[0xc0:0x15c]) == 0xcf56,
            "NDS: logo CRC mismatch")
    header_size = u32(nds, 0x84)
    used_size = u32(nds, 0x80)
    require(0x200 <= header_size <= used_size <= len(nds), "NDS: header/used size outside file")
    intervals = []
    arms = {}

    def section(name, offset, size):
        require(size > 0 and offset >= header_size and offset % 4 == 0
                and offset + size <= used_size, "NDS: " + name + " outside used ROM or unaligned")
        for other_name, other_start, other_end in intervals:
            require(offset + size <= other_start or offset >= other_end,
                    "NDS: " + name + " overlaps " + other_name)
        intervals.append((name, offset, offset + size))

    for name, off in (("ARM9", 0x20), ("ARM7", 0x30)):
        start, entry, ram, size = struct.unpack_from("<IIII", nds, off)
        section(name, start, size)
        require(ram % 4 == 0 and ram + size <= 0x100000000 and ram <= (entry & ~1) <= ram + size - (2 if entry & 1 else 4)
                and (entry & 1 or entry % 4 == 0),
                "NDS: " + name + " entry/RAM range invalid")
        arms[name] = (start, size)
    for name, off in (("FNT", 0x40), ("FAT", 0x48),
                      ("ARM9 overlays", 0x50), ("ARM7 overlays", 0x58)):
        start, size = struct.unpack_from("<II", nds, off)
        if size:
            section(name, start, size)
    banner_offset = u32(nds, 0x68)
    section("banner", banner_offset, BANNER_SIZE)
    banner = nds[banner_offset:banner_offset + BANNER_SIZE]
    require(u16(banner, 0) == 1, "NDS: unsupported B2S banner version")
    require(crc16(banner[0x20:]) == u16(banner, 2), "NDS: banner CRC mismatch")
    expected = "Burn2Slot Enhanced\nExperimental " + version + "\nBased on Burn2Slot"
    for language in range(6):
        start = 0x240 + 0x100 * language
        try:
            title = banner[start:start + 0x100].decode("utf-16le").split("\0", 1)[0]
        except UnicodeDecodeError as e:
            raise ArtifactError("NDS: invalid banner text") from e
        require(title == expected, "NDS: banner title/version mismatch (language %d)" % language)
    arm9_start, arm9_size = arms["ARM9"]
    arm9_end = arm9_start + arm9_size
    require(nds.count(DLDI_MAGIC) == 1, "NDS: missing or duplicated DLDI placeholder")
    dldi = nds.find(DLDI_MAGIC)
    require(arm9_start <= dldi and dldi % 4 == 0 and dldi + 0x80 <= arm9_end,
            "NDS: DLDI header not inside ARM9")
    driver_version, driver_exp, flags, alloc_exp = nds[dldi + 0x0c:dldi + 0x10]
    require(driver_version == 1 and 10 <= driver_exp <= alloc_exp <= 14 and flags <= 0x0f,
            "NDS: invalid DLDI header/size")
    require(dldi + (1 << alloc_exp) <= arm9_end, "NDS: truncated DLDI allocated area")
    name = nds[dldi + 0x10:dldi + 0x40].split(b"\0", 1)[0]
    require(name == b"Default (No interface)" and nds[dldi + 0x60:dldi + 0x64] == b"DLDI"
            and u32(nds, dldi + 0x64) == 0, "NDS: expected unpatched DLDI placeholder")
    text_start, text_end = struct.unpack_from("<II", nds, dldi + 0x40)
    require(text_start % 4 == 0 and 0x80 <= text_end - text_start <= 1 << driver_exp,
            "NDS: invalid DLDI text range")
    for off in range(0x68, 0x80, 4):
        pointer = u32(nds, dldi + off) & ~1
        require(text_start + 0x80 <= pointer < text_end, "NDS: invalid DLDI function pointer")
    return dict(bytes=len(nds), sha256=hashlib.sha256(nds).hexdigest(), version=version,
                arms=arms, banner_offset=banner_offset, dldi_offset=dldi, dldi_allocated=1 << alloc_exp)


def check_gba(gba):
    require(0xc4 <= len(gba) <= MAX_GBA, "GBA: invalid file size")
    require(hashlib.sha256(gba[4:0xa0]).hexdigest() == GBA_LOGO_SHA256, "GBA: logo digest mismatch")
    require(gba[0xb2] == 0x96, "GBA: invalid fixed header byte")
    require((-sum(gba[0xa0:0xbd]) - 0x19) & 255 == gba[0xbd], "GBA: header checksum mismatch")
    require(gba[0xa0:0xac] == b"B2SE_SaveTes", "GBA: not the B2SE SaveTest title")
    branch = u32(gba, 0)
    require(branch >> 24 == 0xea, "GBA: expected ARM branch at entry")
    imm = branch & 0xffffff
    target = 8 + 4 * (imm - (1 << 24) if imm & (1 << 23) else imm)
    require(0xc0 <= target <= len(gba) - 4, "GBA: entry outside file")
    require(b"SRAM_V113" in gba[0xc0:], "GBA: missing expected SRAM marker")
    return dict(bytes=len(gba), crc32=zlib.crc32(gba) & 0xffffffff,
                sha256=hashlib.sha256(gba).hexdigest())


def read_bounded(path, limit):
    with path.open("rb") as file:
        data = file.read(limit + 1)
    require(len(data) <= limit, path.name + ": file exceeds release gate limit")
    return data


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nds", type=Path)
    parser.add_argument("gba", type=Path)
    parser.add_argument("--version", help="expected release version; default inferred from canonical NDS filename")
    parser.add_argument("--nds-sha256", help="expected SHA256 of exact unpatched NDS")
    parser.add_argument("--gba-sha256", help="expected SHA256 of exact SaveTest GBA")
    args = parser.parse_args(argv)
    try:
        match = NDS_NAME.fullmatch(args.nds.name)
        version = args.version or (match.group(1) if match else "")
        require(bool(version), "NDS: expected version required for noncanonical filename")
        if match and args.version:
            require(match.group(1) == args.version, "NDS: filename/expected version mismatch")
        nds = check_nds(read_bounded(args.nds, MAX_B2S_NDS), version)
        gba = check_gba(read_bounded(args.gba, MAX_GBA))
        for name, info, expected_hash in (("NDS", nds, args.nds_sha256), ("GBA", gba, args.gba_sha256)):
            if expected_hash is not None:
                require(re.fullmatch(r"[0-9a-fA-F]{64}", expected_hash) and info["sha256"] == expected_hash.lower(),
                        name + ": expected SHA256 mismatch or invalid hash")
    except (OSError, ArtifactError) as e:
        print("FAIL static artifact gate:", e, file=sys.stderr)
        return 1
    for name, (start, size) in nds["arms"].items():
        print(name, "offset", hex(start), "bytes", size)
    print("PASS NDS header/logo/banner CRC, version, section bounds, unpatched DLDI allocation and GBA logo/header/entry/save marker.")
    print("NDS", nds["version"], "size", nds["bytes"], "SHA256", nds["sha256"])
    print("GBA size", gba["bytes"], "CRC32", "%08X" % gba["crc32"], "SHA256", gba["sha256"])
    print("Static checks only; no DS, DLDI runtime, SAVE or cold boot validation.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
