// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "flasher.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

static unsigned scans;
static bool detect(){++scans;return true;}
static FILE* image(const char* marker){
    std::vector<uint8_t> data(32769,0xff);
    header(data);
    // Split the first marker across the 16 KiB SD read boundary.
    memcpy(data.data()+16380,marker,strlen(marker));
    return romFile(data);
}
struct Sample{
    const char* marker;
    SaveType type;
    uint32_t bytes;
    bool rtc;
    const char* source;
    Fit fit;
    bool allowed;
};
int main(){
    FakeBus bus;
    auto c=inspect(bus,true);
    assert(canTestNor(c)&&testNor(bus,c,false,nullptr));
    c.save=testSram(bus,c.saveTest);
    assert(c.save.tested&&c.saveTest.passed&&c.save.bytes==32*KiB);
    const auto beforeRom=bus.rom;
    const auto beforeSave=bus.save;
    const auto writes=bus.romWrites,saves=bus.saveWrites;
    auto unchanged=[&](){
        assert(bus.romWrites==writes&&bus.saveWrites==saves);
        assert(bus.rom==beforeRom&&bus.save==beforeSave);
    };
    using T=SaveType;
    const char* tag="ROM library marker";
    const char* missing="no marker (not proof of no save)";
    const char* conflict="conflicting ROM markers";
    const Sample samples[]={
        {"",T::Unknown,0,false,missing,Fit::Unknown,false},
        {"SRAM_V11X",T::Unknown,0,false,missing,Fit::Unknown,false},
        {"SRAM_V113",T::Sram,32768,false,tag,Fit::Compatible,true},
        {"SRAM_F_V110",T::Sram,32768,false,tag,Fit::Compatible,true},
        {"EEPROM_V124",T::EepromUnknown,0,false,"EEPROM size not encoded",Fit::Unknown,false},
        {"FLASH_V126",T::Flash64K,65536,false,tag,Fit::SaveTooSmall,false},
        {"FLASH512_V131",T::Flash64K,65536,false,tag,Fit::SaveTooSmall,false},
        {"FLASH1M_V103",T::Flash128K,131072,false,tag,Fit::SaveTooSmall,false},
        {"SIIRTC_V001 SRAM_V113",T::Sram,32768,true,tag,Fit::Compatible,false},
        {"SRAM_V113 EEPROM_V124",T::Unknown,0,false,conflict,Fit::Unknown,false},
        {"FLASH1M_V103 FLASH512_V131",T::Unknown,0,false,conflict,Fit::Unknown,false},
        {"FLASH_V126 SRAM_V113",T::Unknown,0,false,conflict,Fit::Unknown,false}
    };
    for(const auto& s:samples){
        FILE* f=image(s.marker);
        const auto r=analyzeRom(f);
        assert(r.ok&&r.headerOk&&!r.exactDb&&r.rtcHint==s.rtc);
        assert(r.save.type==s.type&&r.save.bytes==s.bytes&&!strcmp(r.save.source,s.source));
        assert(compatibility(c,r)==s.fit&&canProgram(c,r)==s.allowed);
        if(!s.allowed){
            const char* why=nullptr;auto copy=c;
            assert(!programRom(bus,c,f,r,nullptr,why)&&!strcmp(why,"preflight rejected"));
            RomInfo parsed;
            assert(!quickProgramSramFromFile(bus,copy,f,parsed,nullptr,nullptr,detect));
            assert(!scans&&parsed.ok&&!copy.programmed);
        }
        printf("%s | %s | %s | %s\n",*s.marker?s.marker:"absent",s.source,saveName(s.type),
               s.rtc?"RTC blocked":fitName(s.fit));
        fclose(f);unchanged();
    }

    // No marker is Unknown. Explicit None is a separate metadata fixture.
    // Neither an invented None nor an old SRAM classification can bypass reanalysis.
    FILE* blank=image("");
    auto unknown=analyzeRom(blank),none=unknown;
    none.save={T::None,0,false,0,"synthetic explicit None"};
    auto untested=c;untested.save={};untested.saveTest={};
    assert(canProgram(untested,none)&&!canProgram(untested,unknown));
    const char* why=nullptr;
    assert(!programRom(bus,c,blank,none,nullptr,why)&&!strcmp(why,"preflight rejected"));
    auto cached=c;
    assert(!quickProgramSram(bus,cached,blank,none,nullptr));
    fclose(blank);unchanged();

    FILE* src=image("SRAM_V113");
    auto sram=analyzeRom(src);
    assert(canProgram(c,sram)&&!canProgram(untested,sram));
    FILE* flashFile=image("FLASH512_V131");
    auto flash=analyzeRom(flashFile);
    auto board=c;
    board.save.bytes=64*KiB;board.saveTest.bytes=board.save.bytes;
    assert(compatibility(board,flash)==Fit::NeedsPatch&&!canProgram(board,flash));
    board.save.type=T::Flash64K;
    assert(canProgram(board,flash)&&!canProgram(board,sram));
    assert(!quickProgramSram(bus,board,flashFile,flash,nullptr));
    fclose(flashFile);
    // Old test records survive in these fixtures. Every current profile veto must win.
    auto denied=[&](Cart bad,const char* cause){
        assert(bad.romTest.passed&&bad.saveTest.passed);
        assert(!canProgram(bad,sram)&&!canProgram(bad,none));
        assert(!programRom(bus,bad,src,sram,nullptr,why)&&!strcmp(why,"preflight rejected"));
        if(!canTestNor(bad))assert(!quickProgramSram(bus,bad,src,sram,nullptr));
        printf("stale PASS blocked | %s\n",cause);unchanged();
    };
    auto bad=c;bad.matches=2;denied(bad,"ambiguous profile");
    bad=c;bad.idValid=false;denied(bad,"unconfirmed ID");
    bad=c;bad.cfi.valid=false;denied(bad,"invalid CFI");
    bad=c;bad.restored=false;denied(bad,"bus not restored");
    bad=c;bad.capacityUncertain=true;denied(bad,"uncertain capacity");
    bad=c;bad.save.tested=false;
    assert(!canProgram(bad,sram)&&bad.saveTest.passed);
    bad=c;bad.save.type=T::Unknown;
    assert(!canProgram(bad,sram)&&bad.saveTest.passed);
    fclose(src);unchanged();
    puts("PASS SAVE-01: 12 ROM fixtures, explicit None vs Unknown, board protocol, 7 stale results, zero post-calibration writes");
}
