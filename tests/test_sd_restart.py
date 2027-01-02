# SPDX-License-Identifier: GPL-3.0-or-later
"""Restart projections of host I/O, not a FAT implementation or DS evidence."""
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from B2S_SD_Check import audit,crc

def run(folder,trace):
    names=dict(S="S6060002.TXT",B="B6060001.TXT",R="R6060001.TXT")
    raw={k:(folder/v).read_bytes() for k,v in names.items()}
    assert raw["B"]==raw["R"]
    receipt=(names["B"],names["S"],len(raw["S"]),crc(raw["S"]),len(raw["B"]),crc(raw["B"]))
    events=[(k,op,int(n)) for k,op,n in (line.split() for line in trace.read_text().splitlines())]
    assert [k for k,op,n in events if op=="read-close"]==list("SSBSRSB")
    assert [k for k,op,n in events if op=="accepted"]==["S","B"]
    for k in names:
        ops=[op for letter,op,n in events if letter==k and op not in ("write","read")]
        assert ops[:5]==["create","sync","close","read-open","read-close"]
    with TemporaryDirectory() as tmp:
        root=Path(tmp)
        for t in folder.glob("T*.TXT"):
            (root/t.name).write_bytes(t.read_bytes())
        def restart(disk,phase):
            # Rebuild a fresh view from surviving bytes, never the writer's cache.
            for k,name in names.items():
                path=root/name
                if k in disk: path.write_bytes(disk[k])
                elif path.exists(): path.unlink()
            result=audit(root,*receipt)
            errors=result["errors"]
            for k in names:
                data=disk.get(k)
                if data!=raw[k]: assert names[k] in errors,(phase,k,errors)
                if k!="S":
                    status="missing" if data is None else "match" if data==raw[k] else "mismatch"
                    assert result["y_checks"][names[k]]==status,(phase,k)
            assert bool(errors)==(disk!=raw),phase
            return result
        count=0
        for policy in ("prefix","sync","close"):
            disk={}
            for i,(k,op,n) in enumerate(events):
                if policy=="prefix" and op in ("create","write"):
                    disk[k]=raw[k][:n]
                elif op==policy:
                    assert n==len(raw[k])
                    disk[k]=raw[k]
                result=restart(disk,(policy,i,k,op))
                count+=1
                if op=="accepted":
                    assert disk[k]==raw[k]
                    if k=="B": assert not result["errors"]
                if k=="R" and op=="create":
                    assert result["y_checks"][names["B"]]=="match"
            assert disk==raw
        # Explicit violations of persistence after successful same-session readback.
        # These are injected hypotheses, not consequences of a conforming fsync.
        faults=0
        for k in names:
            for value in (None,b"",raw[k][:512],raw[k][:-1]):
                disk=raw.copy()
                if value is None: del disk[k]
                else: disk[k]=value
                restart(disk,("after success",k))
                faults+=1
        restart({"S":raw["S"]},"lost pair")
        prefix=raw["B"][:len(raw["S"])]
        assert len(prefix)==len(raw["S"])
        for disk in ({"S":prefix},dict(raw,S=prefix)):
            outcome=restart(disk,"same-size Y prefix in S")
            assert "вместо серии S" in outcome["errors"][names["S"]]
        print(f"PASS SD-07: {len(events)} boundaries x 3 models = {count} host restarts, {faults+3} injected losses/corruptions")

if __name__=="__main__": run(Path(sys.argv[1]),Path(sys.argv[2]))
