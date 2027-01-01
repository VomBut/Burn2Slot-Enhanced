// SPDX-License-Identifier: GPL-3.0-or-later
// #203: model interrupted diagnostics using production marker generation.
// The ROM prefix is a synthetic CRC fixture, not recovered game data.
#include "old_save_source.h"
#include <cassert>
#include <filesystem>
#include <iostream>
#include <unistd.h>
#ifdef NDEBUG
#error Checks require assertions
#endif
using namespace b2se;
using namespace b2se::old_save;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
constexpr uint32_t Capacity=8*MiB, Sector=128*KiB, Sectors=Capacity/Sector;
constexpr uint32_t Prefix=MiB, PrefixSectors=Prefix/Sector;
using Tail=old_rom::Tail;
struct Device:FakeBus {
    uint32_t saveReads=0, serial=0, maxWord=0;
    uint16_t readRom(uint32_t w) override {
        maxWord=std::max(maxWord,w);
        return FakeBus::readRom(w);
    }
    uint8_t readSave(uint32_t a) override {
        assert(a<save.size());
        ++saveReads;
        return FakeBus::readSave(a);
    }
    bool eepromWriteBits(const uint16_t*,size_t) override {++serial;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++serial;return false;}
    bool eepromReady() override {++serial;return false;}
    auto commands() const {
        return std::array<unsigned,6>{romWrites,saveWrites,erasures,programs,bufferCount,serial};
    }
};
struct Monitor {
    Device& device;
    const Cart& cart;
    Observation seen;
    static bool live(void* ctx,const Bus& bus,const Cart& c,const Observation& s){
        const auto& m=*static_cast<Monitor*>(ctx);
        return &bus==&m.device && &c==&m.cart && m.device.mode==FakeBus::Read &&
            s.board==m.seen.board && s.revision==m.seen.revision &&
            s.session==m.seen.session && s.generation==m.seen.generation &&
            s.operation==m.seen.operation && s.independent && s.stable &&
            !s.conflict && s.readArray;
    }
};
enum class Mode { Low, High, Auto };
struct Point {
    NorStep phase;
    uint32_t done;
    bool cancel;
};
struct Interrupt {
    Point point;
    WriteStop stop;
    unsigned hits=0;
    static Interrupt* active;
    static void progress(NorStep phase,uint32_t done,uint32_t total){
        auto& i=*active;
        if(i.point.cancel&&phase==i.point.phase&&done==i.point.done){
            assert(done<=total);
            ++i.hits;
            i.stop.requested=true;
        }
    }
};
Interrupt* Interrupt::active=nullptr;

struct Case {
    const char* name;
    Point point;
    bool match;
    Tail layout;
    bool lastSector=false;
};
const char* modeName(Mode m){
    return m==Mode::Low?"low":m==Mode::High?"high":"auto";
}
unsigned passed=0, denied=0, matched=0;
void run(Mode mode,const Case& tc,const std::vector<uint8_t>& image,
         FILE* reference,const std::string& path){
    std::cout<<modeName(mode)<<'/'<<tc.name<<std::flush;
    Device b;
    auto diagnostic=inspect(b,true,nullptr,false);
    assert(canTestNor(diagnostic)&&diagnostic.romLimit==Capacity);
    std::fill(b.rom.begin(),b.rom.end(),0xffff);
    // Force the production lean path to choose its mirrored high sites.
    // Only the first sector is seeded; the future tail starts entirely erased.
    if(mode==Mode::High)b.rom[0]=0;
    const auto save=b.save;
    Interrupt cut{tc.point,{},0};
    Interrupt::active=&cut;
    const bool ok=mode==Mode::Auto?
        testNorAuto(b,diagnostic,nullptr,nullptr,&cut.stop,Interrupt::progress):
        testNor(b,diagnostic,false,nullptr,nullptr,true,&cut.stop,Interrupt::progress);
    Interrupt::active=nullptr;
    assert(ok==!tc.point.cancel);
    assert(diagnostic.romTest.attempted&&diagnostic.romTest.passed==ok);
    assert(cut.hits==unsigned(tc.point.cancel));
    assert(cut.stop.stopped==tc.point.cancel);
    if(tc.point.cancel)assert(!strcmp(diagnostic.romTest.reason,"NOR cancelled"));
    if(mode==Mode::High)assert(diagnostic.norMarkerBaseWord==Sector/2-1);
    if(mode==Mode::Low)assert(diagnostic.norMarkerBaseWord==0);
    assert(b.mode==FakeBus::Read&&b.save==save&&!b.saveWrites&&!b.saveReads&&!b.serial);

    // Artificially restore ONLY the valid old ROM prefix. No tail repair,
    // copying a finished pattern, or hardware programming is performed.
    const std::vector<uint16_t> tail(b.rom.begin()+Prefix/2,b.rom.end());
    for(uint32_t i=0;i<Prefix;i+=2)
        b.rom[i/2]=uint16_t(image[i])|(uint16_t(image[i+1])<<8);
    assert(std::equal(tail.begin(),tail.end(),b.rom.begin()+Prefix/2));
    const bool empty=std::all_of(tail.begin(),tail.end(),[](uint16_t w){return w==0xffff;});
    assert(empty==(tc.match&&tc.layout==Tail::Erased));

    // New session, fresh Cart and independent synthetic mapping evidence.
    // inspect is part of the model setup, NOT the read-only capture.
    auto fresh=inspect(b,true,nullptr,false);
    assert(canTestNor(fresh)&&!fresh.capacityUncertain&&!fresh.romTest.attempted);
    assert(std::equal(tail.begin(),tail.end(),b.rom.begin()+Prefix/2));
    Revision profile{"test","A",{b.maker,b.device,b.ext1,b.ext2},Capacity,Sector,
                     NorDriver::AmdDirect,sd::Kind::SramFram,32*KiB,true,true};
    Observation seen{"test","A",2,3,4+passed,true,true,false,true};
    Monitor monitor{b,fresh,seen};
    SramSource source(b,fresh,seen,Monitor::live,&monitor);
    sb::PosixFiles files;
    const auto before=b.commands();
    b.maxWord=0;
    assert(!std::filesystem::exists(path));
    const auto r=source.capture({profile},reference,files,path);
    assert(before==b.commands()&&b.save==save&&
           std::equal(tail.begin(),tail.end(),b.rom.begin()+Prefix/2));
    if(tc.match){
        assert(r.state==State::Captured&&r.rom.status==old_rom::Status::Matched);
        assert(r.rom.tail==tc.layout&&r.rom.offset==Capacity&&b.maxWord==Capacity/2-1);
        assert(r.rom.image.exactDb&&r.rom.image.crc==0x27f7b403u&&r.rom.image.bytes==Prefix);
        assert(r.backup.receipt.valid()&&!r.attempt.oldNoSaveProven);
        assert(b.saveReads==2*save.size()&&std::filesystem::exists(path));
        assert(std::filesystem::remove(path));
        ++matched;
        std::cout<<" MATCH ("<<(empty?"erased":"complete layout")<<")";
    }else{
        assert(r.state==State::OldImage&&r.rom.status==old_rom::Status::NonErasedTail);
        assert(r.rom.offset>=Prefix&&r.rom.offset<Capacity&&!r.rom.image.ok);
        if(tc.lastSector)assert(r.rom.offset>=Capacity-Sector);
        assert(!r.backup.receipt.valid()&&!b.saveReads&&!std::filesystem::exists(path));
        ++denied;
        std::cout<<" DENY offset="<<r.rom.offset;
    }
    std::cout<<"; no active commands during capture\n";
    ++passed;
}
}

int main(){
    std::vector<uint8_t> image(Prefix,0xff);
    header(image);
    // Same synthetic exact SRAM32 CRC fixture as test_old_save_source.cpp.
    const uint8_t crc[]={0x3e,0xe4,0xfd,0xc3};
    std::copy(crc,crc+4,image.end()-4);
    FILE* reference=romFile(image);
    const auto r=analyzeRom(reference);
    assert(r.exactDb&&r.crc==0x27f7b403u&&r.save.type==SaveType::Sram);
    char dir[]="/tmp/b2s-interrupted-pass-XXXXXX";
    assert(mkdtemp(dir));
    const std::string path=std::string(dir)+"/OLD.BAK";
    for(auto mode:{Mode::Low,Mode::High,Mode::Auto}){
        const auto first=mode==Mode::Auto?NorStep::EraseMark:NorStep::MarkFirst;
        const auto second=mode==Mode::Auto?NorStep::MarkSecond:NorStep::EraseSecond;
        const auto layout=mode==Mode::Low?Tail::Low:mode==Mode::High?Tail::High:Tail::Disjoint;
        const Case cases[]={
            {"complete",{first,0,false},true,layout},
            {"before-first",{first,0,true},true,Tail::Erased},
            {"before-tail",{first,PrefixSectors,true},true,Tail::Erased},
            {"first-tail",{first,PrefixSectors+1,true},false,Tail::Erased},
            {"first-before-last",{first,Sectors-1,true},false,Tail::Erased},
            {"between-passes",{second,0,true},false,Tail::Erased},
            {"second-before-tail",{second,PrefixSectors,true},false,Tail::Erased},
            {"second-first-tail",{second,PrefixSectors+1,true},false,Tail::Erased},
            {"second-before-last",{second,Sectors-1,true},false,Tail::Erased,true}
        };
        for(const auto& tc:cases)run(mode,tc,image,reference,path);
    }
    // Auto has a cancellable readback phase AFTER both sets are complete.
    // Exact tail content can match despite that cancelled diagnostic: #179
    // recognizes content only, not a completed prior diagnostic or provenance.
    for(const Case& tc:{
        Case{"before-verify",{NorStep::Verify,0,true},true,Tail::Disjoint},
        Case{"verify-before-last",{NorStep::Verify,Sectors-1,true},true,Tail::Disjoint}
    })run(Mode::Auto,tc,image,reference,path);
    assert(!fclose(reference));
    assert(std::filesystem::remove(dir));
    assert(passed==29&&denied==18&&matched==11);
    std::cout<<"PASS interrupted marker tail: "<<passed<<" cases, "
             <<denied<<" rejected, "<<matched<<" content matches\n";
}
