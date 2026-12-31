// SPDX-License-Identifier: GPL-3.0-or-later
// M06-04a: sequential Quick writes against one Cart and one model bus.
// Synthetic ROMs only. No hardware access or borrowed game data.
#include "diagnostics.h"
#include "flasher.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
struct CountedBus : FakeBus {
    unsigned saveReads=0, eeWrites=0, eeReads=0, eeReady=0;
    uint8_t readSave(uint32_t a) override { ++saveReads;return FakeBus::readSave(a); }
    bool eepromWriteBits(const uint16_t*,size_t) override { ++eeWrites;return false; }
    bool eepromReadBits(uint16_t*,size_t) override { ++eeReads;return false; }
    bool eepromReady() override { ++eeReady;return false; }
};
struct Counts {
    unsigned nr,erase,program,buffer,sr,sw,ew,er,ready;
    explicit Counts(const CountedBus& b):nr(b.romWrites),erase(b.erasures),program(b.programs),
        buffer(b.bufferCount),sr(b.saveReads),sw(b.saveWrites),ew(b.eeWrites),er(b.eeReads),ready(b.eeReady){}
    bool saveSame(const CountedBus& b)const{
        return sr==b.saveReads&&sw==b.saveWrites&&ew==b.eeWrites&&er==b.eeReads&&ready==b.eeReady;
    }
    bool allSame(const CountedBus& b)const{
        return saveSame(b)&&nr==b.romWrites&&erase==b.erasures&&program==b.programs&&buffer==b.bufferCount;
    }
};
struct File {
    FILE* fp;
    RomInfo info;
    explicit File(const std::vector<uint8_t>& bytes):fp(romFile(bytes)),info(analyzeRom(fp)){assert(info.ok&&info.headerOk);}
    ~File(){assert(fclose(fp)==0);}
};
std::vector<uint8_t> image(const char* marker, bool none=false){
    std::vector<uint8_t> bytes(none?MiB:32769,0xff);
    header(bytes);
    memcpy(bytes.data()+16380,marker,strlen(marker));
    // Same synthetic CRC/length recipe as test_save_classification.cpp.
    if(none){const uint8_t tail[]={0x6d,0x00,0xc5,0xf2};std::copy(tail,tail+4,bytes.end()-4);}
    return bytes;
}
unsigned detects=0, skippedSave=0, skippedInit=0, runningSave=0;
WriteStop* ticket=nullptr;
bool detect(){++detects;return true;}
void observer(QuickStage s,QuickState q){
    if(s==QuickStage::Save&&q==QuickState::Skipped)++skippedSave;
    if(s==QuickStage::Init&&q==QuickState::Skipped)++skippedInit;
    if(s==QuickStage::Save&&q==QuickState::Running)++runningSave;
}
void cancelBeforeSave(const char* phase,uint32_t done,uint32_t){
    if(!strcmp(phase,"SAVE QUICK")&&!done)ticket->requested=true;
}
bool field(const std::string& txt,const char* key){return txt.find(std::string(key)+"\n")!=std::string::npos;}
}

int main(){
    File sram(image("SRAM_V113")),none(image("",true)),unknown(image("")),conflict(image("SRAM_V113 FLASH_V126"));
    assert(sram.info.save.type==SaveType::Sram&&explicitNoSave(none.info)&&none.info.crc==0x16e5d0f2u);
    assert(unknown.info.save.type==SaveType::Unknown&&conflict.info.save.type==SaveType::Unknown);
    unsigned cases=0;
    auto check=[&](bool ok,const char* what){if(!ok)fprintf(stderr,"FAIL %s\n",what);assert(ok);++cases;};
    for(bool fileEntry:{false,true}){
        CountedBus b;
        Cart c=inspect(b,true);
        auto quick=[&](File& f){
            detects=skippedSave=skippedInit=runningSave=0;
            RomInfo actual;
            bool ok=fileEntry?quickProgramSramFromFile(b,c,f.fp,actual,nullptr,observer,detect):
                              quickProgramSram(b,c,f.fp,f.info,nullptr,observer);
            if(fileEntry)assert(actual.crc==f.info.crc&&actual.save.type==f.info.save.type);
            return ok;
        };
        auto reject=[&](File& f,const char* desc){
            Counts before(b);auto previousRom=b.rom;auto previousSave=b.save;
            const char* why=nullptr;
            check(!canProgram(c,f.info)&&!programRom(b,c,f.fp,f.info,nullptr,why)&&
                  why&&!strcmp(why,"preflight rejected")&&before.allSame(b),desc);
            check(!quick(f)&&!c.programmed&&!detects&&!runningSave&&before.allSame(b)&&
                  b.rom==previousRom&&b.save==previousSave,desc);
        };
        check(quick(sram)&&c.programmed&&canProgram(c,sram.info)&&c.session.saveInit.passed&&runningSave==1,
              "initial actual SRAM Quick");
        reject(unknown,"missing marker with prior SRAM PASS");
        reject(conflict,"conflicting markers with prior SRAM PASS");
        // Preserve recognisable previous SAVE contents (or model no chip).
        if(fileEntry)b.save.clear();
        else for(unsigned i=0;i<b.save.size();++i)b.save[i]=uint8_t(i*19+7);
        const auto priorSave=b.save;
        Counts beforeNone(b);
        check(quick(none)&&c.programmed&&skippedSave==1&&skippedInit==1&&!runningSave&&
              beforeNone.saveSame(b)&&b.save==priorSave&&b.erasures>beforeNone.erase,
              "actual exact None: zero SAVE or EEPROM traffic");
        auto report=formatReport(c,&none.info);
        check(c.save.type==SaveType::Unknown&&!c.save.tested&&!c.saveTest.attempted&&
              !c.saveTest.passed&&!c.session.saveInit.attempted&&field(report,"SAVE_tested=0")&&
              !canProgram(c,sram.info),"None clears stale SRAM certification");
        reject(unknown,"missing marker after None");
        reject(conflict,"conflicting markers after None");
        // Manual return cannot use the previous SRAM test.
        const char* why=nullptr;Counts beforeManual(b);
        check(!programRom(b,c,sram.fp,sram.info,nullptr,why)&&why&&!strcmp(why,"preflight rejected")&&
              beforeManual.allSame(b),"SRAM manual retry denied until newly tested");
        // Cancellation just before fresh SRAM test must not revive prior PASS.
        WriteStop stop;ticket=&stop;RomInfo parsed;
        check(!quickProgramSramFromFile(b,c,sram.fp,parsed,cancelBeforeSave,nullptr,detect,&stop)&&
              stop.stopped&&!c.programmed&&!canProgram(c,sram.info)&&beforeManual.allSame(b),
              "cancel before SRAM test, no stale admission");
        // Absence of a chip is not proof the game requires no SAVE.
        b.save.clear();Counts missing(b);
        check(!quick(sram)&&!c.programmed&&!c.save.tested&&!canProgram(c,sram.info)&&
              b.saveWrites>missing.sw&&b.romWrites==missing.nr&&b.erasures==missing.erase,
              "SRAM required but no chip: fresh test fails before NOR");
        b.save.assign(32*KiB,0x3c);Counts restored(b);
        check(quick(sram)&&c.programmed&&c.save.tested&&c.saveTest.passed&&
              b.saveWrites>restored.sw&&b.saveReads>restored.sr&&canProgram(c,sram.info),
              "deliberate SRAM retry needs and obtains fresh test");
        check(b.eeWrites==0&&b.eeReads==0&&b.eeReady==0,"no EEPROM commands in SRAM/None/Unknown route");
        // Preserve the existing safety window for the quick no-SAVE route.
        Cart large=c;large.cfi.bytes=large.profileMin=large.profileMax=large.romLimit=MaxRom;
        large.cfi.regions[0].count=MaxRom/large.cfi.regions[0].bytes;
        assert(canTestNor(large));Counts limit(b);
        RomInfo actual;
        bool ok=fileEntry?quickProgramSramFromFile(b,large,none.fp,actual,nullptr,observer,detect):
                          quickProgramSram(b,large,none.fp,none.info,nullptr,observer);
        check(!ok&&!large.programmed&&limit.allSame(b)&&large.operation=="quick: no SAVE 32 MiB window blocked",
              "32 MiB no-SAVE Quick veto");
        large.save={SaveType::Eeprom64K,8192,true};large.romTest.bytes=MaxRom;
        check(!canProgram(large,none.info)&&!programRom(b,large,none.fp,none.info,nullptr,why)&&limit.allSame(b),
              "32 MiB EEPROM manual veto");
        // #160: a smaller logical window must not hide the physical EEPROM overlap.
        for(uint32_t limit:{MaxRom,16*MiB}){
            Cart valid=large;
            valid.profileMin=valid.profileMax=valid.romLimit=valid.romTest.bytes=limit;
            valid.romTest.passed=true;valid.capacityUncertain=false;
            valid.save={SaveType::Sram,32*KiB,true};
            valid.saveTest={};valid.saveTest.attempted=valid.saveTest.passed=true;
            valid.saveTest.bytes=valid.save.bytes;
            check(canProgram(valid,none.info)&&canProgram(valid,sram.info),"tested SRAM remains eligible");
            auto flash=valid;flash.save={SaveType::Flash64K,64*KiB,true,0xbfd4};
            flash.saveTest.bytes=flash.save.bytes;
            check(canProgram(flash,none.info),"known Flash mapping");
            for(unsigned scenario=0;scenario<13;++scenario){
                Cart invalid=valid;
                switch(scenario){
                case 0: invalid.save={};break;
                case 1: invalid.save={SaveType::None,0,true};break;
                case 2: invalid.save={SaveType::Eeprom4K,512,true};break;
                case 3: invalid.save={SaveType::Eeprom64K,8192,true};break;
                case 4: invalid.save={SaveType::EepromUnknown,0,true};break;
                case 5: invalid.save.tested=false;break;
                case 6: invalid.saveTest.attempted=false;break;
                case 7: invalid.saveTest.passed=false;break;
                case 8: invalid.saveTest.bytes/=2;break;
                case 9: invalid.saveTest.badBits=1;break;
                case 10: invalid.saveTest.badBytes=1;break;
                case 11: invalid.save.rawId=0xbfd4;break;
                case 12: invalid=flash;invalid.save.rawId=0xc209;break;
                }
                if(scenario<5)invalid.saveTest.bytes=invalid.save.bytes;
                Counts start(b);
                check(canTestNor(invalid)&&!canProgram(invalid,none.info)&&
                      !programRom(b,invalid,none.fp,none.info,nullptr,why)&&start.allSame(b),
                      "unknown or conflicting mapping blocked before manual commands");
                for(int mode=0;mode<3;++mode){
                    auto attempt=invalid;
                    const bool ran=mode==2?testNorAuto(b,attempt,nullptr):testNor(b,attempt,mode==1,nullptr);
                    check(!ran&&!attempt.romTest.passed&&
                          !strcmp(attempt.romTest.reason,"32 MiB: SAVE mapping unverified")&&
                          start.allSame(b),"standalone NOR refuses without bus commands");
                }
            }
            Counts start(b);
            const bool started=fileEntry?quickProgramSramFromFile(b,valid,none.fp,actual,nullptr,observer,detect):
                                         quickProgramSram(b,valid,none.fp,none.info,nullptr,observer);
            check(!started&&start.allSame(b)&&valid.operation=="quick: no SAVE 32 MiB window blocked",
                  "Quick None never borrows manual SRAM evidence");
        }
        printf("M06-04a %s: %u cumulative checks\n",fileEntry?"file entry":"cached entry",cases);
    }
    printf("PASS M06-04a: %u sequential checks, independent NOR/SAVE/EEPROM counters\n",cases);
}
