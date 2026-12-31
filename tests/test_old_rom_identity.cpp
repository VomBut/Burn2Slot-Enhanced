// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic images only. CRC fixtures intentionally collide with database
// metadata; they are not game data. No device access, command or erase.
#include "old_rom_identity.h"
#include <cassert>
#include <cstring>
#include <vector>
#ifdef NDEBUG
#error Assertions must be enabled
#endif
using namespace b2se;
using namespace b2se::old_rom;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
unsigned checks = 0;
void expect(bool v, const char* name) {
    if (!v) fprintf(stderr, "FAIL %s\n", name);
    assert(v);
    ++checks;
}
struct CounterBus : FakeBus {
    uint32_t readCount = 0, maxRead = 0, saveReads = 0, eeWrites = 0, eeReads = 0, ready = 0;
    explicit CounterBus(uint32_t cap = 2*MiB): FakeBus(cap) {}
    uint16_t readRom(uint32_t w) override {
        assert(w < rom.size()); ++readCount; maxRead = std::max(maxRead, w);
        return FakeBus::readRom(w);
    }
    uint8_t readSave(uint32_t a) override { ++saveReads; return FakeBus::readSave(a); }
    bool eepromWriteBits(const uint16_t*,size_t) override { ++eeWrites; return false; }
    bool eepromReadBits(uint16_t*,size_t) override { ++eeReads; return false; }
    bool eepromReady() override { ++ready; return false; }
    void assertReadOnly() const {
        expect(!romWrites && !erasures && !programs && !bufferCount && !saveReads &&
               !saveWrites && !eeWrites && !eeReads && !ready, "zero NOR/SAVE/EEPROM commands");
    }
    void install(const std::vector<uint8_t>& image) {
        assert(image.size() <= rom.size()*2 && !(image.size() & 1));
        std::fill(rom.begin(),rom.end(),0xffff);
        for (size_t i=0;i<image.size();i+=2)
            rom[i/2]=uint16_t(image[i]) | (uint16_t(image[i+1])<<8);
        readCount=maxRead=0;
    }
};
struct Ref {
    FILE* fp;
    explicit Ref(const std::vector<uint8_t>& bytes):fp(romFile(bytes)){}
    ~Ref(){assert(fclose(fp)==0);}
};
std::vector<uint8_t> image(unsigned type=0){
    std::vector<uint8_t> bytes(MiB,0xff);header(bytes);
    // Reuse existing synthetic fixtures, no game bytes. Type 1 is exact
    // EEPROM512; type 2 exact None + RTC; type 3 same CRC, different bytes.
    if (type==1) {
        memcpy(bytes.data()+16380,"FLASH_V126",10);memcpy(bytes.data()+24576,"SRAM_V113",9);
        const uint8_t t[]={0x4a,0x43,0x26,0xe1};std::copy(t,t+4,bytes.end()-4);
    } else if (type==2) {
        memcpy(bytes.data()+16380,"SRAM_V113",9);memcpy(bytes.data()+24576,"SIIRTC_V001",11);
        const uint8_t t[]={0x45,0x00,0x75,0x49};std::copy(t,t+4,bytes.end()-4);
    } else if (type==3) {
        memcpy(bytes.data()+16380,"SRAM_V113",9);memcpy(bytes.data()+24576,"EEPROM_V124",11);
        const uint8_t t[]={0x97,0x30,0xc0,0xd7};std::copy(t,t+4,bytes.end()-4);
    } else {
        const uint8_t t[]={0x6d,0x00,0xc5,0xf2};std::copy(t,t+4,bytes.end()-4);
    }
    return bytes;
}
struct Live {
    Lease lease;
    bool alive=true;
    static bool check(void* ctx,const Lease& l){
        auto& s=*static_cast<Live*>(ctx);
        return s.alive && l.session==s.lease.session && l.generation==s.lease.generation &&
               l.operation==s.lease.operation && l.physicalBytes==s.lease.physicalBytes &&
               l.mappedBytes==s.lease.mappedBytes && s.lease.geometryVerified &&
               s.lease.readArrayVerified;
    }
};
struct FaultSource: ReadOnlyRom {
    BusReader& bus; uint32_t failAt=0xffffffffu, staleAt=0xffffffffu;
    bool stale=false;
    explicit FaultSource(BusReader& b):bus(b){}
    bool current(const Lease& l) override { return !stale && bus.current(l); }
    bool readWord(uint32_t w,uint16_t& v) override {
        if(w==staleAt){stale=true;return false;}
        return w!=failAt && bus.readWord(w,v);
    }
};
enum class Fault { None, CancelFile, CancelCompare, CancelEnd, InvalidateStart,
                   InvalidateEnd, ChangeRef, AppendRef, ChangeRefAndBus,
                   ReplaceWithRTC, CrossRtc, AppendSeekEnd, CursorMove };
Fault fault=Fault::None;
WriteStop* ticket=nullptr; Live* active=nullptr; FILE* ref=nullptr; CounterBus* cart=nullptr;
void progress(const char* phase,uint32_t done,uint32_t total) {
    if(!strcmp(phase,"OLD ROM FILE")){
        if(fault==Fault::CancelFile&&done==total)ticket->requested=true;
        return;
    }
    assert(!strcmp(phase,"OLD ROM COMPARE"));
    if(fault==Fault::CancelCompare&&done>=4096)ticket->requested=true;
    if(fault==Fault::CancelEnd&&done==total)ticket->requested=true;
    if(fault==Fault::InvalidateStart&&!done)++active->lease.generation;
    if(fault==Fault::InvalidateEnd&&done==total)++active->lease.operation;
    if((fault==Fault::ChangeRef||fault==Fault::ChangeRefAndBus)&&!done){
        assert(!fseek(ref,0x400,SEEK_SET));assert(fputc(0xfe,ref)!=EOF);assert(!fflush(ref));
        assert(!fseek(ref,0,SEEK_SET));
        if(fault==Fault::ChangeRefAndBus)cart->rom[0x200]=0xfffe;
    }
    if((fault==Fault::ReplaceWithRTC||fault==Fault::CrossRtc)&&!done){
        auto replacement=image(fault==Fault::ReplaceWithRTC?2:0);
        if(fault==Fault::CrossRtc)memcpy(replacement.data()+4093,"SIIRTC_V001",11);
        assert(!fseek(ref,0,SEEK_SET));
        assert(fwrite(replacement.data(),1,replacement.size(),ref)==replacement.size());
        assert(!fflush(ref));assert(!fseek(ref,0,SEEK_SET));
        cart->install(replacement);
    }
    if(fault==Fault::CursorMove&&done==4096)assert(!fseek(ref,4098,SEEK_SET));
    if((fault==Fault::AppendRef||fault==Fault::AppendSeekEnd)&&done==total){
        assert(!fseek(ref,0,SEEK_END));assert(fputc(0xee,ref)!=EOF);assert(!fflush(ref));
        // Restore the compare cursor to ORIGINAL EOF, not new EOF.
        if(fault==Fault::AppendRef)assert(!fseek(ref,MiB,SEEK_SET));
    }
}
}
int main(){
    auto none=image(), eeprom=image(1), rtc=image(2), sameCrc=image(3);
    CounterBus b; Lease lease{1,2,3,2*MiB,2*MiB,true,true}; Live live{lease};
    BusReader reader(b,lease,Live::check,&live); FaultSource source(reader);
    Ref old(none), ee(eeprom), rrtc(rtc), collision(sameCrc);
    auto verifyCase=[&](FILE* file,Status expected,uint32_t off,const char* label){
        const auto result=verify(source,lease,file);
        expect(result.status==expected && result.offset==off,label);
        expect((expected==Status::Matched)==result.image.ok,"no partial identity");
        b.assertReadOnly();
        return result;
    };
    b.install(none);auto match=verifyCase(old.fp,Status::Matched,2*MiB,"exact old None + erased tail");
    expect(match.image.exactDb && explicitNoSave(match.image) && match.image.crc==0x16e5d0f2u &&
           match.image.bytes==MiB,"exact old identity, not physical SAVE evidence");
    expect(b.readCount==MiB && b.maxRead==MiB-1,"all words of full window");
    expect(b.save[0]!=0xff,"old separate SAVE not assumed disposable");
    b.install(eeprom);auto em=verifyCase(ee.fp,Status::Matched,2*MiB,"known old EEPROM");
    expect(em.image.save.type==SaveType::Eeprom4K&&em.image.save.bytes==512,"old ROM requirement only");
    b.install(none);verifyCase(collision.fp,Status::ImageMismatch,16380,"same CRC/length but different bytes");
    verifyCase(rrtc.fp,Status::UnsupportedGame,0,"exact RTC blocked");
    b.install(none);b.rom[0x1000]^=0x100;
    verifyCase(old.fp,Status::ImageMismatch,0x2001,"high-byte mismatch offset");
    b.install(none);b.rom.back()=0x00ff;
    verifyCase(old.fp,Status::NonErasedTail,2*MiB-1,"non-erased last byte possible old Batteryless");
    b.install(none);b.rom[MiB/2]=0xfffe;
    verifyCase(old.fp,Status::NonErasedTail,MiB,"first tail byte");
    auto unknown=none;unknown.back()^=1;Ref un(unknown);
    b.install(none);verifyCase(un.fp,Status::UnknownGame,0,"unknown patched old image");
    expect(!b.readCount,"unknown file zero ROM reads");
    auto invalid=none;invalid[0xb2]=0;Ref bad(invalid);
    verifyCase(bad.fp,Status::InvalidReference,0,"invalid header");
    verifyCase(nullptr,Status::InvalidReference,0,"null file");
    auto odd=none;odd.push_back(0xff);Ref oddFile(odd);
    verifyCase(oddFile.fp,Status::InvalidReference,0,"odd old image");
    for(unsigned i=0;i<10;++i){
        Lease l=lease;
        switch(i){
        case 0:l.session=0;break;case 1:l.generation=0;break;case 2:l.operation=0;break;
        case 3:l.geometryVerified=false;break;case 4:l.readArrayVerified=false;break;
        case 5:l.mappedBytes=MiB;break;case 6:l.physicalBytes=MaxRom;l.mappedBytes=MaxRom;break;
        case 7:l.physicalBytes=MaxRom;l.mappedBytes=2*MiB;break;
        case 8:l.physicalBytes=l.mappedBytes=2*MiB+1;break;
        default:l.physicalBytes=l.mappedBytes=0;break;
        }
        expect(verify(source,l,old.fp).status==Status::InvalidLease,"invalid full physical lease");
    }
    expect(!b.readCount,"invalid lease no reads");
    {Lease small=lease;small.physicalBytes=small.mappedBytes=512*KiB;Live state{small};
     BusReader r(b,small,Live::check,&state);
     expect(verify(r,small,old.fp).status==Status::ReferenceTooLarge,"reference too large");}
    {uint16_t v=0;expect(!reader.readWord(lease.mappedBytes/2,v),"adapter end bound");
     BusReader noCheck(b,lease,nullptr,nullptr);expect(!noCheck.readWord(0,v),"no implicit live evidence");}
    for(unsigned i=0;i<3;++i){
        live.lease=lease;
        if(i==0)++live.lease.session;else if(i==1)++live.lease.generation;else ++live.lease.operation;
        verifyCase(old.fp,Status::Stale,0,"stale insertion/generation/operation");
    }
    live.lease=lease;expect(!b.readCount,"stale no reads");
    source.failAt=10;verifyCase(old.fp,Status::ReadFailed,20,"read error");
    source.failAt=0xffffffffu;source.staleAt=10;verifyCase(old.fp,Status::Stale,20,"revoked during read");
    source.stale=false;source.staleAt=0xffffffffu;
    for(Fault f:{Fault::CancelFile,Fault::CancelCompare,Fault::CancelEnd,Fault::InvalidateStart,
                 Fault::InvalidateEnd,Fault::ChangeRef,Fault::AppendRef,Fault::ChangeRefAndBus,
                 Fault::ReplaceWithRTC,Fault::CrossRtc,Fault::AppendSeekEnd,Fault::CursorMove}){
        Ref fixture(none);b.install(none);live.lease=lease;WriteStop stop;ticket=&stop;active=&live;
        ref=fixture.fp;cart=&b;fault=f;
        const auto result=verify(source,lease,fixture.fp,progress,&stop);
        Status want=Status::Cancelled;
        if(f==Fault::InvalidateStart||f==Fault::InvalidateEnd)want=Status::Stale;
        if(f==Fault::ChangeRef)want=Status::ImageMismatch;
        if(f==Fault::AppendRef||f==Fault::ChangeRefAndBus||f==Fault::AppendSeekEnd||
           f==Fault::CursorMove)want=Status::ReferenceChanged;
        if(f==Fault::ReplaceWithRTC||f==Fault::CrossRtc)want=Status::UnsupportedGame;
        expect(result.status==want&&!result.image.ok,"progress cancellation/staleness/file mutation");
        if(f==Fault::CancelFile||f==Fault::InvalidateStart)expect(b.readCount==0,"before scan no reads");
        if(f==Fault::ReplaceWithRTC)expect(result.offset==24576,"same CRC new RTC refused");
        if(f==Fault::CrossRtc)expect(result.offset==4093,"cross-chunk RTC refused");
        b.assertReadOnly();
    }
    fault=Fault::None;live.lease=lease;b.install(none);
    verifyCase(old.fp,Status::Matched,2*MiB,"fresh verify after rejected attempt");
    for(uint32_t size:{MiB,16*MiB}){
        CounterBus large(size);large.install(none);
        Lease l=lease;l.physicalBytes=l.mappedBytes=size;
        Live state{l};BusReader r(large,l,Live::check,&state);
        auto result=verify(r,l,old.fp);
        expect(result.status==Status::Matched&&result.offset==size,"full independent 1/16MiB mapping");
        expect(large.readCount==size/2&&large.maxRead==size/2-1,"no hardcoded 8MiB limit");
        large.assertReadOnly();
    }
    printf("PASS #88 old ROM identity: %u assertions; byte-exact reference and full tail; no writes or SAVE traffic; synthetic data only\n",checks);
}
