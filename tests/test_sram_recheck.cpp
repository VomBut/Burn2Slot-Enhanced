// SPDX-License-Identifier: GPL-3.0-or-later
// Model-only adaptive SRAM fault and cancellation boundaries.
#include "diagnostics.h"
#include "flasher.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <cassert>
#include <algorithm>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"
enum class Scenario {Clean,Transient,CancelStart,StuckRecheck,ShrinkRecheck,CancelQuickEnd,CancelFullEnd,CancelRecheckEnd,ErrorAndCancel};
static constexpr uint32_t addr=0x1234;
static FakeBus* bus;
static WriteStop* ticket;
static Scenario scenario;
static bool rechecking;
static unsigned atBoundary, fullStarts, recheckStarts;
static void progress(const char* phase,uint32_t done,uint32_t total){
    if(!strcmp(phase,"SAVE FULL")&&done==0)++fullStarts;
    if(!strcmp(phase,"SAVE RECHECK")&&done==0){
        ++recheckStarts;rechecking=true;atBoundary=bus->saveWrites;
        if(scenario==Scenario::CancelStart)ticket->requested=true;
        if(scenario==Scenario::StuckRecheck||scenario==Scenario::ErrorAndCancel)bus->badSaveAddr=addr;
        if(scenario==Scenario::ShrinkRecheck)bus->save.resize(16*KiB);
    }
    if(!strcmp(phase,"SAVE")&&done==total&&scenario==Scenario::CancelFullEnd){
        atBoundary=bus->saveWrites;ticket->requested=true;
    }
    if(!strcmp(phase,"SAVE QUICK")&&done==total&&
        ((!rechecking&&scenario==Scenario::CancelQuickEnd)||
        (rechecking&&(scenario==Scenario::CancelRecheckEnd||scenario==Scenario::ErrorAndCancel)))){
        atBoundary=bus->saveWrites;ticket->requested=true;
    }
}
static void reset(FakeBus& b,WriteStop& stop,Scenario s){
    bus=&b;ticket=&stop;scenario=s;rechecking=false;atBoundary=fullStarts=recheckStarts=0;
    if(s!=Scenario::Clean&&s!=Scenario::CancelQuickEnd)b.transientSaveAddr=addr;
}
static bool has(const std::string& report,const char* field){
    return report.find(std::string(field)+"\n")!=std::string::npos;
}
int main(){
    unsigned cases=0,bugs=0;
    auto check=[&](const char* label,bool ok){printf("%s: %s\n",label,ok?"PASS":"BUG");++cases;if(!ok)++bugs;};
    for(auto kind:{Scenario::Clean,Scenario::Transient}){
        FakeBus b;WriteStop stop;MemoryTest t;SaveTrace trace;reset(b,stop,kind);
        auto s=testSramAdaptive(b,t,trace,progress,&stop);
        bool quick=kind==Scenario::Clean;
        check(quick?"clean two passes":"transient -> full + repeat",
            s.tested&&s.bytes==32*KiB&&t.passed&&t.passes==(quick?2u:6u)&&
            trace.fullAttempted==!quick&&trace.repeatPassed==!quick&&
            trace.quickBadBytes==(quick?0u:1u)&&trace.quickFirstBad==(quick?0xffffffffu:addr)&&
            fullStarts==unsigned(!quick)&&recheckStarts==unsigned(!quick)&&!b.romWrites&&!b.erasures);
    }
    const struct {Scenario kind;const char* label;const char* reason;bool cancel;bool mismatch;bool recheck;} faults[]={
        {Scenario::CancelStart,"cancel at recheck entry","SAVE cancelled",true,false,true},
        {Scenario::StuckRecheck,"persistent bit at recheck","SRAM/FRAM mismatches",false,true,true},
        {Scenario::ShrinkRecheck,"capacity 32 -> 16 KiB at recheck","SRAM capacity changed; stop",false,false,true},
        {Scenario::CancelQuickEnd,"cancel at quick completion","SAVE cancelled",true,false,false},
        {Scenario::CancelFullEnd,"cancel at full completion","SAVE cancelled",true,false,false},
        {Scenario::CancelRecheckEnd,"cancel at recheck completion","SAVE cancelled",true,false,true},
        {Scenario::ErrorAndCancel,"mismatch + cancel at recheck completion","SRAM/FRAM mismatches",true,true,true}
    };
    for(auto f:faults){
        FakeBus b;auto c=inspect(b,true);c.romTest.attempted=c.romTest.passed=true;c.romTest.bytes=c.romLimit;
        assert(canTestNor(c)&&!c.capacityUncertain);
        std::vector<uint8_t> data(32768,0xff);header(data);memcpy(data.data()+512,"SRAM_V113",9);
        FILE* fp=romFile(data);RomInfo r;WriteStop stop;reset(b,stop,f.kind);
        auto romBefore=b.rom;auto nw=b.romWrites,ne=b.erasures,np=b.programs;
        bool ok=quickProgramSramFromFile(b,c,fp,r,progress,nullptr,nullptr,&stop);fclose(fp);
        auto txt=formatReport(c,&r);
        printf("%s: returned=%d tested=%d passed=%d stop=%d reason=%s quickFirst=%08X first=%08X mode=%s full=%u repeat=%u SAVE writes=%u boundary=%u NOR=%u/%u/%u\n",
            f.label,ok,c.save.tested,c.saveTest.passed,stop.stopped,c.saveTest.reason,c.saveTrace.quickFirstBad,
            c.saveTest.firstBad,c.saveTrace.mode,fullStarts,recheckStarts,b.saveWrites,atBoundary,b.romWrites-nw,b.erasures-ne,b.programs-np);
        bool initial=f.kind==Scenario::CancelQuickEnd;
        bool boundary=f.kind==Scenario::CancelStart||f.kind==Scenario::CancelQuickEnd||f.kind==Scenario::CancelFullEnd||f.kind==Scenario::CancelRecheckEnd||f.kind==Scenario::ErrorAndCancel;
        bool passes=!ok&&!c.programmed&&!c.save.tested&&!c.saveTest.passed&&!canProgram(c,r)&&
            stop.stopped==f.cancel&&(!f.cancel||stop.requested)&&!strcmp(c.saveTest.reason,f.reason)&&
            (c.saveTest.firstBad==(f.mismatch?addr:0xffffffffu))&&
            c.saveTrace.quickFirstBad==(initial?0xffffffffu:addr)&&c.saveTrace.fullAttempted==!initial&&
            !c.saveTrace.repeatPassed&&fullStarts==unsigned(!initial)&&recheckStarts==unsigned(f.recheck)&&
            b.romWrites==nw&&b.erasures==ne&&b.programs==np&&b.rom==romBefore&&
            (!boundary||b.saveWrites==atBoundary)&&has(txt,"SAVE_test_passed=0")&&
            has(txt,(std::string("SAVE_test_reason=")+f.reason).c_str())&&has(txt,"SAVE_repeat_passed=0")&&
            has(txt,f.mismatch?"SAVE_test_first_bad=00001234":"SAVE_test_first_bad=FFFFFFFF")&&
            has(txt,initial?"SAVE_quick_first_bad=FFFFFFFF":"SAVE_quick_first_bad=00001234")&&
            (!f.recheck||has(txt,"SAVE_mode=extended + recheck failed"));
        if(f.kind==Scenario::ShrinkRecheck)passes=passes&&c.saveTest.bytes==16*KiB&&c.saveTest.passes==0&&b.saveWrites-atBoundary<=192;
        check(f.label,passes);
        // A new explicit diagnostic starts without sticky failure/old traces.
        b.badSaveAddr=b.transientSaveAddr=0xffffffffu;b.save.resize(32*KiB);
        stop={};reset(b,stop,Scenario::Clean);MemoryTest t;SaveTrace trace;
        auto retry=testSramAdaptive(b,t,trace,progress,&stop);
        check("clean explicit retry",retry.tested&&t.passed&&retry.bytes==32*KiB&&!trace.fullAttempted&&!trace.repeatPassed&&!trace.quickBadBytes&&b.rom==romBefore);
    }
    printf("M06-02a: %u cases, %u unexpected\n",cases,bugs);return bugs?1:0;
}
