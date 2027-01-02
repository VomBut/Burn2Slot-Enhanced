# SPDX-License-Identifier: GPL-3.0-or-later
"""Populate or verify a disposable melonDS folder. These data are not playable."""
from pathlib import Path
import sys
import zlib


def fixtures():
    rom = bytearray(32768)
    rom[0xa0:0xac] = b"B2S FAT TEST"
    rom[0xac:0xb0] = b"TST1"
    rom[0xb2] = 0x96
    rom[0xbd] = (-sum(rom[0xa0:0xbd]) - 0x19) & 255
    rom[512:521] = b"SRAM_V113"
    if zlib.crc32(rom) != 0xBEEE75C0:
        raise ValueError("unexpected fixture CRC32")
    return {"000.TXT": b"not a game", "PROBE.GBA": bytes(rom), "ZZ_BAD.gba": bytes(1024)}


if __name__ == "__main__":
    mode, work = sys.argv[1:]
    card = Path(work) / "melonDS DS" / "dldi_sd_card"
    if mode == "create":
        card.mkdir(parents=True)
        for name, data in fixtures().items():
            (card / name).write_bytes(data)
    elif mode == "verify":
        for name, data in fixtures().items():
            if (card / name).read_bytes() != data:
                raise ValueError(f"fixture changed: {name}")
        print("Source fixtures intact. PROBE.GBA: 32768 bytes, CRC32 BEEE75C0")
    else:
        raise ValueError(mode)
