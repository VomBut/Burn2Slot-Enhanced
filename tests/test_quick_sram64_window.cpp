// SPDX-License-Identifier: GPL-3.0-or-later
// #201: production QuickBackup on a synthetic 64 KiB linear SRAM board.
// No game bytes, actual cartridges, or changes to the write policy.
#include "quick_backup.h"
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
constexpr uint32_t Half=32*KiB, Window=64*KiB, Capacity=8*MiB;
constexpr size_t Header=188;
struct Device:FakeBus {
    Device():FakeBus(Capacity,Window){}
    std::vector<unsigned> beforeWrite=std::vector<unsigned>(Window);
    std::vector<unsigned> clearWrites=std::vector<unsigned>(Window);
    std::vector<unsigned> clearReads=std::vector<unsigned>(Window);
    unsigned serial=0;
    bool clearing=false;
    uint8_t readSave(uint32_t a) override {
        assert(a<Window);
        if(!saveWrites)++beforeWrite[a];
        if(clearing)++clearReads[a];
        return FakeBus::readSave(a);
    }
    void writeSave(uint32_t a,uint8_t v) override {
        assert(a<Window);
        if(!saveWrites)
            assert(std::all_of(beforeWrite.begin(),beforeWrite.end(),[](unsigned n){return n==3;}));
        if(clearing){assert(v==0xff);++clearWrites[a];}
        FakeBus::writeSave(a,v);
    }
    bool eepromWriteBits(const uint16_t*,size_t) override {++serial;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++serial;return false;}
    bool eepromReady() override {++serial;return false;}
    auto commands() const {
        return std::array<unsigned,6>{romWrites,saveWrites,erasures,programs,bufferCount,serial};
    }
};
struct Monitor {
    Device& dev;
    const Cart& scan;
    Observation seen;
    static bool live(void* ctx,const Bus& bus,const Cart& c,const Observation& s){
        const auto& m=*static_cast<Monitor*>(ctx);
        return &bus==&m.dev && &c==&m.scan && s.board==m.seen.board &&
            s.revision==m.seen.revision && s.session==m.seen.session &&
            s.generation==m.seen.generation && s.operation==m.seen.operation &&
            s.independent && s.stable && !s.conflict && s.readArray;
    }
};
struct Image {
    std::vector<uint8_t> data;
    FILE* file;
    RomInfo info;
    explicit Image(unsigned kind):data(MiB,0xff),file(nullptr){
        header(data);
        // First two CRC/length fixtures are reused from test_old_save_source.
        // The third is another synthetic exact SRAM32 CRC/length metadata
        // fixture (0x9fd40094); only four artificial suffix bytes differ.
        const uint8_t suffix[][4]={{0x3e,0xe4,0xfd,0xc3},{0x6d,0,0xc5,0xf2},{0xa5,0xea,0x2c,0x29}};
        std::copy(suffix[kind],suffix[kind]+4,data.end()-4);
        file=romFile(data);
        info=analyzeRom(file);
        const uint32_t crcs[]={0x27f7b403u,0x16e5d0f2u,0x9fd40094u};
        assert(info.ok&&info.headerOk&&info.exactDb&&info.bytes==MiB&&info.crc==crcs[kind]);
        assert(kind==1?explicitNoSave(info):(info.save.type==SaveType::Sram&&info.save.bytes==Half));
    }
    ~Image(){assert(!fclose(file));}
    void install(Device& b) const {
        std::fill(b.rom.begin(),b.rom.end(),0xffff);
        for(uint32_t i=0;i<data.size();i+=2)b.rom[i/2]=uint16_t(data[i])|(uint16_t(data[i+1])<<8);
    }
};
uint64_t le(const std::vector<uint8_t>& v,size_t off,unsigned n){
    assert(n<=8&&off+n<=v.size());
    uint64_t x=0;for(unsigned k=0;k<n;++k)x|=uint64_t(v[off+k])<<(8*k);
    return x;
}
uint32_t payloadCrc(const std::vector<uint8_t>& v){
    // Independent plain CRC32, not the writer's header/CRC helpers.
    uint32_t c=0xffffffffu;
    for(auto x:v){
        c^=x;for(unsigned bit=0;bit<8;++bit)c=(c>>1)^((c&1)?0xedb88320u:0u);
    }
    return c^0xffffffffu;
}
void checkBackup(const std::string& path,const std::vector<uint8_t>& expected,
                 const RomInfo& old,const Observation& seen){
    std::ifstream in(path,std::ios::binary);
    assert(in.is_open());
    const std::vector<uint8_t> raw{std::istreambuf_iterator<char>(in),{}};
    assert(!in.bad()&&raw.size()==Header+Window+4);
    assert(!memcmp(raw.data(),"B2SV",4)&&le(raw,4,4)==1);
    assert(le(raw,8,4)==uint32_t(sb::Medium::Separate)&&le(raw,12,4)==uint32_t(sb::Payload::Sram));
    assert(le(raw,16,4)==old.crc&&le(raw,20,4)==old.bytes&&le(raw,24,4)==Window);
    assert(le(raw,28,8)==seen.session&&le(raw,36,8)==seen.generation&&le(raw,44,8)==seen.operation);
    assert(le(raw,52,4)==6&&le(raw,56,4)==14);
    assert(!memcmp(raw.data()+60,"test/A",6)&&!memcmp(raw.data()+124,"sram-linear-v1",14));
    assert(expected.size()==Window&&std::equal(expected.begin(),expected.end(),raw.begin()+Header));
    assert(le(raw,Header+Window,4)==payloadCrc(expected));
}
bool allCount(const std::vector<unsigned>& v,unsigned x){
    return std::all_of(v.begin(),v.end(),[&](unsigned n){return n==x;});
}
struct Boundary {
    Device& dev;
    const RomInfo& old;
    const Observation& seen;
    const std::vector<uint8_t>& original;
    const std::string& path;
    bool mutate;
    unsigned reached=0,clearStart=0,clearEnd=0;
    static Boundary* active;
    static void progress(const char* label,uint32_t done,uint32_t){
        auto& x=*active;
        if(!strcmp(label,"SAVE QUICK")&&!done){
            assert(++x.reached==1&&!x.dev.saveWrites);
            assert(allCount(x.dev.beforeWrite,2));
            checkBackup(x.path,x.original,x.old,x.seen);
            if(x.mutate)x.dev.save.back()^=1;
        }
        if(!strcmp(label,"SAVE CLEAR")){
            if(!done){
                assert(++x.clearStart==1&&x.dev.saveWrites&&x.dev.erasures);
                assert(x.dev.save!=x.original);
                assert(std::any_of(x.dev.save.begin()+Half,x.dev.save.end(),[](uint8_t v){return v!=0xff;}));
                assert(allCount(x.dev.clearWrites,0)&&allCount(x.dev.clearReads,0));
                x.dev.clearing=true;
            }else{
                assert(done==1&&++x.clearEnd==1&&x.dev.clearing);
                x.dev.clearing=false;
            }
        }
    }
};
Boundary* Boundary::active=nullptr;

void run(unsigned oldKind,bool mutate,const std::string& path){
    Device b;
    auto scan=inspect(b,true,nullptr,false);
    assert(canTestNor(scan)&&!scan.capacityUncertain&&scan.romLimit==Capacity);
    Image old(oldKind),target(2);
    assert(old.info.crc!=target.info.crc);
    old.install(b);
    for(uint32_t i=0;i<Half;++i){
        b.save[i]=uint8_t(i*37u+(i>>8));
        b.save[Half+i]=uint8_t(b.save[i]^0xa5);
    }
    const auto original=b.save;
    const auto oldNor=b.rom;
    const auto initial=b.commands();
    Revision profile{"test","A",{b.maker,b.device,b.ext1,b.ext2},Capacity,128*KiB,
                     NorDriver::AmdDirect,sd::Kind::SramFram,Window,true,true};
    Observation seen{"test","A",1+oldKind,2,mutate?4u:3u,true,true,false,true};
    Monitor mon{b,scan,seen};WriteStop stop;Cart work;
    QuickSession session(seen.session);sb::PosixFiles fs;
    Boundary edge{b,old.info,seen,original,path,mutate};
    Boundary::active=&edge;
    QuickBackup q(b,scan,seen,Monitor::live,&mon,stop,fs,old.file,target.file,target.info);
    const bool ok=q.run(session,{profile},path,work,Boundary::progress);
    Boundary::active=nullptr;
    assert(edge.reached==1&&allCount(b.beforeWrite,3)&&!b.serial);
    checkBackup(path,original,old.info,seen);
    if(mutate){
        auto changed=original;changed.back()^=1;
        assert(!ok&&!work.programmed&&q.dispatchResult()==Dispatch::Backup&&stop.requested);
        assert(b.commands()==initial&&b.rom==oldNor&&b.save==changed);
        assert(!edge.clearStart&&!edge.clearEnd&&allCount(b.clearWrites,0)&&allCount(b.clearReads,0));
        std::cout<<"DENY last-byte drift at 65535; no active commands; old B2SV intact";
    }else{
        assert(ok&&work.programmed&&q.dispatchResult()==Dispatch::Started);
        assert(work.save.type==SaveType::Sram&&work.save.tested&&work.save.bytes==Window);
        assert(work.saveTest.passed&&work.saveTest.bytes==Window&&work.saveTest.passes==2);
        assert(work.session.saveInit.attempted&&work.session.saveInit.passed&&!work.session.saveInit.stopRequested);
        assert(b.matchesRom(0,target.info.bytes/2,target.data.data()));
        assert(edge.clearStart==1&&edge.clearEnd==1&&allCount(b.clearWrites,1)&&allCount(b.clearReads,1));
        assert(std::all_of(b.save.begin(),b.save.end(),[](uint8_t v){return v==0xff;}));
        std::cout<<"MATCH 65536 old bytes; target SRAM32 on SRAM64; SAVE CLEAR all 65536 bytes";
    }
    std::cout<<" (old "<<(oldKind==1?"None":"SRAM32")<<")\n";
    assert(std::filesystem::remove(path));
}
}
int main(){
    char dir[]="/tmp/b2s-quick-sram64-XXXXXX";assert(mkdtemp(dir));
    const std::string path=std::string(dir)+"/OLD.BAK";
    for(unsigned old:{0u,1u})for(bool mutate:{false,true})run(old,mutate,path);
    assert(std::filesystem::remove(dir));
    std::cout<<"PASS #201: 4 cases, 2 full-window backups/clears and 2 last-byte refusals\n";
}
