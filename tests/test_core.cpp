// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "flasher.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>
#include <unistd.h>
using namespace b2se;
static unsigned checks=0;
#define CHECK(x) do { ++checks; if(!(x)){std::cerr<<"FAIL "<<__LINE__<<": "<<#x<<"\n";std::abort();} }while(0)
#include "fake_bus.h"
struct EepromBus:FakeBus{
    std::vector<uint8_t> ee;unsigned address=0;bool waiting=false,alias=false;
    EepromBus(unsigned size):ee(size,0xff){}
    bool eepromWriteBits(const uint16_t* bits,size_t n)override{
        unsigned width=ee.size()==512?6:14;
        if(!bits[0]||bits[n-1]||n!=(bits[1]?width+3:width+67))return false;
        unsigned block=0;for(unsigned i=0;i<width;++i)block=(block<<1)|bits[2+i];
        if(block>=ee.size()/8)return false;
        address=(alias?block%64:block)*8;
        if(!bits[1])for(unsigned i=0;i<8;++i){uint8_t v=0;for(unsigned j=0;j<8;++j)v=(v<<1)|bits[2+width+i*8+j];ee[address+i]=v;}
        return true;
    }
    bool eepromReadBits(uint16_t* bits,size_t n)override{
        if(n!=68)return false;
        std::fill(bits,bits+4,0);
        for(unsigned i=0;i<64;++i)bits[4+i]=(ee[address+i/8]>>(7-i%8))&1;
        return true;
    }
    bool eepromReady()override{return !waiting;}
};
static unsigned progressCalls=0; static uint32_t progressLast=0,progressTotal=0;
static void checkReadProgress(const char* phase,uint32_t done,uint32_t total){
    CHECK(!strcmp(phase,"READ ROM")&&done<=total);
    if(!progressCalls){CHECK(done==0);progressTotal=total;}
    else CHECK(done>=progressLast&&total==progressTotal);
    progressLast=done;++progressCalls;
}
static std::string testpath(const char* name){return std::string("/tmp/b2se-test-")+std::to_string(getpid())+"-"+name;}
static QuickDashboard observed;
static unsigned initialReads=0,rechecks=0;
static void countReads(const char* phase,uint32_t done,uint32_t){
    if(done==0){if(!strcmp(phase,"READ ROM"))++initialReads;else if(!strcmp(phase,"CHECK ROM"))++rechecks;}
}
static FakeBus* corruptOnVerify=nullptr;
static void observeQuick(QuickStage stage,QuickState state){
    auto& line=observed.lines[unsigned(stage)];
    if(state==QuickState::Running)CHECK(line.state==QuickState::Pending);
    if(state==QuickState::Passed)CHECK(line.state==QuickState::Running);
    CHECK(observed.mark(stage,state));
    if(stage==QuickStage::Verify&&state==QuickState::Running&&corruptOnVerify)
        corruptOnVerify->rom[0]^=1;
}
static void expectQuick(QuickStage stage,QuickState state){
    CHECK(observed.lines[unsigned(stage)].state==state);
}
int main(){
    CHECK(!clockSampleOk(0)&&!clockSampleOk(19)&&clockSampleOk(20)&&clockSampleOk(66)&&!clockSampleOk(501));
    CHECK((crc32Update(0xffffffffu,(const uint8_t*)"123456789",9)^0xffffffffu)==0xcbf43926u);
    uint8_t q[80];cfiTable(q);Cfi c=parseCfi(q,sizeof(q));CHECK(c.valid&&c.bytes==8*MiB&&c.commandSet==2&&c.regions[0].bytes==128*KiB);
    q[0x27]=32;CHECK(!parseCfi(q,sizeof(q)).valid);cfiTable(q);q[0x2d]=1;CHECK(!parseCfi(q,sizeof(q)).valid);cfiTable(q);q[0x2c]=9;CHECK(!parseCfi(q,sizeof(q)).valid);CHECK(!parseCfi(q,4).valid);
    for(unsigned m:{0u,1u,2u,3u,6u})for(unsigned v:{0u,0xaaaau,0x1234u,0xdeadu,0xffffu})CHECK(decode(encode(v,m),m)==v);
    FakeBus b;auto orig=b.rom;auto save=b.save;
    Cart passive=inspect(b,false);CHECK(!passive.commanded&&!passive.romLimit&&b.romWrites==0&&b.saveWrites==0);
    Cart cart=inspect(b,true);CHECK(cart.cfi.valid&&cart.idValid&&cart.restored&&cart.romLimit==8*MiB&&!cart.capacityUncertain);
    CHECK(b.rom==orig&&b.save==save&&b.erasures==0&&b.programs==0&&b.saveWrites==0);
    FakeBus unknown;unknown.acceptID=false;unknown.acceptCfi=false;Cart u=inspect(unknown,true);CHECK(!u.cfi.valid&&!u.idValid&&!u.romLimit&&u.restored&&unknown.erasures==0);
    auto makeProfiles=[](const char* text,ExternalProfiles& out){FILE* f=tmpfile();CHECK(f);fputs(text,f);rewind(f);bool ok=loadProfiles(f,out);fclose(f);return ok;};
    ExternalProfiles extra;
    CHECK(makeProfiles("# only standard AMD direct\nAMD_LINEAR_V1 TEST_8M 8 128 1234 5678 0000 0000\n",extra)&&extra.size()==1);
    FakeBus newChip;newChip.maker=0x1234;newChip.device=0x5678;
    Cart noProfile=inspect(newChip,true);CHECK(!noProfile.idValid&&!canTestNor(noProfile));
    Cart custom=inspect(newChip,true,&extra);CHECK(custom.externalProfile&&custom.idValid&&canTestNor(custom)&&!canBuffer(custom));
    CHECK(newChip.erasures==0&&newChip.programs==0);
    auto mismatch=extra;mismatch[0].sectorBytes=64*KiB;
    auto conflictProfile=inspect(newChip,true,&mismatch);CHECK(conflictProfile.externalProfile&&!canTestNor(conflictProfile));
    mismatch=extra;mismatch[0].id[3]=1;CHECK(!inspect(newChip,true,&mismatch).idValid);
    CHECK(!makeProfiles("AMD_LINEAR_V1 a 8 128 1234 5678 0000 0000\nAMD_LINEAR_V1 b 8 128 1234 5678 0000 0000\n",extra)&&extra.empty());
    CHECK(!makeProfiles("AMD_LINEAR_V1 a 31 128 1234 5678 0000 0000\n",extra));
    CHECK(!makeProfiles("AMD_LINEAR_V1 a 8 128 1234 5678 0000 0000 extra\n",extra));
    CHECK(!makeProfiles("AMD_LINEAR_V1 a 8 128 1234 5678 0000 FFFF0\n",extra));
    CHECK(!makeProfiles("AMD_LINEAR_V1 a 8 128 1234 5678 0000 -001\n",extra));
    CHECK(makeProfiles("AMD_LINEAR_V1 override 8 128 00C2 22FC 0000 0000\n",extra));
    CHECK(!inspect(b,true,&extra).externalProfile);
    FakeBus broken;broken.failReset=true;Cart fail=inspect(broken,true);CHECK(!fail.restored);
    FakeBus ambiguous;ambiguous.maker=0x89;ambiguous.device=0x227e; // same IDs in multiple FlashGBX profiles (16 or 32)
    // Simulated 8 MiB CFI vs 16/32 MiB profile => never treated as confirmed.
    Cart a=inspect(ambiguous,true);CHECK(a.capacityUncertain);
    MemoryTest mt;
    for(unsigned n:{2u,4u,8u,16u,32u,64u}){
        FakeBus sr(8*MiB,n*KiB);
        SaveInfo info=testSram(sr,mt);CHECK(info.tested&&info.type==SaveType::Sram&&info.bytes==n*KiB&&mt.passes==6&&mt.passed);
        CHECK(mt.mirror==(n==64?0:n*KiB)&&clearSave(sr,info)&&std::all_of(sr.save.begin(),sr.save.end(),[](auto v){return v==255;}));
    }
    SaveTrace st;
    for(unsigned n:{2u,4u,8u,16u,32u,64u}){
        FakeBus sr(8*MiB,n*KiB);auto res=testSramAdaptive(sr,mt,st);
        CHECK(res.tested&&res.bytes==n*KiB&&mt.passes==2&&mt.passed&&!st.fullAttempted);
        CHECK(sr.saveWrites<3*n*KiB);
    }
    FakeBus quickStuck;quickStuck.badSaveAddr=1234;
    CHECK(!testSramAdaptive(quickStuck,mt,st).tested&&st.fullAttempted&&st.quickBadBytes&&mt.badBytes);
    FakeBus transient;transient.transientSaveAddr=1234;
    CHECK(testSramAdaptive(transient,mt,st).tested&&st.fullAttempted&&st.repeatPassed&&st.quickBadBytes&&mt.passes==6);
    FakeBus noSave(8*MiB,0);
    CHECK(!testSramAdaptive(noSave,mt,st).tested&&!st.fullAttempted&&mt.bytes==0);
    FakeBus absent(8*MiB,0);CHECK(!testSram(absent,mt).tested&&!mt.passed);
    FakeBus automatic;CHECK(testSaveAuto(automatic,mt).type==SaveType::Sram);
    FakeBus stuck;stuck.badSaveAddr=1234;CHECK(!testSram(stuck,mt).tested&&mt.badBits&&mt.firstBad==1234);
    FakeBus flash(8*MiB,128*KiB);flash.flashSave=true;
    auto fs=testFlashSave(flash,mt);CHECK(fs.tested&&fs.type==SaveType::Flash128K&&fs.bytes==128*KiB&&fs.rawId==0xc209&&mt.passes==7);
    CHECK(clearSave(flash,fs)&&flash.bankNo==0);
    CHECK(testSaveAuto(flash,mt).type==SaveType::Flash128K);
    flash.aliasBanks=true;CHECK(!testFlashSave(flash,mt).tested&&(mt.badBits||mt.firstBad!=0xffffffffu));
    flash.saveID=0xffff;CHECK(!testFlashSave(flash,mt).tested);
    FakeBus flash64(8*MiB,64*KiB);flash64.flashSave=true;flash64.saveID=0xbfd4;
    CHECK(testFlashSave(flash64,mt).tested&&mt.passes==6);
    for(unsigned size:{512u,8192u}){EepromBus e(size);auto es=testEeprom(e,size,mt);CHECK(es.tested&&es.bytes==size&&mt.passes==6);CHECK(clearSave(e,es));}
    // Pre-latched B must not start a serial operation. Invalid sizes
    // remain rejected rather than choosing another address width.
    for(unsigned size:{512u,8192u}){
        EepromBus e(size);std::fill(e.ee.begin(),e.ee.end(),0x42);
        auto before=e.ee;WriteStop stop;stop.requested=true;
        auto cancelled=clearEepromChecked(e,size,nullptr,&stop);
        CHECK(cancelled.attempted&&cancelled.cancelled&&!cancelled.failed()&&!cancelled.passed&&
              cancelled.stopRequested&&stop.stopped&&!cancelled.writtenBytes&&!cancelled.verifiedBytes&&e.ee==before);
        auto invalid=clearEepromChecked(e,1024,nullptr,nullptr);
        CHECK(invalid.failed()&&!invalid.passed&&!invalid.cancelled&&!invalid.writtenBytes&&!invalid.verifiedBytes&&e.ee==before);
    }
    EepromBus ee(8192);ee.alias=true;CHECK(!testEeprom(ee,8192,mt).tested&&mt.badBytes);
    EepromBus et(512);et.waiting=true;CHECK(!testEeprom(et,512,mt).tested&&mt.firstBad==0);
    CHECK(!testEeprom(b,512,mt).tested);
    CHECK(testNor(b,cart,false,nullptr)&&cart.romTest.passed&&!cart.fullRomTest&&cart.romLimit==8*MiB&&cart.romTest.passes==2);
    FakeBus mirrored(4*MiB);Cart mc=inspect(mirrored,true);CHECK(mc.capacityUncertain&&mc.mirrorHint==4*MiB);
    CHECK(testNor(mirrored,mc,true,nullptr)&&mc.romLimit==4*MiB&&mc.fullRomTest&&mc.romTest.passes==8);
    FakeBus conflict(16*MiB);cfiTable(conflict.cfi,24);conflict.maker=1;conflict.device=0x227e;
    Cart cc=inspect(conflict,true);CHECK(cc.idValid&&cc.special&&cc.cfi.bytes==16*MiB&&cc.profileMin==32*MiB&&cc.capacityUncertain);
    CHECK(testNor(conflict,cc,false,nullptr)&&cc.romLimit==16*MiB&&cc.romTest.mirror==16*MiB&&!cc.capacityUncertain);
    CHECK(!testNor(unknown,u,false,nullptr)&&unknown.erasures==0);
    FakeBus failed;failed.failProgram=true;Cart fc=inspect(failed,true);CHECK(!testNor(failed,fc,false,nullptr)&&!fc.romTest.passed);
    // Synthetic ROM; no copyrighted game bytes. Marker crosses chunk boundary.
    std::vector<uint8_t> data(32769,0xff);header(data);memcpy(data.data()+16380,"SRAM_V113",9);
    FILE* f=romFile(data);RomInfo r=analyzeRom(f,checkReadProgress);CHECK(progressCalls==4&&progressLast==data.size());CHECK(r.ok&&r.headerOk&&r.bytes==data.size()&&r.save.type==SaveType::Sram&&r.save.bytes==32*KiB);
    CHECK(compatibility(cart,r)==Fit::Unknown);
    cart.save=testSram(b,cart.saveTest);CHECK(compatibility(cart,r)==Fit::Compatible&&canProgram(cart,r));
    auto huge=r;huge.bytes=16*MiB;CHECK(compatibility(cart,huge)==Fit::TooLarge&&!canProgram(cart,huge));
    auto flashR=r;flashR.save.type=SaveType::Flash64K;flashR.save.bytes=64*KiB;CHECK(compatibility(cart,flashR)==Fit::SaveTooSmall);
    flashR.save.bytes=32*KiB;CHECK(compatibility(cart,flashR)==Fit::NeedsPatch);
    auto uncertain=cart;uncertain.capacityUncertain=true;CHECK(!canProgram(uncertain,r));
    auto rtc=r;rtc.rtcHint=true;CHECK(!canProgram(cart,rtc));
    for(unsigned i=0;i<4;++i){
        auto path=testpath(("B38_000"+std::to_string(i)+".TXT").c_str());unlink(path.c_str());
        const char* stage=nullptr;int error=-1;
        CHECK(saveReport(path.c_str(),cart,&r,&stage,&error));CHECK(!strcmp(stage,"verified")&&error==0);
        CHECK(!saveReport(path.c_str(),cart,&r,&stage,&error)&&error==EEXIST);
        CHECK(access((path.substr(0,path.size()-4)+".TMP").c_str(),F_OK)!=0);
        FILE* rpt=fopen(path.c_str(),"rb");CHECK(rpt);
        auto expected=formatReport(cart,&r);std::string actual(expected.size(),0);
        CHECK(fread(actual.data(),1,actual.size(),rpt)==actual.size()&&actual==expected&&fgetc(rpt)==EOF);
        CHECK(actual.find("REPORT_END\n")!=std::string::npos);fclose(rpt);unlink(path.c_str());
    }
    CHECK(!saveReport("/no-such-b2se-dir/report.txt",cart,&r));
    auto name=testpath("B31_0001.TXT"),tmp=testpath("B31_0001.TMP");
    FILE* old=fopen(tmp.c_str(),"wb");CHECK(old);fputs("stale",old);fclose(old);
    const char* sdStage=nullptr;int sdErr=0;
    CHECK(!saveReport(name.c_str(),cart,&r,&sdStage,&sdErr)&&sdErr==EEXIST&&access(name.c_str(),F_OK)!=0);
    old=fopen(tmp.c_str(),"rb");CHECK(old&&fgetc(old)=='s');fclose(old);unlink(tmp.c_str());
    std::vector<uint8_t> large(8*MiB,0xff);header(large);memcpy(large.data()+7*MiB,"SRAM_V113",9);
    FILE* stress=romFile(large);progressCalls=progressLast=progressTotal=0;
    auto lr=analyzeRom(stress,checkReadProgress);CHECK(lr.ok&&lr.save.type==SaveType::Sram&&progressCalls==513&&progressLast==8*MiB);fclose(stress);
    CHECK(formatReport(cart,&r).find("REPORT_END")!=std::string::npos);
    const FakeBus admittedWord=b;
    unsigned erasedBefore=b.erasures;
    const char* reason=nullptr;
    CHECK(programRom(b,cart,f,r,nullptr,reason));CHECK(!strcmp(reason,"verified (word)")&&b.erasures==erasedBefore+1&&b.programs>0);
    for(unsigned i=0;i<data.size();++i)CHECK(uint8_t(b.readRom(i/2)>>(i%2*8))==data[i]);
    fclose(f);
    cc.save=testSram(conflict,cc.saveTest);CHECK(canBuffer(cc)&&canProgram(cc,r));
    const FakeBus admittedBuffer=conflict;
    // Keep the exact NOR markers while changing only JEDEC or only CFI.
    // Also reject a lone damaged marker away from sector zero.
    for(bool fast:{false,true})for(int fault=0;fault<3;++fault){
        FakeBus changed=admittedBuffer;
        if(fault==0)changed.device^=1;
        if(fault==1)changed.cfi[0x27]=23;
        if(fault==2)changed.rom[7*128*KiB/2]^=1;
        const auto old=changed.rom;
        FILE* src=romFile(data);
        WriteStop stop{};
        CHECK(!programRom(changed,cc,src,r,nullptr,reason,fast,nullptr,nullptr,nullptr,&stop));
        CHECK(stop.norChanged&&!stop.stopped);
        fclose(src);
        CHECK(!strcmp(reason,"NOR changed; restart diagnostics"));
        CHECK(changed.rom==old&&changed.save==admittedBuffer.save&&
              changed.erasures==admittedBuffer.erasures&&changed.programs==admittedBuffer.programs&&
              changed.bufferCount==admittedBuffer.bufferCount&&changed.saveWrites==admittedBuffer.saveWrites&&
              !changed.stage&&changed.mode==FakeBus::Read);
    }
    // Full-pattern verification on a mirrored device must still be usable.
    mc.save=testSram(mirrored,mc.saveTest);
    f=romFile(data);CHECK(programRom(mirrored,mc,f,r,nullptr,reason));fclose(f);
    f=romFile(data);CHECK(programRom(conflict,cc,f,r,nullptr,reason,true)&&conflict.bufferCount>0&&!strcmp(reason,"verified (buffered)"));fclose(f);
    // Request B inside both programming loops, after a whole command.
    for(bool fast:{false,true}){
        static WriteStop stopped;
        stopped={};
        auto interrupt=[](const char* phase,uint32_t done,uint32_t){
            if(!strcmp(phase,"WRITE")&&done>=16384)stopped.requested=true;
        };
        FakeBus target=admittedBuffer;
        target.erasures=target.programs=target.saveWrites=0;
        auto bytes=data;std::fill(bytes.begin()+256,bytes.begin()+16380,0x31);
        std::fill(bytes.begin()+16400,bytes.end(),0x32);
        FILE* src=romFile(bytes);auto input=analyzeRom(src);
        CHECK(!programRom(target,cc,src,input,interrupt,reason,fast,nullptr,nullptr,nullptr,&stopped));
        CHECK(stopped.stopped&&target.erasures==(fast?2u:1u)&&target.stage==0&&target.mode==FakeBus::Read);
        CHECK(target.rom[15000]==0xffff&&target.saveWrites==0);
        CHECK(fast?target.bufferCount>0:target.programs>0);
        fclose(src);
    }
    for(bool optimized:{false,true}){
        FakeBus target;Cart c=inspect(target,true);
        static WriteStop token;token={};
        auto cancelNor=[](const char*,uint32_t,uint32_t){token.requested=true;};
        CHECK(!(optimized?testNorAuto(target,c,cancelNor,nullptr,&token):testNor(target,c,false,cancelNor,nullptr,false,&token)));
        CHECK(token.stopped&&!c.romTest.passed&&c.capacityUncertain&&target.erasures==1&&target.stage==0);
    }
    {
        FakeBus target;
        static WriteStop ticket;ticket={};
        MemoryTest test;SaveTrace trace;
        auto halt=[](const char*,uint32_t done,uint32_t){if(done==1)ticket.requested=true;};
        auto result=testSramAdaptive(target,test,trace,halt,&ticket);
        CHECK(ticket.stopped&&!result.tested&&!test.passed&&test.passes==1&&!trace.fullAttempted);
        CHECK(!target.erasures&&!target.romWrites);
    }
    // Auto chooses eligible buffers only after three complete pattern checks;
    // it retries words only with verified array-mode evidence.
    auto autoWrite=[&](FakeBus::BufferFault fault,unsigned at,bool expected,const char* mode){
        conflict=admittedBuffer; // independent operation, restore the tested markers
        WriteTrace trace;conflict.bufferFault=fault;conflict.bufferFaultAt=conflict.bufferCount+at;
        unsigned erases=conflict.erasures;
        FILE* af=romFile(data);
        bool ok=programRom(conflict,cc,af,r,nullptr,reason,false,nullptr,&trace);fclose(af);
        CHECK(ok==expected);
        if(expected){
            CHECK(!strcmp(trace.mode,mode));
            for(unsigned a=0;a<data.size();++a)CHECK(uint8_t(conflict.readRom(a/2)>>(a%2*8))==data[a]);
        }else CHECK(conflict.erasures==erases+(at<=3?1:2)); // ambiguous timeout: no further erase
        if(fault==FakeBus::NoFault)CHECK(!strcmp(trace.probe,"three full buffers verified"));
        if(expected&&fault!=FakeBus::NoFault)CHECK(trace.fallbackSector==0&&strcmp(trace.fallback,"none"));
        return trace;
    };
    autoWrite(FakeBus::NoFault,1,true,"buffered");
    autoWrite(FakeBus::IgnoreBuffer,1,true,"word");
    autoWrite(FakeBus::PartialBuffer,1,false,"not started");
    autoWrite(FakeBus::WrongBuffer,1,true,"word");
    autoWrite(FakeBus::IgnoreBuffer,4,true,"buffer then word");
    autoWrite(FakeBus::WrongBuffer,4,true,"buffer then word");
    autoWrite(FakeBus::PartialBuffer,4,false,"buffered");
    conflict.bufferFault=FakeBus::NoFault;
    // Write timeout aborts without re-erasing or continuing.
    FakeBus bad=admittedWord;bad.erasures=bad.programs=0;bad.failProgram=true;f=romFile(data);CHECK(!programRom(bad,cart,f,r,nullptr,reason)&&bad.erasures==1&&bad.programs==1);fclose(f);
    FakeBus quick;Cart qc=inspect(quick,true);f=romFile(data);
    observed={};
    CHECK(quickProgramSram(quick,qc,f,r,nullptr,observeQuick)&&qc.programmed&&qc.romTest.passed&&qc.saveTest.passed&&qc.saveTest.passes==2);
    for(unsigned i=unsigned(QuickStage::File);i<=unsigned(QuickStage::Init);++i)expectQuick(QuickStage(i),QuickState::Passed);
    CHECK(!qc.norDisjointMarkers&&qc.norSecondPassNoErase==0);
    CHECK(std::all_of(quick.save.begin(),quick.save.end(),[](auto v){return v==255;}));fclose(f);
    // Integrated auto cycle for the observed S29GL256 family (synthetic bus).
    FakeBus integrated(16*MiB);cfiTable(integrated.cfi,24);integrated.maker=1;integrated.device=0x227e;integrated.ext1=0x2221;integrated.ext2=0x2201;
    Cart ic=inspect(integrated,true);f=romFile(data);observed={};
    RomInfo actual;
    CHECK(quickProgramSramFromFile(integrated,ic,f,actual,countReads,observeQuick)&&ic.programmed&&ic.saveTest.passes==2&&integrated.bufferCount>3);
    CHECK(actual.crc==r.crc&&initialReads==1&&rechecks==2);
    expectQuick(QuickStage::ReadSD,QuickState::Passed);expectQuick(QuickStage::Detect,QuickState::Passed);
    CHECK(ic.romLimit==16*MiB&&!strcmp(ic.writeTrace.mode,"buffered")&&!ic.fullRomTest);
    CHECK(ic.timing.erases==129&&ic.timing.eraseMs==2580&&ic.timing.eraseBytes==129*128*KiB&&ic.norDisjointMarkers&&ic.norSecondPassNoErase==128);
    ic.timing.active=true;ic.timing.readMs=1000;ic.timing.stageMs[0]=1000;
    auto report=formatReport(ic,&r);
    CHECK(report.find("ERASE_verified_count=129")!=std::string::npos&&report.find("AUTO_SD_READ_ms=1000")!=std::string::npos);
    CHECK(report.find("NOR_disjoint_markers=1")!=std::string::npos&&report.find("NOR_second_pass_no_erase=128")!=std::string::npos);
    CHECK(report.find("WRITE_probe=three full buffers verified")!=std::string::npos&&report.find("SAVE_mode=quick")!=std::string::npos);
    fclose(f);
    // PERF-02: integrated quick path only. Disturb the fresh markers or a
    // proposed blank buffer between calibration and probe, never on hardware.
    struct ProbeBus:FakeBus{
        bool active=false,damage=false;
        unsigned firstEraseCount=0, collateralAt=0, collateralWord=0;
        ProbeBus():FakeBus(16*MiB){
            cfiTable(cfi,24);maker=1;device=0x227e;ext1=0x2221;ext2=0x2201;
        }
        void writeRom(uint32_t w,uint16_t v) override{
            if(stage==5&&v==0x30&&w==0)++firstEraseCount;
            unsigned old=bufferCount;
            FakeBus::writeRom(w,v);
            if(active&&bufferCount!=old&&bufferCount==collateralAt)rom[collateralWord]^=1;
            if(active&&damage&&bufferCount!=old)rom[0]^=1;
        }
    };
    static ProbeBus* target;
    static unsigned dirty;
    auto disturb=[](const char* phase,uint32_t,uint32_t){
        if(!strcmp(phase,"BUFFER PROBE")){
            target->active=true;
            if(dirty!=0xffffffffu)target->rom[dirty]^=1;
        }
    };
    auto checkProbe=[&](FakeBus::BufferFault fault,unsigned at,unsigned damageWord,bool damageGuard,
                        bool ok,unsigned expectedErases,const char* mode,bool legacy=false,unsigned outside=0){
        ProbeBus device;target=&device;dirty=damageWord;
        if(legacy)device.ext1=0x2222;
        if(outside){device.collateralAt=at;device.collateralWord=outside;}
        auto c=inspect(device,true);
        device.bufferFault=fault;device.bufferFaultAt=at;device.damage=damageGuard;
        FILE* source=romFile(data);RomInfo info;
        bool result=quickProgramSramFromFile(device,c,source,info,disturb);
        fclose(source);
        if(outside)CHECK(!result&&c.operation=="probe changed unrelated data");
        CHECK(device.active&&result==ok&&c.programmed==ok);
        CHECK(device.firstEraseCount==expectedErases&&device.erasures==(legacy?254:127)+expectedErases);
        CHECK(c.timing.erases==device.erasures&&!strcmp(c.writeTrace.mode,mode));
        if(ok){
            for(size_t i=0;i<data.size();++i)
                CHECK(uint8_t(device.rom[i/2]>>(8*(i%2)))==data[i]);
        }else{
            CHECK(!c.romTest.passed&&device.bufferCount==(damageWord==0xffffffffu?at:0));
        }
    };
    constexpr auto clean=0xffffffffu;
    checkProbe(FakeBus::NoFault,0,clean,false,true,2,"buffered");
    checkProbe(FakeBus::IgnoreBuffer,2,clean,false,true,2,"word");
    checkProbe(FakeBus::WrongBuffer,3,clean,false,true,2,"word");
    checkProbe(FakeBus::PartialBuffer,1,clean,false,false,1,"not started");
    checkProbe(FakeBus::WrongBuffer,1,clean,true,false,1,"not started");
    checkProbe(FakeBus::NoFault,0,0,false,false,1,"not started");
    checkProbe(FakeBus::NoFault,0,48,false,false,1,"not started");
    checkProbe(FakeBus::PartialBuffer,4,clean,false,false,2,"buffered");
    checkProbe(FakeBus::IgnoreBuffer,4,clean,false,true,3,"buffer then word");
    // Exercise both sides of all three 32-byte probes on both paths.
    for(bool legacy:{true,false})for(unsigned at=1;at<=3;++at){
        const unsigned offset[]={legacy?16u:48u,legacy?32768u:32816u,legacy?65504u:65472u};
        unsigned base=offset[at-1],erases=legacy?3:1;
        for(auto outside:{base-1,base+16})
            checkProbe(FakeBus::WrongBuffer,at,clean,false,false,erases,"not started",legacy,outside);
        checkProbe(FakeBus::WrongBuffer,at,clean,false,true,erases+1,"word",legacy);
        checkProbe(FakeBus::IgnoreBuffer,at,clean,false,true,erases+1,"word",legacy);
        checkProbe(FakeBus::PartialBuffer,at,clean,false,false,erases,"not started",legacy);
    }
    // B is sampled only after a completed command. Hard errors take priority.
    static WriteStop cancel;
    static unsigned afterBuffer, retries, fallbacks;
    static bool atFallback;
    auto poll=[](){
        if(target->bufferCount>=afterBuffer)cancel.requested=true;
    };
    auto progress=[](const char* phase,uint32_t,uint32_t){
        if(!strcmp(phase,"BUFFER PROBE"))target->active=true;
        if(!strcmp(phase,"WORD FALLBACK")){
            ++fallbacks;
            if(atFallback)cancel.requested=true;
        }
        if(!strcmp(phase,"RETRY"))++retries;
    };
    auto cancelCase=[&](bool legacy,unsigned at,FakeBus::BufferFault fault,bool onFallback){
        ProbeBus device;target=&device;
        if(legacy)device.ext1=0x2222;
        auto c=inspect(device,true);
        device.bufferFault=fault;device.bufferFaultAt=at;
        cancel={};cancel.poll=poll;afterBuffer=onFallback?0xffffffffu:at;
        atFallback=onFallback;retries=fallbacks=0;
        FILE* source=romFile(data);RomInfo info;
        bool result=quickProgramSramFromFile(device,c,source,info,progress,nullptr,nullptr,&cancel);
        fclose(source);
        CHECK(!result&&!c.programmed&&!c.romTest.passed&&device.active);
        CHECK(device.firstEraseCount==(legacy?3u:1u)+(at>3));
        CHECK(device.stage==0&&device.mode==FakeBus::Read);
        CHECK(!retries&&fallbacks==unsigned(onFallback));
        if(at<=3||fault!=FakeBus::WrongBuffer)CHECK(device.bufferCount==at);
        if(fault==FakeBus::PartialBuffer){
            CHECK(!cancel.stopped&&c.operation.find("state unproven")!=std::string::npos);
        }else CHECK(cancel.stopped&&c.operation=="write cancelled");
    };
    for(bool legacy:{false,true}){
        for(unsigned at=1;at<=3;++at)
            for(auto fault:{FakeBus::NoFault,FakeBus::IgnoreBuffer,FakeBus::WrongBuffer,FakeBus::PartialBuffer})
                cancelCase(legacy,at,fault,false);
        for(auto fault:{FakeBus::IgnoreBuffer,FakeBus::WrongBuffer})
            cancelCase(legacy,4,fault,true);
        cancelCase(legacy,4,FakeBus::IgnoreBuffer,false);
        cancelCase(legacy,4,FakeBus::PartialBuffer,false);
    }
    // Same family but different extended ID must stay on v314's path.
    FakeBus otherId(16*MiB);cfiTable(otherId.cfi,24);otherId.maker=1;otherId.device=0x227e;otherId.ext1=0x2222;otherId.ext2=0x2201;
    Cart oi=inspect(otherId,true);f=romFile(data);observed={};
    CHECK(quickProgramSramFromFile(otherId,oi,f,actual,nullptr,observeQuick)&&oi.programmed&&!oi.norDisjointMarkers&&oi.timing.erases==258);
    fclose(f);
    // The real 8 MiB/16 MiB geometry, with nonuniform prior data. Exact
    // synthetic integrated count: 128 diagnostic + 64 program (probe reuses fresh markers).
    FakeBus oneErase(16*MiB);cfiTable(oneErase.cfi,24);oneErase.maker=1;oneErase.device=0x227e;oneErase.ext1=0x2221;oneErase.ext2=0x2201;
    Cart oe=inspect(oneErase,true);f=romFile(large);observed={};
    CHECK(quickProgramSramFromFile(oneErase,oe,f,actual,nullptr,observeQuick)&&oe.programmed&&oe.romTest.passes==2&&oe.saveTest.passed);
    CHECK(oe.timing.erases==192&&oe.norSecondPassNoErase==128&&oe.norMarkerBaseWord==65535&&oe.romLimit==16*MiB);
    CHECK(!strcmp(oe.writeTrace.mode,"buffered")&&!strcmp(oe.writeTrace.fallback,"none"));
    bool exact=true;for(uint32_t i=0;i<large.size();i+=2)
        if(oneErase.readRom(i/2)!=(uint16_t(large[i])|uint16_t(large[i+1])<<8)){exact=false;break;}
    CHECK(exact);fclose(f);
    // An actual 4 MiB modulo mirror within an 8 MiB CFI window: second
    // markers are programmed only once per physical sector, checked at all logical addresses.
    FakeBus oneMirror(4*MiB);Cart om=inspect(oneMirror,true);Metrics mm;
    CHECK(testNorAuto(oneMirror,om,nullptr,&mm)&&om.romLimit==4*MiB&&om.romTest.passes==2&&om.romTest.mirror==4*MiB);
    CHECK(mm.erases==64&&om.norSecondPassNoErase==32);
    // Loss of a walking address bit must not pass.
    FakeBus oneAddress;Cart oa=inspect(oneAddress,true);oneAddress.stuckWordBit=8;
    CHECK(!testNorAuto(oneAddress,oa,nullptr)&&oa.capacityUncertain&&!oa.romTest.passed);
    // Bad cell outside either marker set: initial full-sector erase check.
    FakeBus oneEraseBad;Cart eb=inspect(oneEraseBad,true);oneEraseBad.eraseStuckWord=7;
    CHECK(!testNorAuto(oneEraseBad,eb,nullptr)&&eb.capacityUncertain&&!eb.romTest.passed);
    // Writing first set contaminates a future second set; refuse to program
    // any second markers, preserving a fail-closed result.
    FakeBus oneDirty;Cart od=inspect(oneDirty,true);oneDirty.disturbOnWord=0;oneDirty.disturbWord=65535;oneDirty.disturbMask=0xfffe;
    CHECK(!testNorAuto(oneDirty,od,nullptr)&&od.capacityUncertain&&od.romTest.passes==1&&od.norSecondPassNoErase==0);
    // A write of the second set corrupts the first set (or a blank cell).
    for(uint32_t badWord:{0u,7u}){
        FakeBus oneDisturb;Cart oc=inspect(oneDisturb,true);
        oneDisturb.disturbOnWord=65535;oneDisturb.disturbWord=badWord;oneDisturb.disturbMask=0;
        CHECK(!testNorAuto(oneDisturb,oc,nullptr)&&oc.capacityUncertain&&oc.romTest.passes==1&&oc.romTest.badBytes>0&&oc.romTest.firstBad==badWord*2+(badWord==0));
    }
    // New marker pair must also work as independent buffer fallback guard.
    FakeBus oneFallback(16*MiB);cfiTable(oneFallback.cfi,24);oneFallback.maker=1;oneFallback.device=0x227e;Cart of=inspect(oneFallback,true);
    CHECK(testNorAuto(oneFallback,of,nullptr));of.save=testSram(oneFallback,of.saveTest);
    oneFallback.bufferFault=FakeBus::IgnoreBuffer;oneFallback.bufferFaultAt=4;
    f=romFile(data);WriteTrace oft;CHECK(programRom(oneFallback,of,f,r,nullptr,reason,false,nullptr,&oft)&&!strcmp(oft.mode,"buffer then word"));fclose(f);
    // Previous address test leaves low markers. Mirrored high markers are
    // blank; skip only first-pass erases, retain second pass and buffer probe.
    FakeBus leanCart(16*MiB);cfiTable(leanCart.cfi,24);leanCart.maker=1;leanCart.device=0x227e;
    Cart lc=inspect(leanCart,true);CHECK(testNor(leanCart,lc,false,nullptr));
    CHECK(leanCart.erasures==256);
    unsigned beforeLean=leanCart.erasures;Metrics lm;
    CHECK(testNor(leanCart,lc,false,nullptr,&lm,true)&&lc.romTest.passes==2&&lc.romLimit==16*MiB);
    CHECK(lc.norMarkerBaseWord==65535&&lc.norFirstPassSkipped==128&&lm.erases==128&&leanCart.erasures-beforeLean==128);
    CHECK(lc.romTest.mirror==16*MiB&&lc.romTest.passed);
    // Guard at the new marker pair must permit a provably ignored command.
    lc.save=testSram(leanCart,lc.saveTest);
    leanCart.bufferFault=FakeBus::IgnoreBuffer;leanCart.bufferFaultAt=4;
    f=romFile(data);WriteTrace lt;CHECK(programRom(leanCart,lc,f,r,nullptr,reason,false,nullptr,&lt)&&!strcmp(lt.mode,"buffer then word"));fclose(f);
    // A physically smaller modulo-mirrored cart still gets the exact capacity.
    FakeBus leanAlias(4*MiB);Cart la=inspect(leanAlias,true);
    CHECK(testNor(leanAlias,la,false,nullptr));
    CHECK(la.romLimit==4*MiB);
    CHECK(testNor(leanAlias,la,false,nullptr,nullptr,true)&&la.romLimit==4*MiB&&la.romTest.passes==2);
    // Even with blank marker sites, a stuck interior address line must fail.
    FakeBus addressFault;Cart ad=inspect(addressFault,true);
    std::fill(addressFault.rom.begin(),addressFault.rom.end(),0xffff);
    addressFault.stuckWordBit=8;
    CHECK(!testNor(addressFault,ad,false,nullptr,nullptr,true)&&ad.capacityUncertain&&!ad.romTest.passed);
    // Non-marker cell fails the second-pass full-sector blank check.
    FakeBus eraseFault;Cart ef=inspect(eraseFault,true);
    std::fill(eraseFault.rom.begin(),eraseFault.rom.end(),0xffff);
    eraseFault.eraseStuckWord=7;
    CHECK(!testNor(eraseFault,ef,false,nullptr,nullptr,true)&&ef.norFirstPassSkipped==64&&ef.romTest.passes==1&&ef.capacityUncertain);
    FakeBus leanFailed;Cart lf=inspect(leanFailed,true);leanFailed.failProgram=true;
    CHECK(!testNor(leanFailed,lf,false,nullptr,nullptr,true)&&!lf.romTest.passed&&lf.capacityUncertain);
    FakeBus newWrong;Cart nw=inspect(newWrong,true);std::vector<uint8_t> invalid(1024,0);
    f=romFile(invalid);observed={};CHECK(!quickProgramSramFromFile(newWrong,nw,f,actual,nullptr,observeQuick)&&newWrong.erasures==0&&newWrong.saveWrites==0);fclose(f);
    expectQuick(QuickStage::ReadSD,QuickState::Running);expectQuick(QuickStage::File,QuickState::Pending);
    f=romFile(data);observed={};CHECK(!quickProgramSramFromFile(unknown,u,f,actual,nullptr,observeQuick)&&unknown.erasures==0&&unknown.saveWrites==0);fclose(f);
    FakeBus quickBad(8*MiB,8*KiB);Cart qb=inspect(quickBad,true);f=romFile(data);
    observed={};
    CHECK(!quickProgramSram(quickBad,qb,f,r,nullptr,observeQuick)&&!qb.programmed&&quickBad.erasures==0);fclose(f);
    observed.abort();expectQuick(QuickStage::File,QuickState::Passed);expectQuick(QuickStage::Save,QuickState::Failed);expectQuick(QuickStage::Nor,QuickState::Skipped);expectQuick(QuickStage::Write,QuickState::Skipped);
    FakeBus quickWrong;Cart qw=inspect(quickWrong,true);f=romFile(data);
    observed={};
    CHECK(!quickProgramSram(quickWrong,qw,f,flashR,nullptr,observeQuick)&&quickWrong.erasures==0&&quickWrong.saveWrites==0);
    observed.abort();expectQuick(QuickStage::File,QuickState::Failed);expectQuick(QuickStage::Save,QuickState::Skipped);
    auto wrongCrc=r;wrongCrc.crc^=1;CHECK(!quickProgramSram(quickWrong,qw,f,wrongCrc,nullptr)&&quickWrong.saveWrites==0);fclose(f);
    FakeBus quickFail;quickFail.failProgram=true;Cart qf=inspect(quickFail,true);f=romFile(data);
    observed={};
    CHECK(!quickProgramSram(quickFail,qf,f,r,nullptr,observeQuick)&&!qf.programmed&&!qf.romTest.passed);fclose(f);
    observed.abort();expectQuick(QuickStage::Nor,QuickState::Failed);expectQuick(QuickStage::Write,QuickState::Skipped);
    FakeBus verifyFail;Cart vf=inspect(verifyFail,true);f=romFile(data);observed={};corruptOnVerify=&verifyFail;
    CHECK(!quickProgramSram(verifyFail,vf,f,r,nullptr,observeQuick)&&!vf.programmed);fclose(f);corruptOnVerify=nullptr;
    observed.abort();expectQuick(QuickStage::Write,QuickState::Passed);expectQuick(QuickStage::Verify,QuickState::Failed);expectQuick(QuickStage::Init,QuickState::Skipped);
    observed={};CHECK(observed.mark(QuickStage::File,QuickState::Running));CHECK(observed.update(QuickStage::File,1,1));
    CHECK(observed.lines[unsigned(QuickStage::File)].percent==99&&!observed.completed());
    CHECK(observed.mark(QuickStage::File,QuickState::Passed));CHECK(observed.lines[unsigned(QuickStage::File)].percent==100);
    observed.abort();CHECK(!observed.completed());CHECK(observed.lines[unsigned(QuickStage::Report)].state==QuickState::Pending);
    for(unsigned i=0;i<QuickCount;++i)observed.mark(QuickStage(i),QuickState::Passed);
    CHECK(observed.completed());
    // Missing, conflicting and ambiguous EEPROM markers never treated as no-save.
    std::vector<uint8_t> no(1024,0xff);header(no);f=romFile(no);CHECK(analyzeRom(f).save.type==SaveType::Unknown);fclose(f);
    memcpy(no.data()+300,"EEPROM_V124",11);f=romFile(no);CHECK(analyzeRom(f).save.type==SaveType::EepromUnknown);fclose(f);
    memcpy(no.data()+400,"FLASH1M_V103",12);f=romFile(no);CHECK(analyzeRom(f).save.type==SaveType::Unknown);fclose(f);
    no[0xbd]^=1;f=romFile(no);CHECK(!analyzeRom(f).ok);fclose(f);CHECK(!analyzeRom(nullptr).ok);
    CHECK(profileCount()==44&&signatureCount()==62&&gameCount()==2940);
    std::cout<<"PASS: "<<checks<<" assertions, "<<profileCount()<<" NOR profiles, "<<signatureCount()<<" raw ID records, "<<gameCount()<<" game CRC records\n";
}
