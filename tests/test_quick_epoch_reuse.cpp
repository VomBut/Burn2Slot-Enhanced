// SPDX-License-Identifier: GPL-3.0-or-later
// #205: exercise QuickSession via the real QuickBackup public entry point.
// No device, production policy change, or game data.
#include "quick_backup.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <unistd.h>
#ifdef NDEBUG
#error Checks require assertions
#endif
using namespace b2se;
using namespace b2se::old_save;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
constexpr uint64_t Max=std::numeric_limits<uint64_t>::max();
unsigned rejected=0, failed=0, succeeded=0;
struct Device:FakeBus {
    uint64_t reads=0,words=0,serial=0;
    uint16_t readRom(uint32_t w) override {++words;return FakeBus::readRom(w);}
    uint8_t readSave(uint32_t a) override {++reads;return FakeBus::readSave(a);}
    bool eepromWriteBits(const uint16_t*,size_t) override {++serial;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++serial;return false;}
    bool eepromReady() override {++serial;return false;}
    auto commands() const {
        return std::array<uint64_t,6>{romWrites,saveWrites,erasures,programs,bufferCount,serial};
    }
    auto traffic() const {
        return std::array<uint64_t,8>{words,reads,romWrites,saveWrites,erasures,programs,bufferCount,serial};
    }
};
struct Files:sb::PosixFiles {
    unsigned creates=0,opens=0,reads=0,writes=0,syncs=0,closes=0;
    bool failCreate=false,failOpen=false;
    int createExclusive(const char* p) override {
        ++creates;return failCreate?-1:sb::PosixFiles::createExclusive(p);
    }
    int openRead(const char* p) override {
        ++opens;return failOpen?-1:sb::PosixFiles::openRead(p);
    }
    std::ptrdiff_t read(int fd,uint8_t* data,size_t n) override {
        ++reads;return sb::PosixFiles::read(fd,data,n);
    }
    std::ptrdiff_t write(int fd,const uint8_t* data,size_t n) override {
        ++writes;return sb::PosixFiles::write(fd,data,n);
    }
    bool sync(int fd) override {++syncs;return sb::PosixFiles::sync(fd);}
    bool close(int fd) override {++closes;return sb::PosixFiles::close(fd);}
    auto counts() const {return std::array<unsigned,6>{creates,opens,reads,writes,syncs,closes};}
};
struct Image {
    std::vector<uint8_t> data;
    FILE* file;
    RomInfo info;
    explicit Image(bool sram):data(MiB,0xff),file(nullptr){
        header(data);
        // Exact CRC/length metadata fixtures from test_old_save_source.cpp.
        const uint8_t a[]={0x3e,0xe4,0xfd,0xc3},b[]={0x6d,0,0xc5,0xf2};
        const auto* suffix=sram?a:b;
        std::copy(suffix,suffix+4,data.end()-4);
        file=romFile(data);
        info=analyzeRom(file);
        assert(info.ok&&info.exactDb&&info.headerOk&&info.bytes==MiB);
        assert(sram?(info.save.type==SaveType::Sram&&info.save.bytes==32*KiB):explicitNoSave(info));
    }
    ~Image(){assert(!fclose(file));}
    void install(Device& b) const {
        std::fill(b.rom.begin(),b.rom.end(),0xffff);
        for(uint32_t i=0;i<data.size();i+=2)b.rom[i/2]=uint16_t(data[i])|(uint16_t(data[i+1])<<8);
    }
};
struct Monitor {
    Device& dev;
    const Cart& scan;
    Observation seen;
    uint64_t calls=0;
    static bool live(void* ctx,const Bus& bus,const Cart& c,const Observation& s){
        auto& m=*static_cast<Monitor*>(ctx);
        ++m.calls;
        return &bus==&m.dev&&&c==&m.scan&&s.board==m.seen.board&&s.revision==m.seen.revision&&
            s.session==m.seen.session&&s.generation==m.seen.generation&&s.operation==m.seen.operation&&
            s.stable&&s.independent&&!s.conflict&&s.readArray;
    }
};
Observation obs(uint64_t operation,uint64_t generation=5,uint64_t session=7){
    return {"test","A",session,generation,operation,true,true,false,true};
}
struct Temp {
    std::string dir;
    unsigned id=0;
    Temp(){char p[]="/tmp/b2s-epoch-XXXXXX";assert(mkdtemp(p));dir=p;}
    ~Temp(){std::filesystem::remove_all(dir);}
    std::string path(){return dir+"/V"+std::to_string(1000000+id++)+".BAK";}
};
struct Fixture {
    Device dev;
    Cart scan;
    Image old{false},target{true};
    Files files;
    std::vector<Revision> catalog;
    Temp& temp;
    explicit Fixture(Temp& t):scan(inspect(dev,true,nullptr,false)),
        catalog{{"test","A",{dev.maker,dev.device,dev.ext1,dev.ext2},8*MiB,128*KiB,
                 NorDriver::AmdDirect,sd::Kind::SramFram,32*KiB,true,true}},temp(t){
        assert(canTestNor(scan)&&!scan.capacityUncertain);
        old.install(dev);
    }
};
struct Runner {
    Fixture& f;
    Image& from;
    Image& to;
    Monitor monitor;
    WriteStop stop;
    Cart work;
    QuickBackup quick;
    Runner(Fixture& x,Observation s,bool reverse=false):
        f(x),from(reverse?x.target:x.old),to(reverse?x.old:x.target),
        monitor{x.dev,x.scan,s},quick(x.dev,x.scan,s,Monitor::live,&monitor,stop,
        x.files,from.file,to.file,to.info){}
    bool run(QuickSession& session,const std::string& path,Progress cb=nullptr){
        return quick.run(session,f.catalog,path,work,cb);
    }
};
// A denied claim must not even begin the ROM comparison, call the monitor,
// attempt a backup-file open/create, or advance either already-open ROM FILE.
void deny(Runner& r,QuickSession& owner,const char* label){
    auto& f=r.f;
    const auto traffic=f.dev.traffic();
    const auto io=f.files.counts();
    const auto calls=r.monitor.calls;
    const auto a=ftell(r.from.file),b=ftell(r.to.file);
    assert(a>=0&&b>=0);
    const auto path=f.temp.path();
    const auto previous=r.quick.dispatchResult();
    assert(!r.run(owner,path));
    assert(r.quick.dispatchResult()==previous&&r.monitor.calls==calls&&
           f.dev.traffic()==traffic&&f.files.counts()==io&&
           ftell(r.from.file)==a&&ftell(r.to.file)==b&&!std::filesystem::exists(path));
    ++rejected;
    std::cout<<"DENY "<<label<<": file opens=0, bus reads/commands=0\n";
}
void denyNew(Fixture& f,QuickSession& owner,Observation s,const char* label){
    Runner r(f,s);deny(r,owner,label);
}
void success(Runner& r,QuickSession& owner){
    auto& f=r.f;
    const auto original=f.dev.save;
    const auto commands=f.dev.commands();
    const auto creates=f.files.creates,opens=f.files.opens;
    const auto path=f.temp.path();
    assert(r.run(owner,path)&&r.work.programmed&&r.quick.dispatchResult()==Dispatch::Started);
    assert(f.files.creates==creates+1&&f.files.opens>opens&&f.dev.commands()!=commands);
    assert(f.dev.matchesRom(0,r.to.info.bytes/2,r.to.data.data()));
    std::ifstream in(path,std::ios::binary);
    const std::vector<uint8_t> data{std::istreambuf_iterator<char>(in),{}};
    assert(data.size()==192+original.size()&&std::equal(original.begin(),original.end(),data.begin()+188));
    ++succeeded;
    std::cout<<"PASS next operation "<<r.monitor.seen.operation<<": opens="
             <<f.files.creates-creates+f.files.opens-opens<<", active commands observed\n";
}

enum class Fault { PreCancel, OldMismatch, Create, Reopen, CancelBefore, CancelAfter };
const char* name(Fault f){
    switch(f){
    case Fault::PreCancel:return "preflight cancel";
    case Fault::OldMismatch:return "old ROM mismatch";
    case Fault::Create:return "backup create error";
    case Fault::Reopen:return "backup reopen error";
    case Fault::CancelBefore:return "cancel after capture";
    case Fault::CancelAfter:return "cancel after first SRAM pass";
    }
    return "unknown";
}
struct Cut {
    Runner& runner;
    uint32_t point;
    unsigned hits=0;
    static Cut* active;
    static void progress(const char* label,uint32_t done,uint32_t){
        auto& x=*active;
        if(!strcmp(label,"SAVE QUICK")&&done==x.point){
            ++x.hits;x.runner.stop.requested=true;
        }
    }
};
Cut* Cut::active=nullptr;
void errors(Temp& temp,Fault fault){
    Fixture f(temp);QuickSession owner(7);
    Runner r(f,obs(10));
    const auto original=f.dev.save;
    const auto commands=f.dev.commands();
    const auto path=temp.path();
    Cut cut{r,fault==Fault::CancelAfter?1u:0u};
    if(fault==Fault::PreCancel)r.stop.requested=true;
    if(fault==Fault::OldMismatch)f.dev.rom[0x100]^=1;
    f.files.failCreate=fault==Fault::Create;
    f.files.failOpen=fault==Fault::Reopen;
    Cut::active=&cut;
    const bool cancel=fault==Fault::CancelBefore||fault==Fault::CancelAfter;
    assert(!r.run(owner,path,cancel?Cut::progress:nullptr)&&!r.work.programmed);
    Cut::active=nullptr;
    assert(cut.hits==unsigned(cancel));
    assert(r.quick.dispatchResult()==(fault==Fault::CancelAfter?Dispatch::Started:Dispatch::Unavailable));
    const unsigned creates=fault==Fault::Create||fault==Fault::Reopen||cancel;
    const unsigned opens=fault==Fault::Reopen||cancel?1u:0u;
    assert(f.files.creates==creates&&f.files.opens>=opens);
    if(!cancel)assert(f.files.opens==opens);
    const bool exists=fault==Fault::Reopen||cancel;
    assert(std::filesystem::exists(path)==exists);
    if(exists){
        std::ifstream in(path,std::ios::binary);
        const std::vector<uint8_t> data{std::istreambuf_iterator<char>(in),{}};
        assert(data.size()==192+original.size()&&std::equal(original.begin(),original.end(),data.begin()+188));
    }
    if(fault==Fault::CancelAfter){
        assert(f.dev.saveWrites>commands[1]&&f.dev.romWrites==commands[0]&&!f.dev.erasures);
        assert(f.dev.save!=original);
    }else assert(f.dev.commands()==commands&&f.dev.save==original);
    ++failed;
    std::cout<<"EXPECTED ERROR "<<name(fault)<<": create attempts="<<f.files.creates
             <<", reopen attempts="<<f.files.opens<<", SAVE writes="<<f.dev.saveWrites<<"\n";
    // Remove only the injected synthetic fault, not the operation history.
    // In particular, do not restore the SRAM after a completed test pass.
    f.files.failCreate=f.files.failOpen=false;
    if(fault==Fault::OldMismatch)f.dev.rom[0x100]^=1;
    r.stop={};
    deny(r,owner,"same object after error");
    denyNew(f,owner,obs(10),"new object same number");
    denyNew(f,owner,obs(9),"older number");
    denyNew(f,owner,obs(11,4),"generation rollback with higher number");
    denyNew(f,owner,obs(11,6,8),"foreign session");
    denyNew(f,owner,obs(10,6),"same number with newer generation");
    Runner next(f,obs(11));success(next,owner);
    deny(next,owner,"same object after success");
    denyNew(f,owner,obs(11),"new object same successful number");
}
struct Reentry {
    Runner& outer;
    QuickSession& owner;
    unsigned hits=0;
    static Reentry* active;
    static void progress(const char* label,uint32_t done,uint32_t){
        auto& x=*active;
        if(strcmp(label,"SAVE QUICK")||done)return;
        assert(++x.hits==1);
        deny(x.outer,x.owner,"callback same object");
        denyNew(x.outer.f,x.owner,obs(10),"callback same number new object");
        denyNew(x.outer.f,x.owner,obs(11),"callback higher number");
    }
};
Reentry* Reentry::active=nullptr;
void reentry(Temp& temp){
    Fixture f(temp);QuickSession owner(7);
    const auto original=f.dev.save;
    Runner r(f,obs(10));Reentry edge{r,owner};
    Reentry::active=&edge;
    const auto path=temp.path();
    assert(r.run(owner,path,Reentry::progress)&&r.work.programmed&&
           r.quick.dispatchResult()==Dispatch::Started&&edge.hits==1);
    Reentry::active=nullptr;
    ++succeeded;
    std::cout<<"PASS outer operation after refused callback reentry\n";
    // New scan on the same model with the actual programmed contents. The
    // nested rejection must not consume the higher operation number.
    f.scan=inspect(f.dev,true,nullptr,false);
    assert(f.dev.save!=original);
    Runner next(f,obs(11,6),true);success(next,owner);
    denyNew(f,owner,obs(12,5),"rollback after accepted generation advance");
}
void spendCancelled(Fixture& f,QuickSession& owner,Observation s){
    Runner r(f,s);r.stop.requested=true;
    const auto io=f.files.counts();const auto traffic=f.dev.traffic();
    assert(!r.run(owner,f.temp.path())&&r.stop.stopped);
    assert(f.files.counts()==io&&f.dev.traffic()==traffic);
    ++failed;
}
void limits(Temp& temp){
    Fixture f(temp);QuickSession owner(7),zero(0);
    denyNew(f,zero,obs(1,1,0),"zero owner");
    denyNew(f,owner,obs(0),"zero operation");
    denyNew(f,owner,obs(1,0),"zero generation");
    denyNew(f,owner,obs(1,1,0),"zero session");
    spendCancelled(f,owner,obs(Max-1));
    spendCancelled(f,owner,obs(Max));
    denyNew(f,owner,obs(Max),"UINT64_MAX already spent");
    denyNew(f,owner,obs(0),"wrapped operation zero");
    denyNew(f,owner,obs(1,6),"wrapped operation one");
    // New independently identified insertion, not a reset of the old owner.
    QuickSession fresh(8);
    Runner next(f,obs(1,1,8));success(next,fresh);

    Fixture g(temp);QuickSession epoch(7);
    spendCancelled(g,epoch,obs(20,Max));
    denyNew(g,epoch,obs(21,0),"wrapped generation zero");
    denyNew(g,epoch,obs(21,1),"wrapped generation one");
    Runner valid(g,obs(21,Max));success(valid,epoch);
}
}
int main(){
    Temp temp;
    for(auto f:{Fault::PreCancel,Fault::OldMismatch,Fault::Create,Fault::Reopen,
                Fault::CancelBefore,Fault::CancelAfter})errors(temp,f);
    reentry(temp);
    limits(temp);
    assert(rejected==61&&failed==9&&succeeded==10);
    std::cout<<"PASS #205: "<<rejected<<" early refusals, "<<failed
             <<" expected failed attempts, "<<succeeded<<" successful operations\n";
}
