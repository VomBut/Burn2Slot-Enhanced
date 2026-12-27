#!/usr/bin/env python3
"""Generate diagnostic raw-byte signatures and exact game CRC facts from supplied FlashGBX config.
This derived database is GPL-3.0-or-later. No game ROM data is included.
"""
import csv, json, re, sys
from pathlib import Path
src=Path(sys.argv[1]); root=Path(__file__).resolve().parent.parent
def read(p):
    return json.loads(re.sub(r'0x[0-9a-fA-F]+',lambda m:str(int(m[0],16)),p.read_text(encoding='utf-8-sig')))
def q(s):return json.dumps(s,ensure_ascii=True)
# Explicit capabilities: never inferred from a display name in the flasher.
# Exceptions and buffer command verification inherited from the v0.2 allowlist.
policy=json.loads((root/'tools/profile_policy.json').read_text())
profiles=[]; groups={}; signatures=[]
for f in sorted(src.glob('fc_AGB*.txt')):
    d=read(f); c=d.get('commands',{}); ids=d.get('flash_ids',[]); seq=c.get('read_identifier',[])
    name=f.stem.removeprefix('fc_AGB_'); size=d.get('flash_size',0)
    special=any(k in d for k in ('flash_bank_size','flash_bank_select_type','double_die','flash_ids_banks','write_pin','enable_pullups','reset_every')) or size>0x2000000 or d.get('command_set') not in ('AMD','INTEL','SHARP')
    # Short sequences of read-ID only; skip custom commands (e.g. 0x50 alone).
    standard=(len(seq)==1 and seq[0]==[0,0x90]) or (len(seq)==3 and seq[0][1] in (0xaa,0xa9,0xaaa9,0xaaaa) and seq[1][1] in (0x55,0x56,0x5555,0x5556) and seq[2][1] in (0x90,0x9090))
    eligible=bool(standard and ids and len(seq)<=3 and all(isinstance(a,int) and 0<=a//2<=0x5555 and isinstance(v,int) for a,v in seq))
    n=0
    if eligible:
        # USB writer accepts byte addresses; DS writes aligned halfwords.
        key=tuple((a//2,v) for a,v in seq); group=groups.setdefault(key,len(groups))
        for raw in sorted(set(tuple(x) for x in ids)):
            offsets=d.get('flash_id_offsets',list(range(len(raw))))
            if len(raw)<4 or len(raw)>8 or len(raw)!=len(offsets) or max(offsets)>=64:continue
            driver='None'
            if d.get('command_set')=='AMD' and (not special or name in policy['plain_board_exceptions']):
                if key==((0x555,0xaa),(0x2aa,0x55),(0x555,0x90)): driver='AmdDirect'
                if key==((0x555,0xa9),(0x2aa,0x56),(0x555,0x90)): driver='AmdSwap01'
            buffered=driver=='AmdDirect' and name in policy['buffered_candidates']
            signatures.append((group,name,size,special,tuple(offsets),raw,driver,buffered)); n+=1
    profiles.append((name,size,d.get('command_set'),len(d.get('names',[])),n,'special' if special else 'linear candidate','; '.join(d.get('names',[]))))
with (root/'docs/profile_inventory.csv').open('w',encoding='utf-8',newline='') as f:
    w=csv.writer(f); w.writerow(['profile','bytes','command_set','board_names','included_signatures','class','source_names']);w.writerows(profiles)
with (root/'arm9/include/profile_db.inc').open('w') as f:
    f.write('// Derived from FlashGBX config/fc_AGB*.txt; GPL-3.0-or-later. See docs/SOURCES.md.\n')
    f.write('static const ProbeSeq probeSeqs[] = {\n')
    for seq,idx in groups.items():
        f.write('  {%d,{%s}},\n'%(len(seq),','.join('{0x%X,0x%X}'%x for x in seq)))
    f.write('};\nstatic const Profile profiles[] = {\n')
    for g,name,size,special,ofs,raw,driver,buffered in signatures:
        f.write('  {%d,%s,%du,%s,%d,{%s},{%s},NorDriver::%s,%s},\n'%(g,q(name),size,str(special).lower(),len(raw),','.join(map(str,ofs)),','.join(map(str,raw)),driver,str(buffered).lower()))
    f.write('};\n')
data=json.loads((src/'db_AGB.json').read_text())
# Exact checksum + length; conflicting entries excluded; no title or game code needed.
games={}
for d in data.values():
    if not all(isinstance(d.get(k),int) for k in ('rc','rs','st','ss')):continue
    key=d['rc'],d['rs']; games.setdefault(key,set()).add((d['st'],d['ss']))
games={k:next(iter(v)) for k,v in games.items() if len(v)==1}
game_count=0
with (root/'arm9/include/game_db.inc').open('w') as f:
    f.write('// Derived from FlashGBX db_AGB.json; GPL-3.0-or-later. CRC32, length, save type, bytes.\nstatic const GameEntry games[] = {\n')
    for (crc,size),(st,ss) in sorted(games.items()):
        if 0<=crc<=0xffffffff and 0<size<=0x2000000 and 0<=st<=9 and 0<=ss<=0x20000:
            f.write('  {0x%08Xu,%du,%d,%du},\n'%(crc,size,st,ss)); game_count+=1
    f.write('};\n')
print('profiles',len(profiles),'included',sum(p[4]>0 for p in profiles),'signatures',len(signatures),'probe groups',len(groups),'game records',game_count)
