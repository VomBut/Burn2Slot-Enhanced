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

static unsigned detects;
static bool detect(){++detects;return true;}
int main(){
    FakeBus bus;
    auto cart=inspect(bus,true);
    assert(bus.romWrites&&!bus.saveWrites&&!bus.erasures&&!bus.programs&&!bus.bufferCount);
    const auto diagnostics=bus.romWrites;
    const auto rom=bus.rom;
    const auto save=bus.save;
    // Synthetic evidence only. Do not run a destructive calibration to build a fixture.
    cart.romTest.attempted=cart.romTest.passed=true;
    cart.romTest.bytes=cart.romLimit;
    cart.save={SaveType::Sram,32*KiB,true};
    cart.saveTest.attempted=cart.saveTest.passed=true;
    cart.saveTest.bytes=cart.save.bytes;
    std::vector<uint8_t> data(8192,0xff);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    FILE* fp=romFile(data);
    auto info=analyzeRom(fp);
    assert(canTestNor(cart)&&canProgram(cart,info));
    auto unchanged=[&](){
        assert(bus.romWrites==diagnostics&&!bus.saveWrites&&!bus.erasures&&!bus.programs&&!bus.bufferCount);
        assert(bus.rom==rom&&bus.save==save);
    };
    unsigned cases=0;
    auto reject=[&](Cart c,RomInfo r,bool norAllowed,bool quickReject){
        assert(canTestNor(c)==norAllowed);
        if(canProgram(c,r))fprintf(stderr,"unexpected approval case %u: SAVE type=%u bytes=%u\n",cases+1,unsigned(r.save.type),r.save.bytes);
        assert(!canProgram(c,r));
        if(!knownSaveSize(r.save)||!knownSaveSize(c.save))assert(compatibility(c,r)!=Fit::Compatible);
        const char* why=nullptr;
        assert(!programRom(bus,c,fp,r,nullptr,why)&&!strcmp(why,"preflight rejected"));
        unchanged();
        if(quickReject){
            assert(!quickProgramSram(bus,c,fp,r,nullptr)&&!c.programmed);
            unchanged();
        }
        ++cases;
    };
    auto nor=[&](auto mutate){auto c=cart;mutate(c);reject(c,info,false,true);};
    nor([](Cart& c){c.matches=0;});
    nor([](Cart& c){c.matches=2;});
    nor([](Cart& c){c.restored=false;});
    nor([](Cart& c){c.driver=NorDriver::None;});
    nor([](Cart& c){c.idValid=false;});
    nor([](Cart& c){c.cfi.valid=false;});
    nor([](Cart& c){c.cfi.commandSet=1;});
    nor([](Cart& c){c.cfi.count=2;});
    nor([](Cart& c){c.cfi.stride=2;});
    nor([](Cart& c){c.cfi.encoding=1;});
    nor([](Cart& c){--c.cfi.regions[0].count;});
    nor([](Cart& c){c.cfi.regions[0].bytes=0;});
    nor([](Cart& c){c.profileMin=0;});
    nor([](Cart& c){--c.romLimit;});
    // Quick mode measures capacity and SAVE itself. Cached evidence gates manual programming.
    auto manual=[&](auto mutate){auto c=cart;mutate(c);reject(c,info,true,false);};
    manual([](Cart& c){c.capacityUncertain=true;});
    manual([](Cart& c){c.romTest.passed=false;});
    manual([](Cart& c){--c.romTest.bytes;});
    manual([](Cart& c){c.save.tested=false;});
    manual([](Cart& c){c.save.type=SaveType::Unknown;});
    manual([](Cart& c){c.save.bytes=16*KiB;});
    auto source=[&](auto mutate){auto r=info;mutate(r);reject(cart,r,true,true);};
    source([&](RomInfo& r){r.bytes=cart.romLimit+1;});
    source([](RomInfo& r){r.headerOk=false;});
    source([](RomInfo& r){r.rtcHint=true;});
    source([](RomInfo& r){r.save.type=SaveType::Unknown;});
    source([](RomInfo& r){r.save.type=SaveType::EepromUnknown;});
    auto exact=info;exact.bytes=cart.romLimit;assert(canProgram(cart,exact));
    auto none=info;none.save={SaveType::None,0};assert(canProgram(cart,none));
    // Actual file entry point must reject these before even probing the cartridge.
    for(auto marker:{"","EEPROM_V124","FLASH_V126","SRAM_V113 SIIRTC_V001","SRAM_V113 FLASH_V126"}){
        auto bytes=data;
        memset(bytes.data()+512,0xff,32);
        memcpy(bytes.data()+512,marker,strlen(marker));
        auto f=romFile(bytes);
        RomInfo parsed;auto c=cart;
        assert(!quickProgramSramFromFile(bus,c,f,parsed,nullptr,nullptr,detect));
        assert(parsed.ok&&!detects&&!c.programmed);
        fclose(f);unchanged();++cases;
    }
    source([](RomInfo& r){r.save.bytes=0;});
    source([](RomInfo& r){r.save.type=SaveType::None;});
    manual([](Cart& c){c.save.bytes=SaveWindow+1;});
    source([](RomInfo& r){r.save.bytes=32767;});
    for(auto spec:{SaveInfo{SaveType::Eeprom4K,512},SaveInfo{SaveType::Eeprom64K,8192},
                   SaveInfo{SaveType::Flash64K,64*KiB},SaveInfo{SaveType::Flash128K,128*KiB}}){
        auto c=cart;auto r=info;
        c.save=r.save=spec;c.save.tested=true;c.saveTest.bytes=spec.bytes;
        assert(canProgram(c,r));
        --r.save.bytes;
        reject(c,r,true,true);
        r.save=spec;++c.save.bytes;
        reject(c,r,true,false);
    }
    fclose(fp);
    printf("PASS SAFE-01: %u denied cases, diagnostics isolated, zero NOR/SAVE changes\n",cases);
}
