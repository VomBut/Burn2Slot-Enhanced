// SPDX-License-Identifier: GPL-3.0-or-later
// Deterministic command counts, not estimates of DS runtime or flash endurance.
#include "diagnostics.h"
#include "flasher.h"
#include "readback.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>
#include <cstdio>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"
namespace {
constexpr uint32_t Sector=128*KiB, Chunk=32;
struct MeterBus:FakeBus{
    uint64_t reads=0,spanReads=0;
    unsigned spans=0;
    bool direct=false;
    bool matchesRom(uint32_t start,uint32_t words,const uint8_t* expected) override{
        if(!direct)return Bus::matchesRom(start,words,expected);
        ++spans;
        const volatile uint16_t* slot=rom.data();
        return compareRomWords(start,words,expected,[&](uint32_t w){
            assert(w<rom.size());++spanReads;return slot[w];
        });
    }
    unsigned damageAt=0;
    uint32_t damageWord=0;
    MeterBus():FakeBus(16*MiB){
        maker=1;device=0x227e;ext1=0x2221;ext2=0x2201;
        cfiTable(cfi,24);
    }
    uint16_t readRom(uint32_t w) override{
        ++reads;return FakeBus::readRom(w);
    }
    void writeRom(uint32_t w,uint16_t v) override{
        unsigned before=bufferCount;
        FakeBus::writeRom(w,v);
        if(bufferCount!=before&&bufferCount==damageAt)rom[damageWord]^=1;
    }
};
struct Case{
    const char* name;
    FakeBus::BufferFault fault;
    unsigned at;
    bool allowBuffer, damageGuard, ok;
    const char* mode;
    const char* fallback;
    const char* why;
    unsigned erases;
    uint32_t fallbackSector;
};
}
static void checkSpan(){
    constexpr uint32_t n=Sector/2,base=MaxRom/2-n;
    std::vector<uint8_t> bytes(Sector);
    for(unsigned i=0;i<Sector;++i)bytes[i]=uint8_t(i*37);
    for(bool blank:{false,true})for(unsigned bad:{0u,1u,15u,16u,2047u,2048u,n-1,n}){
        unsigned calls=0;
        auto read=[&](uint32_t w){
            assert(w==base+calls&&calls<n);
            const auto i=calls++;
            uint16_t v=blank?0xffff:uint16_t(bytes[2*i]+256u*bytes[2*i+1]);
            return uint16_t(i==bad?v^0x8000:v);
        };
        assert(compareRomWords(base,n,blank?nullptr:bytes.data(),read)==(bad==n));
        assert(calls==std::min(n,bad+1));
    }
    auto forbidden=[](uint32_t){assert(false);return uint16_t(0);};
    assert(!compareRomWords(base,n+1,nullptr,forbidden));
    assert(!compareRomWords(0xffffffffu,1,nullptr,forbidden));
    assert(!compareRomWords(1,0xffffffffu,nullptr,forbidden));
    assert(!compareRomWords(0,0,nullptr,forbidden));
}
int main(){
    checkSpan();
    MeterBus calibrated;
    auto cart=inspect(calibrated,true);
    assert(canTestNor(cart)&&canBuffer(cart));
    assert(testNorAuto(calibrated,cart,nullptr));
    cart.save=testSramAdaptive(calibrated,cart.saveTest,cart.saveTrace);
    assert(cart.romTest.passed&&cart.saveTest.passed&&cart.romLimit==16*MiB);
    // Three sectors, odd tail. Non-erased data in every programmed chunk.
    std::vector<uint8_t> data(2*Sector+8193);
    for(size_t i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    FILE* fp=romFile(data);const auto rom=analyzeRom(fp);
    assert(canProgram(cart,rom)&&rom.save.type==SaveType::Sram);
    constexpr unsigned late=3+Sector/Chunk+5;
    const Case cases[]={
        {"word only",FakeBus::NoFault,0,false,false,true,"word","none","verified (word)",3,0xffffffffu},
        {"buffer ok",FakeBus::NoFault,0,true,false,true,"buffered","none","verified (buffered)",4,0xffffffffu},
        {"probe ignored",FakeBus::IgnoreBuffer,2,true,false,true,"word","probe ignored","verified (word)",4,0},
        {"probe mismatch",FakeBus::WrongBuffer,2,true,false,true,"word","probe mismatch","verified (word)",4,0},
        {"probe partial",FakeBus::PartialBuffer,2,true,false,false,"not started","none","buffer probe timeout; state unproven",1,0xffffffffu},
        {"late ignored",FakeBus::IgnoreBuffer,late,true,false,true,"buffer then word","buffer ignored during write","verified (word)",5,Sector},
        {"late mismatch",FakeBus::WrongBuffer,late,true,false,true,"buffer then word","buffer sector mismatch","verified (word)",5,Sector},
        {"late partial",FakeBus::PartialBuffer,late,true,false,false,"buffered","none","buffer program timeout; state unproven; stop",3,0xffffffffu},
        {"late damaged guard",FakeBus::IgnoreBuffer,late,true,true,false,"buffered","none","buffer program timeout; state unproven; stop",3,0xffffffffu},
        {"late mismatch damaged guard",FakeBus::WrongBuffer,late,true,true,false,"buffered","none","buffer verify failed; read guard unproven",3,0xffffffffu},
    };
    uint64_t wordCommands=0,bufferCommands=0;
    for(const auto& item:cases){
      uint64_t referenceReads=0;
      unsigned referenceWrites=0;
      for(bool direct:{false,true}){
        auto bus=calibrated;bus.direct=direct;
        auto c=cart;c.bufferAllowed=item.allowBuffer;
        assert(canProgram(c,rom));
        bus.bufferFault=item.fault;bus.bufferFaultAt=bus.bufferCount+item.at;
        if(item.damageGuard){
            bus.damageAt=bus.bufferCount+item.at;
            // ReadGuard for sector 1 samples sector 2 at this exact marker.
            bus.damageWord=2*Sector/2+(cart.norMarkerBaseWord&~1u);
        }
        const auto erases=bus.erasures,words=bus.programs,buffers=bus.bufferCount,commands=bus.romWrites;
        const auto saveWrites=bus.saveWrites;
        const auto reads=bus.reads;
        Metrics m;WriteTrace trace;const char* reason=nullptr;
        assert(programRom(bus,c,fp,rom,nullptr,reason,false,nullptr,&trace,&m)==item.ok);
        const auto usedReads=bus.reads-reads;
        const auto usedCommands=bus.romWrites-commands;
        if(!strcmp(item.name,"word only"))wordCommands=usedCommands;
        if(!strcmp(item.name,"buffer ok"))bufferCommands=usedCommands;
        assert(!strcmp(reason,item.why)&&!strcmp(trace.mode,item.mode)&&!strcmp(trace.fallback,item.fallback));
        assert(trace.fallbackSector==item.fallbackSector&&bus.erasures-erases==item.erases);
        assert(m.erases==item.erases&&m.eraseBytes==item.erases*Sector);
        assert(bus.stage==0&&bus.mode==FakeBus::Read&&bus.saveWrites==saveWrites&&bus.save==calibrated.save);
        uint32_t first=0xffffffffu,checked=0;
        for(uint32_t i=0;i<3*Sector;++i){
            const uint8_t actual=bus.rom[i/2]>>(8*(i%2));
            const uint8_t expected=i<data.size()?data[i]:0xff;
            ++checked;if(actual!=expected&&first==0xffffffffu)first=i;
        }
        assert((first==0xffffffffu)==item.ok);
        // No erase/write beyond the requested sectors. A failed later command
        // never erases sector 2, even when that sector's guard was disturbed.
        size_t begin=(item.ok?3*Sector:item.at<=3?Sector:2*Sector)/2;
        for(size_t i=begin;i<bus.rom.size();++i)
            if(!item.damageGuard||i!=bus.damageWord)assert(bus.rom[i]==calibrated.rom[i]);
        if(item.ok){
            auto rb=compareRom(bus,c,fp,rom,nullptr);
            assert(rb.passed&&rb.complete&&rb.checkedBytes==data.size()&&rb.cartCrc==rom.crc);
            assert(rb.firstBad==0xffffffffu&&!rb.badBytes);
        }else if(item.at>3){
            assert(first>=Sector&&first<2*Sector);
            assert(bus.programs-words==2); // only probe guards, no retry by word
        }
        if(!direct){
            referenceReads=usedReads;referenceWrites=usedCommands;
            continue;
        }
        assert(referenceReads==usedReads+bus.spanReads&&referenceWrites==usedCommands);
        assert(bus.spans>0&&bus.spanReads>bus.spans);
        if(!strcmp(item.name,"buffer ok")){
            assert(referenceReads==885812&&bus.spanReads==10*Sector/2&&bus.spans==10);
            printf("PERF-03: %llu reads unchanged, %llu scalar dispatches + %u spans\n",
                   (unsigned long long)referenceReads,(unsigned long long)usedReads,bus.spans);
        }
        printf("%s | %s | %s | %s | erase=%u words=%u buffers=%u writes=%u scalar_reads=%llu checked=%u first=%08X\n",
               item.name,item.ok?"PASS":"STOP",trace.mode,trace.fallback,item.erases,bus.programs-words,
               bus.bufferCount-buffers,usedCommands,(unsigned long long)usedReads,checked,first);
    }
    }
    assert(bufferCommands<wordCommands);
    fclose(fp);
    puts("PASS PERF-01: 10 scenarios, full readback and padded tail on success, no extra erase after uncertain state");
}
