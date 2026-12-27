import struct,sys,zlib
from pathlib import Path
nds=Path(sys.argv[1]).read_bytes()
gba=Path(sys.argv[2]).read_bytes()
def u32(d,o):return struct.unpack_from('<I',d,o)[0]
def u16(d,o):return struct.unpack_from('<H',d,o)[0]
def crc16(d):
 c=0xffff
 for b in d:
  c^=b
  for _ in range(8):c=(c>>1)^(0xa001 if c&1 else 0)
 return c
for name,off in [('ARM9',0x20),('ARM7',0x30)]:
 start,entry,ram,size=struct.unpack_from('<IIII',nds,off)
 assert size and start>=0x200 and start+size<=len(nds) and ram<=entry<ram+size
 print(name,'offset',hex(start),'bytes',size)
assert crc16(nds[:0x15e])==u16(nds,0x15e)
assert crc16(nds[0xc0:0x15c])==u16(nds,0x15c)
assert b'\xed\xa5\x8d\xbf Chishm' in nds
assert gba[0xb2]==0x96 and (-sum(gba[0xa0:0xbd])-0x19)&255==gba[0xbd]
assert b'SRAM_V113' in gba
print('PASS NDS header CRC, logo CRC, ARM bounds, DLDI and GBA header checksum/save marker.')
print('GBA size',len(gba),'CRC32',hex(zlib.crc32(gba)))
