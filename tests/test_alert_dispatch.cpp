// SPDX-License-Identifier: GPL-3.0-or-later
// M07-03b: exercise real dispatch and session entry points with the existing
// host cartridge, key, SD and sound shims. No physical media or SDK required.
// Build as run_session.sh, substituting this translation unit and adding
// -Wl,--wrap=fread. --reproduce accepts only the two precisely known RED cases.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
#define main b2s_existing_session_main
#include "test_session.cpp"
#undef main
#pragma GCC diagnostic pop

static unsigned cases, unexpected, knownRed;
static bool cancelFirstReadbackChunk;
extern "C" size_t __real_fread(void*,size_t,size_t,FILE*);
extern "C" size_t __wrap_fread(void* buf,size_t size,size_t count,FILE* file){
    const auto n=__real_fread(buf,size,count,file);
    if(cancelFirstReadbackChunk&&writing&&
       quickDash.lines[unsigned(QuickStage::Readback)].state==QuickState::Running){
        assert(size==1&&count==4096&&n==count);
        cancelFirstReadbackChunk=false;
        fakeKey=KEY_B; // polled by the progress callback after this chunk
    }
    return n;
}
static const char* cue(Alert a){
    return a==Alert::Done?"Done":a==Alert::Error?"Error":"Cancelled";
}
static void expectCue(const std::string& label,Alert expected,unsigned before,bool known=false){
    ++cases;
    if(alerts==before+1&&lastAlert==expected)return;
    if(known&&alerts==before+1&&lastAlert==Alert::Cancelled&&expected==Alert::Error)++knownRed;
    else ++unexpected;
    fprintf(stderr,"RED %s: expected %s, got %s, calls=%u\n",label.c_str(),cue(expected),cue(lastAlert),alerts-before);
}
static void matrix(){
    // Direct dispatch truth table: explicit failures dominate confirmed B;
    // even an optimistic upstream ok flag must not produce a success cue.
    for(unsigned mask=0;mask<64;++mask){
        const bool ok=mask&1,saved=mask&2,close=mask&4,init=mask&8,manual=mask&16,stopped=mask&32;
        cart.session={};cart.readback={};writeStop={};
        cart.session.sourceCloseError=close?EIO:0;
        if(init)cart.session.saveInit.attempted=true;
        cart.session.manualResult=manual?"FAIL":"SKIP";
        writeStop.requested=writeStop.stopped=stopped;
        const Alert expected=!saved||close||init||manual?Alert::Error:stopped?Alert::Cancelled:ok?Alert::Done:Alert::Error;
        const auto before=alerts;notifyWrite(ok,saved);
        expectCue("dispatch mask "+std::to_string(mask),expected,before);
    }
    // A B request which has not reached a stop checkpoint is not cancellation.
    cart.session={};writeStop={};writeStop.requested=true;
    auto before=alerts;notifyWrite(false,true);expectCue("unacknowledged B + failure",Alert::Error,before);
    cart.session.saveInit.attempted=true;cart.session.saveInit.cancelled=true;writeStop.stopped=true;
    before=alerts;notifyWrite(false,true);expectCue("cancelled SAVE (not SAVE error)",Alert::Cancelled,before);
    cart.session={};writeStop={};
}
static void writeFixture(const std::vector<uint8_t>& data){
    std::ofstream out(choice,std::ios::binary);out.write((const char*)data.data(),data.size());assert(out);
}
static void autoRun(SessionMode mode){liveCounts=keyFrames=0;run(mode,true);}
static void readbackCases(SessionMode mode){
    const std::string name=mode==SessionMode::QuickWrite?"Quick":"Suite X";
    // Control cases plus simultaneous mismatch and B during the first chunk.
    for(unsigned mask=0;mask<4;++mask){
        const bool corrupt=mask&1,stop=mask&2;
        bus.readbackFaultHit=false;
        bus.readbackFault=corrupt?SessionBus::ReadbackCorrupt:SessionBus::ReadbackHealthy;
        cancelFirstReadbackChunk=stop;
        const auto before=alerts;autoRun(mode);
        assert(!cancelFirstReadbackChunk&&bus.readbackFaultHit==corrupt);
        assert(cart.session.saveInit.passed&&cart.readback.attempted);
        assert(cart.readback.badBytes==unsigned(corrupt)&&writeStop.stopped==stop);
        assert(cart.readback.checkedBytes==(stop?4096:selected.bytes));
        assert(cart.programmed==(!corrupt&&!stop)&&cart.readback.passed==(!corrupt&&!stop));
        assert(!corrupt||cart.readback.firstBad==2048);
        const auto receiptText=verifyReceipt(true);
        assert(reportHas(receiptText,corrupt||stop?"SESSION_checks=FAIL\n":"SESSION_checks=PASS\n"));
        expectCue(name+" readback corrupt="+std::to_string(corrupt)+" B="+std::to_string(stop),
                  corrupt?Alert::Error:stop?Alert::Cancelled:Alert::Done,before,corrupt&&stop);
    }
}
static void manualCases(const std::vector<uint8_t>& data,bool noSave){
    for(bool buffered:{false,true}){
        for(unsigned scenario=0;scenario<(noSave?1u:5u);++scenario){
            cart=inspect(bus,true);assert(canTestNor(cart)&&canBuffer(cart)&&testNorAuto(bus,cart,nullptr));
            if(!noSave)cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
            auto* f=romFile(data);selected=analyzeRom(f);fclose(f);hasRom=selected.ok;filename=choice;
            assert(canProgram(cart,selected));
            const auto before=alerts,saveBefore=bus.saveWrites,readsBefore=bus.allSaveReads;
            // 0 healthy, 1 NOR stop, 2 SAVE failure, 3 failure with B,
            // 4 source-close error with B. All exercised through flash().
            bus.cancelErase=scenario==1||scenario==4?bus.erasures+1:0;
            if(scenario==4)armCloseFault(choice);
            bus.initArmed=scenario==2||scenario==3;bus.initManual=true;bus.initFault=bus.initArmed;
            bus.initKey=scenario==3?SessionBus::FirstInitWrite:SessionBus::NoInitKey;
            bus.initWrites=bus.initReads=0;bus.initKeySent=false;
            keyFrames=exitKeyIndex=0;exitKeys={KEY_A,buffered?KEY_X:KEY_A,KEY_B};scriptedExit=true;
            flash();scriptedExit=false;
            assert(exitKeyIndex==exitKeys.size()&&cart.programmed==(scenario==0));
            if(scenario==2||scenario==3)assert(cart.session.saveInit.failed());
            if(scenario==4)assert(closedOnce()&&cart.session.sourceCloseError);
            if(scenario==1||scenario==3||scenario==4)assert(writeStop.stopped);
            if(noSave)assert(!cart.session.saveInit.attempted&&bus.saveWrites==saveBefore&&bus.allSaveReads==readsBefore);
            else if(scenario==0)assert(cart.session.saveInit.passed&&bus.saveWrites>saveBefore);
            verifyReceipt(false);
            expectCue(std::string(buffered?"manual buffer":"manual word")+
                      (noSave?" ROM-only":" scenario "+std::to_string(scenario)),
                      scenario==0?Alert::Done:scenario==1?Alert::Cancelled:Alert::Error,before);
            bus.initArmed=false;bus.badSaveAddr=0xffffffffu;bus.cancelErase=0;
        }
    }
}
int main(int argc,char** argv){
    assert(argc==1||(argc==2&&!strcmp(argv[1],"--reproduce")));
    matrix();
    char root[]="/tmp/b2s-alert-XXXXXX";assert(mkdtemp(root));auto cwd=fs::current_path();base=root;
    clockOk=sdReady=true;clockSampleMs=63;fault=sdCacheBypass=false;ru=false;
    bus.maker=1;bus.device=0x227e;bus.ext1=0x2221;bus.ext2=0x2201;cfiTable(bus.cfi,24);
    bus.save.resize(32*KiB);bus.flashSave=false;bus.bankNo=bus.saveStage=0;bus.badSaveAddr=0xffffffffu;
    std::vector<uint8_t> data(56584);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    choice=base+"/sram.gba";writeFixture(data);
    readbackCases(SessionMode::QuickWrite);readbackCases(SessionMode::SuiteWrite);
    auto before=alerts;
    sdReady=false;fakeKey=KEY_B;autoRun(SessionMode::QuickWrite);
    assert(writeStop.stopped&&reportError&&!cart.programmed);
    expectCue("report failure + B",Alert::Error,before);
    before=alerts;autoRun(SessionMode::QuickWrite);
    assert(cart.programmed&&cart.readback.passed&&cart.session.saveInit.passed&&reportError&&!writeStop.stopped);
    expectCue("healthy ROM and SAVE + report failure",Alert::Error,before);sdReady=true;
    for(bool stop:{false,true}){
        bus.initArmed=true;bus.initManual=false;bus.initFault=true;
        bus.initKey=stop?SessionBus::FirstInitWrite:SessionBus::NoInitKey;
        bus.initWrites=bus.initReads=0;bus.initKeySent=false;
        before=alerts;autoRun(SessionMode::QuickWrite);
        assert(cart.session.saveInit.failed()&&!cart.programmed&&writeStop.stopped==stop);
        expectCue(stop?"Quick SAVE failure + B":"Quick SAVE failure",Alert::Error,before);
        bus.initArmed=false;bus.badSaveAddr=0xffffffffu;
    }
    manualCases(data,false);
    // ROM-only: no SAVE INIT is required; no SAVE reads or writes allowed.
    data=noSaveFixture();choice=base+"/none.gba";writeFixture(data);
    for(auto mode:{SessionMode::QuickWrite,SessionMode::SuiteWrite}){
        const auto writes=bus.saveWrites,reads=bus.allSaveReads;before=alerts;autoRun(mode);
        assert(cart.programmed&&cart.readback.passed&&!cart.session.saveInit.attempted&&bus.saveWrites==writes&&bus.allSaveReads==reads);
        expectCue(mode==SessionMode::QuickWrite?"Quick ROM-only":"Suite X ROM-only",Alert::Done,before);
    }
    manualCases(data,true);
    before=alerts;run(SessionMode::Compare);assert(alerts==before);++cases;
    fs::current_path(cwd);fs::remove_all(root);
    printf("M07-03b: %u cases, %u known RED, %u unexpected RED\n",cases,knownRed,unexpected);
    return unexpected|| (argc==2?knownRed!=2:knownRed!=0);
}
