#!/usr/bin/env python3
"""Use the libgba default console font from our B2SE_SaveTest build.
The offset is verified against consoleInit in the pinned libgba 0.5.4 ELF.
Latin ASCII glyphs are unmodified; Cyrillic uses our original pixel font.
See upstream/sdk-notices/libgba_license.txt.
"""
import re
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
source=ROOT/'gba_test/B2SE_SaveTest.gba'
dest=ROOT/'arm9/include/font.inc'
rom=source.read_bytes()
base=0x7f4c
assert rom[base+ord('A')*8:base+ord('A')*8+8]==bytes.fromhex('1e33333f33333300'), 'Unexpected GBA font layout'
font=[int(s,16) for s in re.findall(r'0x[0-9a-fA-F]+',dest.read_text())]
assert len(font)==194*16
for ch in range(32,127):
    for y,b in enumerate(rom[base+ch*8:base+ch*8+8]):
        for x in range(2):
            font[ch*16+y*2+x]=sum(((b>>(7-x*4-j))&1)<<(j*4) for j in range(4))
# Keep Cyrillic glyphs from the original hand-drawn set unchanged.
dest.write_text('// Latin ASCII: libgba 0.5.4 default console font, see upstream/sdk-notices/libgba_license.txt.\n// Cyrillic: original hand-drawn font.\nalignas(4) static const uint16_t fontTiles[] = {\n'+''.join(','.join(hex(x) for x in font[i:i+16])+',\n' for i in range(0,len(font),16))+'};\n')
