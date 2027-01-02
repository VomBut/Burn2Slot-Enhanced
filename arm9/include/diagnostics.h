// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include "metrics.h"
#include <stddef.h>
#include <stdio.h>
#include <string>
#include <vector>
namespace b2se {
constexpr uint32_t MiB=1024u*1024, KiB=1024u;
constexpr uint32_t MaxRom=32*MiB, SaveWindow=64*KiB;
// Sequential verification only. Polls, read guards and independent readback
// continue to use single-word transactions. nullptr means erased (FFFF).
template<class ReadWord>
inline bool compareRomWords(uint32_t start,uint32_t words,const uint8_t* expected,ReadWord read){
    if(!words||start>=MaxRom/2||words>MaxRom/2-start)return false;
    if(!expected){
        // Four sequential samples per loop; each mismatch short-circuits
        // before any subsequent volatile/cart read. The tail is scalar.
        uint32_t i=0;
        const uint32_t bulk=words&~3u;
        for(;i<bulk;i+=4){
            if(read(start+i)!=0xffff||read(start+i+1)!=0xffff||
               read(start+i+2)!=0xffff||read(start+i+3)!=0xffff)return false;
        }
        for(;i<words;++i)if(read(start+i)!=0xffff)return false;
    }else{
        for(uint32_t i=0;i<words;++i){
            const uint16_t want=uint16_t(expected[2*i])|(uint16_t(expected[2*i+1])<<8);
            if(read(start+i)!=want)return false;
        }
    }
    return true;
}
// Joint NOR verification needs the original failing sample, not a reread.
struct MarkerFailure { uint32_t offset=0xffffffffu; uint16_t actual=0; };
template<class ReadWord>
inline bool compareMarkerWords(uint32_t start,uint32_t words,const uint16_t* expected,
                               MarkerFailure& failure,ReadWord read){
    failure={};
    if(!expected||!words||start>=MaxRom/2||words>MaxRom/2-start)return false;
    auto match=[&](uint32_t i){
        const uint16_t got=read(start+i);
        if(got!=expected[i]){failure={i,got};return false;}
        return true;
    };
    uint32_t i=0;
    const uint32_t bulk=words&~3u;
    for(;i<bulk;i+=4)
        if(!match(i)||!match(i+1)||!match(i+2)||!match(i+3))return false;
    for(;i<words;++i)if(!match(i))return false;
    return true;
}
class Bus {
public:
    virtual uint16_t readRom(uint32_t word)=0;
    virtual bool matchesRom(uint32_t start,uint32_t words,const uint8_t* expected){
        return compareRomWords(start,words,expected,[this](uint32_t w){return readRom(w);});
    }
    virtual bool matchesMarkers(uint32_t start,uint32_t words,const uint16_t* expected,MarkerFailure& failure){
        return compareMarkerWords(start,words,expected,failure,[this](uint32_t w){return readRom(w);});
    }
    virtual void writeRom(uint32_t word,uint16_t value)=0;
    virtual uint8_t readSave(uint32_t address)=0;
    virtual void writeSave(uint32_t address,uint8_t value)=0;
    // Serial EEPROM transport: each array element is one halfword bus transfer.
    virtual bool eepromWriteBits(const uint16_t*,size_t){return false;}
    virtual bool eepromReadBits(uint16_t*,size_t){return false;}
    virtual bool eepromReady(){return false;}
    virtual uint32_t clockMs(){return 0;}
    virtual ~Bus()=default;
};
enum class SaveType : uint8_t { Unknown, None, Eeprom4K, Eeprom64K, EepromUnknown, Sram, Flash64K, Flash128K, Dacs, Batteryless };
struct MemoryTest {
    bool attempted=false, passed=false;
    uint32_t bytes=0, badBytes=0, badBits=0, firstBad=0xffffffffu, passes=0, mirror=0;
    uint32_t elapsedMs=0;
    const char* reason="not tested";
};
// A request is acknowledged only between completed commands. Errors win.
struct WriteStop {
    bool requested=false, stopped=false;
    void (*poll)()=nullptr;
    bool norChanged=false; // manual admission failed, distinct from B cancellation
    bool checkpoint(){
        if(!requested&&poll)poll();
        if(requested)stopped=true;
        return stopped;
    }
};
inline bool stopWrite(WriteStop* s){return s&&s->checkpoint();}
using Progress = void(*)(const char*,uint32_t,uint32_t);
struct SaveInfo {
    SaveType type=SaveType::Unknown;
    uint32_t bytes=0;
    bool tested=false;
    uint16_t rawId=0;
    const char* source="unknown";
};
// Validate the declared protocol before comparing capacities. A zero-sized
// requirement is meaningful only for a game explicitly classified as None.
inline bool knownSaveSize(const SaveInfo& s){
    switch(s.type){
    case SaveType::None:return s.bytes==0;
    case SaveType::Sram:return s.bytes>=256&&s.bytes<=SaveWindow&&!(s.bytes&(s.bytes-1));
    case SaveType::Eeprom4K:return s.bytes==512;
    case SaveType::Eeprom64K:return s.bytes==8192;
    case SaveType::Flash64K:return s.bytes==64*KiB;
    case SaveType::Flash128K:return s.bytes==128*KiB;
    default:return false;
    }
}
struct Region {uint32_t count=0, bytes=0;};
struct Cfi {
    bool valid=false;
    uint32_t bytes=0, bufferBytes=0;
    uint16_t commandSet=0;
    uint8_t count=0, encoding=0, stride=0;
    Region regions[8];
};
enum class NorDriver : uint8_t { None, AmdDirect, AmdSwap01 };
struct ExternalProfile {std::string name; uint32_t bytes=0,sectorBytes=0; uint16_t id[4]={};};
using ExternalProfiles=std::vector<ExternalProfile>;
bool loadProfiles(FILE* fp,ExternalProfiles& result);
struct ReadbackResult {
    bool attempted=false, complete=false, passed=false;
    uint32_t expectedBytes=0, checkedBytes=0, expectedCrc=0, fileCrc=0, cartCrc=0;
    uint32_t badBytes=0, firstBad=0xffffffffu;
    const char* reason="not tested";
};
struct WriteTrace {
    const char* probe="not attempted";
    const char* mode="not started";
    const char* fallback="none";
    uint32_t fallbackSector=0xffffffffu,elapsedMs=0;
};
struct SaveTrace {
    const char* mode="not attempted";
    uint32_t quickBadBytes=0,quickFirstBad=0xffffffffu;
    bool fullAttempted=false,repeatPassed=false;
};
struct SaveInitTrace {
    bool attempted=false,passed=false,stopRequested=false;
    // EEPROM initialization can stop at a block boundary, independently
    // of an actual protocol error. Counts cover only acknowledged blocks.
    bool cancelled=false;
    uint32_t writtenBytes=0,verifiedBytes=0;
    bool failed()const{return attempted&&!passed&&!cancelled;}
};
struct SessionTrace {
    bool quickDirect=false; // report only, never authorizes an operation
    const char* mode="none";
    const char* initialReport="NOT_RUN"; // first TXT attempt in this session
    bool readOnly=false,sdAttempted=false,sdPassed=false;
    unsigned sdCreated=0,sdVerified=0;
    uint32_t sdMs=0;
    std::string sdFile,stages,priorName,priorSummary;
    std::string priorBody; // validated S bytes, session only, never embedded in B/R
    uint32_t priorBytes=0,priorCrc=0;
    bool priorValid=false,priorMatched=false;
    const char* sdStage="not run";
    int sdError=0;
    SaveInitTrace saveInit;
    // Manual write outcome is independent of the subsequent TXT receipt.
    // ROM phase PASS means programRom returned success, before close/INIT.
    const char* manualRomResult="SKIP";
    const char* manualResult="SKIP";
    bool manualStop=false;
    bool sourceCloseAttempted=false;
    int sourceCloseError=0;
};
struct Cart {
    bool commanded=false, restored=true, headerOk=false;
    uint32_t mirrorHint=0, profileMin=0, profileMax=0, romLimit=0;
    uint16_t maker=0, device=0, extended1=0, extended2=0;
    bool idValid=false, special=false, capacityUncertain=true;
    int probeGroup=-1;
    unsigned matches=0;
    NorDriver driver=NorDriver::None;
    bool bufferAllowed=false, externalProfile=false;
    std::string profiles;
    std::string probeLog;
    Cfi cfi;
    MemoryTest romTest, saveTest;
    ReadbackResult readback;
    Metrics timing;
    SessionTrace session;
    WriteTrace writeTrace;
    SaveTrace saveTrace;
    bool clockOk=false;
    uint32_t clockSampleMs=0;
    uint32_t norMarkerBaseWord=0,norFirstPassSkipped=0;
    bool norDisjointMarkers=false;
    uint32_t norSecondPassNoErase=0;
    bool fullRomTest=false;
    unsigned writeEncoding=0;
    bool programmed=false;
    bool uiSingle=true, uiRussian=false, sdCacheBypass=false;
    unsigned uiSwitches=0;
    std::string operation;
    SaveInfo save;
    const char* saveHint="not scanned";
};
struct RomInfo {
    bool ok=false, headerOk=false, exactDb=false, rtcHint=false;
    uint32_t bytes=0, crc=0;
    SaveInfo save;
    char title[13]={};
};
// An absent SDK marker or uniform hardware reads are never proof.
inline bool explicitNoSave(const RomInfo& r){
    return r.ok&&r.headerOk&&r.exactDb&&!r.rtcHint&&r.save.type==SaveType::None&&r.save.bytes==0;
}
enum class Fit { Invalid, TooLarge, Unknown, SaveTooSmall, NeedsPatch, Compatible };
const char* saveName(SaveType t);
const char* fitName(Fit f);
uint32_t crc32Update(uint32_t state,const uint8_t* data,size_t n);
bool validHeader(const uint8_t* p,size_t n);
uint16_t encode(uint16_t v,unsigned mode);
uint16_t decode(uint16_t v,unsigned mode);
Cfi parseCfi(const uint8_t* p,size_t n);
Cart inspect(Bus& bus,bool commands,const ExternalProfiles* extra=nullptr,bool sampleSave=true);
SaveInfo testSram(Bus& bus,MemoryTest& test,Progress cb=nullptr);
SaveInfo testSramAdaptive(Bus& bus,MemoryTest& test,SaveTrace& trace,Progress cb=nullptr,WriteStop* stop=nullptr);
SaveInfo testFlashSave(Bus& bus,MemoryTest& test,Progress cb=nullptr);
SaveInfo testSaveAuto(Bus& bus,MemoryTest& test,Progress cb=nullptr);
SaveInfo testEeprom(Bus& bus,uint32_t bytes,MemoryTest& test,Progress cb=nullptr);
bool clearEeprom(Bus& bus,uint32_t bytes);
SaveInitTrace clearEepromChecked(Bus& bus,uint32_t bytes,Progress cb,WriteStop* stop);
bool canClearSave(const SaveInfo& save);
bool clearSave(Bus& bus,const SaveInfo& save);
bool saveReport(const char* path,const Cart& cart,const RomInfo* rom,const char** stage=nullptr,int* error=nullptr);
RomInfo analyzeRom(FILE* fp,Progress cb=nullptr,const char* phase="READ ROM",WriteStop* stop=nullptr);
Fit compatibility(const Cart& cart,const RomInfo& rom);
std::string formatReport(const Cart& cart,const RomInfo* rom,const char* copyInitial=nullptr);
bool exportReport(FILE* file,const Cart& cart,const RomInfo* rom);
unsigned profileCount();
unsigned signatureCount();
unsigned gameCount();
}
