# SPDX-License-Identifier: GPL-3.0-or-later
"""Run with a directory containing a known good S/B/R/T host session."""
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZIP_DEFLATED
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from B2S_SD_Check import audit,crc

def sealed(data):
    body=data.split(b"BODY_CRC32=")[0]
    return body+b"BODY_CRC32="+crc(body).encode()+b"\nREPORT_END\n"

def run(folder):
    src={p.name:p.read_bytes() for p in folder.glob("*.TXT")}
    b="B3230001.TXT";r="R3230001.TXT";s="S3230002.TXT";t="T3230015.TXT"
    assert not audit(folder)["errors"] and len(src)==13
    with TemporaryDirectory() as tmp:
        z=Path(tmp)/"test.zip"
        def check(mods,expected=None):
            with ZipFile(z,"w",ZIP_DEFLATED) as archive:
                for k,v in {**src,**mods}.items():
                    if v is not None:archive.writestr("reports/"+k,v)
            return audit(z,expected)
        assert not check({})["errors"]
        earlier={"B3230000.TXT":src[b],"R3230000.TXT":src[r]}
        for data in [None,b"",src[b][:-1],src[b]+b"x",src[b].replace(b"PASS",b"FAIL",1)]:
            result=check({**earlier,b:data})
            assert result["pair"]==b and b in result["errors"] and r not in result["errors"]
            assert any(r in note for note in result["notes"])
        assert r in check({r:None})["errors"]
        assert b in check({**earlier,b:None,r:None},b)["errors"]
        assert s in check({s:b""})["errors"]
        assert t in check({t:None})["errors"]
        assert t in check({t:src["T3230016.TXT"]})["errors"]
        assert b in check({b:sealed(src[b].replace(b"PREVIOUS_report=S3230002",b"PREVIOUS_report=S3230000"))})["errors"]
        assert s in check({s:sealed(src[s].replace(b"READBACK_passed=1",b"READBACK_passed=0"))})["errors"]
        assert s in check({s:sealed(src[s].replace(b"SESSION_checks=PASS",b"SESSION_checks=PASS\nSESSION_checks=PASS"))})["errors"]
        assert b in check({r:sealed(src[r].replace(b"ui_russian=0",b"ui_russian=1"))})["errors"]
        assert "B3230002.TMP" in check({"B3230002.TMP":b""})["errors"]
        for extra in [{b.lower():src[b]},{"other/"+b:src[b]}]:
            try: check(extra)
            except ValueError: pass
            else: raise AssertionError("ambiguous input accepted")
        assert not check({"game.gba":b"ignored","B3220000.TXT":b""})["errors"]
    assert src=={p.name:p.read_bytes() for p in folder.glob("*.TXT")}
    print("PASS SD-03 folder/ZIP, empty, missing, stale, corrupt, duplicate, conflicting and foreign reports, unchanged input")

if __name__=="__main__": run(Path(sys.argv[1]))
