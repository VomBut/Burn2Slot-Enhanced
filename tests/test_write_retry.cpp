// SPDX-License-Identifier: GPL-3.0-or-later
// M05-02a (#59): real HOST flasher entry points, synthetic ROM and FakeBus.
// Reuse one bus/Cart across successful write, B, rejected retry, fresh success.
// No physical commands, firmware changes, or assumptions of SAVE persistence.
// The test supplies inspect() at the QuickDetect boundary (like the UI),
// not a UI key/menu simulation. Small synthetic CFI windows keep HOST fast.
#include "diagnostics.h"
#include "flasher.h"
#include "readback.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
constexpr uint32_t Sector=128*KiB;
constexpr uint32_t Large=4*Sector, Small=2*Sector;
enum class Cut { NorFirst, VerifyFirst, VerifyLast };
enum class Change { UnknownProfile, SmallerWindow };

struct CountedBus : FakeBus {
    unsigned sr=0, ew=0, er=0, ready=0, unexpectedAfterB=0;
    bool afterB=false;
    CountedBus():FakeBus(Large){cfiTable(cfi,19);}
    void writeRom(uint32_t w,uint16_t v) override {
        // Only reset/read-array commands may follow acknowledged B.
        if(afterB&&(w!=0||(v!=0xf0&&v!=0xff)))++unexpectedAfterB;
        FakeBus::writeRom(w,v);
    }
    uint8_t readSave(uint32_t a) override {++sr;return FakeBus::readSave(a);}
    bool eepromWriteBits(const uint16_t*,size_t) override {++ew;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++er;return false;}
    bool eepromReady() override {++ready;return false;}
};
struct Counts {
    unsigned nr=0, erase=0, words=0, buffers=0, sr=0, sw=0, ew=0, er=0, ready=0;
    Counts()=default;
    explicit Counts(const CountedBus& b):nr(b.romWrites),erase(b.erasures),
        words(b.programs),buffers(b.bufferCount),sr(b.sr),sw(b.saveWrites),
        ew(b.ew),er(b.er),ready(b.ready){}
    bool noChanges(const CountedBus& b)const{
        return erase==b.erasures&&words==b.programs&&buffers==b.bufferCount&&
            sw==b.saveWrites&&ew==b.ew&&er==b.er&&ready==b.ready;
    }
    bool allSame(const CountedBus& b)const{
        return noChanges(b)&&nr==b.romWrites&&sr==b.sr;
    }
};
struct File {
    std::vector<uint8_t> data;
    FILE* fp;
    RomInfo info;
    explicit File(uint32_t size,unsigned seed):data(size){
        for(size_t i=0;i<data.size();++i)data[i]=uint8_t(1+(i*17+seed)%251);
        header(data);memcpy(data.data()+512,"SRAM_V113",9);
        fp=romFile(data);info=analyzeRom(fp);
        assert(info.ok&&info.headerOk&&info.bytes==size&&info.save.type==SaveType::Sram);
    }
    ~File(){assert(fclose(fp)==0);}
    File(const File&)=delete;
    File& operator=(const File&)=delete;
};
struct Context {
    CountedBus bus;
    Cart cart;
    RomInfo parsed;
    WriteStop stop;
    bool cancel=false, hit=false;
    Cut cut=Cut::NorFirst;
    unsigned detects=0, norStarted=0, norPassed=0, verifyStarted=0, verifyPassed=0, initStarted=0;
    Counts atB, afterDetect, atNorStart, atNorPass;
    std::vector<uint16_t> romAtB;
    std::vector<uint8_t> saveAtB;
    uint32_t progressAtB=0, totalAtB=0;
};
Context* active=nullptr;

bool detect(){
    auto& x=*active;
    ++x.detects;
    const Counts before(x.bus);
    auto rom=x.bus.rom;auto save=x.bus.save;
    // Match the public QuickDetect contract: replace cached recognition
    // and NOR/SAVE evidence with a fresh actual JEDEC/CFI inspection.
    x.cart=inspect(x.bus,true);
    assert(x.cart.restored&&x.bus.stage==0&&x.bus.mode==FakeBus::Read);
    assert(before.noChanges(x.bus)&&x.bus.rom==rom&&x.bus.save==save);
    x.afterDetect=Counts(x.bus);
    return x.cart.restored;
}
void observe(QuickStage s,QuickState q){
    auto& x=*active;
    if(s==QuickStage::Nor&&q==QuickState::Running){++x.norStarted;x.atNorStart=Counts(x.bus);}
    if(s==QuickStage::Nor&&q==QuickState::Passed){++x.norPassed;x.atNorPass=Counts(x.bus);}
    if(s==QuickStage::Verify&&q==QuickState::Running)++x.verifyStarted;
    if(s==QuickStage::Verify&&q==QuickState::Passed)++x.verifyPassed;
    if(s==QuickStage::Init&&q==QuickState::Running)++x.initStarted;
}
void progress(const char* phase,uint32_t done,uint32_t total){
    auto& x=*active;
    if(!x.cancel||x.hit)return;
    bool hit=x.cut==Cut::NorFirst?!strcmp(phase,"NOR MARK")&&done==1:
        !strcmp(phase,"VERIFY")&&(x.cut==Cut::VerifyFirst?done==Sector:done==total);
    if(!hit)return;
    assert(total>0&&done>0);
    x.hit=true;x.progressAtB=done;x.totalAtB=total;
    x.atB=Counts(x.bus);x.romAtB=x.bus.rom;x.saveAtB=x.bus.save;
    x.stop.requested=true;x.bus.afterB=true;
}
bool quick(Context& x,File& f,bool cancel=false,Cut cut=Cut::NorFirst){
    active=&x;
    x.stop={};x.cancel=cancel;x.cut=cut;x.hit=false;
    x.detects=x.norStarted=x.norPassed=x.verifyStarted=x.verifyPassed=x.initStarted=0;
    x.progressAtB=x.totalAtB=0;
    x.bus.afterB=false;x.bus.unexpectedAfterB=0;
    const bool ok=quickProgramSramFromFile(x.bus,x.cart,f.fp,x.parsed,progress,observe,detect,&x.stop);
    assert(x.parsed.ok&&x.parsed.crc==f.info.crc&&x.parsed.bytes==f.info.bytes);
    x.bus.afterB=false;
    return ok;
}
bool field(const std::string& r,const char* s){return r.find(std::string(s)+"\n")!=std::string::npos;}
void noPass(const Context& x){
    assert(!x.cart.programmed&&!x.cart.romTest.passed&&!x.cart.readback.passed);
    assert(!x.cart.session.saveInit.attempted&&!x.cart.session.saveInit.passed);
    assert(!canProgram(x.cart,x.parsed));
    const auto report=formatReport(x.cart,&x.parsed);
    assert(field(report,"ROM_program_verified=0")&&field(report,"ROM_test_passed=0")&&
           field(report,"READBACK_passed=0")&&field(report,"SAVE_INIT_result=SKIP"));
}
void denyManual(Context& x,File& f){
    const Counts before(x.bus);const auto rom=x.bus.rom;const auto save=x.bus.save;
    const char* why=nullptr;
    // A fresh stop token deliberately cannot revive stale NOR admission.
    WriteStop fresh;
    assert(!canProgram(x.cart,f.info));
    assert(!programRom(x.bus,x.cart,f.fp,f.info,nullptr,why,false,nullptr,nullptr,nullptr,&fresh));
    assert(why&&!strcmp(why,"preflight rejected")&&!fresh.requested&&!fresh.stopped);
    assert(before.allSame(x.bus)&&x.bus.rom==rom&&x.bus.save==save);
}
void healthy(Context& x,File& f,uint32_t capacity){
    const Counts before(x.bus);
    assert(quick(x,f));
    assert(x.detects==1&&x.norStarted==1&&x.norPassed==1&&x.verifyStarted==1&&x.verifyPassed==1&&x.initStarted==1);
    assert(!x.stop.stopped&&!x.stop.requested&&!x.hit&&x.cart.programmed&&
           x.cart.romTest.attempted&&x.cart.romTest.passed&&x.cart.romTest.bytes==capacity&&
           x.cart.romLimit==capacity&&!x.cart.capacityUncertain&&canProgram(x.cart,f.info));
    // Actual fresh NOR preparation plus image writes, not just a stale PASS.
    assert(x.atNorPass.erase-x.atNorStart.erase>=capacity/Sector&&
           x.atNorPass.words>x.atNorStart.words);
    assert(x.bus.erasures>x.atNorPass.erase&&x.bus.programs>before.words);
    assert(x.cart.session.saveInit.attempted&&x.cart.session.saveInit.passed);
    assert(!x.cart.readback.attempted); // the detection replaced prior proof
    const Counts written(x.bus);
    x.cart.readback=compareRom(x.bus,x.cart,f.fp,f.info);
    assert(x.cart.readback.complete&&x.cart.readback.passed&&
           x.cart.readback.checkedBytes==f.info.bytes&&x.cart.readback.cartCrc==f.info.crc);
    assert(written.allSame(x.bus));
    const auto end=((f.data.size()+Sector-1)/Sector)*Sector;
    for(size_t i=0;i<end;++i){
        const uint8_t actual=uint8_t(x.bus.rom[i/2]>>(8*(i%2)));
        assert(actual==(i<f.data.size()?f.data[i]:0xff));
    }
    assert(x.bus.stage==0&&x.bus.mode==FakeBus::Read&&!x.bus.ew&&!x.bus.er&&!x.bus.ready);
}
const char* cutName(Cut cut){
    switch(cut){
        case Cut::NorFirst:return "NOR first marker";
        case Cut::VerifyFirst:return "VERIFY first sector";
        case Cut::VerifyLast:return "VERIFY final sector";
    }
    return "?";
}
void sequence(Cut cut,Change change){
    Context x;
    File oldImage(Small+1,1),nextImage(Small+1,2),smallImage(Sector+1,3);
    assert(oldImage.info.crc!=nextImage.info.crc&&nextImage.info.bytes>Small);
    healthy(x,oldImage,Large);

    // An actual prior success is present before each B case.
    assert(x.cart.programmed&&x.cart.readback.passed);
    const Counts before(x.bus);
    assert(!quick(x,nextImage,true,cut));
    assert(x.detects==1&&x.norStarted==1&&x.hit&&x.stop.requested&&x.stop.stopped);
    assert(x.progressAtB==(cut==Cut::VerifyLast?3*Sector:cut==Cut::VerifyFirst?Sector:1));
    assert(x.initStarted==0&&x.verifyPassed==0&&x.verifyStarted==unsigned(cut!=Cut::NorFirst)&&
           x.norPassed==unsigned(cut!=Cut::NorFirst));
    assert(x.bus.erasures>before.erase&&x.atB.noChanges(x.bus)&&
           x.bus.sr==x.atB.sr&&x.bus.unexpectedAfterB==0&&
           x.bus.rom==x.romAtB&&x.bus.save==x.saveAtB&&
           x.bus.stage==0&&x.bus.mode==FakeBus::Read);
    assert(x.cart.operation==(cut==Cut::NorFirst?"NOR cancelled":"write cancelled"));
    noPass(x);
    denyManual(x,nextImage);

    // Change the synthetic physical device only between attempts. Retain
    // the same object/counters, and require the explicit new Quick command
    // to rescan and reject before active SAVE/NOR preparation.
    if(change==Change::UnknownProfile){
        x.bus.maker=0x1234;x.bus.device=0x5678;
    }else{
        x.bus.rom.resize(Small/2);cfiTable(x.bus.cfi,18);
    }
    const Counts changed(x.bus);const auto rom=x.bus.rom;const auto save=x.bus.save;
    assert(!quick(x,nextImage));
    assert(x.detects==1&&!x.stop.stopped&&!x.hit&&x.norStarted==0&&
           x.norPassed==0&&x.verifyStarted==0&&x.verifyPassed==0&&x.initStarted==0);
    assert(changed.noChanges(x.bus)&&x.afterDetect.allSame(x.bus)&&
           x.bus.rom==rom&&x.bus.save==save);
    assert(!x.cart.romTest.attempted&&!x.cart.saveTest.attempted);
    if(change==Change::UnknownProfile){
        assert(!canTestNor(x.cart)&&x.cart.matches==0&&x.cart.operation=="quick: unsupported NOR geometry/profile or bus failure");
    }else{
        assert(canTestNor(x.cart)&&x.cart.cfi.bytes==Small&&x.cart.romLimit==Small&&
               x.parsed.bytes==Small+1&&x.cart.operation=="quick: preflight rejected");
    }
    noPass(x);
    denyManual(x,nextImage);

    if(change==Change::UnknownProfile){
        // Reconnect the known synthetic profile, then explicitly request retry.
        x.bus.maker=0xc2;x.bus.device=0x22fc;
        healthy(x,nextImage,Large);
    }else{
        // The smaller window remains in effect; the new selected image fits.
        healthy(x,smallImage,Small);
    }
    printf("PASS %s / %s: B stops, stale manual denied, fresh detect rejects, explicit retry verified\n",
           cutName(cut),change==Change::UnknownProfile?"unknown profile":"smaller window");
}
} // namespace

int main(){
    unsigned sequences=0;
    for(auto cut:{Cut::NorFirst,Cut::VerifyFirst,Cut::VerifyLast})
        for(auto change:{Change::UnknownProfile,Change::SmallerWindow}){
            sequence(cut,change);++sequences;
        }
    printf("PASS M05-02a: %u sequences, 12 manual refusals, 6 Quick refusals, 12 successful writes with independent readback\n",sequences);
}
