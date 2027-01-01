// SPDX-License-Identifier: GPL-3.0-or-later
// #219: one negative live observation, with immediate recovery of the mock
// monitor. An operation that observed the failure must not regain admission.
// Only synthetic files and FakeBus; this is not a physical insertion detector.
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
using Traffic=std::array<uint64_t,8>;
struct Device:FakeBus {
    uint64_t words=0,bytes=0,serial=0;
    uint16_t readRom(uint32_t w) override {++words;return FakeBus::readRom(w);}
    uint8_t readSave(uint32_t a) override {++bytes;return FakeBus::readSave(a);}
    bool eepromWriteBits(const uint16_t*,size_t) override {++serial;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++serial;return false;}
    bool eepromReady() override {++serial;return false;}
    Traffic traffic() const {
        return {words,bytes,romWrites,saveWrites,erasures,programs,bufferCount,serial};
    }
};
struct Image {
    std::vector<uint8_t> data;
    FILE* file;
    RomInfo info;
    explicit Image(bool sram):data(MiB,0xff),file(nullptr){
        header(data);
        // Same synthetic CRC/length fixtures as test_old_save_source.cpp.
        const uint8_t a[]={0x3e,0xe4,0xfd,0xc3},b[]={0x6d,0x00,0xc5,0xf2};
        const auto* suffix=sram?a:b;
        std::copy(suffix,suffix+4,data.end()-4);
        file=romFile(data);info=analyzeRom(file);
        assert(info.ok&&info.headerOk&&info.exactDb&&info.bytes==MiB);
        assert(sram?(info.save.type==SaveType::Sram&&info.save.bytes==32*KiB):explicitNoSave(info));
    }
    ~Image(){assert(!fclose(file));}
    void install(Device& b) const{
        std::fill(b.rom.begin(),b.rom.end(),0xffff);
        for(uint32_t i=0;i<data.size();i+=2)b.rom[i/2]=uint16_t(data[i])|(uint16_t(data[i+1])<<8);
    }
};
struct Temp {
    std::string dir;
    unsigned id=0;
    Temp(){char p[]="/tmp/b2s-live-XXXXXX";assert(mkdtemp(p));dir=p;}
    ~Temp(){std::filesystem::remove_all(dir);}
    std::string path(){return dir+"/V"+std::to_string(1000000+id++)+".BAK";}
};
Observation observation(uint64_t op){return {"test","A",7,5,op,true,true,false,true};}
struct Monitor {
    Device& dev;
    const Cart& scan;
    Observation seen;
    enum class Counter { Rom,Save };
    Counter counter=Counter::Rom;
    uint64_t threshold=0,calls=0;
    bool armed=false,onNextPoll=false;
    unsigned negatives=0;
    Traffic atFault{};
    void arm(Counter c,uint64_t after,bool nextPoll=false){
        assert(!armed&&!negatives);
        counter=c;onNextPoll=nextPoll;
        threshold=after+(nextPoll?0:(c==Counter::Rom?dev.words:dev.bytes));armed=true;
    }
    static bool live(void* ctx,const Bus& bus,const Cart& c,const Observation& s){
        auto& m=*static_cast<Monitor*>(ctx);++m.calls;
        assert(&bus==&m.dev&&&c==&m.scan&&s.session==m.seen.session&&
               s.generation==m.seen.generation&&s.operation==m.seen.operation&&
               s.board==m.seen.board&&s.revision==m.seen.revision&&
               s.independent&&s.stable&&!s.conflict&&s.readArray);
        if(m.onNextPoll){
            assert(m.armed);m.onNextPoll=false;
            m.threshold+=m.counter==Counter::Rom?m.dev.words:m.dev.bytes;
        }
        if(m.armed&&(m.counter==Counter::Rom?m.dev.words:m.dev.bytes)>=m.threshold){
            m.armed=false;++m.negatives;m.atFault=m.dev.traffic();return false;
        }
        // Deliberately NOT sticky. The code under test must spend the attempt.
        return true;
    }
    void stopped() const{
        assert(negatives==1&&!armed&&dev.traffic()==atFault);
    }
    void recovered(){
        assert(negatives==1);
        assert(live(this,dev,scan,seen)); // direct control: the monitor is live again
    }
};
using Counter=Monitor::Counter;
struct Fixture {
    Device bus;
    Cart scan;
    Image old{false},targetSram{true},targetNone{false};
    Revision profile;
    sb::PosixFiles files;
    explicit Fixture(bool buffer=false):scan(inspect(bus,true,nullptr,false)),
        profile{"test","A",{bus.maker,bus.device,bus.ext1,bus.ext2},8*MiB,128*KiB,
                NorDriver::AmdDirect,sd::Kind::SramFram,32*KiB,true,true}{
        assert(canTestNor(scan)&&!scan.capacityUncertain);
        scan.bufferAllowed=buffer;assert(canBuffer(scan)==buffer);
        old.install(bus);bus.words=bus.bytes=0;
    }
};
std::vector<uint8_t> bytes(const std::string& path){
    std::ifstream in(path,std::ios::binary);assert(in);
    return {std::istreambuf_iterator<char>(in),{}};
}
unsigned denied=0,controls=0;
void log(const char* scenario,const Monitor& m){
    ++denied;
    std::cout<<"PASS "<<scenario<<": fault at ROM words "<<m.atFault[0]
             <<", SAVE bytes "<<m.atFault[1]<<", no later bus traffic\n";
}
void freshCapture(Fixture& f,Temp& tmp){
    Monitor next{f.bus,f.scan,observation(2)};WriteStop stop;
    SramSource src(f.bus,f.scan,next.seen,Monitor::live,&next,&stop);
    const auto before=f.bus.bytes;
    const auto path=tmp.path();
    const auto r=src.capture({f.profile},f.old.file,f.files,path);
    assert(r.state==State::Captured&&r.backup.receipt.valid()&&
           f.bus.bytes-before==2*f.profile.saveBytes);
    const auto data=bytes(path);
    assert(data.size()==192+f.bus.save.size()&&
           std::equal(f.bus.save.begin(),f.bus.save.end(),data.begin()+188));
    ++controls;
}
void captureFault(Temp& tmp,Counter c,uint64_t n){
    Fixture f;
    const auto original=f.bus.traffic(); const auto save=f.bus.save;const auto rom=f.bus.rom;
    Monitor m{f.bus,f.scan,observation(1)};WriteStop stop;
    SramSource src(f.bus,f.scan,m.seen,Monitor::live,&m,&stop);
    m.arm(c,n);
    const auto path=tmp.path();
    const auto r=src.capture({f.profile},f.old.file,f.files,path);
    assert(r.state!=State::Captured&&!r.backup.receipt.valid());
    assert((c==Counter::Rom?m.atFault[0]:m.atFault[1])==n);
    if(c==Counter::Rom){
        assert(!std::filesystem::exists(path)&&!f.bus.bytes);
        assert(r.state==(n?State::OldImage:State::Stale));
        if(n)assert(r.rom.status==old_rom::Status::Stale);
    }else assert(r.state==State::Backup&&r.backup.status==sb::Status::Stale);
    m.stopped();m.recovered();
    const auto polls=m.calls;
    uint8_t byte=0;
    assert(!src.current(r.attempt)&&src.readAt(0,&byte,1)<0&&
           src.dispatch(f.old.file,f.files)==Dispatch::Unavailable&&
           src.capture({f.profile},f.old.file,f.files,path).state==State::Stale);
    m.stopped();assert(m.calls==polls);
    assert(f.bus.save==save&&f.bus.rom==rom);
    assert(std::equal(original.begin()+2,original.end(),m.atFault.begin()+2));
    log(c==Counter::Rom?"capture ROM comparison":"capture SAVE stream",m);
    freshCapture(f,tmp);
}
enum class DispatchCut { Entry,Rom,Save,Policy,Recheck };
struct Action {
    Monitor& monitor;
    DispatchCut cut;
    unsigned policy=0,rechecks=0,first=0;
    static bool allowed(void* ctx,const Bus&,const Cart&,const sb::Attempt&){
        auto& a=*static_cast<Action*>(ctx);++a.policy;
        if(a.cut==DispatchCut::Policy)a.monitor.arm(Counter::Rom,0);
        return true;
    }
    static bool recheck(void* ctx){
        auto& a=*static_cast<Action*>(ctx);++a.rechecks;
        if(a.cut==DispatchCut::Recheck)a.monitor.arm(Counter::Rom,0);
        return true;
    }
    static bool command(void* ctx,Bus& bus){
        ++static_cast<Action*>(ctx)->first;bus.writeSave(0,0x52);return true;
    }
};
void dispatchFault(Temp& tmp,DispatchCut cut){
    Fixture f;Monitor m{f.bus,f.scan,observation(1)};WriteStop stop;
    Action action{m,cut};
    SramSource src(f.bus,f.scan,m.seen,Monitor::live,&m,&stop,
                   {&action,Action::allowed,Action::command,Action::recheck});
    const auto path=tmp.path();
    const auto r=src.capture({f.profile},f.old.file,f.files,path);
    assert(r.state==State::Captured&&r.backup.receipt.valid());
    const auto stored=bytes(path);const auto before=f.bus.traffic();
    auto expected=Dispatch::Stale;
    if(cut==DispatchCut::Entry)m.arm(Counter::Rom,0);
    if(cut==DispatchCut::Rom){m.arm(Counter::Rom,96+17);expected=Dispatch::OldImage;}
    if(cut==DispatchCut::Save){m.arm(Counter::Save,17);expected=Dispatch::Backup;}
    assert(src.dispatch(f.old.file,f.files)==expected&&action.first==0);
    assert(action.policy==unsigned(cut==DispatchCut::Policy||cut==DispatchCut::Recheck));
    assert(action.rechecks==unsigned(cut==DispatchCut::Recheck));
    if(cut==DispatchCut::Rom)assert(m.atFault[0]==before[0]+96+17);
    if(cut==DispatchCut::Save)assert(m.atFault[1]==before[1]+17);
    m.stopped();m.recovered();
    const auto polls=m.calls;uint8_t byte=0;
    // A valid stored receipt is not a reusable live permission.
    assert(r.backup.receipt.storedIntact(f.files)&&bytes(path)==stored);
    stop={};
    assert(!src.current(r.attempt)&&src.readAt(0,&byte,1)<0&&
           sb::verifyPrerequisite(f.files,src,r.attempt,&r.backup.receipt)==sb::Status::Stale&&
           src.dispatch(f.old.file,f.files)==Dispatch::Unavailable&&
           src.capture({f.profile},f.old.file,f.files,tmp.path()).state==State::Stale);
    m.stopped();assert(m.calls==polls&&std::equal(before.begin()+2,before.end(),m.atFault.begin()+2));
    log("dispatch prerequisite",m);freshCapture(f,tmp);
}
struct Edge {
    Monitor& m;
    const char* label;
    uint64_t after;
    unsigned hits=0;
    static Edge* active;
    static void progress(const char* label,uint32_t done,uint32_t){
        auto& e=*active;
        if(done||strcmp(label,e.label)||e.hits)return;
        ++e.hits;e.m.arm(Counter::Rom,e.after,true);
    }
};
Edge* Edge::active=nullptr;
void quickFault(Temp& tmp,bool sram,bool buffer,const char* label,uint64_t after){
    Fixture f(buffer);
    Image& target=sram?f.targetSram:f.targetNone;
    // Distinct old and new image even in the None route.
    Image& old=sram?f.old:f.targetSram;old.install(f.bus);
    const auto original=f.bus.save;const auto before=f.bus.traffic();
    Monitor m{f.bus,f.scan,observation(1)};WriteStop stop;QuickSession session(m.seen.session);
    const auto path=tmp.path();Cart work;
    QuickBackup q(f.bus,f.scan,m.seen,Monitor::live,&m,stop,f.files,old.file,target.file,target.info);
    Edge edge{m,label,after};Edge::active=&edge;
    assert(!q.run(session,{f.profile},path,work,Edge::progress)&&!work.programmed);
    Edge::active=nullptr;assert(edge.hits==1);
    m.stopped();m.recovered();
    const bool first=!strcmp(label,sram?"SAVE QUICK":"NOR MARK");
    const auto expected=first?(after?Dispatch::OldImage:Dispatch::Stale):Dispatch::Started;
    if(q.dispatchResult()!=expected)std::cerr<<label<<" cut "<<after<<" dispatch "<<int(q.dispatchResult())<<" expected "<<int(expected)<<'\n';
    assert(q.dispatchResult()==expected);
    if(first)assert(std::equal(before.begin()+2,before.end(),m.atFault.begin()+2));
    else if(!strcmp(label,"NOR MARK"))assert(m.atFault[2]==before[2]&&m.atFault[3]>before[3]);
    else assert(m.atFault[2]>before[2]);
    const auto stored=bytes(path);
    assert(stored.size()==192+original.size()&&std::equal(original.begin(),original.end(),stored.begin()+188));
    const auto polls=m.calls;
    stop={};
    assert(!q.run(session,{f.profile},tmp.path(),work));
    m.stopped();assert(m.calls==polls&&bytes(path)==stored);
    log(label,m);
    if(first){
        // Pre-command rejection leaves the old image intact. New operation,
        // new monitor/source object and new backup path, on the SAME device.
        Monitor next{f.bus,f.scan,observation(2)};WriteStop fresh;
        QuickBackup retry(f.bus,f.scan,next.seen,Monitor::live,&next,fresh,f.files,
                          old.file,target.file,target.info);
        const auto retryPath=tmp.path();
        assert(retry.run(session,{f.profile},retryPath,work)&&work.programmed&&
               retry.dispatchResult()==Dispatch::Started);
        assert(f.bus.matchesRom(0,target.info.bytes/2,target.data.data()));
        const auto retried=bytes(retryPath);
        assert(retried.size()==stored.size()&&retried[44]==2&&stored[44]==1&&
               std::equal(original.begin(),original.end(),retried.begin()+188)&&bytes(path)==stored);
        ++controls;
    }
}
}
int main(){
    Temp tmp;
    for(uint64_t n:std::array<uint64_t,5>{0,17,2048,MiB/2,8*MiB/2})
        captureFault(tmp,Counter::Rom,n);
    for(uint64_t n:{17ull,32768ull,32769ull,65536ull})
        captureFault(tmp,Counter::Save,n);
    for(auto c:{DispatchCut::Entry,DispatchCut::Rom,DispatchCut::Save,DispatchCut::Policy,DispatchCut::Recheck})
        dispatchFault(tmp,c);
    for(bool sram:{false,true}){
        quickFault(tmp,sram,false,sram?"SAVE QUICK":"NOR MARK",0);
        quickFault(tmp,sram,false,sram?"SAVE QUICK":"NOR MARK",113);
        for(bool buffer:{false,true}){
            quickFault(tmp,sram,buffer,buffer?"BUFFER PROBE":"WRITE",0);
            quickFault(tmp,sram,buffer,buffer?"BUFFER PROBE":"WRITE",2048);
        }
    }
    quickFault(tmp,true,false,"NOR MARK",17);
    quickFault(tmp,true,false,"SAVE CLEAR",2048);
    assert(denied==28&&controls==18);
    std::cout<<"PASS #219: "<<denied<<" transient refusals, "<<controls<<" fresh operation controls\n";
}
