# SPDX-License-Identifier: GPL-3.0-or-later
"""#174: real text_screen renderer + font, current static denial messages.

Standalone Python + host C++17 compiler. No firmware, SDK or DS required.
The selected literals are extracted from main.cpp; missing or changed anchors
fail for review instead of silently omitting a message.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "arm9/source/main.cpp"
PAIR = re.compile(r'tr\(("(?:[^"\\]|\\.)*"),\s*("(?:[^"\\]|\\.)*")\)')
# RU anchor identifies each actual tr pair. "row" is its starting cursor
# position; Quick reasons are written into row 12 (see quickFinished).
MESSAGES = [
    ("32 МиБ: запись запрещена.", 0),
    ("Запись не разрешена.", 0),
    ("RTC: запись запрещена", 12),
    ("ROM изменён / ошибка SD", 12),
    ("Без SAVE: 32 МиБ запрещено", 12),
    ("Авто: SRAM или без SAVE", 12),
    ("Ошибка ROM или SD", 12),
    ("Сбой сверки после записи", 12),
    ("SD: сбой, запись не начата", 12),
    ("Режим SD без кэша.", 0),
    ("Запись запрещена", 0),  # suiteMenu, after a newline
]
CPP = r'''
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "text_screen.h"
#include "font.inc"
using namespace b2sui;
static uint16_t map[Cols*Rows], pixels[256*192];

static bool check(const char* name, unsigned row, const char* msg, bool probe=false) {
    Screen s{map,0,0,pixels,fontTiles};
    clear(s);
    char cursor[32];
    std::snprintf(cursor,sizeof(cursor),"\x1b[%u;0H",row);
    render(s,cursor);
    // Check each intended line via the actual decoder, renderer and font.
    // Compare the cursor BEFORE a following newline or wrap hides overflow.
    bool good=true;
    unsigned y=row, width=0;
    const unsigned char* p=reinterpret_cast<const unsigned char*>(msg);
    if (std::strncmp(msg,"\x1b[2J",4)==0) {
        render(s,"\x1b[2J"); p+=4; y=0;
    }
    while (*p) {
        unsigned char token[3]={*p++,0,0};
        if(token[0]=='\n'){
            render(s,"\n"); ++y; width=0;
            if (y>=Rows || s.y!=y) good=false;
            continue;
        }
        unsigned cp=token[0];
        if(cp>=0xc2&&cp<=0xdf&&(*p&0xc0)==0x80){
            token[1]=*p++; cp=((cp&31)<<6)|(token[1]&63);
        }else if(cp>=128||cp<32){
            good=false; break;
        }
        unsigned code=glyph(cp);
        bool ink=false;
        if(code<sizeof(fontTiles)/sizeof(fontTiles[0])/16)
            for(unsigned yy=0;yy<8;++yy)for(unsigned xx=0;xx<8;++xx)
                ink|=fontPixel(fontTiles,code,xx,yy);
        if ((code=='?'&&cp!='?') || (cp!=' '&&!ink)) good=false;
        ++width;
        render(s,reinterpret_cast<const char*>(token));
        if (width>Cols || y>=Rows || s.y!=y || s.x!=width ||
            map[s.y*Cols+s.x-1]!=code) good=false;
        if (!good){
            if(!probe)std::printf("RED %s row=%u width=%u: %s\n",name,y,width,msg);
            break;
        }
    }
    return good;
}
int main(){
    unsigned errors=0,cases=0;
    // Exact width plus newline must not cause an extra wrap.
    if(!check("exact width",12,"12345678901234567890123456789012\nOK"))return 2;
    if(check("one extra cell",12,"123456789012345678901234567890123",true))return 3;
    if(!check("clear control",18,"\x1b[2JOK"))return 4;
    // Next generated lines run the real source literals.
'''
def main():
    source = SOURCE.read_text(encoding="utf-8")
    pairs = PAIR.findall(source)
    lines = [CPP]
    seen = set()
    for anchor, row in MESSAGES:
        # C++ strings contain escaped newlines; match a complete intended line.
        candidates = {(ru, en) for ru, en in pairs
                      if ru[1:-1].removeprefix(r"\x1b[2J").strip(r"\n").split(r"\n")[0] == anchor}
        if not candidates:
            raise AssertionError(f"missing source anchor: {anchor}")
        for ru, en in sorted(candidates):
            for lang, literal in (("RU", ru), ("EN", en)):
                key = (row, literal)
                if key in seen:
                    continue
                seen.add(key)
                lines.append(f'++cases; errors+=!check("{lang} #{len(seen)}",{row},{literal});\n')
    lines.append('std::printf("%u messages, %u overflow/glyph errors\\n",cases,errors);return errors?1:0;}')
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path / "probe.cpp").write_text("".join(lines), encoding="utf-8")
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-I", str(ROOT / "arm9/include"), str(path / "probe.cpp"),
                        "-o", str(path / "probe")], check=True)
        subprocess.run([str(path / "probe")], check=True)


if __name__ == "__main__":
    main()
