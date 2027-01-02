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
#include <map>
#include <unistd.h>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"
#include <nds.h>
struct SessionBus:FakeBus{
    using FakeBus::FakeBus;
    uint32_t spans=0,spanReads=0,cancelErase=0;
    bool cancelLastReadback=false,finalReadbackKey=false;
    enum ReadbackFault { ReadbackHealthy, ReadbackCorrupt, ReadbackGrowSource };
    ReadbackFault readbackFault=ReadbackHealthy;
    bool readbackFaultHit=false;
    unsigned postVerifyRomWrites=0,postVerifySaveWrites=0;
    unsigned finalReadbackRomWrites=0,finalReadbackSaveWrites=0;
    uint16_t readRom(uint32_t w) override;
    // QA-06: latch B at an actual SAVE command/verification boundary.
    unsigned allSaveReads=0;
    bool initArmed=false,initManual=false,initFault=false,initKeySent=false;
    enum InitKey { NoInitKey, FirstInitWrite, LastInitRead } initKey=NoInitKey;
    unsigned initWrites=0,initReads=0,initRomWrites=0;
    bool inInit()const;
    uint8_t readSave(uint32_t a) override;
    void writeSave(uint32_t a,uint8_t v) override;
    // QA-08: serial EEPROM model, checks complete command/response pairs.
    enum EePoint { EeNone, EeWrite, EeReady, EeReadRequest, EeReadResponse };
    enum EeFault { EeHealthy, EeTransport, EeMismatch };
    std::vector<uint8_t> ee;
    unsigned eeAddress=0,eeWritten=0,eeReadyCount=0,eeRequests=0,eeResponses=0,eeRomWrites=0;
    bool eeArmed=false,eeKey=false,eeLast=false,eeHit=false;
    EePoint eePoint=EeNone,eePending=EeNone;
    EeFault eeFault=EeHealthy;
    bool eeEvent(EePoint point,unsigned block);
    bool eepromWriteBits(const uint16_t*,size_t) override;
    bool eepromReadBits(uint16_t*,size_t) override;
    bool eepromReady() override;
    bool appendOnFinalVerify=false,sourceAppended=false;
    unsigned lastVerifySaveWrites=0,lastVerifyRomWrites=0;
    void mutateSource(uint32_t start,uint32_t words,const uint8_t* expected);
    bool matchesRom(uint32_t start,uint32_t words,const uint8_t* expected) override{
        if(!expected&&erasures==cancelErase&&cancelErase)fakeKey=KEY_B;
        ++spans;
        const volatile uint16_t* slot=rom.data();
        const bool matches=compareRomWords(start,words,expected,[&](uint32_t w){
            assert(w<rom.size());++spanReads;return slot[w];
        });
        if(matches&&appendOnFinalVerify)mutateSource(start,words,expected);
        return matches;
    }
};
static SessionBus bus(16*MiB);
unsigned fakeKey=0;
static unsigned scriptedKey=0, keyFrames=0;
static bool keyPending=false, exitByStart=false;
static std::vector<unsigned> exitKeys;
static unsigned exitKeyIndex=0;
static bool scriptedExit=false;
static void (*beforeScriptedKey)(unsigned)=nullptr;
unsigned nextFakeKey(){
    // Bound accidental UI loops so a broken cancel path fails deterministically.
    assert(++keyFrames<4096);
    if(scriptedExit&&exitKeyIndex<exitKeys.size()){
        const unsigned k=exitKeys[exitKeyIndex++];if(beforeScriptedKey)beforeScriptedKey(k);return k;
    }
    if(keyPending){keyPending=false;return scriptedKey;}
    if(exitByStart)return KEY_START;
    return 2; // KEY_B: default exit from result or blocked-message screen
}
static void tapMenuKey(unsigned k){scriptedKey=k;keyPending=true;keyFrames=0;}
#include "../arm9/source/main.cpp"
bool SessionBus::inInit()const{
    return initArmed&&writing&&(initManual||quickDash.lines[unsigned(QuickStage::Init)].state==QuickState::Running);
}
void SessionBus::writeSave(uint32_t a,uint8_t v){
    FakeBus::writeSave(a,v);
    if(!inInit())return;
    if(!initWrites){
        initRomWrites=romWrites;
        if(initFault)badSaveAddr=1;
        if(initKey==FirstInitWrite){fakeKey=KEY_B;initKeySent=true;}
    }
    ++initWrites;
}
uint8_t SessionBus::readSave(uint32_t a){
    ++allSaveReads;
    auto v=FakeBus::readSave(a);
    if(inInit()&&initWrites){
        ++initReads;
        if(initKey==LastInitRead&&a==SaveWindow-1){fakeKey=KEY_B;initKeySent=true;}
    }
    return v;
}
bool SessionBus::eeEvent(EePoint point,unsigned block){
    if(!eeArmed||!writing||point!=eePoint||block!=(eeLast?ee.size()/8-1:0))return false;
    assert(!eeHit);eeHit=true;
    if(eeKey)fakeKey=KEY_B;
    return eeFault!=EeHealthy;
}
bool SessionBus::eepromWriteBits(const uint16_t* bits,size_t n){
    assert(!ee.empty()&&eePending==EeNone);
    const unsigned w=ee.size()==512?6:14;
    assert(bits[0]==1&&bits[n-1]==0&&n==(bits[1]?w+3:w+67));
    unsigned block=0;
    for(unsigned i=0;i<w;++i){assert(bits[2+i]<=1);block=(block<<1)|bits[2+i];}
    assert(block<ee.size()/8);eeAddress=block;
    if(bits[1]){
        if(eeArmed){assert(block==eeRequests++&&eeReadyCount==ee.size()/8);
            if(eeEvent(EeReadRequest,block))return false;}
        eePending=EeReadResponse;return true;
    }
    if(eeArmed){
        if(!eeWritten)eeRomWrites=romWrites;
        assert(block==eeWritten++&&eeReadyCount==block&&!eeRequests);
        if(eeEvent(EeWrite,block))return false;
    }
    for(unsigned i=0;i<8;++i){uint8_t v=0;for(unsigned j=0;j<8;++j)v=(v<<1)|bits[2+w+i*8+j];ee[block*8+i]=v;}
    eePending=EeReady;return true;
}
bool SessionBus::eepromReady(){
    assert(eePending==EeReady);eePending=EeNone;
    if(eeArmed){assert(eeAddress==eeReadyCount++);return !eeEvent(EeReady,eeAddress);}
    return true;
}
bool SessionBus::eepromReadBits(uint16_t* bits,size_t n){
    assert(eePending==EeReadResponse&&n==68);eePending=EeNone;
    bool fault=false;
    if(eeArmed){assert(eeAddress==eeResponses++);fault=eeEvent(EeReadResponse,eeAddress);}
    if(fault&&eeFault==EeTransport)return false;
    std::fill(bits,bits+4,0);
    for(unsigned i=0;i<64;++i)bits[4+i]=(ee[eeAddress*8+i/8]>>(7-i%8))&1;
    if(fault)bits[4]^=1;
    return true;
}
uint16_t SessionBus::readRom(uint32_t w){
    if(readbackFault!=ReadbackHealthy&&writing&&
       quickDash.lines[unsigned(QuickStage::Readback)].state==QuickState::Running&&w==1024){
        assert(!readbackFaultHit);readbackFaultHit=true;
        postVerifyRomWrites=romWrites;postVerifySaveWrites=saveWrites;
        if(readbackFault==ReadbackCorrupt)rom[w]^=1;
        else{
            std::ofstream append(filename,std::ios::binary|std::ios::app);
            append.put('!');append.close();assert(append);
        }
        readbackFault=ReadbackHealthy;
    }
    const auto value=FakeBus::readRom(w);
    if(cancelLastReadback&&writing&&quickDash.lines[unsigned(QuickStage::Readback)].state==QuickState::Running
       &&selected.bytes&&w==(selected.bytes-1)/2){
        assert(!finalReadbackKey);
        finalReadbackKey=true;cancelLastReadback=false;
        finalReadbackRomWrites=romWrites;finalReadbackSaveWrites=saveWrites;
        fakeKey=KEY_B;
    }
    return value;
}
void SessionBus::mutateSource(uint32_t start,uint32_t words,const uint8_t* expected){
    if(!expected||!writing||quickDash.lines[unsigned(QuickStage::Verify)].state!=QuickState::Running
       ||start+words<(selected.bytes+1)/2)return;
    assert(!sourceAppended);
    std::ofstream append(filename,std::ios::binary|std::ios::app);assert(append);
    append.put('x');append.close();assert(append);
    sourceAppended=true;appendOnFinalVerify=false;
    lastVerifySaveWrites=saveWrites;lastVerifyRomWrites=romWrites;
}
#include "sd_exit_io.h"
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
static unsigned toggleCalls=0;
void toggleScreens(){++toggleCalls;}
unsigned screenSwitchCount(){return 0;}
bool russianUi(){return ru;}
void toggleLanguage(){ru=!ru;}
const char* tr(const char* a,const char* b){return ru?a:b;}
static unsigned liveCounts=0;
static std::string row(unsigned y);
static std::string screenLine(const char* text){
    uint16_t cells[64];std::fill_n(cells,64,32);
    b2sui::Screen screen{cells};
    b2sui::render(screen,text);
    assert(screen.y==0&&screen.x<=32);
    return std::string(cells,cells+32);
}
static void checkNorScope(){
    assert(row(16)==screenLine(ru?"Проверка всех секторов NOR":"Checking all NOR sectors"));
    assert(row(14)==screenLine(ru?"Не отключать питание":"Do not power off"));
    assert(row(15)==screenLine(ru?"B: остановить без отката":"B: stop (no rollback)"));
    assert(row(17)==std::string(32,' '));
}
static bool cancelBeforeManualInit=false;
int printBottom(const char* fmt,...){
    char buf[2048];va_list args;va_start(args,fmt);int n=vsnprintf(buf,sizeof(buf),fmt,args);va_end(args);
    assert(n>=0&&n<int(sizeof(buf)));if(strstr(buf,"\x1b[2J"))++clears;
    b2sui::render(bottom,buf);
    if(cancelBeforeManualInit&&writing&&strstr(buf,"Initializing SAVE")){
        cancelBeforeManualInit=false;fakeKey=KEY_B;
    }
    if(writing&&!strncmp(buf,"\x1b[12;22H",8)){
        unsigned done,total;
        assert(sscanf(buf+8,"%u/%u",&done,&total)==2&&total==128);
        assert(done==liveCounts%129);
        assert(quickDash.lines[unsigned(QuickStage::Nor)].state==QuickState::Running);
        if(runMode==SessionMode::QuickWrite&&selected.bytes==56584&&
           !writeStop.requested&&(done==0||done==64||done==128))checkNorScope();
        ++liveCounts;
    }
    return n;
}
static bool omitIntent=false;
std::string browseForFile(const std::vector<std::string>&,uint32_t,bool,bool destructive,QuickChoice* intent){
    if(intent){
        assert(destructive&&*intent==QuickChoice::None);
        if(!omitIntent&&!choice.empty())*intent=QuickChoice::Direct;
    }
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
    assert(cart.session.quickDirect==(m==SessionMode::QuickWrite));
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
    assert(cart.readback.passed&&cart.session.sdPassed&&lastReport=="S6090000.TXT");
    const auto first=verifyReceipt(true);
    const auto oldBatch=cart.session.sdFile;
    assert(oldBatch=="T6090009.TXT");
    unchanged();

    // Reserve the last number with a valid earlier suite. In the other case
    // only the final report's mount flag is off, not the host filesystem.
    const auto previous=exhausted?"S6099999.TXT":"S6090000.TXT";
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
    expectLine(17,ru?"Y: Сохранить копию TXT (B/R)":"Y: Save TXT copy (B/R)");
    assert(row(18).find("START:")!=std::string::npos);
    assert(cart.readback.passed&&cart.session.sdPassed&&cart.session.sdFile=="T6090019.TXT");
    assert(quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed);
    const auto failedStage=std::string(exhausted?"no free name":"not mounted");
    const int expectedError=exhausted?EEXIST:EIO;
    assert(reportError==expectedError&&reportStage==failedStage&&receipt.attempts==0);
    assert(row(16).find("SD: "+failedStage+" ("+std::to_string(expectedError)+")")==0);
    assert(row(16).find("S609")==std::string::npos&&!fs::exists(base+"/S6090001.TXT"));
    if(exhausted)assert(lastReport.empty()&&receipt.error==EEXIST);
    else assert(lastReport=="SD error"&&!receipt.bytes&&!receipt.crc&&!reportMs);
    assert(readFile(base+"/"+previous)==first);
    unchanged();

    // Same calls as SaveReport in main.cpp. No new selection or suite run.
    sdReady=true;
    if(exhausted){base=firstDir+"-fresh";assert(fs::create_directory(base));}
    const auto before=picks;
    const auto result=currentReport("FAIL");
    assert(saveReportCopy());resultView();
    assert(picks==before&&lastReport=="B6090000.TXT"&&cart.readback.passed);
    const auto manual=verifyReceipt(false);
    assert(readFile(base+"/R6090000.TXT")==manual);
    assert(manual==result&&manual.find("SESSION_REPORT=FAIL\n")!=std::string::npos&&manual.find("REPORT_initial=FAIL\n")!=std::string::npos);
    assert(manual.find("SESSION_SD_last=T6090019.TXT\n")!=std::string::npos);
    assert(readFile(firstDir+"/S6090000.TXT")==first&&readFile(firstDir+"/"+previous)==first);
    assert(!fs::exists(base+"/T6090020.TXT"));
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
    printf("PASS SD-01 %s: %s -> B609 + R609; Y %suses %s / %s, no cart writes\n",
           ru?"RU":"EN",failedStage.c_str(),exhausted?"finds no suite in fresh dir, original dir ":"",
           previous,oldBatch.c_str());
}
static void checkNorLine(){
    const auto rom=bus.romWrites,save=bus.saveWrites;
    const char* labels[][2]={{"Стир. + метки 1","Erase + marks 1"},{"Метки 1","Markers 1"},
        {"Метки 2","Markers 2"},{"Стир. + метки 2","Erase + marks 2"},
        {"Проверка адресов NOR","Checking NOR addresses"},{"Сверка NOR","Verify NOR"}};
    for(bool language:{true,false})for(auto mode:{SessionMode::QuickWrite,SessionMode::SuiteWrite}){
        ru=language;runMode=mode;quickDash.prepare(mode);quickDrawAll();
        quickEvent(QuickStage::Nor,QuickState::Running);
        iprintf("\x1b[13;0HETA\x1b[15;0HB: stop");
        const auto before=clears;
        for(unsigned n=0;n<6;++n){
            const auto step=NorStep(n);
            const bool mapping=step==NorStep::Mapping;
            quickNorDetail(step,0,mapping?0:1024);
            uint16_t cells[64];std::fill_n(cells,64,32);
            b2sui::Screen screen{cells};
            b2sui::render(screen,labels[n][ru?0:1]);
            if(!mapping){
                screen.x=16;b2sui::render(screen,ru?"сект.":"sect.");
                screen.x=22;b2sui::render(screen,"   0/1024");
            }
            assert(row(12)==std::string(cells,cells+32));
            if(!mapping){
                quickNorDetail(step,1,1024);
                assert(row(12).substr(22)=="   1/1024 ");
                quickNorDetail(step,1024,1024);
                assert(row(12).substr(22)=="1024/1024 ");
            }
            assert(clears==before&&row(13).find("ETA")==0&&row(15).find("B: stop")==0);
        }
        quickEvent(QuickStage::Nor,QuickState::Passed);
        assert(row(12)==std::string(32,' '));
    }
    runMode=SessionMode::SuiteRead;quickDash.prepare(runMode);
    quickNorDetail(NorStep::Verify,0,128);
    assert(row(12)==std::string(32,' ')&&bus.romWrites==rom&&bus.saveWrites==save);
    puts("PASS UI-331: RU/EN 32 cells, 1024 sectors, no spill, no redraw of dashboard or writes");
}
static void checkQuickNorProgress(){
    clockOk=true;
    for(bool language:{false,true}){
        ru=language;runMode=SessionMode::QuickWrite;
        quickDash.prepare(runMode);quickDrawAll();beginWrite();
        const auto before=clears, switches=toggleCalls;
        liveCounts=0;
        quickEvent(QuickStage::Nor,QuickState::Running);
        const auto start=quickStart[unsigned(QuickStage::Nor)];
        for(unsigned i=0;i<=64;++i){
            hostTicks()=start+i*1000;
            quickNorDetail(NorStep::EraseMark,i,128);
            if(i==0||i==64)checkNorScope();
        }
        assert(row(12).find("64/128")!=std::string::npos);
        assert(row(13).find("~01:04")!=std::string::npos);
        fakeKey=KEY_SELECT;quickProgress("NOR MARK",64,384);
        assert(toggleCalls==switches+1&&clears==before);
        checkNorScope();
        quickEvent(QuickStage::Nor,QuickState::Passed);
        quickEvent(QuickStage::Write,QuickState::Running);
        assert(row(16)==std::string(32,' ')&&row(13)==std::string(32,' '));
        assert(row(15).find("B:")==0&&clears==before);
        finishWrite();liveCounts=0;

        quickDash.prepare(runMode);quickDrawAll();beginWrite();
        quickEvent(QuickStage::Nor,QuickState::Running);
        fakeKey=KEY_B;quickProgress("NOR MARK",0,384);
        assert(writeStop.requested&&row(15)==screenLine(ru?"Остановка...":"Stopping..."));
        finishWrite();quickDash.abort();
        quickEvent(QuickStage::Report,QuickState::Running);
        assert(row(16)==std::string(32,' '));
        writeStop={};
    }
    clockOk=false;
    puts("PASS M04-02: RU/EN NOR scope, 32 cells, sector 0/64, ETA, SELECT, B, write and report transitions");
}
static void checkNorEta(){
    NorPassEta eta;
    assert(!eta.sample(0,128,0)&&!eta.sample(3,128,3000));
    assert(eta.sample(4,128,4000)==124);
    assert(!eta.sample(0,128,128000)&&!eta.sample(4,128,128499));
    assert(eta.sample(5,128,128500)==13);
    assert(!eta.sample(6,64,128600)&&!eta.sample(7,128,128700));
    assert(!eta.sample(0,128,5)&&!eta.sample(4,128,4));
    assert(!eta.sample(0,128,0)&&!eta.sample(128,128,128000));
    const auto save=bus.saveWrites,rom=bus.romWrites;
    clockOk=true;
    for(bool language:{false,true})for(auto mode:{SessionMode::QuickWrite,SessionMode::SuiteWrite}){
        ru=language;runMode=mode;quickDash.prepare(mode);quickDrawAll();
        quickEvent(QuickStage::Nor,QuickState::Running);
        auto start=quickStart[unsigned(QuickStage::Nor)];
        auto detail=[&](uint32_t ms,NorStep phase,uint32_t done,uint32_t total){
            hostTicks()=start+ms-1;
            quickNorDetail(phase,done,total);
        };
        const auto warning=row(14),button=row(15);
        detail(1,NorStep::EraseMark,0,128);
        detail(3001,NorStep::EraseMark,3,128);
        assert(row(13).substr(12)==std::string(20,' '));
        detail(4001,NorStep::EraseMark,4,128);
        quickProgress("NOR MARK",4,384);
        assert(row(13).find("NOR 00:04")==0&&row(13).find("~02:04")!=std::string::npos);
        assert(row(12).find("4/128")!=std::string::npos);
        detail(128001,NorStep::EraseMark,128,128);
        detail(128002,NorStep::Mapping,0,0);
        assert(row(13).find("NOR 02:08")==0&&row(13).find('~')==std::string::npos);
        detail(128003,NorStep::MarkSecond,0,64);
        detail(128503,NorStep::MarkSecond,5,64);
        quickProgress("NOR MARK",138,384);
        assert(row(13).find("~00:06")!=std::string::npos);
        detail(134403,NorStep::Verify,0,128);
        assert(row(13).find('~')==std::string::npos);
        detail(134903,NorStep::Verify,50,128);
        quickProgress("NOR MARK",306,384);
        assert(row(13).find("~00:01")!=std::string::npos);
        assert(row(14)==warning&&row(15)==button);
        beginWrite();fakeKey=KEY_B;quickProgress("NOR MARK",307,384);
        assert(writeStop.requested&&row(13)==std::string(32,' '));
        quickNorDetail(NorStep::Verify,52,128);
        assert(row(13)==std::string(32,' '));
        quickEvent(QuickStage::Nor,QuickState::Failed);
        writing=false;writeStop={};
    }
    clockOk=false;
    assert(bus.saveWrites==save&&bus.romWrites==rom);
    puts("PASS UI-332: per-pass ETA 124/6/1 s, 128/64/128 sectors, RU/EN, B, clock and stale resets");
}
static void checkStartExit(const std::string& root,const std::string& source){
    base=root+"/exit";assert(fs::create_directory(base));choice=source;
    const auto oldCart=cart;
    const auto oldRom=bus.romWrites,oldSave=bus.saveWrites,oldErase=bus.erasures;
    requireConsent=false;fault=false;clockOk=true;hostDevice.name="fat";
    beforeUnmount=[](){assert(watchExitIo&&exitHandles==0&&cartCloseCalls==1);};
    for(unsigned mode=0;mode<3;++mode){
        // Start A, then simulated restart and Y on the same files.
        // Third run has an exhausted S namespace and must show a report error.
        ru=mode!=1;sdReady=hostMounted=true;hostStuck=mode==1;
        assert(initSd(mode<2?KEY_L|KEY_R:0));
        closeRequested=false;cartCloseCalls=unmountCalls=keyFrames=exitIoCalls=exitHandles=exitKeyIndex=0;
        exitKeys={KEY_DOWN,KEY_DOWN,KEY_DOWN,KEY_DOWN,KEY_DOWN,KEY_A,
                  mode==1?KEY_Y:KEY_A,KEY_START};
        if(mode==2){std::ofstream(base+"/S6099999.TXT")<<"reserved";}
        cart=oldCart;scriptedExit=watchExitIo=true;
        runMenuAndClose(reportVolume(base));
        scriptedExit=watchExitIo=false;
        assert(closeRequested&&exitKeyIndex==exitKeys.size());
        assert(keyFrames==exitKeys.size()+240&&unmountCalls==1&&!sdReady);
        assert(exitIoCalls&&exitHandles==0&&hostMounted==(mode==1));
        assert(bus.romWrites==oldRom&&bus.saveWrites==oldSave&&bus.erasures==oldErase);
        if(mode<2){
            assert(cart.readback.passed&&cart.session.sdPassed&&exitReceiptAvailable());
            const auto name=lastReport,bytes=readFile(base+"/"+name);
            assert(name==(mode?"B6090000.TXT":"S6090000.TXT"));
            assert(bytes.find("SD_cache_mode=bypass\n")!=std::string::npos);
            if(mode)assert(bytes.find("PREVIOUS_SD_cache_mode=bypass\n")!=std::string::npos);
            assert(row(5).find(name)==0&&bytes.size()==receipt.bytes&&diskCrc(bytes)==receipt.crc);
            char line[32];snprintf(line,sizeof line,"%u B  CRC %08X",receipt.bytes,receipt.crc);
            assert(row(6).find(line)==0);
            if(mode)assert(cart.session.priorMatched&&readFile(base+"/R"+name.substr(1))==bytes);
        }else{
            assert(cart.readback.passed&&reportError==EEXIST&&!exitReceiptAvailable());
            assert(row(5).find("no free name")==0&&row(6).find("errno ")==0);
            assert(row(5).find("B609")==std::string::npos&&row(6).find("CRC")==std::string::npos);
        }
    }
    beforeUnmount=nullptr;
    // Actual menu denies QuickWrite and all advanced active actions in bypass.
    assert(initSd(KEY_L|KEY_R));sdReady=true;
    const auto before=picks,rom=bus.romWrites,save=bus.saveWrites;
    for(bool advanced:{false,true})for(unsigned i=0;i<b2sui::menuCount(advanced);++i){
        auto action=b2sui::menuItem(advanced,i).action;
        if(availableWithSdMode(action))continue;
        if(!hostMounted)assert(initSd(KEY_L|KEY_R));
        sdReady=true;
        unmountCalls=keyFrames=exitKeyIndex=0;exitKeys.clear();
        if(advanced){
            exitKeys.insert(exitKeys.end(),7,KEY_DOWN);exitKeys.push_back(KEY_A);
        }
        exitKeys.insert(exitKeys.end(),i,KEY_DOWN);
        exitKeys.insert(exitKeys.end(),{KEY_A,KEY_B,KEY_B}); // dismiss blocked, exit
        if(advanced)exitKeys.push_back(KEY_B);
        scriptedExit=true;runMenuAndClose(reportVolume(base));scriptedExit=false;
        assert(exitKeyIndex==exitKeys.size()&&unmountCalls==1);
        assert(picks==before&&bus.romWrites==rom&&bus.saveWrites==save);
    }
    beforeUnmount=nullptr;
    assert(initSd(0));
    // Exit directly from main menu with no receipt; no report I/O.
    receipt={};lastReport.clear();reportError=0;reportStage="not requested";
    sdReady=hostMounted=true;hostStuck=false;cartCloseCalls=unmountCalls=keyFrames=exitIoCalls=exitHandles=exitKeyIndex=0;
    exitKeys={KEY_B};scriptedExit=watchExitIo=true;
    runMenuAndClose(reportVolume(base));
    scriptedExit=watchExitIo=false;
    assert(!closeRequested&&exitKeyIndex==1&&keyFrames==121&&unmountCalls==1&&!sdReady&&!hostMounted);
    assert(!exitIoCalls&&!exitHandles&&row(5)==std::string(32,' '));
    beforeUnmount=nullptr;cart=oldCart;base=root;sdReady=hostMounted=true;hostStuck=false;
    fakeKey=keyFrames=clears=0;closeRequested=false;ru=false;
    puts("PASS SD-09: actual menu A/Y + START, report error, menu B, receipt CRC, no file I/O after unmount or cart writes");
}
static void checkManualIdGuard(){
    using namespace b2sui;
    const auto oldCart=cart;
    const auto oldSave=bus.save;
    const auto oldRu=ru;
    assert(initSd(0));clockOk=true;fault=false;
    for(auto action:{Action::SaveAuto,Action::SaveFlash})
    for(unsigned size:{0u,32*KiB,64*KiB})
    for(bool stale:{false,true})for(bool russian:{false,true}){
        ru=russian;cart={};bus.save.assign(size,0x37);
        if(stale){
            cart.save.type=SaveType::Flash128K;cart.save.tested=true;
            cart.save.bytes=128*KiB;cart.saveTest.passed=true;
            cart.romTest.passed=true;
        }
        cart.session.sdFile="prior";
        const auto image=bus.save;
        const auto rom=bus.romWrites,saves=bus.saveWrites;
        exitKeys.clear();
        for(bool advanced:{false,true}){
            unsigned i=0;
            while(i<menuCount(advanced)&&menuItem(advanced,i).action!=(advanced?action:Action::Diagnostics)){
                exitKeys.push_back(KEY_DOWN);++i;
            }
            assert(i<menuCount(advanced));exitKeys.push_back(KEY_A);
        }
        exitKeys.insert(exitKeys.end(),{KEY_B,KEY_B,KEY_B});
        keyFrames=exitKeyIndex=0;scriptedExit=true;
        beforeScriptedKey=[](unsigned k){
            if(exitKeyIndex+2==exitKeys.size()){
                assert(k==KEY_B && row(0).find("SAVE:")==0);
                if(!ru)assert(row(1).find("No verified SAVE backup")==0);
            }
        };
        runMenuAndClose("");
        beforeScriptedKey=nullptr;scriptedExit=false;
        assert(exitKeyIndex==exitKeys.size() && cart.session.sdFile=="prior");
        assert(bus.romWrites==rom && bus.saveWrites==saves && bus.save==image);
    }
    bus.save=oldSave;cart=oldCart;ru=oldRu;clockOk=false;
    keyFrames=clears=exitKeyIndex=0;exitKeys.clear();
    puts("PASS #242: 24 manual Auto/FLASH blocks, unchanged SAVE and evidence");
}
static void checkCacheMode(){
    for(bool ok:{true,false}){
        hostMountOk=ok;
        for(unsigned held=0;held<1024;++held){
            defaultMountCalls=bypassMountCalls=0;
            const bool bypass=(held&(KEY_L|KEY_R))==(KEY_L|KEY_R);
            assert(initSd(held)==ok&&sdCacheBypass==bypass);
            assert(defaultMountCalls==unsigned(!bypass)&&bypassMountCalls==unsigned(bypass));
        }
    }
    hostMountOk=true;assert(initSd(KEY_L|KEY_R));
    // All menu actions, both normal and diagnostics. No active probes in bypass.
    using namespace b2sui;
    for(bool advanced:{false,true})for(unsigned i=0;i<menuCount(advanced);++i){
        const auto action=menuItem(advanced,i).action;
        const bool blocked=action==Action::QuickWrite||action==Action::ManualWrite||
            action==Action::Identify||action==Action::NorAddresses||action==Action::NorFull||
            action==Action::SaveAuto||action==Action::SaveSram||action==Action::SaveFlash||action==Action::SaveEeprom;
        assert(availableWithSdMode(action)==!blocked);
    }
    clockOk=true;fault=false;ru=false;
    menu(false,5);
    assert(row(12).find("A/Y: read only  X: blocked")==0);
    menu(false,4);
    assert(row(12).find("Unavailable with DVM cache off")==0&&row(18).find("ROM/SAVE writes blocked")==0);
    ru=true;
    const auto rom=bus.romWrites,save=bus.saveWrites,before=picks;
    for(auto mode:{SessionMode::SuiteWrite,SessionMode::QuickWrite})runSession(mode);
    tapMenuKey(KEY_X);suiteMenu();
    assert(!keyPending&&picks==before&&bus.romWrites==rom&&bus.saveWrites==save);
    assert(currentReport().find("SD_cache_mode=bypass\n")!=std::string::npos);
    assert(initSd(0)&&!sdCacheBypass&&currentReport().find("SD_cache_mode=default\n")!=std::string::npos);
    clockOk=false;fakeKey=keyFrames=clears=0;
    puts("PASS SD-11: 2048 startup key/failure cases, one mount, diagnostic actions gated, no fallback");
}
static void checkSdExit(){
    const auto oldRom=bus.romWrites,oldSave=bus.saveWrites;
    for(bool lang:{true,false}){
        ru=lang;hostDevice.name="fat";hostMounted=true;
        assert(reportVolume("fat:/games/sub")=="fat:");
        assert(reportVolume("/games")=="fat:"&&reportVolume("/")=="fat:");
        for(auto bad:{"sd:/other",":/bad","/bad:dir","fat0:/wrong"})
            assert(reportVolume(bad).empty());
        for(auto bad:{static_cast<const char*>(nullptr),"","fat:","bad/path"}){
            hostDevice.name=bad;assert(reportVolume("/").empty());
        }
        hostDevice.name="sd";
        const auto volume=reportVolume("sd:/");
        assert(volume=="sd:");
        auto check=[&](unsigned line,const char* text){
            uint16_t cells[b2sui::Cols*b2sui::Rows]={};
            std::fill_n(cells,b2sui::Cols*b2sui::Rows,32);
            b2sui::Screen screen{cells};b2sui::render(screen,text);
            assert(row(line)==std::string(cells,cells+32)&&cells[32]==32);
        };
        for(unsigned mode=0;mode<5;++mode){
            sdReady=mode!=4;hostMounted=mode!=3;hostStuck=mode==1;
            unmountCalls=keyFrames=0;
            finishSd(mode==2?"":volume);
            assert(!sdReady&&unmountCalls==unsigned(mode<2));
            assert(keyFrames==(mode==0?120u:240u));
            if(mode==0)check(0,tr("Том SD отключён.","SD volume detached."));
            else if(mode==1)check(0,tr("Том SD ещё подключён.","SD volume still mounted."));
            else check(0,tr("Том SD не определён.","SD volume unknown."));
            check(mode?2:1,tr("Проверьте TXT после перезапуска.","Recheck TXT after restart."));
            assert(closeSd(volume)==SdExit::Unknown&&unmountCalls==unsigned(mode<2));
        }
    }
    assert(bus.romWrites==oldRom&&bus.saveWrites==oldSave);
    hostDevice.name="fat";hostMounted=true;hostStuck=false;ru=true;
    fakeKey=keyFrames=clears=0;
    puts("PASS SD-08: named/default/missing volume, detached/stuck/skipped, RU/EN, one unmount, no cart writes");
}
// QA-05 targets the real UI path; inject only fclose of the chosen ROM.
static unsigned closeChecks=0,closeFailures=0,closeRomWrites=0,closeSaveWrites=0;
static void closeSnapshot(){closeRomWrites=bus.romWrites;closeSaveWrites=bus.saveWrites;}
static void armCloseFault(const std::string& source,int error=EIO){
    assert(!sourceFaultStream&&sourceFaultPath.empty());
    sourceFaultOpens=sourceFaultCloses=0;
    sourceFaultPath=source;sourceFaultErrno=error;sourceFaultHook=closeSnapshot;
}
static void closeCase(const char* what,bool expected){
    ++closeChecks;
    if(!expected){++closeFailures;fprintf(stderr,"FAIL QA-05 %s: operation=%s programmed=%d readback=%d alert=%d\n",
        what,cart.operation.c_str(),cart.programmed,cart.readback.passed,int(lastAlert));}
}
static bool closedOnce(){
    return sourceFaultOpens==1&&sourceFaultCloses==1&&sourceFaultPath.empty()&&!sourceFaultStream;
}
static bool reportHas(const std::string& b,const std::string& field){return b.find(field)!=std::string::npos;}
static void testSourceClose(const std::string& original){
    // A new small synthetic ROM, never the owner's input.
    choice=base+"/qa05.gba";std::vector<uint8_t> bytes(56584);
    for(unsigned i=0;i<bytes.size();++i)bytes[i]=uint8_t(1+i%251);
    header(bytes);memcpy(bytes.data()+512,"SRAM_V113",9);
    {std::ofstream out(choice,std::ios::binary);out.write((const char*)bytes.data(),bytes.size());assert(out);}
    auto small=choice;ru=false;sdReady=true;bus.cancelErase=0;
    for(bool buffered:{false,true}){
        cart=inspect(bus,true);assert(canTestNor(cart)&&canBuffer(cart));
        assert(testNorAuto(bus,cart,nullptr));
        cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
        auto* f=romFile(bytes);selected=analyzeRom(f);fclose(f);
        hasRom=selected.ok;assert(canProgram(cart,selected));filename=small;
        cart.session={};cart.readback={};
        armCloseFault(small);keyFrames=exitKeyIndex=0;
        exitKeys={KEY_A,buffered?KEY_X:KEY_A,KEY_B};scriptedExit=true;
        flash();scriptedExit=false;
        assert(exitKeyIndex==exitKeys.size()&&closedOnce());
        auto out=verifyReceipt(false);
        assert(reportHas(out,"SESSION_SOURCE_CLOSE=FAIL\n")&&reportHas(out,("SESSION_SOURCE_CLOSE_errno="+std::to_string(EIO)+"\n").c_str()));
        closeCase(buffered?"manual buffered":"manual word",!cart.programmed&&!cart.romTest.passed&&lastAlert==Alert::Error&&
            bus.saveWrites==closeSaveWrites&&bus.romWrites==closeRomWrites&&
            reportHas(out,"ROM_program_verified=0\n")&&reportHas(out,"operation=source close failed"));
    }
    // A full byte comparison remains factually successful; the session is not.
    armCloseFault(small,0);run(SessionMode::Compare);assert(closedOnce());
    auto compare=verifyReceipt(true);
    assert(reportHas(compare,"SESSION_SOURCE_CLOSE=FAIL\n")&&reportHas(compare,("SESSION_SOURCE_CLOSE_errno="+std::to_string(EIO)+"\n").c_str()));
    closeCase("compare close (errno absent)",cart.readback.passed&&cart.readback.complete&&
        cart.readback.checkedBytes==bytes.size()&&reportHas(compare,"SESSION_READBACK=PASS\n")&&
        reportHas(compare,"SESSION_checks=FAIL\n")&&row(12).find("ROM close error")==0);
    // Failed S must not be accepted on Y, even when all actual ROM bytes match.
    armCloseFault(small);run(SessionMode::SuiteRead);assert(closedOnce());
    auto suite=verifyReceipt(true);
    assert(reportHas(suite,"SESSION_SOURCE_CLOSE=FAIL\n"));
    closeCase("suite A close",cart.readback.passed&&reportHas(suite,"SESSION_checks=FAIL\n"));
    run(SessionMode::Review);
    closeCase("review rejects failed close S",!cart.session.priorValid&&!cart.readback.attempted&&!cart.session.sdPassed);
    // Quick mode has already written and initialized SAVE before the
    // final source close; do not falsely claim it remains unchanged.
    armCloseFault(small);liveCounts=0;run(SessionMode::QuickWrite,true);assert(closedOnce());
    auto quick=verifyReceipt(true);
    assert(reportHas(quick,"SESSION_SOURCE_CLOSE=FAIL\n"));
    closeCase("quick close",cart.readback.passed&&cart.readback.complete&&!cart.programmed&&!cart.romTest.passed&&
        lastAlert==Alert::Error&&bus.romWrites==closeRomWrites&&bus.saveWrites==closeSaveWrites&&
        reportHas(quick,"SESSION_INIT=PASS\n")&&reportHas(quick,"SESSION_READBACK=PASS\n")&&
        reportHas(quick,"SESSION_checks=FAIL\n")&&row(12).find("ROM close error")==0&&
        readFile(base+"/R"+lastReport.substr(1))==quick);
    // A close error concurrent with prior cancellation must not erase the
    // cancellation evidence; the SD error cue takes priority.
    armCloseFault(small);bus.cancelErase=bus.erasures+1;liveCounts=0;run(SessionMode::QuickWrite,true);assert(closedOnce());
    auto stopped=verifyReceipt(true);
    assert(reportHas(stopped,"SESSION_SOURCE_CLOSE=FAIL\n"));
    closeCase("cancel and close",writeStop.stopped&&!cart.programmed&&lastAlert==Alert::Error&&
        reportHas(stopped,"operation=cancelled by B")&&reportHas(stopped,"SESSION_checks=FAIL\n"));
    bus.cancelErase=0;
    // A fresh comparison closes normally and must not inherit any close fault.
    // The aborted NOR test above changed the cart, so repeat a healthy quick
    // write before testing normal compare.
    liveCounts=0;run(SessionMode::QuickWrite,true);
    closeCase("retry healthy quick",cart.programmed&&cart.readback.passed&&lastAlert==Alert::Done&&
        reportHas(verifyReceipt(true),"SESSION_checks=PASS\n"));
    run(SessionMode::Compare);
    closeCase("retry healthy compare",cart.readback.passed&&reportHas(verifyReceipt(true),"SESSION_checks=PASS\n"));
    assert(reportHas(verifyReceipt(true),"SESSION_SOURCE_CLOSE=PASS\nSESSION_SOURCE_CLOSE_errno=0\n"));
    fs::remove(small);choice=original;sourceFaultHook=nullptr;
    printf("QA-05 source close UI: %u cases; %u unexpected results\n",closeChecks,closeFailures);
    fflush(stdout);
    assert(!closeFailures);
}
static unsigned initChecks=0,initFailures=0;
static void testSaveInitStop(const std::string& original){
    // Only synthetic ROMs and the fake cartridge; all real gate checks run.
    std::vector<uint8_t> bytes(56584);
    for(unsigned i=0;i<bytes.size();++i)bytes[i]=uint8_t(1+i%251);
    header(bytes);choice=base+"/qa06.gba";ru=false;sdReady=true;
    auto prepare=[&](bool flashSave,bool large){
        bus.flashSave=flashSave;bus.save.resize(flashSave?(large?128:64)*KiB:32*KiB);
        bus.saveID=large?0xc209:0xbfd4;bus.bankNo=bus.saveStage=0;
        bus.badSaveAddr=0xffffffffu;
        std::fill(bytes.begin()+512,bytes.begin()+528,0);
        const char* mark=flashSave?(large?"FLASH1M_V103":"FLASH_V123"):"SRAM_V113";
        memcpy(bytes.data()+512,mark,strlen(mark));
        {std::ofstream out(choice,std::ios::binary);out.write((const char*)bytes.data(),bytes.size());assert(out);}
    };
    auto runCase=[&](bool manual,bool buffer,bool flashSave,bool large,SessionBus::InitKey key,bool fail){
        prepare(flashSave,large);
        if(manual){
            cart=inspect(bus,true);assert(canTestNor(cart)&&canBuffer(cart)&&testNorAuto(bus,cart,nullptr));
            cart.save=flashSave?testFlashSave(bus,cart.saveTest):testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
            auto* f=romFile(bytes);selected=analyzeRom(f);fclose(f);
            hasRom=selected.ok;assert(canProgram(cart,selected));filename=choice;
            cart.session={};cart.readback={};
        }
        bus.initArmed=true;bus.initManual=manual;bus.initFault=fail;bus.initKey=key;
        bus.initWrites=bus.initReads=0;bus.initKeySent=false;
        const unsigned alertsBefore=alerts,saveBefore=bus.saveWrites;
        if(manual){
            keyFrames=exitKeyIndex=0;exitKeys={KEY_A,buffer?KEY_X:KEY_A,KEY_B};scriptedExit=true;
            flash();scriptedExit=false;
            assert(exitKeyIndex==exitKeys.size());
        }else{liveCounts=0;run(SessionMode::QuickWrite,true);}
        bus.initArmed=false;
        const bool cancel=key!=SessionBus::NoInitKey;
        assert(bus.initWrites&&bus.initReads&&bus.initKeySent==cancel&&alerts==alertsBefore+1);
        assert(bus.romWrites==bus.initRomWrites&&bus.saveStage==0&&bus.bankNo==0);
        assert(std::all_of(bus.save.begin(),bus.save.end(),[](uint8_t v){return v==0xff;}));
        if(manual)assert(bus.saveWrites==saveBefore+bus.initWrites);
        if(!flashSave)assert(bus.initWrites==32*KiB&&bus.initReads==(fail?2:SaveWindow));
        const auto out=verifyReceipt(!manual);
        assert(reportHas(out,fail?"SAVE_INIT_result=FAIL\n":"SAVE_INIT_result=PASS\n"));
        assert(reportHas(out,cancel?"SAVE_INIT_stop=1\n":"SAVE_INIT_stop=0\n"));
        if(fail)assert(row(manual?15:12).find("SAVE init error")==0);
        bool ok=!cancel&&!fail;
        bool result=cart.programmed==ok&&cart.romTest.passed==ok&&
            writeStop.requested==cancel&&writeStop.stopped==cancel&&
            lastAlert==(fail?Alert::Error:cancel?Alert::Cancelled:Alert::Done)&&
            reportHas(out,ok?"ROM_program_verified=1\n":"ROM_program_verified=0\n");
        if(fail)result=result&&cart.operation.find("SAVE init failed")!=std::string::npos;
        else if(cancel)result=result&&cart.operation.find("cancelled by B")==0;
        if(!manual)result=result&&cart.readback.attempted==ok&&
            reportHas(out,fail?"SESSION_INIT=FAIL\n":"SESSION_INIT=PASS\n")&&
            reportHas(out,ok?"SESSION_checks=PASS\n":"SESSION_checks=FAIL\n")&&
            reportHas(out,ok?"SESSION_READBACK=PASS\n":"SESSION_READBACK=SKIP\n")&&
            readFile(base+"/R"+lastReport.substr(1))==out;
        ++initChecks;
        if(!result){++initFailures;fprintf(stderr,"FAIL QA-06 %s %s flash=%d large=%d B=%d fail=%d: op=%s stopped=%d readback=%d alert=%d\n",
            manual?"manual":"quick",buffer?"buffer":"word",flashSave,large,int(key),fail,cart.operation.c_str(),
            writeStop.stopped,cart.readback.attempted,int(lastAlert));}
        bus.badSaveAddr=0xffffffffu;
    };
    for(bool buffer:{false,true}){
        runCase(true,buffer,false,false,SessionBus::NoInitKey,false);
        runCase(true,buffer,false,false,SessionBus::FirstInitWrite,false);
        runCase(true,buffer,false,false,SessionBus::LastInitRead,false);
        runCase(true,buffer,false,false,SessionBus::NoInitKey,true);
        runCase(true,buffer,false,false,SessionBus::FirstInitWrite,true);
    }
    runCase(true,false,true,false,SessionBus::FirstInitWrite,false);
    runCase(true,true,true,true,SessionBus::FirstInitWrite,false);
    runCase(false,false,false,false,SessionBus::FirstInitWrite,false);
    runCase(false,false,false,false,SessionBus::LastInitRead,false);
    runCase(false,false,false,false,SessionBus::FirstInitWrite,true);
    runCase(false,false,false,false,SessionBus::NoInitKey,true);
    runCase(false,false,false,false,SessionBus::NoInitKey,false);
    // A later read-only session must not inherit initialization or B.
    run(SessionMode::Compare);
    auto fresh=verifyReceipt(true);
    assert(reportHas(fresh,"SAVE_INIT_result=SKIP\nSAVE_INIT_stop=0\n")&&cart.readback.passed);
    fs::remove(choice);choice=original;bus.initArmed=false;
    printf("QA-06 SAVE init boundary: %u cases; %u unexpected results\n",initChecks,initFailures);
    fflush(stdout);assert(!initFailures);
}
// Synthetic bytes with a valid header and a CRC/length for one existing
// None/0 database row. This deliberately exercises classification, not a game.
static std::vector<uint8_t> syntheticFixture(uint32_t crc){
    std::vector<uint8_t> v(MiB,0xff);header(v);
    const uint32_t seed=crc32Update(0xffffffffu,v.data(),v.size()-4);
    uint8_t patch[4]={};const uint32_t base=crc32Update(seed,patch,4)^0xffffffffu;
    uint32_t piv[32]={},coeff[32]={};
    for(unsigned i=0;i<32;++i){
        memset(patch,0,4);patch[i/8]=uint8_t(1u<<(i%8));
        uint32_t x=(crc32Update(seed,patch,4)^0xffffffffu)^base,mask=1u<<i;
        for(int j=31;j>=0;--j)if(x&(1u<<j)){
            if(piv[j]){x^=piv[j];mask^=coeff[j];}
            else{piv[j]=x;coeff[j]=mask;break;}
        }
    }
    uint32_t target=crc^base,mask=0;
    for(int j=31;j>=0;--j)if(target&(1u<<j)){assert(piv[j]);target^=piv[j];mask^=coeff[j];}
    assert(!target);
    for(unsigned i=0;i<4;++i)v[v.size()-4+i]=uint8_t(mask>>(i*8));
    return v;
}
static std::vector<uint8_t> noSaveFixture(){
    auto v=syntheticFixture(0x16e5d0f2u);
    auto* f=romFile(v);auto info=analyzeRom(f);fclose(f);
    assert(info.ok&&info.exactDb&&info.save.type==SaveType::None&&info.save.bytes==0&&!info.rtcHint);
    return v;
}
static void testNoSave(const std::string& original){
    auto data=noSaveFixture();choice=base+"/qa07.gba";ru=false;sdReady=true;
    {std::ofstream out(choice,std::ios::binary);out.write((const char*)data.data(),data.size());assert(out);}
    const auto synthetic=choice;
    unsigned cases=0,failures=0;
    auto check=[&](bool ok,const char* label){++cases;if(!ok){++failures;fprintf(stderr,"FAIL QA-07 %s\n",label);}};
    auto prep=[&](bool present){
        bus.save.resize(present?32*KiB:0);for(unsigned i=0;i<bus.save.size();++i)bus.save[i]=uint8_t(i*19+1);
        bus.flashSave=false;bus.badSaveAddr=0xffffffffu;bus.bankNo=bus.saveStage=0;
    };
    // Full production UI, including no-SAVE chip and existing old SAVE bytes.
    for(bool present:{true,false}){
        prep(present);const auto save=bus.save;auto writes=bus.saveWrites,reads=bus.allSaveReads;
        liveCounts=0;run(SessionMode::QuickWrite,true);
        const auto out=verifyReceipt(true);
        check(bus.saveWrites==writes&&bus.allSaveReads==reads&&bus.save==save&&cart.programmed&&cart.readback.passed&&lastAlert==Alert::Done&&
              reportHas(out,"SESSION_SAVE=SKIP\n")&&reportHas(out,"SESSION_INIT=SKIP\n")&&reportHas(out,"SAVE_INIT_result=SKIP\n")&&
              reportHas(out,"SESSION_checks=PASS\n"),present?"quick with SAVE":"quick without SAVE");
    }
    // Cached entry runs the same full reanalysis. No stale physical SAVE PASS.
    prep(true);cart=inspect(bus,true);cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
    auto* f=romFile(data);auto info=analyzeRom(f);
    const auto save=bus.save;auto writes=bus.saveWrites,reads=bus.allSaveReads;
    bool ok=quickProgramSram(bus,cart,f,info,nullptr);fclose(f);
    check(ok&&cart.programmed&&bus.saveWrites==writes&&bus.allSaveReads==reads&&bus.save==save&&!cart.saveTest.attempted&&!cart.session.saveInit.attempted,"cached prior SAVE test");
    // The 32 MiB window reaches the EEPROM mapping area. Do not permit
    // an untested no-SAVE path to calibrate that window.
    auto large=cart;large.cfi.bytes=MaxRom;large.cfi.regions[0].count=MaxRom/large.cfi.regions[0].bytes;
    large.profileMin=large.profileMax=large.romLimit=MaxRom;
    assert(canTestNor(large));
    auto romWrites=bus.romWrites;
    f=romFile(data);ok=quickProgramSram(bus,large,f,info,nullptr);fclose(f);
    check(!ok&&!large.programmed&&bus.romWrites==romWrites&&bus.saveWrites==writes&&bus.allSaveReads==reads,"32 MiB guard");
    auto invalid=cart;invalid.matches=0;
    f=romFile(data);ok=quickProgramSram(bus,invalid,f,info,nullptr);fclose(f);
    check(!ok&&!invalid.programmed&&bus.romWrites==romWrites&&bus.saveWrites==writes&&bus.allSaveReads==reads,"unknown NOR guard");
    // Manual path: the pre-existing no-SAVE rule stays usable on a tested NOR.
    cart=inspect(bus,true);assert(canTestNor(cart)&&testNorAuto(bus,cart,nullptr));
    selected=info;hasRom=true;filename=synthetic;cart.session={};
    reads=bus.allSaveReads;writes=bus.saveWrites;
    keyFrames=exitKeyIndex=0;exitKeys={KEY_A,KEY_A,KEY_B};scriptedExit=true;flash();scriptedExit=false;
    check(cart.programmed&&lastAlert==Alert::Done&&bus.save==save&&bus.saveWrites==writes&&bus.allSaveReads==reads,"manual no SAVE");
    if(const char* samples=getenv("SAMPLES"))
        std::ofstream(fs::path(samples)/"manual_no_save.dat",std::ios::binary)<<verifyReceipt(false);
    // Cancellation while NOR work is active may change ROM, never SAVE.
    bus.cancelErase=bus.erasures+1;liveCounts=0;run(SessionMode::QuickWrite,true);bus.cancelErase=0;
    check(!cart.programmed&&writeStop.stopped&&lastAlert==Alert::Cancelled&&bus.save==save&&bus.saveWrites==writes&&bus.allSaveReads==reads,"B during NOR");
    // New isolated suite, then Y. Capture real S/T fixture through run_sd_check.
    prep(false);auto oldbase=base;base+="/qa07_suite";assert(fs::create_directory(base));
    choice=synthetic;liveCounts=0;writes=bus.saveWrites;reads=bus.allSaveReads;
    run(SessionMode::SuiteWrite,true);auto noSaveSuite=readFile(base+"/"+lastReport);
    check(cart.programmed&&cart.readback.passed&&lastAlert==Alert::Done&&bus.saveWrites==writes&&bus.allSaveReads==reads&&
          reportHas(noSaveSuite,"SESSION_checks=PASS\n")&&reportHas(noSaveSuite,"SESSION_SAVE=SKIP\n")&&reportHas(noSaveSuite,"SESSION_INIT=SKIP\n"),"suite no SAVE");
    run(SessionMode::Review);
    check(cart.session.priorValid&&cart.session.priorMatched&&cart.readback.passed&&bus.saveWrites==writes&&bus.allSaveReads==reads,"Y no SAVE");
    // QA-12: read-only Y after X, then a fresh A/Y on the same cart.
    // No further ROM/SAVE commands, while the X test remains in live Cart.
    if(const char* samples=getenv("SAMPLES")){
        auto dir=fs::path(samples)/"suite_nosave";
        fs::copy_file(base+"/"+lastReport,dir/lastReport);
        fs::copy_file(base+"/R"+lastReport.substr(1),dir/("R"+lastReport.substr(1)));
    }
    auto xSuite=base+"/S6090000.TXT";auto priorX=readFile(xSuite);
    assert(cart.romTest.passed);
    run(SessionMode::SuiteRead);
    auto aName=lastReport;auto freshBatch=cart.session.sdFile;
    assert(cart.readback.passed&&cart.session.sdPassed&&cart.romTest.passed&&
           bus.saveWrites==writes&&bus.allSaveReads==reads);
    run(SessionMode::Review);
    assert(cart.session.priorValid&&cart.session.priorMatched&&cart.session.priorName==aName&&
           cart.readback.passed&&cart.romTest.passed&&bus.saveWrites==writes&&bus.allSaveReads==reads&&readFile(xSuite)==priorX);
    if(const char* samples=getenv("SAMPLES")){
        auto dir=fs::path(samples)/"history_nosave_read";fs::create_directory(dir);
        for(const auto& e:fs::directory_iterator(base)){
            auto n=e.path().filename().string();
            if(n==aName||n==lastReport||n=="R"+lastReport.substr(1)||
               (n.size()==12&&n.substr(0,7)==freshBatch.substr(0,7)))fs::copy_file(e.path(),dir/n);
        }
    }
    puts("PASS QA-12 UI: no-SAVE X/Y then A/Y, previous S intact, live NOR test retained, zero cart writes in read-only stages");
    base=oldbase;prep(true);fs::remove(synthetic);choice=original;
    printf("QA-07 no SAVE: %u cases; %u unexpected results\n",cases,failures);fflush(stdout);assert(!failures);
}
static void testEepromInitStop(const std::string& original){
    using P=SessionBus::EePoint;using F=SessionBus::EeFault;
    struct Case {P point;F fault;bool key,last;};
    const Case matrix[]={
        {P::EeNone,F::EeHealthy,false,false},
        {P::EeWrite,F::EeHealthy,true,false},{P::EeReady,F::EeHealthy,true,false},
        {P::EeReady,F::EeHealthy,true,true},{P::EeReadRequest,F::EeHealthy,true,false},
        {P::EeReadResponse,F::EeHealthy,true,false},{P::EeReadResponse,F::EeHealthy,true,true},
        {P::EeWrite,F::EeTransport,true,false},{P::EeReady,F::EeTransport,true,false},
        {P::EeReady,F::EeTransport,true,true},{P::EeReadRequest,F::EeTransport,true,false},
        {P::EeReadResponse,F::EeTransport,true,false},{P::EeReadResponse,F::EeMismatch,true,true},
        {P::EeReady,F::EeTransport,false,true},{P::EeReadResponse,F::EeMismatch,false,false}
    };
    unsigned cases=0,failures=0;
    ru=false;sdReady=true;choice=base+"/qa08.gba";
    for(unsigned size:{512u,8192u}){
        const auto bytes=syntheticFixture(size==512?0x071c3f2bu:0x0b6ca48au);
        {std::ofstream out(choice,std::ios::binary);out.write((const char*)bytes.data(),bytes.size());assert(out);}
        for(const auto& m:matrix){
            unsigned blocks=size/8;
            bus.ee.assign(size,0x17);bus.eePending=P::EeNone;
            cart=inspect(bus,true);assert(canTestNor(cart)&&canBuffer(cart)&&testNorAuto(bus,cart,nullptr));
            cart.save=testEeprom(bus,size,cart.saveTest);
            assert(cart.save.tested&&cart.saveTest.passed&&cart.save.bytes==size);
            auto* f=romFile(bytes);selected=analyzeRom(f);fclose(f);
            assert(selected.ok&&selected.exactDb&&selected.save.type==cart.save.type&&selected.save.bytes==size&&!selected.rtcHint);
            hasRom=true;assert(canProgram(cart,selected));filename=choice;cart.session={};cart.readback={};
            const auto previousEe=bus.ee;
            bus.eeArmed=true;bus.eePoint=m.point;bus.eeFault=m.fault;bus.eeKey=m.key;bus.eeLast=m.last;bus.eeHit=false;
            bus.eeWritten=bus.eeReadyCount=bus.eeRequests=bus.eeResponses=0;
            const auto alertsBefore=alerts,savesBefore=bus.saveWrites;
            const bool buffer=cases%2;
            keyFrames=exitKeyIndex=0;exitKeys={KEY_A,buffer?KEY_X:KEY_A,KEY_B};scriptedExit=true;
            flash();scriptedExit=false;bus.eeArmed=false;
            assert(exitKeyIndex==exitKeys.size()&&bus.eePending==P::EeNone);
            assert(alerts==alertsBefore+1&&bus.saveWrites==savesBefore&&bus.romWrites==bus.eeRomWrites);
            assert(bus.eeHit==(m.point!=P::EeNone));
            const unsigned n=m.last?blocks:1;
            const bool failed=m.fault!=F::EeHealthy;
            const bool full=!failed&&(m.point==P::EeNone||(m.point==P::EeReadResponse&&m.last));
            const unsigned wantWrites=m.point==P::EeWrite||m.point==P::EeReady?n:blocks;
            const unsigned wantReady=m.point==P::EeWrite&&failed?n-1:wantWrites;
            const unsigned wantRequests=m.point==P::EeReadRequest||m.point==P::EeReadResponse?n:m.point==P::EeNone?blocks:0;
            const unsigned wantResponses=m.point==P::EeReadRequest&&failed?n-1:wantRequests;
            const auto out=verifyReceipt(false);
            const unsigned writtenBytes=8*(wantReady-(m.point==P::EeReady&&failed));
            const unsigned verifiedBytes=8*(wantResponses-(m.point==P::EeReadResponse&&failed));
            const unsigned changedBytes=8*(wantWrites-(m.point==P::EeWrite&&failed));
            assert(std::all_of(bus.ee.begin(),bus.ee.begin()+changedBytes,[](uint8_t v){return v==0xff;}));
            assert(std::equal(bus.ee.begin()+changedBytes,bus.ee.end(),previousEe.begin()+changedBytes));
            const bool ok=full&&!m.key;
            bool result=cart.programmed==ok&&cart.romTest.passed==ok&&
                writeStop.stopped==m.key&&writeStop.requested==m.key&&
                lastAlert==(failed?Alert::Error:m.key?Alert::Cancelled:Alert::Done)&&
                bus.eeWritten==wantWrites&&bus.eeReadyCount==wantReady&&bus.eeRequests==wantRequests&&bus.eeResponses==wantResponses&&
                reportHas(out,failed?"SAVE_INIT_result=FAIL\n":full?"SAVE_INIT_result=PASS\n":"SAVE_INIT_result=CANCELLED\n")&&
                reportHas(out,m.key?"SAVE_INIT_stop=1\n":"SAVE_INIT_stop=0\n")&&
                reportHas(out,"EEPROM_INIT_written_bytes="+std::to_string(writtenBytes)+"\n")&&
                reportHas(out,"EEPROM_INIT_verified_bytes="+std::to_string(verifiedBytes)+"\n")&&
                reportHas(out,ok?"ROM_program_verified=1\n":"ROM_program_verified=0\n");
            if(failed)result=result&&cart.operation=="SAVE init failed"&&row(15).find("SAVE init error")==0;
            else if(m.key)result=result&&cart.operation.find("cancelled by B")==0;
            ++cases;if(!result){++failures;fprintf(stderr,
                "FAIL QA-08 EEPROM %u point=%d fault=%d B=%d last=%d commands W/ready/R/response=%u/%u/%u/%u expected=%u/%u/%u/%u op=%s\n",
                size,int(m.point),int(m.fault),m.key,m.last,bus.eeWritten,bus.eeReadyCount,bus.eeRequests,bus.eeResponses,
                wantWrites,wantReady,wantRequests,wantResponses,cart.operation.c_str());}
        }
    }
    run(SessionMode::Compare);
    const auto fresh=verifyReceipt(true);
    assert(cart.readback.passed&&reportHas(fresh,"SAVE_INIT_result=SKIP\nSAVE_INIT_stop=0\n")&&
        fresh.find("EEPROM_INIT_written_bytes=")==std::string::npos);
    bus.ee.clear();fs::remove(choice);choice=original;
    printf("QA-08 EEPROM init boundary: %u cases; %u unexpected results\n",cases,failures);fflush(stdout);assert(!failures);
}
static void testManualOutcome(const std::string& original){
    // QA-09: actual manual word/buffer entry with synthetic file and FakeBus.
    const std::string path=base+"/qa09.gba";
    std::vector<uint8_t> data(56584);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    unsigned checks=0,failures=0;
    ru=false;sdReady=true;choice=path;
    for(bool buffer:{false,true}){
        for(unsigned faultCase:{0u,1u,2u,3u,4u,5u,7u,6u}){
            {std::ofstream out(path,std::ios::binary);out.write((const char*)data.data(),data.size());assert(out);}
            cart=inspect(bus,true);assert(canTestNor(cart)&&canBuffer(cart)&&testNorAuto(bus,cart,nullptr));
            cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
            auto* f=romFile(data);selected=analyzeRom(f);fclose(f);
            assert(selected.ok&&canProgram(cart,selected));hasRom=true;filename=path;
            cart.session={};cart.readback={};
            const unsigned romBefore=bus.romWrites,saveBefore=bus.saveWrites,alertsBefore=alerts;
            const auto save=bus.save;
            // 0 healthy, 1 open failure, 2 source change, 3 program failure,
            // 4 stop after erase, 5 source close failure, 6 stop before SAVE, 7 close error + B.
            if(faultCase==1)assert(fs::remove(path));
            if(faultCase==2){std::ofstream out(path,std::ios::binary|std::ios::app);out.put('!');}
            bus.failProgram=faultCase==3;
            bus.cancelErase=faultCase==4||faultCase==7?bus.erasures+1:0;
            if(faultCase==5||faultCase==7)armCloseFault(path);
            cancelBeforeManualInit=faultCase==6;
            keyFrames=exitKeyIndex=0;exitKeys={KEY_A,buffer?KEY_X:KEY_A,KEY_B};scriptedExit=true;
            flash();scriptedExit=false;
            assert(exitKeyIndex==exitKeys.size()&&alerts==alertsBefore+1);
            if(faultCase==5||faultCase==7)assert(closedOnce());
            bus.failProgram=false;bus.cancelErase=0;assert(!cancelBeforeManualInit);
            const bool ok=faultCase==0,cancel=faultCase==4||faultCase==6||faultCase==7;
            const bool cancelled=cancel&&faultCase!=7;
            assert(cart.programmed==ok&&cart.romTest.passed==ok&&writeStop.stopped==cancel&&
                   lastAlert==(ok?Alert::Done:cancelled?Alert::Cancelled:Alert::Error));
            if(!ok)assert(bus.saveWrites==saveBefore&&bus.save==save);
            else assert(bus.saveWrites>saveBefore);
            if(faultCase==1||faultCase==2)assert(bus.romWrites==romBefore);
            const auto out=verifyReceipt(false);
            const auto copy=readFile(base+"/R"+lastReport.substr(1));assert(copy==out);
            assert(reportHas(out,ok?"SAVE_INIT_result=PASS\n":"SAVE_INIT_result=SKIP\n"));
            const std::string rom=faultCase==1?"SKIP":faultCase==2||faultCase==3?"FAIL":(faultCase==4||faultCase==7)?"CANCELLED":"PASS";
            const std::string result=ok?"PASS":cancelled?"CANCELLED":"FAIL";
            const bool pass=reportHas(out,"SESSION_mode=manual_write\n")&&
                reportHas(out,"MANUAL_ROM_result="+rom+"\n")&&reportHas(out,"MANUAL_result="+result+"\n")&&
                reportHas(out,cancel?"MANUAL_stop=1\n":"MANUAL_stop=0\n")&&
                reportHas(out,ok?"ROM_program_verified=1\n":"ROM_program_verified=0\n");
            if(const char* samples=getenv("SAMPLES")){
                std::ofstream(fs::path(samples)/("manual_pre_"+std::to_string(checks)+".dat"),std::ios::binary)<<out;
            }
            ++checks;
            if(!pass){++failures;fprintf(stderr,"FAIL QA-09 manual %s case=%u, expected %s/%s, operation=%s\n",
                buffer?"buffer":"word",faultCase,rom.c_str(),result.c_str(),cart.operation.c_str());}
        }
    }
    // Last case wrote/verified ROM, then cancelled before SAVE. Fresh
    // read-only compare must not inherit any manual status.
    run(SessionMode::Compare);
    const auto fresh=verifyReceipt(true);
    assert(cart.readback.passed&&fresh.find("MANUAL_result=")==std::string::npos);
    fs::remove(path);choice=original;
    printf("QA-09 manual outcomes: %u cases; %u unexpected results\n",checks,failures);
    fflush(stdout);assert(!failures);
}
// QA-13: repeat the menu's report-saving operation without re-running
// diagnostics or touching the bus. All writes below are on the host model.
static void testReportCopies(const std::string& root,const std::string& original){
    const auto oldBase=base;
    const std::string small=root+"/qa13.gba";
    std::vector<uint8_t> data(56584);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    {std::ofstream out(small,std::ios::binary);out.write((const char*)data.data(),data.size());assert(out);}
    bus.save.resize(32*KiB);bus.flashSave=false;bus.bankNo=bus.saveStage=0;bus.badSaveAddr=0xffffffffu;
    choice=small;ru=false;
    unsigned cases=0;
    for(const std::string mode:{"quick","compare","a","y","x","manual"}){
        for(bool initialOk:{true,false}){
            const std::string id=mode+(initialOk?"_ok":"_fail");
            base=root+"/qa13_"+id;assert(fs::create_directory(base));choice=small;
            sdReady=true;liveCounts=0;
            if(mode=="y"){run(SessionMode::SuiteRead);assert(cart.session.sdPassed&&cart.readback.passed);}
            sdReady=initialOk;
            if(mode=="manual"){
                cart=inspect(bus,true);assert(canTestNor(cart)&&testNorAuto(bus,cart,nullptr));
                cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
                auto* f=romFile(data);selected=analyzeRom(f);fclose(f);
                assert(selected.ok&&canProgram(cart,selected));hasRom=true;filename=small;
                cart.session={};cart.readback={};
                keyFrames=exitKeyIndex=0;exitKeys={KEY_A,KEY_A,KEY_B};scriptedExit=true;
                flash();scriptedExit=false;assert(cart.programmed);
            }else{
                const auto m=mode=="quick"?SessionMode::QuickWrite:mode=="compare"?SessionMode::Compare:
                    mode=="a"?SessionMode::SuiteRead:mode=="y"?SessionMode::Review:SessionMode::SuiteWrite;
                run(m,mode=="quick"||mode=="x");
                assert(cart.readback.passed);
            }
            assert(bool(reportError)!=initialOk&&std::string(cart.session.initialReport)==(initialOk?"PASS":"FAIL"));
            const auto first=initialOk?lastReport:std::string("-");
            const auto snapshot=initialOk?readFile(base+"/"+first):std::string{};
            const auto rom=bus.romWrites,save=bus.saveWrites,erases=bus.erasures;
            const auto before=picks,beforeAlerts=alerts;
            const auto stage=cart.session.stages;
            sdReady=true;assert(saveReportCopy());resultView();
            auto firstCopy=lastReport;const auto body=verifyReceipt(false);
            assert(readFile(base+"/R"+firstCopy.substr(1))==body);
            // A failed re-save must not change the initial report status.
            sdReady=false;assert(!saveReportCopy());sdReady=true;
            assert(saveReportCopy());resultView();auto secondCopy=lastReport;
            assert(secondCopy!=firstCopy&&readFile(base+"/"+firstCopy)==body);
            const auto second=verifyReceipt(false);
            assert(readFile(base+"/R"+secondCopy.substr(1))==second);
            assert(body==second&&reportHas(body,"REPORT_export=copy\n")&&
                   reportHas(body,initialOk?"REPORT_initial=PASS\n":"REPORT_initial=FAIL\n")&&
                   std::string(cart.session.initialReport)==(initialOk?"PASS":"FAIL"));
            if(initialOk)assert(snapshot.find("REPORT_export=")==std::string::npos);
            assert(cart.session.stages==stage&&bus.romWrites==rom&&bus.saveWrites==save&&bus.erasures==erases&&picks==before&&alerts==beforeAlerts);
            if(initialOk)assert(readFile(base+"/"+first)==snapshot);
            if(const char* samples=getenv("SAMPLES")){
                auto dst=fs::path(samples)/("report_copy_"+id);fs::create_directory(dst);
                for(const auto& e:fs::directory_iterator(base)){
                    auto n=e.path().filename().string();
                    if(n.size()==12&&n.substr(8)==".TXT")fs::copy_file(e.path(),dst/n);
                }
                std::ofstream(dst/"names.dat")<<first<<" "<<firstCopy<<" "<<secondCopy<<"\n";
            }
            ++cases;
        }
    }
    // A saved diagnostic of a failed operation is still a failed operation.
    base=root+"/qa13_compare_bad";assert(fs::create_directory(base));choice=base+"/absent.gba";
    sdReady=true;run(SessionMode::Compare);
    assert(reportError==0&&!cart.readback.attempted&&!hasRom);
    const auto failedOriginal=lastReport;
    const auto romBefore=bus.romWrites,saveBefore=bus.saveWrites;
    assert(saveReportCopy());resultView();
    assert(bus.romWrites==romBefore&&bus.saveWrites==saveBefore&&
           reportHas(verifyReceipt(false),"SESSION_checks=FAIL\n")&&
           reportHas(verifyReceipt(false),"REPORT_initial=PASS\n"));
    if(const char* samples=getenv("SAMPLES")){
        auto dst=fs::path(samples)/"report_copy_compare_bad";fs::create_directory(dst);
        for(const auto& e:fs::directory_iterator(base)){
            auto n=e.path().filename().string();
            if(n.size()==12&&n.substr(8)==".TXT")fs::copy_file(e.path(),dst/n);
        }
        std::ofstream(dst/"names.dat")<<failedOriginal<<" "<<lastReport<<" "<<lastReport<<"\n";
    }
    ++cases;
    base=oldBase;choice=original;sdReady=true;fs::remove(small);
    printf("QA-13 UI: %u real initial/re-save scenarios, no extra cart writes\n",cases);fflush(stdout);
}
// QA-17: actual key loop after a failed final directory scan.
struct RetrySnapshot {
    unsigned rom=0,save=0,erase=0,program=0,reads=0,spans=0,pick=0,cues=0;
    std::string stages;
    void capture(){
        rom=bus.romWrites;save=bus.saveWrites;erase=bus.erasures;program=bus.programs;
        reads=bus.allSaveReads;spans=bus.spanReads;pick=picks;cues=alerts;stages=cart.session.stages;
    }
    void unchanged()const{
        assert(rom==bus.romWrites&&save==bus.saveWrites&&erase==bus.erasures&&program==bus.programs);
        assert(reads==bus.allSaveReads&&spans==bus.spanReads&&pick==picks&&stages==cart.session.stages);
    }
};
static RetrySnapshot retrySnap;
static std::string retryStage, retryS, retrySBytes;
static bool retryGuard=false,retryTwice=false,retryHint=false;
static int retryErr=0;
static unsigned retriesSeen=0;
static void checkDirFailure(){
    assert(reportDirHits==1&&!reportDirStream&&reportDirFault==ReportDirFault::None);
    assert(reportError==retryErr&&reportStage==retryStage&&!receipt.attempts);
    assert(!exitReceiptAvailable()&&lastReport.empty()&&!receipt.bytes&&!receipt.crc);
    assert(!strcmp(cart.session.initialReport,"FAIL"));
}
static void retryKey(unsigned k){
    if(k!=KEY_Y)return;
    if(!retriesSeen++){
        checkDirFailure();
        assert(cart.readback.passed&&quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed);
        assert(row(13).find("ROM: OK | TXT: FAIL")==0&&row(16).find("SD: "+retryStage)==0);
        retryHint=row(17).find("Y: Save TXT copy")==0;
        retrySnap.capture();
        if(retryGuard){std::ofstream f(retryS,std::ios::binary|std::ios::app);f<<"corrupt";}
        if(retryTwice)reportDirFault=ReportDirFault::Close;
    }else{
        retrySnap.unchanged();
    }
}
static void testDirectoryRetry(const std::string& root,const std::string& original){
    const auto oldBase=base;const std::string small=root+"/qa17.gba";
    std::vector<uint8_t> data(56584);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    {std::ofstream f(small,std::ios::binary);f.write((const char*)data.data(),data.size());assert(f);}
    bus.save.resize(32*KiB);bus.flashSave=false;bus.bankNo=bus.saveStage=0;bus.badSaveAddr=0xffffffffu;
    // Read-only cases start with matching simulated cart bytes.
    for(unsigned i=0;i<data.size()/2;++i)bus.rom[i]=uint16_t(data[i*2]|(data[i*2+1]<<8));
    unsigned cases=0,failures=0;
    for(const std::string mode:{"quick","compare","a","y","x","manual","guard","twice"}){
        for(auto injected:{ReportDirFault::Open,ReportDirFault::Read,ReportDirFault::Close}){
            retryGuard=mode=="guard";retryTwice=mode=="twice";
            if((retryGuard||retryTwice)&&injected!=ReportDirFault::Open)continue;
            base=root+"/qa17_"+mode+"_"+std::to_string(int(injected));assert(fs::create_directory(base));
            choice=small;ru=false;sdReady=true;liveCounts=0;retryS.clear();retrySBytes.clear();
            if(mode=="y"||retryGuard){
                run(SessionMode::SuiteRead);assert(cart.session.sdPassed&&cart.readback.passed);
                retryS=base+"/"+lastReport;retrySBytes=readFile(retryS);
            }
            // A report failure must clear the previous successful receipt, even
            // when the previous operation used another directory.
            reportStage="verified";reportDirFault=injected;reportDirHits=0;
            retryErr=injected==ReportDirFault::Open?EACCES:EIO;
            retryStage=mode=="a"||mode=="x"?"suite directory":"report directory";
            retriesSeen=0;retryHint=false;
            if(mode=="manual"){
                cart=inspect(bus,true);assert(canTestNor(cart)&&testNorAuto(bus,cart,nullptr));
                cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
                auto* f=romFile(data);selected=analyzeRom(f);fclose(f);
                assert(selected.ok&&canProgram(cart,selected));hasRom=true;filename=small;
                cart.session={};cart.readback={};
                keyFrames=exitKeyIndex=0;exitKeys={KEY_A,KEY_A,KEY_B};scriptedExit=true;
                flash();scriptedExit=false;assert(cart.programmed);
                checkDirFailure();retrySnap.capture();
                // Drive the actual SaveReport action, then exit/unmount.
                assert(initSd(0));sdReady=true;hostStuck=false;unmountCalls=0;
                unsigned pos=0;
                while(pos<b2sui::menuCount(false)&&b2sui::menuItem(false,pos).action!=b2sui::Action::SaveReport)++pos;
                assert(pos<b2sui::menuCount(false));
                keyFrames=exitKeyIndex=0;exitKeys.assign(pos,KEY_DOWN);
                exitKeys.insert(exitKeys.end(),{KEY_A,KEY_B,KEY_B});scriptedExit=true;
                runMenuAndClose(reportVolume(base));scriptedExit=false;
                assert(exitKeyIndex==exitKeys.size()&&unmountCalls==1&&!sdReady&&!hostMounted);
                retryHint=true;
            }else{
                const auto m=mode=="quick"?SessionMode::QuickWrite:mode=="a"?SessionMode::SuiteRead:
                    mode=="x"?SessionMode::SuiteWrite:mode=="y"||retryGuard?SessionMode::Review:SessionMode::Compare;
                requireConsent=writesCart(m);keyFrames=exitKeyIndex=0;
                exitKeys={KEY_Y,KEY_Y,KEY_B}; // no second copy after success or S guard
                scriptedExit=true;beforeScriptedKey=retryKey;
                runSession(m);beforeScriptedKey=nullptr;scriptedExit=false;
                assert(exitKeyIndex==exitKeys.size()&&retriesSeen==2u);
            }
            retrySnap.unchanged();
            bool ok=retryHint;
            if(retryGuard){
                ok=ok&&reportError&&std::string(reportStage)=="S before B"&&!exitReceiptAvailable()&&
                    reportDirHits==1&&alerts==retrySnap.cues+1;
                assert(readFile(retryS)==retrySBytes+"corrupt");
                for(auto& e:fs::directory_iterator(base))
                    assert(e.path().filename().string()[0]!='B'&&e.path().filename().string()[0]!='R');
            }else if(exitReceiptAvailable()){
                const auto body=mode=="manual"?readFile(base+"/"+lastReport):verifyReceipt(true);
                if(mode=="manual"){
                    assert(receipt.attempts==1&&body.size()==receipt.bytes&&diskCrc(body)==receipt.crc);
                    assert(row(5).find(lastReport)==0&&row(4).find("TXT checked before exit")==0);
                    assert(initSd(0));sdReady=true;
                }
                unsigned pairFiles=0;
                for(auto& e:fs::directory_iterator(base)){
                    const auto n=e.path().filename().string();
                    if(n[0]=='B'||n[0]=='R')++pairFiles;
                }
                assert(pairFiles==2);
                ok=ok&&reportHas(body,"REPORT_export=copy\n")&&reportHas(body,"REPORT_initial=FAIL\n")&&
                    !strcmp(cart.session.initialReport,"FAIL")&&readFile(base+"/R"+lastReport.substr(1))==body;
                if(mode!="manual")ok=ok&&row(13).find("ROM: OK | TXT: copy OK")==0&&
                    row(17).find("First TXT: FAIL")==0&&reportHas(body,"SESSION_REPORT=FAIL\n");
                ok=ok&&alerts==retrySnap.cues+unsigned(retryTwice)&&reportDirHits==(retryTwice?2u:1u);
                if(!retryS.empty())assert(readFile(retryS)==retrySBytes);
            }else ok=false;
            ++cases;if(!ok)++failures;
            printf("QA-17 %s / %d: %s\n",mode.c_str(),int(injected),ok?"PASS":"FAIL");fflush(stdout);
            reportDirFault=ReportDirFault::None;
        }
    }
    base=oldBase;choice=original;sdReady=true;fs::remove(small);
    printf("QA-17 directory retry: %u cases; %u unexpected results\n",cases,failures);fflush(stdout);
    assert(!failures);
}


// QA-17: actual production menu/session/receipt paths; no physical cartridge.
static void testDirectoryReceipts(const std::string& root){
    bus=SessionBus(16*MiB);
    bus.maker=1;bus.device=0x227e;bus.ext1=0x2221;bus.ext2=0x2201;cfiTable(bus.cfi,24);
    clockOk=sdReady=true;fault=false;sdCacheBypass=false;clockSampleMs=63;
    std::vector<uint8_t> data(56584);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    auto small=root+"/qa17.gba";{std::ofstream f(small,std::ios::binary);f.write((const char*)data.data(),data.size());assert(f);}
    // Seed the cart with the exact ROM so A/Compare/Y are genuine matches.
    for(unsigned i=0;i<data.size()/2;++i)bus.rom[i]=uint16_t(data[2*i])|uint16_t(data[2*i+1])<<8;
    unsigned cases=0,missing=0;
    auto arm=[](DirectoryFault kind,unsigned scan){
        assert(!directoryHandle);directoryFault=kind;directoryTarget=scan;directorySeen=directoryHits=0;
    };
    auto disarm=[](){
        assert(directoryHits==1&&!directoryHandle);directoryFault=DirectoryFault::None;
    };
    auto files=[](){
        std::map<std::string,std::string> result;
        for(const auto& e:fs::directory_iterator(base))
            if(e.is_regular_file())result.emplace(e.path().filename().string(),readFile(e.path().string()));
        return result;
    };
    auto busState=[](){return std::vector<unsigned>{bus.romWrites,bus.saveWrites,bus.erasures,bus.programs,bus.allSaveReads,bus.spans,bus.spanReads,picks};};
    auto noStale=[](const char* stage){
        assert(reportError==EIO&&std::string(reportStage)==stage&&!exitReceiptAvailable());
        assert(lastReport.empty()&&receipt.name.empty()&&!receipt.bytes&&!receipt.crc&&!receipt.attempts);
        iprintf("\x1b[2J");showExitReceipt();assert(row(5).find(stage)==0&&row(6).find("errno ")==0&&row(6).find("CRC")==std::string::npos);
    };
    auto firstVisible=[&](bool failed){
        // The first attempt and the latest receipt have separate meanings.
        const auto expected=std::string(ru?"":"First TXT: ")+(failed?"FAIL":"PASS");
        auto has=[&](unsigned line){
            if(!ru)return row(line).find(expected)==0;
            uint16_t cells[b2sui::Cols*2]={};b2sui::Screen screen{cells};
            std::fill_n(cells,64,32);
            b2sui::render(screen,failed?"Первый TXT: СБОЙ":"Первый TXT: OK");
            return row(line)==std::string(cells,cells+32);
        };
        details();if(!has(18))++missing;
        iprintf("\x1b[2J");showExitReceipt();if(!has(7))++missing;
    };
    for(auto kind:{DirectoryFault::Open,DirectoryFault::Read,DirectoryFault::Close}){
        for(std::string mode:{"compare","a","y","manual","quick","y_gate"}){
            ru=(kind==DirectoryFault::Read);
            base=root+"/qa17_"+std::to_string(int(kind))+"_"+mode;assert(fs::create_directory(base));
            choice=small;sdReady=true;liveCounts=0;cart=Cart{};
            run(SessionMode::SuiteRead);assert(cart.readback.passed&&cart.session.sdPassed&&exitReceiptAvailable());
            auto old=files();assert(old.count("S6090000.TXT"));
            auto oldS=old.at("S6090000.TXT");
            if(mode=="manual"){
                cart=inspect(bus,true);assert(canTestNor(cart)&&testNorAuto(bus,cart,nullptr));
                cart.save=testSramAdaptive(bus,cart.saveTest,cart.saveTrace);
                auto* f=romFile(data);selected=analyzeRom(f);fclose(f);
                assert(selected.ok&&canProgram(cart,selected));hasRom=true;filename=small;
                cart.session={};cart.readback={};
                arm(kind,1);keyFrames=exitKeyIndex=0;exitKeys={KEY_A,KEY_A,KEY_B};scriptedExit=true;
                flash();scriptedExit=false;assert(cart.programmed&&std::string(cart.session.manualResult)=="PASS");
            }else{
                auto m=mode=="a"?SessionMode::SuiteRead:mode=="quick"?SessionMode::QuickWrite:
                    mode=="compare"?SessionMode::Compare:SessionMode::Review;
                arm(kind,mode=="a"?3:mode=="y"?2:1);
                run(m,mode=="quick");
            }
            disarm();
            for(auto& [name,body]:old)assert(readFile(base+"/"+name)==body);
            if(mode=="y_gate"){
                assert(!cart.session.priorValid&&!cart.session.sdPassed&&!cart.readback.attempted&&
                    cart.session.sdError==EIO&&std::string(cart.session.sdStage)=="suite directory");
                assert(exitReceiptAvailable()&&std::string(cart.session.initialReport)=="PASS");
                assert(reportHas(readFile(base+"/"+lastReport),"SESSION_checks=FAIL\n"));
                firstVisible(false);
            }else{
                assert(std::string(cart.session.initialReport)=="FAIL");
                if(mode!="manual")assert(cart.readback.passed&&quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed);
                noStale(mode=="a"?"suite directory":"report directory");
                firstVisible(true);
                auto now=files();
                // A creates a fresh T batch, but never an S or B/R after allocator failure.
                assert(now.size()==old.size()+(mode=="a"?10:0));
            }
            const auto operation=cart.operation, stages=cart.session.stages;
            const auto initial=std::string(cart.session.initialReport);
            auto before=busState();auto disk=files();
            assert(saveReportCopy());resultView();const auto body=verifyReceipt(false);
            assert(reportHas(body,"REPORT_export=copy\n")&&reportHas(body,"REPORT_initial="+initial+"\n"));
            assert(busState()==before&&cart.operation==operation&&cart.session.stages==stages);
            firstVisible(initial=="FAIL");disk=files();
            // A failed repeat export must clear the latest receipt, not rewrite its history.
            arm(kind,1);assert(!saveReportCopy());disarm();noStale("report directory");
            assert(files()==disk&&busState()==before&&std::string(cart.session.initialReport)==initial);
            firstVisible(initial=="FAIL");
            if(mode=="y"){
                // Valid prior S is guarded even on a retry. Corrupt only the host test file.
                std::ofstream(base+"/S6090000.TXT",std::ios::binary|std::ios::trunc)<<"changed";
                auto changed=files();assert(!saveReportCopy());noStale("S before B");
                assert(files()==changed&&busState()==before);
                std::ofstream(base+"/S6090000.TXT",std::ios::binary|std::ios::trunc)<<oldS;
            }
            assert(saveReportCopy());resultView();const auto second=verifyReceipt(false);
            assert(second==body&&busState()==before&&files().size()==disk.size()+2&&cart.operation==operation&&cart.session.stages==stages);
            for(auto& [name,bytes]:disk)assert(readFile(base+"/"+name)==bytes);
            firstVisible(initial=="FAIL");++cases;
        }
    }
    printf("QA-17: %u fault/mode scenarios, %u missing first-attempt UI labels; original results and retry invariants checked\n",cases,missing);
    fflush(stdout);assert(!missing);
}
// M05-04: start each menu path with the same successful QuickWrite.
// A cancelled choice keeps the evidence, a new failed attempt must replace it.
static void testWriteMenuBoundary(){
    const auto prior=cart;
    const auto rom=selected;
    const auto source=filename,dir=base,first=lastReport;
    const auto original=readFile(dir+"/"+first);
    assert(prior.programmed&&prior.readback.passed&&!prior.session.stages.empty());
    assert(canProgram(prior,rom)&&canBuffer(prior)&&first.front()=='B');
    assert(readFile(dir+"/R"+first.substr(1))==original);
    enum Path { Picker, Directory, Warning, Method, Compare, QuickError, ManualError };
    for(auto path:{Picker,Directory,Warning,Method,Compare,QuickError,ManualError}){
        const bool manual=path==Warning||path==Method||path==ManualError;
        const bool started=path==QuickError||path==ManualError;
        cart=prior;selected=rom;hasRom=true;filename=source;
        sdReady=hostMounted=true;hostStuck=false;requireConsent=path!=Compare;
        choice=started?dir+"/missing.gba":"";
        if(path==ManualError)filename=choice;
        if(path==Directory){
            // Restore the valid report directory when dismissing the chdir error.
            static std::string restoreDir;
            restoreDir=dir;base=dir+"/missing-directory";
            beforeScriptedKey=[](unsigned key){
                if(key==KEY_B){base=restoreDir;beforeScriptedKey=nullptr;}
            };
        }
        const auto writes=bus.romWrites,save=bus.saveWrites,erases=bus.erasures;
        const auto cues=alerts,beforePicks=picks;
        keyFrames=exitKeyIndex=0;
        const unsigned cursor=manual?6:path==Compare?3:4;
        exitKeys.assign(cursor,KEY_DOWN);
        exitKeys.push_back(KEY_A);
        if(path==Method||path==ManualError)exitKeys.push_back(KEY_A);
        if(path==ManualError)exitKeys.push_back(KEY_A);
        if(manual||path==Directory||started)exitKeys.push_back(KEY_B);
        if(!started){
            // Return to Save report in the same menu, then dismiss Results.
            exitKeys.insert(exitKeys.end(),cursor-2,KEY_UP);
            exitKeys.insert(exitKeys.end(),{KEY_A,KEY_B});
        }
        exitKeys.push_back(KEY_B);
        scriptedExit=true;runMenuAndClose(reportVolume(dir));scriptedExit=false;
        base=dir;
        assert(exitKeyIndex==exitKeys.size()&&picks==beforePicks+unsigned(!manual&&path!=Directory));
        assert(bus.romWrites==writes&&bus.saveWrites==save&&bus.erasures==erases);
        assert(!reportError&&lastReport!=first&&lastReport.front()=='B');
        const auto body=readFile(dir+"/"+lastReport);
        assert(body==readFile(dir+"/R"+lastReport.substr(1))&&diskCrc(body)==receipt.crc);
        assert(readFile(dir+"/"+first)==original&&readFile(dir+"/R"+first.substr(1))==original);
        if(started){
            assert(alerts==cues+1&&lastAlert==Alert::Error);
            assert(!cart.programmed&&!cart.readback.attempted&&!cart.romTest.passed);
            assert(body.find("ROM_program_verified=0\n")!=std::string::npos);
            assert(body.find("READBACK_attempted=0\n")!=std::string::npos);
            assert(body.find(manual?"MANUAL_result=FAIL\n":"SESSION_checks=FAIL\n")!=std::string::npos);
        }else{
            assert(alerts==cues&&cart.programmed&&cart.readback.passed);
            assert(cart.session.stages==prior.session.stages&&!strcmp(cart.session.initialReport,"PASS"));
            assert(!strcmp(cart.timing.prep.status,"complete"));
            assert(body.find("READBACK_passed=1\n")!=std::string::npos);
            assert(body.find("ROM_program_verified=1\n")!=std::string::npos);
        }
    }
    puts("PASS M05-04: 5 pre-start exits, 2 started failures, B/R evidence, zero extra writes");
}

// M05-02: the later independent readback can fail after VERIFY and SAVE
// completed. A failed write session must revoke the manual admission proof,
// preserve its earlier stage evidence, and require a fresh explicit run.
static void testPostWriteReadbackFailure(const std::string& root){
    base=root+"/m05-02";assert(fs::create_directory(base));
    choice=base+"/post_verify.gba";
    std::vector<uint8_t> data(56584);
    for(unsigned i=0;i<data.size();++i)data[i]=uint8_t(1+i%251);
    header(data);memcpy(data.data()+512,"SRAM_V113",9);
    std::ofstream(choice,std::ios::binary).write((const char*)data.data(),data.size());
    bus.maker=1;bus.device=0x227e;bus.ext1=0x2221;bus.ext2=0x2201;cfiTable(bus.cfi,24);
    bus.save.resize(32*KiB);bus.flashSave=false;bus.bankNo=bus.saveStage=0;
    bus.badSaveAddr=0xffffffffu;bus.failProgram=false;bus.cancelErase=0;
    sdReady=clockOk=true;clockSampleMs=63;fault=sdCacheBypass=false;ru=false;
    unsigned checks=0;
    for(auto mode:{SessionMode::QuickWrite,SessionMode::SuiteWrite}){
        for(auto injected:{SessionBus::ReadbackCorrupt,SessionBus::ReadbackGrowSource}){
            bus.readbackFault=injected;bus.readbackFaultHit=false;liveCounts=0;
            run(mode,true);
            assert(bus.readbackFaultHit&&bus.readbackFault==SessionBus::ReadbackHealthy);
            assert(cart.readback.attempted&&!cart.readback.passed&&lastAlert==Alert::Error);
            assert(!cart.programmed&&!cart.romTest.passed&&!canProgram(cart,selected));
            assert(bus.romWrites==bus.postVerifyRomWrites&&bus.saveWrites==bus.postVerifySaveWrites);
            assert(cart.session.saveInit.passed&&quickDash.lines[unsigned(QuickStage::Verify)].state==QuickState::Passed);
            const bool corrupt=injected==SessionBus::ReadbackCorrupt;
            assert(cart.readback.complete==corrupt);
            assert(!strcmp(cart.readback.reason,corrupt?"ROM differs":"source length changed or read error"));
            if(corrupt)assert(cart.readback.firstBad==2048&&cart.readback.badBytes==1);
            const auto report=verifyReceipt(true);
            for(auto field:{"SESSION_VERIFY=PASS\n","SESSION_INIT=PASS\n","SESSION_READBACK=FAIL\n",
                "SESSION_checks=FAIL\n","ROM_program_verified=0\n","ROM_test_passed=0\n"})
                assert(report.find(field)!=std::string::npos);
            assert(report.find("operation=post-write readback: ")!=std::string::npos);
            assert(row(12).find("Post-write compare failed")==0);
            assert(row(14).find("ROM: new NOR test required")==0);
            // The direct manual menu is denied even before its destructive
            // confirmation, and cannot erase/program or clear SAVE again.
            const unsigned romWrites=bus.romWrites,saveWrites=bus.saveWrites,erases=bus.erasures;
            keyFrames=0;flash();
            assert(lastAlert==Alert::Error&&bus.romWrites==romWrites&&
                   bus.saveWrites==saveWrites&&bus.erasures==erases);
            if(!corrupt)fs::resize_file(choice,data.size());
            // Fresh QuickWrite includes active detection, SAVE and all
            // 128 NOR sectors again; no stale proof or automatic retry.
            liveCounts=0;run(SessionMode::QuickWrite,true);
            assert(cart.programmed&&cart.romTest.passed&&cart.readback.passed&&
                   lastAlert==Alert::Done&&bus.erasures>=erases+128);
            assert(quickDash.lines[unsigned(QuickStage::Detect)].state==QuickState::Passed&&
                   quickDash.lines[unsigned(QuickStage::Nor)].state==QuickState::Passed);
            assert(!writeStop.stopped&&!strcmp(cart.timing.prep.status,"complete"));
            ++checks;
        }
    }
    testWriteMenuBoundary();
    printf("PASS M05-02: %u post-write readback failures, manual denied, fresh QuickWrite verified\n",checks);
}
int main(int argc,char** argv){
    if(argc==2&&!strcmp(argv[1],"--m05-02")){
        char tmp[]="/tmp/b2s-m05-02-XXXXXX";assert(mkdtemp(tmp));auto cwd=fs::current_path();
        testPostWriteReadbackFailure(tmp);fs::current_path(cwd);fs::remove_all(tmp);return 0;
    }
    if(argc==2&&!strcmp(argv[1],"--qa17")){
        char tmp[]="/tmp/b2s-qa17-XXXXXX";assert(mkdtemp(tmp));auto cwd=fs::current_path();
        testDirectoryReceipts(tmp);fs::current_path(cwd);fs::remove_all(tmp);return 0;
    }
    checkSdExit();
    checkManualIdGuard();
    if(argc==2&&!strcmp(argv[1],"--manual-id"))return 0;
    checkCacheMode();
    checkNorLine();
    checkNorEta();
    checkQuickNorProgress();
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
    std::ofstream(base+"/T6099999.TXT").close();
    run(SessionMode::SuiteWrite,true);
    assert(lastAlert==Alert::Error);
    assert(!bus.romWrites&&!bus.saveWrites&&!cart.session.sdPassed&&!cart.commanded);
    assert(readFile(base+"/"+lastReport).find("SESSION_checks=FAIL")!=std::string::npos);
    fs::remove(base+"/T6099999.TXT");
    // Complete integration path, no cold boot or hardware result implied.
    run(SessionMode::SuiteWrite,true);
    assert(cart.session.sdPassed&&cart.session.sdVerified==10&&cart.programmed&&cart.readback.passed);
    assert(lastAlert==Alert::Done);
    assert(liveCounts==3*129);liveCounts=0;
    assert(cart.timing.erases==192&&cart.norDisjointMarkers&&cart.session.sdCreated==10);
    assert(!reportError&&quickDash.completed()&&cart.readback.checkedBytes==data.size());
    // 192 blank checks, 64 written sectors, 64 final comparisons.
    assert(bus.spans==320&&bus.spanReads==320u*65536u);
    printf("PASS PERF-03 session: %u halfword reads in %u spans\n",bus.spanReads,bus.spans);
    if(argc==2)assert(selected.crc==0xa0bb36ab);
    const auto written=readFile(base+"/"+lastReport);
    assert(written.find("NOR_PREP_status=complete\n")!=std::string::npos);
    assert(written.find("NOR_PREP_verified_erases=128\n")!=std::string::npos);
    assert(written.find("ERASE_verified_count=192\n")!=std::string::npos);
    assert(written.find("SESSION_checks=PASS")!=std::string::npos&&written.find("SESSION_WRITE=PASS")!=std::string::npos);
    assert(written.find("SESSION_REPORT=RUNNING")!=std::string::npos&&written.find("REPORT_END\n")!=std::string::npos);
    run(SessionMode::Review);
    assert(cart.session.priorValid&&cart.session.priorMatched&&cart.readback.passed);
    assert(readFile(base+"/"+lastReport).find("PREVIOUS_ERASE_verified_count=192")!=std::string::npos);
    // QA-12: preserve a complete genuine Y linked to the written X suite.
    if(const char* samples=getenv("SAMPLES")){
        auto dir=fs::path(samples)/"suite_write";
        fs::copy_file(base+"/"+lastReport,dir/lastReport);
        fs::copy_file(base+"/R"+lastReport.substr(1),dir/("R"+lastReport.substr(1)));
    }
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
    assert(suiteName=="S6090002.TXT");
    // Review uses prior suite data even if an unrelated SD batch is newer.
    Receipt batch;unsigned count=0;assert(sdBatch(base+"/",true,batch,count));
    auto initialCart=cart;cart=Cart{}; // simulate fresh in-memory state
    run(SessionMode::Review);
    assert(cart.session.priorValid&&cart.session.priorMatched&&cart.session.sdVerified==10&&cart.readback.passed);
    auto reviewed=readFile(base+"/"+lastReport);
    assert(reviewed.find("PREVIOUS_report="+suiteName)!=std::string::npos);
    assert(reviewed.find("PREVIOUS_READBACK_checked_bytes="+std::to_string(8*MiB)+"\n")!=std::string::npos);
    assert(lastReport.substr(0,4)=="B609");
    // Contradictions are rejected even when the body CRC was recomputed.
    for(auto key:{"SESSION_SD_error","SESSION_SD_attempted","SESSION_SD_stage","READBACK_attempted","READBACK_first_bad","READBACK_checked_bytes","READBACK_cart_crc","SESSION_SD_created","SESSION_WRITE","READBACK_bad_bytes","ROM_crc","SESSION_checks","SESSION_SD_last","SAVE_test_passes"}){
        auto changed=body.substr(0,body.rfind("BODY_CRC32="));
        auto marker=std::string("\n")+key+"=";
        auto where=changed.find(marker);assert(where!=std::string::npos);where+=marker.size();
        changed.replace(where,changed.find('\n',where)-where,"99999999999");
        char end[64];snprintf(end,sizeof end,"BODY_CRC32=%08X\nREPORT_END\n",crc32Update(0xffffffffu,(const uint8_t*)changed.data(),changed.size())^0xffffffffu);
        std::ofstream(base+"/S6090003.TXT",std::ios::binary)<<changed<<end;
        run(SessionMode::Review);
        assert(!cart.session.priorValid&&!cart.session.sdPassed&&!cart.readback.attempted&&cart.session.priorSummary.empty());
        assert(cart.session.sdError==EINVAL);
    }
    fs::remove(base+"/S6090003.TXT");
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
    std::ofstream(base+"/S6090003.TXT")<<"incomplete";
    run(SessionMode::Review);assert(!cart.session.priorValid&&cart.session.priorName=="S6090003.TXT");
    fs::remove(base+"/S6090003.TXT");
    fs::remove(base+"/T6090012.TXT");
    run(SessionMode::Review);
    assert(cart.session.priorValid&&!cart.session.sdPassed&&cart.session.sdVerified==2&&!cart.readback.attempted);
    cart=initialCart;
    assert(diskCrc("123456789")==0xcbf43926u);
    for(bool language:{true,false})for(bool exhausted:{false,true})
        reportRecovery(root,language,exhausted);
    base=root;ru=false;cart=initialCart;
    checkStartExit(root,chosen);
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
    // QA-11: a known ROM bound can refuse a readback after source analysis.
    // Compare is read-only; its result must not claim the cart differs.
    choice=chosen;auto limitBefore=cart.romLimit;auto uncertainBefore=cart.capacityUncertain;
    cart.romLimit=192;cart.capacityUncertain=false;
    run(SessionMode::Compare);
    assert(cart.readback.attempted&&!cart.readback.complete&&!cart.readback.passed&&
           cart.readback.checkedBytes==0&&!strcmp(cart.readback.reason,"source exceeds known ROM limit"));
    if(const char* samples=getenv("SAMPLES"))
        std::ofstream(fs::path(samples)/"compare_bound.dat",std::ios::binary)<<verifyReceipt(true);
    cart.romLimit=limitBefore;cart.capacityUncertain=uncertainBefore;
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
    // A path alone is not authorization. Do not inherit the prior report.
    choice=chosen;requireConsent=true;omitIntent=true;cart.session.quickDirect=true;
    const auto priorReport=lastReport;
    runSession(SessionMode::QuickWrite);
    assert(bus.romWrites==oldWrites&&bus.saveWrites==oldSaves&&!writing&&lastReport==priorReport);
    omitIntent=false;
    // B during automatic preflight must not touch the bus or leave a PASS.
    choice=chosen;ru=false;fakeKey=KEY_B;
    run(SessionMode::QuickWrite,true);
    assert(writeStop.stopped&&!writing&&!cart.programmed&&!cart.romTest.passed);
    assert(row(13).find("Stopped by B")==0&&lastAlert==Alert::Cancelled);
    assert(bus.romWrites==oldWrites&&bus.saveWrites==oldSaves);
    assert(readFile(base+"/"+lastReport).find("QUICK_choice=DISCARD\nQUICK_backup=SKIP_BY_USER\n")!=std::string::npos);
    assert(readFile(base+"/"+lastReport).find("operation=cancelled by B")!=std::string::npos);
    assert(readFile(base+"/"+lastReport).find("SESSION_checks=FAIL")!=std::string::npos);
    // A new request must start clean, and report failure overrides the cancel sound.
    sdReady=false;fakeKey=KEY_B;run(SessionMode::QuickWrite,true);
    assert(writeStop.stopped&&lastAlert==Alert::Error&&reportError);
    choice=base+"/missing.gba";run(SessionMode::QuickWrite,true);
    assert(!writeStop.requested&&!writeStop.stopped&&lastAlert==Alert::Error);
    assert(bus.romWrites==oldWrites&&bus.saveWrites==oldSaves);
    puts("PASS B cancellation, fresh state, no stale success, 1/2/3 PCM pulses, report failure priority");
    // Real UI path on FakeBus. B arrives during the first NOR blank check.
    sdReady=true;choice=chosen;bus.cancelErase=bus.erasures+1;
    const auto buffersBefore=bus.bufferCount;
    run(SessionMode::QuickWrite,true);
    assert(writeStop.stopped&&!writing&&!cart.programmed&&lastAlert==Alert::Cancelled);
    assert(liveCounts==2); // first sector 0 -> 1 before cancellation
    assert(bus.erasures==bus.cancelErase&&bus.bufferCount==buffersBefore);
    assert(row(12).find("NOR 00:")==0&&row(12).find("sect. 1/128")!=std::string::npos);
    assert(row(13).find("Stopped by B")==0&&row(14).find("ROM/SAVE")==0);
    auto partial=verifyReceipt(true);
    assert(partial.find("NOR_PREP_status=cancelled\n")!=std::string::npos);
    assert(partial.find("NOR_PREP_verified_erases=1\n")!=std::string::npos);
    assert(partial.find("NOR_PREP_erase_ms=20\n")!=std::string::npos);
    assert(partial.find("SESSION_checks=FAIL\n")!=std::string::npos);
    assert(readFile(base+"/R"+lastReport.substr(1))==partial);
    puts("PASS PERF-07 UI B during NOR: partial B/R match, stopped before buffer, cancelled alert");
    // QA-03: B is pressed during the very last ROM halfword of the
    // production write-session readback, after the write/verify/SAVE stages.
    bus.cancelErase=0;bus.cancelLastReadback=true;liveCounts=0;
    run(SessionMode::QuickWrite,true);
    assert(bus.finalReadbackKey&&writeStop.requested&&writeStop.stopped&&!writing);
    assert(!cart.programmed&&!cart.romTest.passed&&!cart.readback.passed&&!cart.readback.complete);
    assert(cart.readback.attempted&&cart.readback.checkedBytes==selected.bytes&&
           !strcmp(cart.readback.reason,"readback cancelled"));
    assert(bus.romWrites==bus.finalReadbackRomWrites&&bus.saveWrites==bus.finalReadbackSaveWrites);
    assert(quickDash.lines[unsigned(QuickStage::Readback)].state==QuickState::Failed&&!quickDash.completed());
    assert(lastAlert==Alert::Cancelled&&row(13).find("Stopped by B")==0&&row(14).find("ROM/SAVE")==0);
    auto finalCancelled=verifyReceipt(true);
    for(auto field:{"READBACK_complete=0\n","READBACK_passed=0\n","READBACK_reason=readback cancelled\n",
                    "SESSION_READBACK=FAIL\n","SESSION_checks=FAIL\n","ROM_program_verified=0\n","operation=cancelled by B"})
        assert(finalCancelled.find(field)!=std::string::npos);
    assert(readFile(base+"/R"+lastReport.substr(1))==finalCancelled);
    // A new read-only comparison is independent of the cancelled write state.
    run(SessionMode::Compare);
    assert(cart.readback.passed&&cart.readback.complete&&!cart.programmed);
    assert(readFile(base+"/"+lastReport).find("SESSION_READBACK=PASS\n")!=std::string::npos);
    puts("PASS QA-03 UI: final ROM halfword B, no stale PASS/ready cue, matching B/R, no subsequent writes, independent read-only compare");
    // QA-04: source grows during the last final-verify span. Mutate only
    // a temporary copy; the normal fixture and user files remain unchanged.
    choice=base+"/qa04_source.gba";fs::copy_file(chosen,choice);
    const auto sizeBefore=fs::file_size(choice);
    bus.appendOnFinalVerify=true;liveCounts=0;
    run(SessionMode::QuickWrite,true);
    assert(bus.sourceAppended&&fs::file_size(choice)==sizeBefore+1);
    assert(!cart.programmed&&!cart.romTest.passed&&!cart.readback.attempted&&lastAlert==Alert::Error);
    assert(cart.operation=="source length changed or read error during verify"&&!writeStop.stopped);
    assert(bus.saveWrites==bus.lastVerifySaveWrites&&bus.romWrites==bus.lastVerifyRomWrites);
    assert(quickDash.lines[unsigned(QuickStage::Verify)].state==QuickState::Failed&&
           quickDash.lines[unsigned(QuickStage::Init)].state==QuickState::Skipped);
    auto changedSource=verifyReceipt(true);
    for(auto field:{"SESSION_VERIFY=FAIL\n","SESSION_INIT=SKIP\n","SESSION_READBACK=SKIP\n",
                    "SESSION_checks=FAIL\n","ROM_program_verified=0\n",
                    "operation=source length changed or read error during verify"})
        assert(changedSource.find(field)!=std::string::npos);
    assert(readFile(base+"/R"+lastReport.substr(1))==changedSource);
    fs::remove(choice);choice=chosen;
    puts("PASS QA-04 UI: last ROM verify source append, no SAVE clear/readback/ready cue, B/R match, no subsequent writes");
    testSourceClose(chosen);
    testSaveInitStop(chosen);
    testNoSave(chosen);
    testEepromInitStop(chosen);
    testManualOutcome(chosen);
    // A successful manual report may not turn failed programming into a ready cue.
    writeStop={};notifyWrite(false,true);assert(lastAlert==Alert::Error);
    notifyWrite(true,false);assert(lastAlert==Alert::Error);
    testReportCopies(root,chosen);
    testDirectoryRetry(root,chosen);
    // SD receipt failure must not leave a previous success on screen.
    sdReady=false;run(SessionMode::Compare);assert(reportError&&!receipt.bytes&&reportMs==0);
    assert(quickDash.lines[unsigned(QuickStage::Report)].state==QuickState::Failed);
    testDirectoryReceipts(root);
    testPostWriteReadbackFailure(root);
    fs::current_path(cwd);fs::remove_all(root);
    puts("PASS production sessions: 8 MiB, 192 simulated erases, single screen RU/EN, review prior batch/CRC/truncation/changed ROM, SD failure stops before commands, no stale test/receipt, mismatch and bad source");
}
