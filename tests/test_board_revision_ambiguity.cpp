// SPDX-License-Identifier: GPL-3.0-or-later
// #218: exercise actual SramSource and Revision, not a parallel catalogue model.
// All evidence, device contents and files are synthetic. No DS producer.
#include "old_save_source.h"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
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
using Traffic=std::array<uint64_t,8>;
struct Device:FakeBus {
    uint64_t words=0,bytes=0,serial=0;
    std::vector<unsigned> visits;
    bool bounded=false;
    explicit Device(uint32_t n):FakeBus(8*MiB,n),visits(n){}
    uint16_t readRom(uint32_t w) override{
        assert(!bounded||w<rom.size());++words;return FakeBus::readRom(w);
    }
    uint8_t readSave(uint32_t a) override{
        assert(a<save.size());++visits[a];++bytes;return FakeBus::readSave(a);
    }
    bool eepromWriteBits(const uint16_t*,size_t) override {++serial;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++serial;return false;}
    bool eepromReady() override {++serial;return false;}
    Traffic traffic() const {
        return {words,bytes,romWrites,saveWrites,erasures,programs,bufferCount,serial};
    }
};
struct Files:sb::PosixFiles {
    unsigned creates=0,opens=0;
    int createExclusive(const char* p) override{++creates;return sb::PosixFiles::createExclusive(p);}
    int openRead(const char* p) override{++opens;return sb::PosixFiles::openRead(p);}
};
struct Temp {
    std::string dir;
    unsigned id=0;
    Temp(){char p[]="/tmp/b2s-revision-XXXXXX";assert(mkdtemp(p));dir=p;}
    ~Temp(){std::filesystem::remove_all(dir);}
    std::string path(){return dir+"/V"+std::to_string(1000000+id++)+".BAK";}
};
struct Image {
    std::vector<uint8_t> data;
    FILE* file;
    RomInfo info;
    explicit Image(bool sram=false):data(MiB,0xff),file(nullptr){
        header(data);
        // Synthetic fixtures with the exact database metadata used by
        // test_old_save_source.cpp; no game image or code from a game.
        const uint8_t a[]={0x3e,0xe4,0xfd,0xc3},b[]={0x6d,0x00,0xc5,0xf2};
        const auto* suffix=sram?a:b;
        std::copy(suffix,suffix+4,data.end()-4);
        file=romFile(data);info=analyzeRom(file);
        assert(info.ok&&info.exactDb&&info.headerOk&&info.bytes==MiB);
        assert(sram?(info.save.type==SaveType::Sram&&info.save.bytes==32*KiB):explicitNoSave(info));
    }
    ~Image(){assert(!fclose(file));}
    void install(Device& b) const{
        std::fill(b.rom.begin(),b.rom.end(),0xffff);
        for(uint32_t i=0;i<data.size();i+=2)b.rom[i/2]=uint16_t(data[i])|(uint16_t(data[i+1])<<8);
    }
};
struct Monitor {
    const Device& dev;
    const Cart& scan;
    Observation seen;
    unsigned calls=0,policy=0,actions=0;
    static bool live(void* ctx,const Bus& bus,const Cart& c,const Observation& s){
        auto& m=*static_cast<Monitor*>(ctx);++m.calls;
        return &bus==&m.dev&&&c==&m.scan&&s.board==m.seen.board&&s.revision==m.seen.revision&&
            s.session==m.seen.session&&s.generation==m.seen.generation&&s.operation==m.seen.operation&&
            s.independent&&s.stable&&!s.conflict&&s.readArray;
    }
    static bool allowed(void* ctx,const Bus&,const Cart&,const sb::Attempt&){
        ++static_cast<Monitor*>(ctx)->policy;return true;
    }
    static bool first(void* ctx,Bus& b){
        ++static_cast<Monitor*>(ctx)->actions;b.writeSave(0,0x52);return true; // FakeBus only
    }
};
struct Fixture {
    Device bus;
    Cart scan;
    Image old;
    Revision profile;
    Observation seen{"board-A","rev-1",7,5,1,true,true,false,true};
    explicit Fixture(uint32_t n=32*KiB,bool sram=false):bus(n),scan(inspect(bus,true,nullptr,false)),
        old(sram),profile{seenBoard(),seenRevision(),{bus.maker,bus.device,bus.ext1,bus.ext2},
            8*MiB,128*KiB,NorDriver::AmdDirect,sd::Kind::SramFram,n,true,true}{
        assert(canTestNor(scan)&&!scan.capacityUncertain);
        old.install(bus);bus.words=bus.bytes=0;bus.bounded=true;
        for(uint32_t i=0;i<n;++i)bus.save[i]=uint8_t(i*19u+(i>>8));
    }
    static const char* seenBoard(){return "board-A";}
    static const char* seenRevision(){return "rev-1";}
};
unsigned refusals=0,controls=0;
void noAdmission(Fixture& f,Temp& tmp,const char* label,const std::vector<Revision>& catalog,
                 State expected,bool compared=false){
    const auto before=f.bus.traffic();const auto save=f.bus.save;const auto rom=f.bus.rom;
    Files files;Monitor m{f.bus,f.scan,f.seen};WriteStop stop;
    SramSource src(f.bus,f.scan,f.seen,Monitor::live,&m,&stop,{&m,Monitor::allowed,Monitor::first});
    const auto path=tmp.path();
    const auto r=src.capture(catalog,f.old.file,files,path);
    if(r.state!=expected)std::cerr<<label<<": got "<<int(r.state)<<" expected "<<int(expected)<<'\n';
    assert(r.state==expected&&!r.backup.receipt.valid()&&!src.retainsMapping());
    assert(!files.creates&&!files.opens&&!std::filesystem::exists(path));
    uint8_t x=0;
    assert(!src.current(r.attempt)&&src.readAt(0,&x,1)<0&&
           src.dispatch(f.old.file,files)==Dispatch::Unavailable&&
           src.capture(catalog,f.old.file,files,path).state==State::Stale);
    assert(!m.policy&&!m.actions);
    const auto after=f.bus.traffic();
    if(compared){assert(after[0]==before[0]+f.bus.rom.size()&&r.rom.status==old_rom::Status::Matched);}
    else assert(after[0]==before[0]);
    assert(std::equal(before.begin()+1,before.end(),after.begin()+1));
    assert(f.bus.rom==rom&&f.bus.save==save);
    ++refusals;
    std::cout<<"PASS reject "<<label<<" (state "<<int(expected)<<")\n";
}
void duplicates(Fixture& f,Temp& tmp){
    // The second record must count even when it could never match NOR or
    // would be unsupported. Filtering first makes ordering a write gate.
    auto other=f.profile;other.board="unrelated";
    for(unsigned field=0;field<10;++field){
        auto conflict=f.profile;
        switch(field){
        case 0:break; // exact duplicate is still two records
        case 1:conflict.physicalBytes/=2;break;
        case 2:conflict.sectorBytes/=2;break;
        case 3:conflict.jedec[0]^=1;break;
        case 4:conflict.jedec[3]^=1;break;
        case 5:conflict.driver=NorDriver::AmdSwap01;break;
        case 6:conflict.saveBytes*=2;break;
        case 7:conflict.kind=sd::Kind::Flash;break;
        case 8:conflict.linearRom=false;break;
        case 9:conflict=Revision{};conflict.board=f.seen.board;conflict.revision=f.seen.revision;break;
        }
        noAdmission(f,tmp,"duplicate exact key / matching first",{f.profile,other,conflict},State::Ambiguous);
        noAdmission(f,tmp,"duplicate exact key / matching last",{conflict,other,f.profile},State::Ambiguous);
    }
    // Same chip identifiers, NOT the same independently observed board.
    auto wrongBoard=f.profile;wrongBoard.board="board-B";
    auto wrongRevision=f.profile;wrongRevision.revision="rev-10";
    auto wrongCase=f.profile;wrongCase.board="BOARD-A";
    noAdmission(f,tmp,"same JEDEC, no exact key",{wrongBoard,wrongRevision,wrongCase},State::Unconfirmed);
    noAdmission(f,tmp,"empty catalogue",{},State::Unconfirmed);
    auto missing=f.profile;missing.revision.clear();
    noAdmission(f,tmp,"missing revision",{missing},State::Unconfirmed);
    missing=f.profile;missing.board.clear();
    noAdmission(f,tmp,"missing board",{missing},State::Unconfirmed);
}
void labels(Fixture& f,Temp& tmp){
    const auto original=f.seen;
    const std::vector<std::string> invalid={"",std::string(32,'x'),"bad/name","bad\\name","a b","a\tb",
        "a\nb","a\rb","a:b",std::string("a\0b",3),"\xc3\xa9",std::string(1,char(0x7f))};
    for(const auto& label:invalid)for(bool board:{false,true}){
        f.seen=original;auto p=f.profile;
        (board?f.seen.board:f.seen.revision)=label;
        (board?p.board:p.revision)=label;
        // Exact matching invalid strings must not become valid evidence.
        noAdmission(f,tmp,board?"invalid board label":"invalid revision label",{p},State::Unconfirmed);
    }
    f.seen=original;
}
void partialProfiles(Fixture& f,Temp& tmp){
    for(unsigned field=0;field<13;++field){
        auto p=f.profile;State expected=State::Mapping;
        switch(field){
        case 0:p.jedec={};break;
        case 1:p.physicalBytes=0;break;
        case 2:p.sectorBytes=0;break;
        case 3:p.driver=NorDriver::None;break;
        case 4:p.linearRom=false;break;
        case 5:p.separateLinearSram=false;break;
        case 6:p.physicalBytes=MaxRom;break;
        case 7:p.physicalBytes=UINT32_MAX;break;
        case 8:p.physicalBytes-=p.sectorBytes;break;
        case 9:p.sectorBytes=4096;break;
        case 10:p.jedec[2]^=1;break;
        case 11:p.kind=sd::Kind::Unknown;expected=State::Unsupported;break;
        case 12:p.saveBytes=0;expected=State::Unsupported;break;
        }
        noAdmission(f,tmp,"partial or mismatched profile",{p},expected);
    }
    for(uint32_t n:{1u,255u,257u,32767u,65535u,65537u,128*KiB,UINT32_MAX}){
        auto p=f.profile;p.saveBytes=n;
        noAdmission(f,tmp,"invalid SRAM extent",{p},State::Unsupported);
    }
    for(auto k:{sd::Kind::Absent,sd::Kind::Flash,sd::Kind::Eeprom}){
        auto p=f.profile;p.kind=k;
        p.saveBytes=k==sd::Kind::Absent?0:k==sd::Kind::Flash?64*KiB:512;
        noAdmission(f,tmp,"different SAVE protocol",{p},State::Unsupported);
    }
}
void scanGeometry(Fixture& f,Temp& tmp){
    const auto original=f.scan;
    for(unsigned field=0;field<12;++field){
        f.scan=original;auto p=f.profile;
        switch(field){
        case 0:f.scan.romLimit/=2;break;
        case 1:f.scan.profileMin/=2;break;
        case 2:f.scan.profileMax*=2;break;
        case 3:f.scan.cfi.regions[0].count--;break;
        case 4:f.scan.cfi.regions[0].count=UINT32_MAX;break;
        case 5:f.scan.cfi.regions[0].bytes=0;p.sectorBytes=0;break;
        case 6:f.scan.cfi.stride=2;break;
        case 7:f.scan.cfi.count=2;break;
        case 8:f.scan.capacityUncertain=true;break;
        case 9:f.scan.matches=2;break;
        case 10:f.scan.cfi.bytes=f.scan.romLimit=f.scan.profileMin=f.scan.profileMax=p.physicalBytes=MaxRom;
                f.scan.cfi.regions[0].count=MaxRom/p.sectorBytes;break;
        case 11:f.scan.maker=p.jedec[0]=0xffff;break;
        }
        noAdmission(f,tmp,"inconsistent scan geometry",{p},State::Mapping);
    }
    f.scan=original;
}
std::vector<uint8_t> readFile(const std::string& path){
    std::ifstream in(path,std::ios::binary);assert(in);
    return {std::istreambuf_iterator<char>(in),{}};
}
void positive(Temp& tmp,uint32_t n,const std::string& board,const std::string& rev,bool reverse){
    Fixture f(n);f.seen.board=f.profile.board=board;f.seen.revision=f.profile.revision=rev;
    auto b=f.profile;b.board=board.size()==31?"other-board":board+"Z";b.saveBytes=64*KiB;
    auto r=f.profile;r.revision=rev.size()==31?"other-rev":rev+"Z";r.kind=sd::Kind::Flash;
    // Other exact-key records can share all four JEDEC words; those records
    // must not poison an independently identified unique board/revision.
    std::vector<Revision> catalog{b,f.profile,r};
    if(reverse)std::reverse(catalog.begin(),catalog.end());
    Files files;Monitor m{f.bus,f.scan,f.seen};WriteStop stop;
    SramSource src(f.bus,f.scan,f.seen,Monitor::live,&m,&stop,{&m,Monitor::allowed,Monitor::first});
    auto before=f.bus.traffic();const auto path=tmp.path();
    const auto result=src.capture(catalog,f.old.file,files,path);
    assert(result.state==State::Captured&&result.backup.receipt.valid()&&src.retainsMapping());
    assert(f.bus.bytes==2*n&&std::all_of(f.bus.visits.begin(),f.bus.visits.end(),[](unsigned c){return c==2;}));
    assert(result.attempt.old.bytes==n&&result.attempt.old.profile==board+"/"+rev&&
           result.attempt.old.layout=="sram-linear-v1"&&result.attempt.old.romCrc==f.old.info.crc&&
           !result.attempt.oldNoSaveProven);
    const auto stored=readFile(path);
    assert(stored.size()==192+n&&std::equal(f.bus.save.begin(),f.bus.save.end(),stored.begin()+188));
    assert(stored[52]==board.size()+1+rev.size()&&
           std::equal(result.attempt.old.profile.begin(),result.attempt.old.profile.end(),stored.begin()+60));
    // Capture copies the chosen record, and cannot substitute a neighbour
    // when the caller later edits unrelated catalogue data.
    catalog.clear();
    uint8_t x=0;assert(src.readAt(n,&x,1)==0&&src.readAt(n-1,&x,2)<0&&
        src.readAt(n+1,&x,1)<0&&src.readAt(UINT32_MAX,&x,1)<0&&
        src.readAt(0,&x,SIZE_MAX)<0&&src.readAt(0,nullptr,1)<0&&f.bus.bytes==2*n);
    assert(src.readAt(n-1,&x,1)==1&&x==f.bus.save.back()&&f.bus.bytes==2*n+1);
    assert(result.backup.receipt.storedIntact(files)&&files.creates==1);
    const auto after=f.bus.traffic();
    assert(std::equal(before.begin()+2,before.end(),after.begin()+2)&&!m.policy&&!m.actions);
    ++controls;
    std::cout<<"PASS unique key "<<board<<"/"<<rev<<", "<<n<<" bytes, full bounded backup\n";
}
}
int main(){
    Temp tmp;Fixture f;
    duplicates(f,tmp);labels(f,tmp);partialProfiles(f,tmp);scanGeometry(f,tmp);
    Fixture tooSmall(16*KiB,true);
    noAdmission(tooSmall,tmp,"old SRAM32 beyond exact board window",{tooSmall.profile},State::Mismatch,true);
    for(uint32_t n=256;n<=64*KiB;n*=2)positive(tmp,n,"board-A","rev-1",n%1024==0);
    positive(tmp,32*KiB,"A","1",false);
    positive(tmp,64*KiB,std::string(27,'a')+"._-Z",std::string(27,'R')+"._-9",true);
    assert(refusals==85&&controls==11);
    std::cout<<"PASS #218: "<<refusals<<" rejected profiles, "<<controls<<" unique-key/window controls\n";
}
