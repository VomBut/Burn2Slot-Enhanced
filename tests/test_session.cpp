// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the production UI session, renderer and storage on a fake cartridge.
// The file picker and key events are simulated; actual buttons require DS.
#define B2SE_TEST_HOST
#include "diagnostics.h"
#include "text_screen.h"
#include <algorithm>
#include <cstring>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"
#include <nds.h>
struct SessionBus:FakeBus{
    using FakeBus::FakeBus;
    uint32_t spans=0,spanReads=0;
    bool matchesRom(uint32_t start,uint32_t words,const uint8_t* expected) override{
        ++spans;
        const volatile uint16_t* slot=rom.data();
        return compareRomWords(start,words,expected,[&](uint32_t w){
            assert(w<rom.size());++spanReads;return slot[w];
        });
    }
};
static SessionBus bus(16*MiB);
unsigned fakeKey=0;
static unsigned scriptedKey=0, keyFrames=0;
static bool keyPending=false, exitByStart=false;
unsigned nextFakeKey(){
    // Bound accidental UI loops so a broken cancel path fails deterministically.
    assert(++keyFrames<4096);
    if(keyPending){keyPending=false;return scriptedKey;}
    if(exitByStart)return KEY_START;
    return 2; // KEY_B: default exit from result or blocked-message screen
}
static void tapMenuKey(unsigned k){scriptedKey=k;keyPending=true;keyFrames=0;}
#include "../arm9/source/main.cpp"
static unsigned alerts=0;
static Alert lastAlert=Alert::Cancelled;
int soundPlaySample(const void* data,int format,unsigned bytes,unsigned rate,unsigned volume,unsigned pan,bool loop,unsigned offset){
    assert(format==SoundFormat_8Bit&&bytes==5120&&rate==8192&&volume>0&&volume<=127&&pan==64&&!loop&&!offset);
    assert(!writing);
    const auto* pcm=static_cast<const int8_t*>(data);
    unsigned pulses=0,quiet=500;
    for(unsigned i=0;i<bytes;++i){
        if(pcm[i]){if(quiet>=100)++pulses;quiet=0;}else ++quiet;
    }
    assert(pulses>=1&&pulses<=3);
    lastAlert=pulses==1?Alert::Cancelled:pulses==2?Alert::Done:Alert::Error;
    ++alerts;return 0;
}
namespace fs=std::filesystem;
static uint16_t mapCells[b2sui::Cols*b2sui::Rows];
static b2sui::Screen bottom{mapCells};
static std::string choice;
static bool ru=true,requireConsent=false;
static unsigned clears=0,picks=0;
void printTop(const char*,...){}
bool singleScreen(){return true;}
void toggleScreens(){}
unsigned screenSwitchCount(){return 0;}
bool russianUi(){return ru;}
const char* tr(const char* a,const char* b){return ru?a:b;}
int printBottom(const char* fmt,...){
    char buf[2048];va_list args;va_start(args,fmt);int n=vsnprintf(buf,sizeof(buf),fmt,args);va_end(args);
    assert(n>=0&&n<int(sizeof(buf)));if(strstr(buf,"\x1b[2J"))++clears;
    b2sui::render(bottom,buf);return n;
}
std::string browseForFile(const std::vector<std::string>&,uint32_t,bool,bool destructive){
    assert(destructive==requireConsent);++picks;return choice;
}
static std::string row(unsigned y){
    auto start=mapCells+y*b2sui::Cols;
    return std::string(start,start+b2sui::Cols);
}
static std::string readFile(const std::string& p){
    std::ifstream f(p,std::ios::binary);assert(f);return {std::istreambuf_iterator<char>(f),{}};
}
static void run(SessionMode m,bool write=false){
    requireConsent=write;clears=0;unsigned before=picks;
    auto oldROM=bus.romWrites,oldSave=bus.saveWrites;
    unsigned beforeAlerts=alerts;
    const bool suite=isSuite(m);
    if(suite){
        tapMenuKey(m==SessionMode::SuiteRead?KEY_A:m==SessionMode::Review?KEY_Y:KEY_X);
        suiteMenu();
        assert(!keyPending&&keyFrames==2);
    }else runSession(m);
    assert(clears==(suite?2u:1u)&&picks==before+1);
    assert(runMode==m&&alerts==beforeAlerts+unsigned(write));
    if(!write)assert(bus.romWrites==oldROM&&bus.saveWrites==oldSave);
    assert(row(0).find("  ")!=0&&row(18).find("B:")==0);
}
// SD-01: independent whole-file CRC, including the report footer.
static uint32_t diskCrc(const std::string& bytes){
    uint32_t value=0xffffffffu;
    for(unsigned char c:bytes){
        value^=c;
        for(int bit=0;bit<8;++bit)value=(value>>1)^((value&1)?0xedb88320u:0u);
    }
    return ~value;
}
static std::string verifyReceipt(bool dashboard){
    assert(!reportError&&!receipt.error&&receipt.attempts==1);
    assert(lastReport==receipt.name&&std::string(reportStage)=="verified");
    const auto bytes=readFile(base+"/"+lastReport);
    assert(bytes.size()==receipt.bytes&&diskCrc(bytes)==receipt.crc);
    assert(bytes.size()>=11&&bytes.compare(bytes.size()-11,11,"REPORT_END\n")==0);
    char sizeCrc[48];
    snprintf(sizeCrc,sizeof sizeCrc,"%u B %s%08X",receipt.bytes,dashboard?"":" CRC ",receipt.crc);
    if(dashboard)assert(row(16).find(lastReport+" "+sizeCrc)==0);
    else{
        std::string screen;
        for(unsigned y=0;y<b2sui::Rows;++y)screen+=row(y)+"\n";
        assert(screen.find(lastReport)!=std::string::npos&&screen.find(sizeCrc)!=std::string::npos);
    }
    return bytes;
}
static void reportRecovery(const std::string& root,bool language,bool exhausted){
    ru=language;
    base=root+(ru?"/ru":"/en")+(exhausted?"-full":"-offline");
    assert(fs::create_directory(base));
    const auto firstDir=base;
    const auto writes=bus.romWrites,saves=bus.saveWrites,erases=bus.erasures,programs=bus.programs;
    auto unchanged=[&](){
        assert(bus.romWrites==writes&&bus.saveWrites==saves);
        assert(bus.erasures==erases&&bus.programs==programs);
    };
    run(SessionMode::SuiteRead);
    assert(cart.readback.passed&&cart.session.sdPassed&&lastReport=="S3250000.TXT");
    const auto first=verifyReceipt(true);
    const auto oldBatch=cart.session.sdFile;
    assert(oldBatch=="T3250009.TXT");
    unchanged();

    // Reserve the last number with a valid earlier suite. In the other case
    // only the final report's mount flag is off, not the host filesystem.
    const auto previous=exhausted?"S3259999.TXT":"S3250000.TXT";
    if(exhausted)fs::copy_file(base+"/"+lastReport,base+"/"+previous);
    else sdReady=false;
    closeRequested=false;
    exitByStart=exhausted;
    run(SessionMode::SuiteRead);
    assert(closeRequested==exitByStart);
    closeRequested=exitByStart=false;
    auto expectLine=[](unsigned y,const char* label){
        uint16_t cells[b2sui::Cols*2]={};
        b2sui::Screen screen{cells};
        std::fill_n(cells,64,32);
        b2sui::render(screen,label);
        assert(screen.y==0&&row(y)==std::string(cells,cells+32));
    };
    expectLine(13,ru?"ROM: OK | TXT: СБОЙ":"ROM: OK | TXT: FAIL");
    expectLine(17,ru?"B: Сохранить отчёт (B/R, без S)":"B: Save report (B/R, no S)");
    assert(row(18).find("START:")!=std::string::npos);
    assert(cart.readback.passed&&cart.session.sdPassed&&cart.session.sdFile=="T3250019.TXT");
    assert(quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed);
    const auto failedStage=std::string(exhausted?"no free name":"not mounted");
    const int expectedError=exhausted?EEXIST:EIO;
    assert(reportError==expectedError&&reportStage==failedStage&&receipt.attempts==0);
    assert(row(16).find("SD: "+failedStage+" ("+std::to_string(expectedError)+")")==0);
    assert(row(16).find("S325")==std::string::npos&&!fs::exists(base+"/S3250001.TXT"));
    if(exhausted)assert(lastReport.empty()&&receipt.error==EEXIST);
    else assert(lastReport=="SD error"&&!receipt.bytes&&!receipt.crc&&!reportMs);
    assert(readFile(base+"/"+previous)==first);
    unchanged();

    // Same calls as SaveReport in main.cpp. No new selection or suite run.
    sdReady=true;
    if(exhausted){base=firstDir+"-fresh";assert(fs::create_directory(base));}
    const auto before=picks;
    const auto result=currentReport();
    assert(report());resultView();
    assert(picks==before&&lastReport=="B3250000.TXT"&&cart.readback.passed);
    const auto manual=verifyReceipt(false);
    assert(readFile(base+"/R3250000.TXT")==manual);
    assert(manual==result&&manual.find("SESSION_REPORT=FAIL\n")!=std::string::npos);
    assert(manual.find("SESSION_SD_last=T3250019.TXT\n")!=std::string::npos);
    assert(readFile(firstDir+"/S3250000.TXT")==first&&readFile(firstDir+"/"+previous)==first);
    assert(!fs::exists(base+"/T3250020.TXT"));
    unchanged();

    run(SessionMode::Review);
    if(exhausted){
        assert(cart.session.priorName.empty()&&!cart.session.priorValid&&!cart.readback.attempted);
        assert(cart.session.sdError==ENOENT&&!cart.session.sdPassed);
        base=firstDir;
        run(SessionMode::Review);
    }
    assert(cart.session.priorName==previous&&cart.session.sdFile==oldBatch);
    assert(cart.session.priorMatched&&cart.session.sdVerified==10&&cart.readback.passed);
    assert(readFile(firstDir+"/"+previous)==first);
    unchanged();
    printf("PASS SD-01 %s: %s -> B325 + R325; Y %suses %s / %s, no cart writes\n",
           ru?"RU":"EN",failedStage.c_str(),exhausted?"finds no suite in fresh dir, original dir ":"",
           previous,oldBatch.c_str());
}
int main(int argc,char** argv){
    char root[]="/tmp/b319-session-XXXXXX";assert(mkdtemp(root));base=root;
    auto cwd=fs::current_path();
    clockOk=sdReady=true;clockSampleMs=63;
    bus.maker=1;bus.device=0x227e;bus.ext1=0x2221;bus.ext2=0x2201;cfiTable(bus.cfi,24);
    std::vector<uint8_t> data(8*MiB);
    if(argc==2){
        auto raw=readFile(argv[1]);assert(raw.size()==data.size());std::copy(raw.begin(),raw.end(),data.begin());
    }else{
        for(size_t i=0;i<data.size();++i)data[i]=uint8_t(i*23+(i>>16));
        header(data);memcpy(data.data()+500,"SRAM_V113",9);
    }
    choice=base+"/source.gba";
    std::ofstream(choice,std::ios::binary).write((const char*)data.data(),data.size());
    // Every A/B/X/Y combination, both languages and clock/bus fault states.
    // Priority: B cancels; A/Y read-only win over X; X needs both safety gates.
    const auto selectedPath=choice;choice.clear();
    unsigned dispatchCases=0;
    for(bool language:{false,true})for(bool clock:{false,true})for(bool busFault:{false,true}){
        ru=language;clockOk=clock;fault=busFault;
        for(unsigned mask=0;mask<16;++mask){
            unsigned k=(mask&1?KEY_A:0)|(mask&2?KEY_B:0)|(mask&4?KEY_X:0)|(mask&8?KEY_Y:0);
            const bool readOnly=!(k&KEY_B)&&(k&(KEY_A|KEY_Y));
            const bool write=!(k&KEY_B)&&!readOnly&&(k&KEY_X);
            const bool shouldPick=!busFault&&(readOnly||(write&&clock));
            requireConsent=write;
            const auto before=picks, oldRom=bus.romWrites, oldSave=bus.saveWrites;
            const auto oldFilename=filename;
            const auto oldMode=runMode;
            tapMenuKey(k);suiteMenu();
            assert(!keyPending&&keyFrames==(k==0||(write&&(!clock||busFault))?2u:1u));
            assert(picks==before+unsigned(shouldPick));
            assert(bus.romWrites==oldRom&&bus.saveWrites==oldSave);
            assert(filename==oldFilename&&runMode==oldMode);
            ++dispatchCases;
        }
    }
    assert(dispatchCases==128);
    printf("PASS suite menu dispatch: %u RU/EN key masks, clock/fault states, cancelled picker and no writes\n",dispatchCases);
    picks=0;choice=selectedPath;ru=true;clockOk=true;fault=false;
    // No write when picker cancelled, clock failed, or bus is not restored.
    auto chosen=choice;choice.clear();requireConsent=true;
    runSession(SessionMode::SuiteWrite);choice=chosen;
    clockOk=false;runSession(SessionMode::SuiteWrite);clockOk=true;
    fault=true;runSession(SessionMode::SuiteWrite);fault=false;
    assert(!bus.romWrites&&!bus.saveWrites&&picks==1);
    // Reserving the final test file prevents a fresh SD batch.
    std::ofstream(base+"/T3259999.TXT").close();
    run(SessionMode::SuiteWrite,true);
    assert(lastAlert==Alert::Error);
    assert(!bus.romWrites&&!bus.saveWrites&&!cart.session.sdPassed&&!cart.commanded);
    assert(readFile(base+"/"+lastReport).find("SESSION_checks=FAIL")!=std::string::npos);
    fs::remove(base+"/T3259999.TXT");
    // Complete integration path, no cold boot or hardware result implied.
    run(SessionMode::SuiteWrite,true);
    assert(cart.session.sdPassed&&cart.session.sdVerified==10&&cart.programmed&&cart.readback.passed);
    assert(lastAlert==Alert::Done);
    assert(cart.timing.erases==192&&cart.norDisjointMarkers&&cart.session.sdCreated==10);
    assert(!reportError&&quickDash.completed()&&cart.readback.checkedBytes==data.size());
    // 192 blank checks, 64 written sectors, 64 final comparisons.
    assert(bus.spans==320&&bus.spanReads==320u*65536u);
    printf("PASS PERF-03 session: %u halfword reads in %u spans\n",bus.spanReads,bus.spans);
    if(argc==2)assert(selected.crc==0xa0bb36ab);
    const auto written=readFile(base+"/"+lastReport);
    assert(written.find("SESSION_checks=PASS")!=std::string::npos&&written.find("SESSION_WRITE=PASS")!=std::string::npos);
    assert(written.find("SESSION_REPORT=RUNNING")!=std::string::npos&&written.find("REPORT_END\n")!=std::string::npos);
    run(SessionMode::Review);
    assert(cart.session.priorValid&&cart.session.priorMatched&&cart.readback.passed);
    assert(readFile(base+"/"+lastReport).find("PREVIOUS_ERASE_verified_count=192")!=std::string::npos);
    // Read-only report after a write must never inherit a PASS for NOR/SAVE.
    ru=false;run(SessionMode::SuiteRead);
    assert(cart.readback.passed&&cart.session.sdPassed&&row(0).find("Combined verification")==0);
    auto body=readFile(base+"/"+lastReport);
    for(auto expected:{"SESSION_WRITE=SKIP","SESSION_READBACK=PASS","ROM_program_verified=0","SAVE_test_attempted=0","ROM_test_attempted=0","command_probe=0","SESSION_SD_rechecked=10","SESSION_checks=PASS"})
        assert(body.find(expected)!=std::string::npos);
    assert(row(2).find("Read SD")==0&&row(3).find("Compare ROM/CRC")==0&&row(4).find("SD report")==0);
    assert(row(13).find("All stages passed")==0);
    assert(cart.romTest.passed&&cart.save.tested); // no change to existing eligibility
    const auto suiteName=lastReport;
    assert(suiteName=="S3250002.TXT");
    // Review uses prior suite data even if an unrelated SD batch is newer.
    Receipt batch;unsigned count=0;assert(sdBatch(base+"/",true,batch,count));
    auto initialCart=cart;cart=Cart{}; // simulate fresh in-memory state
    run(SessionMode::Review);
    assert(cart.session.priorValid&&cart.session.priorMatched&&cart.session.sdVerified==10&&cart.readback.passed);
    auto reviewed=readFile(base+"/"+lastReport);
    assert(reviewed.find("PREVIOUS_report="+suiteName)!=std::string::npos);
    assert(reviewed.find("PREVIOUS_READBACK_checked_bytes=8388608")!=std::string::npos);
    assert(lastReport.substr(0,4)=="B325");
    // Contradictions are rejected even when the body CRC was recomputed.
    for(auto key:{"SESSION_SD_error","SESSION_SD_attempted","SESSION_SD_stage","READBACK_attempted","READBACK_first_bad","READBACK_checked_bytes","READBACK_cart_crc","SESSION_SD_created","SESSION_WRITE","READBACK_bad_bytes","ROM_crc","SESSION_checks","SESSION_SD_last","SAVE_test_passes"}){
        auto changed=body.substr(0,body.rfind("BODY_CRC32="));
        auto marker=std::string("\n")+key+"=";
        auto where=changed.find(marker);assert(where!=std::string::npos);where+=marker.size();
        changed.replace(where,changed.find('\n',where)-where,"99999999999");
        char end[64];snprintf(end,sizeof end,"BODY_CRC32=%08X\nREPORT_END\n",crc32Update(0xffffffffu,(const uint8_t*)changed.data(),changed.size())^0xffffffffu);
        std::ofstream(base+"/S3250003.TXT",std::ios::binary)<<changed<<end;
        run(SessionMode::Review);
        assert(!cart.session.priorValid&&!cart.session.sdPassed&&!cart.readback.attempted&&cart.session.priorSummary.empty());
        assert(cart.session.sdError==EINVAL);
    }
    fs::remove(base+"/S3250003.TXT");
    // Wrong selected file may not be treated as the ROM of the last suite.
    {std::fstream x(choice,std::ios::binary|std::ios::in|std::ios::out);x.seekp(5000);x.put(char(data[5000]^1));}
    run(SessionMode::Review);
    assert(!cart.session.priorMatched&&!cart.readback.attempted&&cart.session.priorValid);
    {std::fstream x(choice,std::ios::binary|std::ios::in|std::ios::out);x.seekp(5000);x.put(char(data[5000]));}
    // Do not fall back to older passing reports on a CRC error or truncation.
    {std::fstream x(base+"/"+suiteName,std::ios::binary|std::ios::in|std::ios::out);x.seekp(100);x.put(char(body[100]^1));}
    run(SessionMode::Review);
    assert(!cart.session.priorValid&&!cart.session.sdPassed&&!cart.readback.attempted);
    std::ofstream(base+"/"+suiteName,std::ios::binary).write(body.data(),body.size());
    std::ofstream(base+"/S3250003.TXT")<<"incomplete";
    run(SessionMode::Review);assert(!cart.session.priorValid&&cart.session.priorName=="S3250003.TXT");
    fs::remove(base+"/S3250003.TXT");
    fs::remove(base+"/T3250012.TXT");
    run(SessionMode::Review);
    assert(cart.session.priorValid&&!cart.session.sdPassed&&cart.session.sdVerified==2&&!cart.readback.attempted);
    cart=initialCart;
    assert(diskCrc("123456789")==0xcbf43926u);
    for(bool language:{true,false})for(bool exhausted:{false,true})
        reportRecovery(root,language,exhausted);
    base=root;ru=false;cart=initialCart;
    // Explicit compare reports the exact first byte, no second screen.
    bus.rom.back()^=1;bus.rom[data.size()/2-1]^=0x100;
    run(SessionMode::Compare);
    assert(!cart.readback.passed&&cart.readback.firstBad==data.size()-1&&cart.readback.badBytes==1);
    assert(row(10).find("First mismatch: 007FFFFF")==0);
    assert(readFile(base+"/"+lastReport).find("SESSION_checks=FAIL")!=std::string::npos);
    // Unreadable source still produces a diagnostic with no stale CRC.
    choice=base+"/absent.gba";run(SessionMode::Compare);
    assert(!cart.readback.attempted&&!hasRom&&!reportError);
    assert(readFile(base+"/"+lastReport).find("SESSION_FILE_READ=FAIL")!=std::string::npos);
    // Standalone analysis keeps one screen and discards stale success on errors.
    choice=chosen;requireConsent=false;
    auto oldWrites=bus.romWrites,oldSaves=bus.saveWrites;
    for(bool language:{true,false}){
        ru=language;clears=0;
        assert(pickRom()&&hasRom&&clears==1&&row(7).find("100%")!=std::string::npos);
        assert(row(11).find("CRC32: ")==0&&row(12).find("SAVE: SRAM/FRAM")==0);
        assert(row(18).find("A/B:")==0&&lastReport.empty()&&!receipt.bytes);
        assert(!cart.readback.attempted&&currentReport().find("SESSION_FILE_READ=PASS")!=std::string::npos);
    }
    choice.clear();clears=0;assert(!pickRom()&&hasRom&&!clears);
    choice=base+"/broken.gba";
    for(int size:{-1,15,256}){
        if(size>=0)std::ofstream(choice,std::ios::binary)<<std::string(size,'!');
        clears=0;assert(!pickRom()&&clears==1&&!hasRom&&!selected.crc);
        assert(row(9).find(size<0?"File open failed":size==15?"Invalid size":"Invalid header")==0);
        assert(row(11).find("CRC32")==std::string::npos&&currentReport().find("SESSION_FILE_READ=FAIL")!=std::string::npos);
    }
    // Valid headers with unresolved, conflicting or RTC markers do not authorize writes.
    for(std::string marker:{"","EEPROM_V123","SRAM_V113 FLASH_V123","SRAM_V113 SIIRTC_V001"}){
        std::vector<uint8_t> fixture(1024,0);header(fixture);
        memcpy(fixture.data()+600,marker.data(),marker.size());
        std::ofstream(choice,std::ios::binary).write((const char*)fixture.data(),fixture.size());
        clears=0;assert(pickRom()&&clears==1&&!canProgram(cart,selected));
        if(marker.find("SIIRTC")!=std::string::npos)assert(row(15).find("RTC: write blocked")==0);
        else if(marker.find("EEPROM")==0)assert(row(12).find("SAVE: EEPROM size unknown")==0);
        else assert(row(14).find("SAVE type unknown")==0);
    }
    assert(oldWrites==bus.romWrites&&oldSaves==bus.saveWrites);
    puts("PASS standalone analysis RU/EN, one screen, CRC, SAVE marker, cancel, missing, short, invalid header, unknown, conflicting, EEPROM and RTC");
    // B during automatic preflight must not touch the bus or leave a PASS.
    choice=chosen;ru=false;fakeKey=KEY_B;
    run(SessionMode::QuickWrite,true);
    assert(writeStop.stopped&&!writing&&!cart.programmed&&!cart.romTest.passed);
    assert(row(13).find("Stopped by B")==0&&lastAlert==Alert::Cancelled);
    assert(bus.romWrites==oldWrites&&bus.saveWrites==oldSaves);
    assert(readFile(base+"/"+lastReport).find("operation=cancelled by B")!=std::string::npos);
    assert(readFile(base+"/"+lastReport).find("SESSION_checks=FAIL")!=std::string::npos);
    // A new request must start clean, and report failure overrides the cancel sound.
    sdReady=false;fakeKey=KEY_B;run(SessionMode::QuickWrite,true);
    assert(writeStop.stopped&&lastAlert==Alert::Error&&reportError);
    choice=base+"/missing.gba";run(SessionMode::QuickWrite,true);
    assert(!writeStop.requested&&!writeStop.stopped&&lastAlert==Alert::Error);
    assert(bus.romWrites==oldWrites&&bus.saveWrites==oldSaves);
    puts("PASS B cancellation, fresh state, no stale success, 1/2/3 PCM pulses, report failure priority");
    // A successful manual report may not turn failed programming into a ready cue.
    writeStop={};notifyWrite(false,true);assert(lastAlert==Alert::Error);
    notifyWrite(true,false);assert(lastAlert==Alert::Error);
    // SD receipt failure must not leave a previous success on screen.
    sdReady=false;run(SessionMode::Compare);assert(reportError&&!receipt.bytes&&reportMs==0);
    assert(quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed);
    fs::current_path(cwd);fs::remove_all(root);
    puts("PASS production sessions: 8 MiB, 192 simulated erases, single screen RU/EN, review prior batch/CRC/truncation/changed ROM, SD failure stops before commands, no stale test/receipt, mismatch and bad source");
}
