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
    unsigned markerSpans=0,markerReads=0;
    uint32_t corrupt=0xffffffffu;
    bool matchesMarkers(uint32_t start,uint32_t words,const uint16_t* expected,MarkerFailure& failure) override{
        if(!direct)return Bus::matchesMarkers(start,words,expected,failure);
        ++markerSpans;
        const volatile uint16_t* slot=rom.data();
        return compareMarkerWords(start,words,expected,failure,[&](uint32_t w){
            assert(w<rom.size()&&w==markerReads);
            ++markerReads;++spanReads;
            return uint16_t(slot[w]^(w==corrupt?0x8000:0));
        });
    }
    unsigned damageAt=0;
    uint32_t damageWord=0;
    explicit MeterBus(uint32_t cap=16*MiB):FakeBus(cap){
        maker=1;device=0x227e;ext1=0x2221;ext2=0x2201;
        cfiTable(cfi,cap==MaxRom?25:24);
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
// Observe each individual read across unrolled groups, tails and the
// final address in the full GBA ROM window. No post-fault read is allowed.
static void checkSpanTails(){
    for(uint32_t words=1;words<=13;++words){
        const uint32_t base=MaxRom/2-words;
        std::vector<uint16_t> expected(words);
        for(uint32_t i=0;i<words;++i)expected[i]=uint16_t(0x1234u+i);
        for(uint32_t bad=0;bad<=words;++bad){
            uint32_t calls=0;
            auto blank=[&](uint32_t w){
                assert(w==base+calls&&calls<words&&calls<=bad);
                return uint16_t(calls++==bad?0xfffe:0xffff);
            };
            assert(compareRomWords(base,words,nullptr,blank)==(bad==words));
            assert(calls==std::min(words,bad+1));
            calls=0;MarkerFailure f{0,0};
            auto marked=[&](uint32_t w){
                assert(w==base+calls&&calls<words&&calls<=bad);
                auto i=calls++;return uint16_t(expected[i]^(i==bad?0x8000:0));
            };
            assert(compareMarkerWords(base,words,expected.data(),f,marked)==(bad==words));
            assert(calls==std::min(words,bad+1));
            if(bad<words)assert(f.offset==bad&&f.actual==uint16_t(expected[bad]^0x8000));
            else assert(f.offset==0xffffffffu);
        }
    }
    puts("PASS M04-01: 104 span cases per path, exact read order/tails/faults at 32 MiB boundary");
}

static void prepCost(const char* file,unsigned size){
    MeterBus device;device.direct=true;
    auto c=inspect(device,true);
    static MeterBus* active;
    active=&device;
    static uint64_t startReads,prepReads;
    static unsigned eraseStart,prepErases;
    prepErases=0;
    auto observe=[](QuickStage s,QuickState state){
        if(s!=QuickStage::Nor)return;
        if(state==QuickState::Running){
            startReads=active->reads+active->spanReads;eraseStart=active->erasures;
        }else if(state==QuickState::Passed){
            prepReads=active->reads+active->spanReads-startReads;
            prepErases=active->erasures-eraseStart;
        }
    };
    FILE* fp;
    if(file)fp=fopen(file,"rb");
    else{
        std::vector<uint8_t> bytes(size);
        for(unsigned i=0;i<size;++i)bytes[i]=uint8_t(1+i%251);
        header(bytes);memcpy(bytes.data()+512,"SRAM_V113",9);
        fp=romFile(bytes);
    }
    RomInfo rom;
    assert(fp&&quickProgramSramFromFile(device,c,fp,rom,nullptr,observe));
    assert(c.programmed&&rom.bytes==size&&prepErases==128);
    assert(device.erasures==128+(size+Sector-1)/Sector);
    assert(prepReads==16802183&&device.markerSpans==128&&device.markerReads==8*MiB);
    auto rb=compareRom(device,c,fp,rom,nullptr);
    assert(rb.complete&&rb.passed&&rb.checkedBytes==size&&rb.cartCrc==rom.crc);
    fclose(fp);
    printf("prep bytes=%u crc=%08X reads=%llu prepErases=%u allErases=%u writes=%u\n",
           size,rom.crc,(unsigned long long)prepReads,prepErases,device.erasures,device.romWrites);
}

// Exercise the maximum allowed GBA ROM size on a known 32 MiB synthetic
// SRAM configuration. This does not extend any hardware-write whitelist.
static void checkMaxRom(){
    MeterBus device(MaxRom);device.direct=true;
    auto c=inspect(device,true);
    assert(c.cfi.bytes==MaxRom&&c.profileMin==MaxRom&&canTestNor(c));
    std::vector<uint8_t> bytes(MaxRom);
    for(uint32_t i=0;i<MaxRom;++i)bytes[i]=uint8_t(1+i%251);
    header(bytes);memcpy(bytes.data()+512,"SRAM_V113",9);
    FILE* fp=romFile(bytes);RomInfo r;
    assert(quickProgramSramFromFile(device,c,fp,r,nullptr));
    assert(r.bytes==MaxRom&&c.programmed&&c.romLimit==MaxRom&&!c.capacityUncertain);
    auto rb=compareRom(device,c,fp,r,nullptr);
    assert(rb.complete&&rb.passed&&rb.checkedBytes==MaxRom&&rb.cartCrc==r.crc);
    for(uint32_t i=0;i<MaxRom/2;++i)
        assert(device.rom[i]==uint16_t(bytes[2*i]|(uint16_t(bytes[2*i+1])<<8)));
    // One extra byte must be rejected before any cart/SAVE command.
    assert(fseek(fp,0,SEEK_END)==0&&fputc(0x42,fp)!=EOF&&fflush(fp)==0);
    auto writes=device.romWrites,saveWrites=device.saveWrites,erases=device.erasures;
    RomInfo tooLarge;
    assert(!quickProgramSramFromFile(device,c,fp,tooLarge,nullptr)&&!tooLarge.ok);
    assert(device.romWrites==writes&&device.saveWrites==saveWrites&&device.erasures==erases);
    fclose(fp);
    printf("PASS M04-01: 32 MiB SRAM full ROM readback=%u CRC=%08X; 32 MiB+1 rejected before write\n",r.bytes,r.crc);
}

static void checkMarkers(){
    constexpr uint32_t n=Sector/2;
    for(unsigned bad:{0u,1u,n-1,n,n+7,8*MiB-1}){
        MeterBus bus;bus.direct=true;bus.corrupt=bad;
        auto cart=inspect(bus,true);
        assert(!testNorAuto(bus,cart,nullptr));
        assert(cart.capacityUncertain&&!cart.romTest.passed&&cart.romTest.passes==1);
        assert(cart.romTest.firstBad==bad*2+1&&cart.romTest.badBytes==1&&cart.romTest.badBits==1);
        assert(bus.markerReads==bad+1&&bus.markerSpans==bad/n+1);
        assert(bus.erasures==128&&bus.bufferCount==0&&!bus.saveWrites);
    }
    auto never=[](uint32_t){assert(false);return uint16_t(0);};
    uint16_t one=1;MarkerFailure f{0,1};
    assert(!compareMarkerWords(0,0,&one,f,never)&&f.offset==0xffffffffu);
    assert(!compareMarkerWords(0,1,nullptr,f,never));
    assert(!compareMarkerWords(MaxRom/2-1,2,&one,f,never));
    assert(!compareMarkerWords(0xffffffffu,1,&one,f,never));
    assert(!compareMarkerWords(1,0xffffffffu,&one,f,never));
    assert(compareMarkerWords(MaxRom/2-1,1,&one,f,[](uint32_t w){
        assert(w==MaxRom/2-1);return uint16_t(1);
    }));
    puts("PASS PERF-06: 6 first-fault offsets, no reread, bounds, 128 joint checks");
}
// Synthetic increments per operation, intentionally crossing a 32-bit wrap.
// These numbers test accounting only. They are not estimates of DS latency.
struct TimedBus:MeterBus{
    uint32_t now=0xfffffff0u;
    uint32_t clockMs()override{return now;}
    void writeRom(uint32_t w,uint16_t v)override{
        unsigned e=erasures,m=programs;
        MeterBus::writeRom(w,v);
        now+=3*(erasures-e)+(programs-m);
    }
    bool matchesRom(uint32_t start,uint32_t words,const uint8_t* expected)override{
        now+=2;
        return MeterBus::matchesRom(start,words,expected);
    }
    bool matchesMarkers(uint32_t start,uint32_t words,const uint16_t* expected,MarkerFailure& f)override{
        now+=5;
        return MeterBus::matchesMarkers(start,words,expected,f);
    }
};
static void checkNorProgress(){
    static unsigned counts[6],totals[6];
    auto track=[](NorStep step,uint32_t done,uint32_t total){
        auto i=unsigned(step);assert(i<6);
        if(step==NorStep::Mapping){assert(!done&&!total);++counts[i];return;}
        if(!done)totals[i]=total;
        assert(total==totals[i]&&done==counts[i]&&done<=total);
        ++counts[i];
    };
    FakeBus mirror(4*MiB);
    auto c=inspect(mirror,true);
    assert(testNorAuto(mirror,c,nullptr,nullptr,nullptr,track));
    assert(counts[0]==65&&counts[2]==33&&counts[4]==1&&counts[5]==65);
    assert(!counts[1]&&!counts[3]&&c.romLimit==4*MiB);
    std::fill_n(counts,6,0);
    FakeBus legacy;
    auto d=inspect(legacy,true);
    assert(testNor(legacy,d,false,nullptr,nullptr,true,nullptr,track));
    assert(counts[1]==65&&counts[3]==65&&counts[4]==2);
    assert(!counts[0]&&!counts[2]&&!counts[5]);
    std::fill_n(counts,6,0);
    FakeBus failed;failed.eraseStuckWord=7;
    auto e=inspect(failed,true);
    assert(!testNorAuto(failed,e,nullptr,nullptr,nullptr,track));
    assert(counts[0]==1&&!counts[2]&&!counts[4]&&!counts[5]);
    puts("PASS UI-331: mirror 64/32/64, legacy 64/64, failed first sector not counted");
}
static void checkPrepClock(){
    static TimedBus* active;
    static WriteStop token;
    static unsigned cancelAt;
    auto callback=[](const char*,uint32_t done,uint32_t){
        active->now+=7;
        if(done==cancelAt)token.requested=true;
    };
    for(bool exact:{false,true})for(unsigned cutoff:{0u,1u,129u,257u}){
        if(!exact&&cutoff==257)continue;
        TimedBus device;active=&device;token={};cancelAt=cutoff;
        auto c=inspect(device,true);
        c.timing.active=true;
        const auto before=device.now;
        const bool ok=exact?testNorAuto(device,c,callback,&c.timing,&token):
                            testNor(device,c,false,callback,&c.timing,true,&token);
        const auto& p=c.timing.prep;
        assert(ok==!cutoff&&token.stopped==bool(cutoff));
        assert(p.total()==device.now-before&&p.verifiedErases==device.erasures);
        assert(p.eraseMs==3*device.erasures&&p.blankMs==2*device.erasures);
        assert(p.markMs==device.programs&&p.markMs>0);
        assert(p.otherMs==7*(cutoff?cutoff:exact?384:256));
        assert(p.verifyMs==(!exact?0:!cutoff?640:cutoff==257?5:0));
        auto report=formatReport(c,nullptr);
        assert(report.find(cutoff?"NOR_PREP_status=cancelled\n":"NOR_PREP_status=complete\n")!=std::string::npos);
        assert(report.find("NOR_PREP_total_ms="+std::to_string(p.total())+"\n")!=std::string::npos);
        if(cutoff)assert(c.capacityUncertain&&!c.romTest.passed);
        c.idValid=false;
        assert(!testNorAuto(device,c,nullptr,&c.timing));
        assert(formatReport(c,nullptr).find("NOR_PREP_")==std::string::npos);
    }
    TimedBus device;device.eraseStuckWord=7;
    auto c=inspect(device,true);c.timing.active=true;
    assert(!testNorAuto(device,c,nullptr,&c.timing));
    const auto& p=c.timing.prep;
    assert(p.total()==5&&p.eraseMs==3&&p.blankMs==2&&!p.verifiedErases);
    assert(formatReport(c,nullptr).find("NOR_PREP_status=failed\n")!=std::string::npos);
    puts("PASS PERF-07: both NOR paths, partial timing on B and blank failure, wrap, no stale TXT");
}
int main(int argc,char** argv){
    checkNorProgress();
    checkPrepClock();
    checkSpanTails();
    checkMaxRom();
    assert(argc==1||argc==3);
    prepCost(argc==3?argv[1]:nullptr,56584);
    prepCost(argc==3?argv[2]:nullptr,8*MiB);
    checkMarkers();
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
            // 128 sectors x 2 layouts x 17 sites x double reads before
            // and after the ID/CFI check on this 16 MiB fixture.
            constexpr uint64_t admissionReads=128*2*17*2*2+2006;
            assert(referenceReads==885812+admissionReads&&bus.spanReads==10*Sector/2&&bus.spans==10);
            printf("PERF-03: %llu reads including admission, %llu scalar dispatches + %u spans\n",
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
