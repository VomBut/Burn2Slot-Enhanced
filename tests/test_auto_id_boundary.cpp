// SPDX-License-Identifier: GPL-3.0-or-later
// HOST #240. Default is the safety assertion (RED on 605). --reproduce
// validates the historical failure signature, never authorizes a write.
#include "diagnostics.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>
using namespace b2se;
#define CHECK(x) do { if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(2);} }while(0)
#include "fake_bus.h"

namespace {
using Bytes=std::vector<uint8_t>;
using Trace=std::vector<std::pair<uint32_t,uint8_t>>;
constexpr uint32_t A=0x5555,B=0x2aaa;
const Trace probe={{A,0xaa},{B,0x55},{A,0x90},{A,0xaa},{B,0x55},{A,0xf0}};
struct NextWrite {};
struct Watch final:FakeBus {
    using FakeBus::FakeBus;
    Trace writes;
    Bytes atId;
    bool idMode=false, inject=false;
    unsigned samples=0;
    void writeSave(uint32_t addr,uint8_t data) override {
        // Stop before alias probes or erase, even on an unexpected path.
        if(writes.size()==6)throw NextWrite{};
        writes.emplace_back(addr,data);
        FakeBus::writeSave(addr,data);
    }
    uint8_t readSave(uint32_t addr) override {
        ++samples;
        if(!writes.empty() && atId.empty()){
            atId=save;
            idMode=saveIdMode;
        }
        auto v=FakeBus::readSave(addr);
        // Inject a read error only during the post-reset comparison.
        return inject && writes.size()==6 && addr==0 ? v^1 : v;
    }
};
bool run(unsigned size,bool automatic,bool flash,bool inject,bool reproduce){
    Watch bus(8*MiB,size);
    bus.flashSave=flash;
    bus.saveID=0x1234; // unsupported, should exit before erase
    bus.inject=inject;
    bus.save[A]=0x31;bus.save[B]=0x42;
    const Bytes before=bus.save;
    MemoryTest t{};
    SaveInfo result{};
    bool intercepted=false;
    try{
        result=automatic?testSaveAuto(bus,t):testFlashSave(bus,t);
    }catch(const NextWrite&){intercepted=true;}
    const bool safe=bus.writes.empty() && !bus.romWrites && bus.save==before &&
                    !t.passed && !result.tested;
    if(!reproduce)return safe;
    CHECK(!bus.romWrites && bus.writes==probe && bus.saveWrites==6);
    CHECK(bus.idMode==flash && !bus.saveIdMode);
    Bytes expected=before;
    if(!flash){expected[A]=0x90;expected[B]=0x55;}
    CHECK(bus.atId==expected);
    if(!flash)expected[A]=0xf0;
    CHECK(bus.save==expected);
    CHECK(intercepted==(automatic && !flash && !inject));
    CHECK(!t.passed && !result.tested);
    if(!intercepted){
        CHECK(t.attempted && result.rawId==(flash?0x1234:0));
        if(inject)CHECK(!std::strcmp(t.reason,"FLASH reset mismatch"));
    }
    std::printf("%s %u KiB %s first 5555=AA, ID %02X/%02X, reset %02X/%02X, %s\n",
        automatic?"Auto":"Flash",size/KiB,flash?"FLASH":"SRAM",
        bus.atId[A],bus.atId[B],bus.save[A],bus.save[B],
        intercepted?"stopped before SRAM probe":t.reason);
    return safe;
}
}
int main(int argc,char** argv){
    const bool reproduce=argc==2 && !std::strcmp(argv[1],"--reproduce");
    CHECK(argc==1 || reproduce);
    Watch passive;
    const auto before=passive.save;
    inspect(passive,false);
    CHECK(passive.samples && !passive.romWrites && !passive.saveWrites && passive.save==before);
    bool safe=true;
    for(bool automatic:{false,true}){
        for(unsigned size:{32*KiB,64*KiB}){
            safe &= run(size,automatic,false,false,reproduce);
            safe &= run(size,automatic,false,true,reproduce);
        }
        safe &= run(64*KiB,automatic,true,false,reproduce);
    }
    if(reproduce){std::puts("Reproduced #240 on FakeBus; not a safety PASS");return 0;}
    if(!safe)std::fputs("UNSAFE: active SAVE commands without prior evidence or backup\n",stderr);
    return safe?0:1;
}
