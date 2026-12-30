// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic SAVE bus fault injection; no real cartridge access.
#include "diagnostics.h"
#include <vector>
#include <cstring>
#include <cstdio>
#include <algorithm>
#include <cassert>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"
struct FlashFaultBus:FakeBus{
    bool partial=false,skipOne=false,dropReturn=false,dropAllOne=false,skipAfterWitness=false,ignoreFinalErase=false,skipReturnAfterWitness=false,ignoreWitness=false;
    unsigned skipped=0,chipErases=0,bytePrograms=0;
    explicit FlashFaultBus(bool large=true):FakeBus(128*KiB,large?128*KiB:64*KiB){
        flashSave=true;saveID=large?0xc209:0xbfd4;
    }
    void writeSave(uint32_t a,uint8_t v) override{
        if(saveStage==7&&((v==1&&(skipOne||dropAllOne||(skipAfterWitness&&bytePrograms)))||(v==0&&(dropReturn||(skipReturnAfterWitness&&bytePrograms))))){
            skipOne=false;dropReturn=false;++skipped;++saveWrites;saveStage=0;return;
        }
        if(saveStage==6&&a==0x5555&&v==0x10){
            ++chipErases;
            if(partial||(ignoreFinalErase&&chipErases==2)){
                if(partial)std::fill(save.begin(),save.begin()+SaveWindow,0xff);
                ++saveWrites;saveStage=0;return;
            }
        }
        if(saveStage==3){++bytePrograms;if(ignoreWitness){++saveWrites;saveStage=0;return;}}
        FakeBus::writeSave(a,v);
    }
};
static FlashFaultBus* active;
static void progress(const char* phase,uint32_t done,uint32_t total){
    if(active&&!strcmp(phase,"FLASH SAVE")&&done==total)active->dropReturn=true;
}
static unsigned nonFF(const FlashFaultBus& b,unsigned bank){
    return std::count_if(b.save.begin()+bank*SaveWindow,b.save.begin()+(bank+1)*SaveWindow,[](uint8_t x){return x!=0xff;});
}
int main(){
    unsigned cases=0,bugs=0;
    auto check=[&](const char* label,bool ok){++cases;if(!ok)++bugs;printf("%s: %s\n",label,ok?"PASS":"BUG");};
    for(bool skip:{false,true}){
        FlashFaultBus b;MemoryTest t;active=skip?&b:nullptr;
        auto s=testFlashSave(b,t,progress);active=nullptr;
        printf("diagnostic return fault=%d tested=%d passed=%d passes=%u bank=%u bad=%u\n",skip,s.tested,t.passed,t.passes,b.bankNo,t.badBytes);
        check(skip?"dropped final return rejects":"normal 128 diagnostic",skip?(!s.tested&&!t.passed&&b.skipped==1):s.tested&&t.passed&&b.bankNo==0&&t.passes==7);
        assert(!b.romWrites&&!b.erasures&&!b.programs);
    }
    for(bool partial:{false,true})for(bool skip:{false,true}){
        FlashFaultBus b;MemoryTest t;auto s=testFlashSave(b,t);assert(s.tested);
        b.partial=partial;b.skipOne=skip;b.chipErases=b.bytePrograms=0;
        bool ok=clearSave(b,s);
        printf("clear partial=%d skip=%d pass=%d nonFF=%u/%u bank=%u skipped=%u erases=%u\n",partial,skip,ok,nonFF(b,0),nonFF(b,1),b.bankNo,b.skipped,b.chipErases);
        check("clear outcome",partial?!ok:ok&&nonFF(b,0)==0&&nonFF(b,1)==0&&b.bankNo==0);
        assert(!b.romWrites&&!b.erasures&&!b.programs);
    }
    for(unsigned kind=0;kind<5;++kind){
        FlashFaultBus b;MemoryTest t;auto s=testFlashSave(b,t);assert(s.tested);
        b.chipErases=b.bytePrograms=0;
        if(kind==0)b.dropAllOne=true;
        if(kind==1)b.skipAfterWitness=true;
        if(kind==2)b.ignoreFinalErase=true;
        if(kind==3)b.skipReturnAfterWitness=true;
        if(kind==4)b.ignoreWitness=true;
        bool ok=clearSave(b,s);
        printf("witness fault=%u pass=%d nonFF=%u/%u bank=%u skipped=%u erases=%u\n",kind,ok,nonFF(b,0),nonFF(b,1),b.bankNo,b.skipped,b.chipErases);
        check("unproven witness rejects",!ok);
        assert(!b.romWrites&&!b.erasures&&!b.programs);
    }
    {
        FlashFaultBus b(false);MemoryTest t;auto s=testFlashSave(b,t);assert(s.tested&&t.passes==6);
        b.chipErases=b.bytePrograms=0;bool ok=clearSave(b,s);
        check("64 KiB normal unchanged",ok&&nonFF(b,0)==0&&b.chipErases==1&&!b.bytePrograms);
    }
    printf("M06-02b: %u cases, %u unexpected\n",cases,bugs);
    return bugs?1:0;
}
