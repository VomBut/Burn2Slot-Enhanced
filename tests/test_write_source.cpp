// SPDX-License-Identifier: GPL-3.0-or-later
// QA-04: deterministic host-only source faults in actual manual/quick write.
#include "flasher.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
constexpr uint32_t Sector=128*KiB;
enum class Fault { Good, AppendWriteStart, AppendWriteMiddle, AppendWriteEnd,
    AppendVerifyStart, AppendVerifyEnd, ShortWrite, ShortVerify,
    ExactWriteError, ExactVerifyError, WriteEofError, VerifyEofError,
    ChangeVerify, AppendVerifyEndCancel };
enum class Phase { Other, Write, Verify };
struct Source {
    std::vector<uint8_t> data;
    off64_t pos=0;
    Fault fault=Fault::Good;
    Phase phase=Phase::Other;
    unsigned eofFaults=0,exactFaults=0;
    bool changed=false;
    FILE* file=nullptr;
};
struct TestBus:FakeBus {
    TestBus():FakeBus(16*MiB) {
        maker=1;device=0x227e;ext1=0x2221;ext2=0x2201;
        cfiTable(cfi,24);
    }
};
static Source* current=nullptr;
static TestBus* activeBus=nullptr;
static WriteStop* activeStop=nullptr;
static unsigned baseErases=0,baseRomWrites=0,baseSaveWrites=0,initStages=0;
static bool beganWrite=false;
static unsigned checks=0,failed=0;
static bool isWrite(Phase p){return p==Phase::Write;}
static ssize_t readCookie(void* ptr,char* dst,size_t count){
    auto& s=*static_cast<Source*>(ptr);
    if(s.pos>=off64_t(s.data.size())){
        if((s.fault==Fault::WriteEofError&&isWrite(s.phase))||
           (s.fault==Fault::VerifyEofError&&s.phase==Phase::Verify)){
            ++s.eofFaults;errno=EIO;return -1;
        }
        return 0;
    }
    size_t n=std::min(count,s.data.size()-size_t(s.pos));
    memcpy(dst,s.data.data()+s.pos,n);s.pos+=n;return n;
}
static int seekCookie(void* ptr,off64_t* offset,int whence){
    auto& s=*static_cast<Source*>(ptr);
    const auto dest=(whence==SEEK_END?off64_t(s.data.size()):whence==SEEK_CUR?s.pos:0)+*offset;
    if(dest<0){errno=EINVAL;return -1;}
    s.pos=dest;*offset=dest;return 0;
}
static FILE* open(Source& s){
    cookie_io_functions_t io{};io.read=readCookie;io.seek=seekCookie;
    s.file=fopencookie(&s,"r",io);
    assert(s.file&&setvbuf(s.file,nullptr,_IONBF,0)==0);
    return s.file;
}
static void progress(const char* label,uint32_t done,uint32_t total){
    auto& s=*current;
    if(!strcmp(label,"WRITE")){
        s.phase=Phase::Write;
        if(!beganWrite){
            beganWrite=true;baseErases=activeBus->erasures;
            baseRomWrites=activeBus->romWrites;baseSaveWrites=activeBus->saveWrites;
        }
    }else if(!strcmp(label,"VERIFY"))s.phase=Phase::Verify;
    else return;
    if(s.changed)return;
    const bool w=isWrite(s.phase), v=s.phase==Phase::Verify;
    if((s.fault==Fault::AppendWriteStart&&w&&!done)||
       (s.fault==Fault::AppendWriteMiddle&&w&&done==Sector)||
       (s.fault==Fault::AppendWriteEnd&&w&&done==total)||
       (s.fault==Fault::AppendVerifyStart&&v&&!done)||
       ((s.fault==Fault::AppendVerifyEnd||s.fault==Fault::AppendVerifyEndCancel)&&v&&done==total)){
        s.data.push_back(0x3b);s.changed=true;
        if(s.fault==Fault::AppendVerifyEndCancel)activeStop->requested=true;
    }else if((s.fault==Fault::ShortWrite&&w&&!done)||(s.fault==Fault::ShortVerify&&v&&!done)){
        s.data.resize(Sector);s.changed=true;
    }else if(s.fault==Fault::ChangeVerify&&v&&!done){
        s.data.back()^=1;s.changed=true;
    }
}
static void observe(QuickStage stage,QuickState state){
    if(stage==QuickStage::Init&&state==QuickState::Running)++initStages;
}
struct Case{Fault fault;const char* name;const char* reason;unsigned erases;};
static const Case cases[]={
    {Fault::Good,"unchanged",nullptr,2},
    {Fault::AppendWriteStart,"append before first write","source length changed or read error during write",1},
    {Fault::AppendWriteMiddle,"append between sectors","source length changed or read error during write",1},
    {Fault::AppendWriteEnd,"append after last write","source length changed or read error during verify",2},
    {Fault::AppendVerifyStart,"append before verify","source length changed or read error during verify",2},
    {Fault::AppendVerifyEnd,"append at final verify callback","source length changed or read error during verify",2},
    {Fault::ShortWrite,"truncate in write","SD read failed",1},
    {Fault::ShortVerify,"truncate in verify","verify SD failed",2},
    {Fault::ExactWriteError,"exact read with ferror in write","SD read failed",0},
    {Fault::ExactVerifyError,"exact read with ferror in verify","verify SD failed",2},
    {Fault::WriteEofError,"write EOF I/O error","source length changed or read error during write",1},
    {Fault::VerifyEofError,"verify EOF I/O error","source length changed or read error during verify",2},
    {Fault::ChangeVerify,"same-size source mutation","final ROM verify mismatch",2},
    {Fault::AppendVerifyEndCancel,"final extra byte + B","source length changed or read error during verify",2}
};
static void checkCase(const Case& item,TestBus& bus,Cart& cart,bool quick,bool buffered,const std::vector<uint8_t>& bytes){
    Source s{bytes};s.fault=item.fault;
    auto* f=open(s);
    auto parsed=analyzeRom(f);assert(parsed.ok&&parsed.save.type==SaveType::Sram);
    current=&s;activeBus=&bus;
    WriteStop stop;activeStop=&stop;beganWrite=false;initStages=baseErases=baseRomWrites=baseSaveWrites=0;
    const char* reason=nullptr;
    const auto oldSave=bus.saveWrites;
    bool ok=quick?quickProgramSramFromFile(bus,cart,f,parsed,progress,observe,nullptr,&stop):
        programRom(bus,cart,f,parsed,progress,reason,buffered,nullptr,nullptr,nullptr,&stop);
    if(quick)reason=cart.operation.c_str();
    assert(beganWrite);
    const bool expected=item.fault==Fault::Good;
    bool pass=ok==expected&&reason!=nullptr&&bus.erasures-baseErases==item.erases;
    if(!expected)pass=pass&&strcmp(reason,item.reason)==0&&!stop.stopped;
    if(quick){
        pass=pass&&cart.programmed==expected&&initStages==unsigned(expected);
        if(expected)pass=pass&&bus.saveWrites>baseSaveWrites;
        else pass=pass&&!cart.romTest.passed&&bus.saveWrites==baseSaveWrites;
    }else pass=pass&&bus.saveWrites==oldSave;
    if(item.fault==Fault::ExactWriteError)pass=pass&&bus.romWrites==baseRomWrites;
    if(item.fault==Fault::ExactWriteError||item.fault==Fault::ExactVerifyError)pass=pass&&s.exactFaults>0;
    if(item.fault==Fault::WriteEofError||item.fault==Fault::VerifyEofError)pass=pass&&s.eofFaults>0;
    if(item.fault==Fault::AppendVerifyEndCancel)pass=pass&&stop.requested&&!stop.stopped;
    ++checks;
    if(!pass){++failed;fprintf(stderr,"FAIL QA-04 %s/%s: ok=%d reason=%s erases=%u init=%u exact=%u eof=%u stop=%d\n",
        quick?"quick":buffered?"buffer":"word",item.name,ok,reason,bus.erasures-baseErases,initStages,s.exactFaults,s.eofFaults,stop.stopped);}
    fclose(f);current=nullptr;activeBus=nullptr;activeStop=nullptr;
}
} // namespace

// Model the stream's sticky error indicator raised despite an exact fread.
// The cookie supplies actual bytes; only ferror is injected, and only in
// the selected post-preflight phase. No fabricated device-side success.
extern "C" int __real_ferror(FILE*);
extern "C" int __wrap_ferror(FILE* f){
    if(current&&f==current->file&&
       ((current->fault==Fault::ExactWriteError&&current->phase==Phase::Write)||
        (current->fault==Fault::ExactVerifyError&&current->phase==Phase::Verify))){
        ++current->exactFaults;return 1;
    }
    return __real_ferror(f);
}

int main(){
    std::vector<uint8_t> bytes(Sector+8193);
    for(unsigned i=0;i<bytes.size();++i)bytes[i]=uint8_t(1+i%251);
    header(bytes);memcpy(bytes.data()+512,"SRAM_V113",9);
    TestBus baseline;
    auto known=inspect(baseline,true);
    assert(canTestNor(known)&&canBuffer(known)&&testNorAuto(baseline,known,nullptr));
    known.save=testSramAdaptive(baseline,known.saveTest,known.saveTrace);
    assert(known.romTest.passed&&known.saveTest.passed);
    auto* controlFile=romFile(bytes);assert(canProgram(known,analyzeRom(controlFile)));fclose(controlFile);
    for(bool buffered:{false,true})for(const auto& item:cases){
        TestBus bus=baseline;Cart cart=known;
        checkCase(item,bus,cart,false,buffered,bytes);
    }
    // Verify the actual quick pipeline does not start clearSave after a
    // rejected ROM source. Its earlier, approved SAVE test is not undone.
    for(unsigned index:{0u,1u,5u,8u,9u,10u,11u,13u}){
        TestBus bus;auto cart=inspect(bus,true);
        checkCase(cases[index],bus,cart,true,true,bytes);
    }
    printf("QA-04 write source matrix: %u cases; %u unexpected results\n",checks,failed);
    return failed?1:0;
}
