// SPDX-License-Identifier: GPL-3.0-or-later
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
unsigned cases=0;
void check(bool ok,const char* what){
    if(!ok)std::cerr<<"failed: "<<what<<'\n';
    assert(ok);++cases;
}
struct Device:FakeBus {
    uint32_t reads=0,words=0,serial=0,limit=0,loseAt=0,changeAt=0;
    bool connected=true;
    uint32_t driftWord=0, driftByte=0;
    uint16_t readRom(uint32_t w) override {++words;
        const auto value=FakeBus::readRom(w);
        if(words==driftWord)rom[0]^=1;
        return value;}
    uint8_t readSave(uint32_t a) override {
        assert(a<limit && connected);++reads;
        if(reads==driftByte)rom[95]^=0x8000;
        if(reads==loseAt)connected=false;
        if(reads==changeAt)save[a]^=1;
        return FakeBus::readSave(a);
    }
    bool eepromWriteBits(const uint16_t*,size_t) override {++serial;return false;}
    bool eepromReadBits(uint16_t*,size_t) override {++serial;return false;}
    bool eepromReady() override {++serial;return false;}
};
struct Monitor {
    Device* device;
    const Cart* cart;
    Observation seen;
    static bool live(void* ctx,const Bus& bus,const Cart& c,const Observation& s){
        auto& m=*static_cast<Monitor*>(ctx);
        return m.device==&bus && m.cart==&c && m.device->connected &&
               s.board==m.seen.board && s.revision==m.seen.revision &&
               s.session==m.seen.session && s.generation==m.seen.generation &&
               s.operation==m.seen.operation && m.seen.stable && m.seen.independent &&
               !m.seen.conflict && m.seen.readArray;
    }
};
struct Image {
    FILE* file;
    // Synthetic 1 MiB images. Only the database CRC/length metadata is
    // shared with the fixture targets (SRAM32, None and EEPROM512).
    Image(Device& b,unsigned mode){
        std::vector<uint8_t> data(MiB,0xff);header(data);
        const uint8_t tail[][4]={{0x3e,0xe4,0xfd,0xc3},{0x6d,0,0xc5,0xf2},{0x4a,0x43,0x26,0xe1}};
        if(mode==2){
            memcpy(data.data()+16380,"FLASH_V126",10);memcpy(data.data()+24576,"SRAM_V113",9);
        }
        std::copy(tail[mode],tail[mode]+4,data.end()-4);
        file=romFile(data);
        std::fill(b.rom.begin(),b.rom.end(),0xffff);
        for(unsigned i=0;i<MiB;i+=2)b.rom[i/2]=uint16_t(data[i])|(uint16_t(data[i+1])<<8);
    }
    ~Image(){assert(!fclose(file));}
};
std::vector<uint8_t> bytes(const std::string& path){
    std::ifstream in(path,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};
}
}
int main(){
    char tmp[]="/tmp/b2s-old-save-XXXXXX";assert(mkdtemp(tmp));
    Device b;
    auto cart=inspect(b,true,nullptr,false);
    assert(canTestNor(cart)&&!cart.capacityUncertain);
    const auto commands=b.romWrites;
    const auto original=cart;
    auto clean=[&](){check(b.romWrites==commands&&!b.saveWrites&&!b.serial&&!b.erasures&&
                            !b.programs&&!b.bufferCount,"no active bus commands");};
    Revision profile{"test","A",{b.maker,b.device,b.ext1,b.ext2},8*MiB,128*KiB,
                     NorDriver::AmdDirect,sd::Kind::SramFram,32*KiB,true,true};
    Observation s{"test","A",1,2,3,true,true,false,true};
    Monitor monitor{&b,&cart,s};
    sb::PosixFiles fs;
    auto path=[&](){return std::string(tmp)+"/V"+std::to_string(1000000+s.operation)+".BAK";};
    auto reset=[&](){
        b.words=b.reads=b.loseAt=b.changeAt=0;b.connected=true;cart=original;
        ++s.operation;monitor.seen=s;b.limit=uint32_t(b.save.size());
    };
    Image old(b,0);
    for(unsigned i=0;i<31;++i){
        reset();auto obs=s;std::vector<Revision> list{profile};auto& p=list.front();
        switch(i){
        case 0:obs.independent=false;break;case 1:obs.stable=false;break;
        case 2:obs.conflict=true;break;case 3:obs.readArray=false;break;
        case 4:obs.generation=0;break;case 5:obs.board="bad/name";break;
        case 6:obs.revision="";break;case 7:list.clear();break;
        case 8:list.push_back(profile);list.back().jedec[0]++;break;
        case 9:p.revision="B";break;case 10:p.linearRom=false;break;
        case 11:p.separateLinearSram=false;break;case 12:p.jedec[3]++;break;
        case 13:p.sectorBytes/=2;break;case 14:p.driver=NorDriver::None;break;
        case 15:p.physicalBytes/=2;break;case 16:cart.romLimit/=2;break;
        case 17:cart.externalProfile=true;break;case 18:cart.capacityUncertain=true;break;
        case 19:cart.save.type=SaveType::Flash64K;break;case 20:cart.saveTest.attempted=true;break;
        case 21:cart.romTest.attempted=true;break;case 22:cart.restored=false;break;
        case 23:p.kind=sd::Kind::Flash;p.saveBytes=64*KiB;break;
        case 24:p.kind=sd::Kind::Eeprom;p.saveBytes=512;break;
        case 25:p.kind=sd::Kind::Absent;p.saveBytes=0;break;
        case 26:p.saveBytes=32767;break;case 27:monitor.seen.generation++;break;
        case 28:cart.cfi.bytes=cart.romLimit=cart.profileMin=cart.profileMax=p.physicalBytes=MaxRom;
                cart.cfi.regions[0].count=256;break;
        case 29:cart.special=true;break;case 30:cart.matches=2;break;
        }
        SramSource src(b,cart,obs,Monitor::live,&monitor);
        auto r=src.capture(list,old.file,fs,path());
        check(!r.backup.receipt.valid()&&!b.reads&&!b.words&&!std::filesystem::exists(path()),"deny before bus/file");
        if(i==8)check(r.state==State::Ambiguous,"ambiguity before NOR");
        clean();
    }
    reset();b.rom.back()=0x1234;
    SramSource dirty(b,cart,s,Monitor::live,&monitor);
    auto bad=dirty.capture({profile},old.file,fs,path());
    check(bad.rom.status==old_rom::Status::NonErasedTail&&!b.reads&&!std::filesystem::exists(path()),"dirty tail");
    b.rom.back()=0xffff;
    reset();auto small=profile;small.saveBytes=16*KiB;
    SramSource shortBoard(b,cart,s,Monitor::live,&monitor);
    check(shortBoard.capture({small},old.file,fs,path()).state==State::Mismatch&&!b.reads,"undersized SRAM");
    for(unsigned mode:{0u,1u,2u}){
        Image img(b,mode);
        for(unsigned n:{32*KiB,64*KiB}){
            b.save.resize(n);for(unsigned i=0;i<n;++i)b.save[i]=uint8_t(i*37+(i>>8));
            reset();auto p=profile;p.saveBytes=n;auto other=p;other.revision="B";other.kind=sd::Kind::Flash;
            SramSource src(b,cart,s,Monitor::live,&monitor);
            uint8_t x=0;
            check(src.readAt(0,&x,1)<0&&!b.reads,"unbound");
            auto r=src.capture({p,other},img.file,fs,path());
            if(mode==2){
                check(r.state==State::Mismatch&&!b.reads&&!std::filesystem::exists(path()),"EEPROM game on SRAM");
                continue;
            }
            check(r.state==State::Captured&&r.backup.receipt.valid()&&b.reads==2*n,"capture plus independent comparison");
            auto a=r.attempt;auto payload=bytes(path());
            check(a.old.profile=="test/A"&&a.old.layout=="sram-linear-v1"&&a.old.bytes==n&&
                  a.old.romCrc==(mode?0x16e5d0f2u:0x27f7b403u)&&!a.oldNoSaveProven&&
                  payload.size()==188+n+4&&std::equal(b.save.begin(),b.save.end(),payload.begin()+188),"entire B2SV payload");
            check(src.readAt(n,&x,1)==0&&src.readAt(n-1,&x,2)<0&&src.readAt(UINT32_MAX,&x,1)<0&&
                  src.readAt(1,&x,SIZE_MAX)<0&&src.readAt(0,nullptr,1)<0&&b.reads==2*n,"bounded reads");
            auto forged=a;forged.old.profile="test/B";check(!src.current(forged),"wrong revision");
            forged=a;forged.old.romCrc++;check(!src.current(forged),"wrong ROM");
            forged=a;forged.operation++;check(!src.current(forged),"wrong operation");
            check(sb::verifyPrerequisite(fs,src,a,&r.backup.receipt)==sb::Status::Verified&&b.reads==3*n,"reopen at gate");
            check(src.capture({p},img.file,fs,path()).state==State::Stale,"one capture only");
            monitor.seen.generation++;check(!src.current(a),"revoked");
            monitor.seen=s;check(!src.current(a)&&src.readAt(0,&x,1)<0&&b.reads==3*n,"no revival");
            clean();
        }
    }
    Image ordinary(b,0);
    reset();
    SramSource unmonitored(b,cart,s,nullptr,nullptr);
    check(unmonitored.capture({profile},ordinary.file,fs,path()).state==State::Stale && !b.words && !b.reads,"monitor required");
    b.save.resize(32*KiB);
    for(unsigned i=0;i<5;++i){
        reset();WriteStop stop;
        SramSource src(b,cart,s,Monitor::live,&monitor,&stop);
        if(i==0)b.loseAt=17;
        if(i==1)b.changeAt=b.limit+1;
        if(i==2)stop.requested=true;
        auto r=src.capture({profile},ordinary.file,fs,path());
        if(i<3){
            check(!r.backup.receipt.valid()&&r.state!=State::Captured,"capture interruption");
            if(i==0)check(b.reads==17,"no extra byte after removal");
            if(i==1)check(r.backup.status==sb::Status::ContentMismatch,"changed during reopen");
            if(i==2)check(!b.words&&!b.reads,"cancel before reads");
        }else{
            check(r.state==State::Captured,"prerequisite fixture");
            if(i==3)stop.requested=true;else b.save.back()^=1;
            check(!sb::prerequisitePassed(sb::verifyPrerequisite(fs,src,r.attempt,&r.backup.receipt)),"gate rejects change");
        }
        clean();
    }
    // Same monitor, board, NOR geometry and SAVE. Only the ROM changes.
    for(unsigned phase=0;phase<4;++phase){
        reset();
        const auto first=b.rom[0],last=b.rom[95];
        if(phase==0)b.driftWord=cart.romLimit/2; // after final comparison word
        if(phase==1)b.driftByte=17;              // first backup block
        if(phase==2)b.driftByte=2*b.limit;       // last byte on reopen
        SramSource src(b,cart,s,Monitor::live,&monitor);
        auto r=src.capture({profile},ordinary.file,fs,path());
        if(phase<3){
            check(r.rom.status==old_rom::Status::Matched,"initial comparison complete");
            check(!r.backup.receipt.valid() && r.state==State::Backup,"silent ROM change revokes capture");
            check(b.reads==(phase==0?0u:phase==1?1024u:2*b.limit),"no next block after ROM drift");
        }else{
            check(r.state==State::Captured,"stable until prerequisite");
            b.rom[0xac/2]^=1;
            check(sb::verifyPrerequisite(fs,src,r.attempt,&r.backup.receipt)==sb::Status::Stale,
                  "changed game code invalidates receipt");
            b.rom[0xac/2]^=1;
        }
        b.driftWord=b.driftByte=0;b.rom[0]=first;b.rom[95]=last;
        uint8_t x=0;
        check(src.readAt(0,&x,1)<0,"restored header cannot revive revoked operation");
        clean();
    }
    enum class Scenario { Ok, Error, Cancel, CancelLate, Swap, Policy, BadRom, BadTail,
                          ChangedSave, Missing, Truncated, Unbound, NoStop, NoPolicy };
    using S=Scenario;
    struct Command {
        S scenario;
        Device& device;
        Monitor& monitor;
        WriteStop& stop;
        FILE* file;
        sb::FileOps& files;
        SramSource* source=nullptr;
        unsigned policies=0,calls=0;
        static bool allowed(void* ctx,const Bus& bus,const Cart& cart,const sb::Attempt& attempt){
            auto& c=*static_cast<Command*>(ctx);
            ++c.policies;
            check(&bus==&c.device && &cart==c.monitor.cart &&
                  attempt.operation==c.monitor.seen.operation,"bound action identity");
            check(c.device.reads==3*c.device.limit,"verified bytes before policy");
            check(c.source->dispatch(c.file,c.files)==Dispatch::Unavailable,"no recursion during policy");
            if(c.scenario==S::CancelLate)c.stop.requested=true;
            if(c.scenario==S::Swap)++c.monitor.seen.generation;
            return c.scenario!=S::Policy;
        }
        static bool first(void* ctx,Bus& bus){
            auto& c=*static_cast<Command*>(ctx);
            ++c.calls;
            check(&bus==&c.device && c.policies==1,"dispatch bound bus after policy");
            bus.writeSave(0,0x52); // FakeBus only
            check(c.source->dispatch(c.file,c.files)==Dispatch::Unavailable,"no recursion from command");
            return c.scenario!=S::Error;
        }
    };
    for(auto scenario:{S::Ok,S::Error,S::Cancel,S::CancelLate,S::Swap,S::Policy,S::BadRom,
                       S::BadTail,S::ChangedSave,S::Missing,S::Truncated,S::Unbound,S::NoStop,S::NoPolicy}){
        reset();
        WriteStop stop;
        Command cmd{scenario,b,monitor,stop,ordinary.file,fs};
        FirstAction action{&cmd,Command::allowed,Command::first};
        if(scenario==S::Unbound)action={};
        if(scenario==S::NoPolicy)action.allowed=nullptr;
        SramSource src(b,cart,s,Monitor::live,&monitor,scenario==S::NoStop?nullptr:&stop,action);
        cmd.source=&src;
        check(src.dispatch(ordinary.file,fs)==Dispatch::Unavailable,"no dispatch before capture");
        const auto r=src.capture({profile},ordinary.file,fs,path());
        check(r.state==State::Captured && b.saveWrites==0,"capture never dispatches");
        const auto copy=r.backup.receipt;
        const auto originalByte=b.save[0];
        Dispatch expected=Dispatch::Denied;
        switch(scenario){
        case S::Ok:expected=Dispatch::Started;break;
        case S::Error:expected=Dispatch::CommandFailed;break;
        case S::Cancel:stop.requested=true;expected=Dispatch::Stale;break;
        case S::CancelLate:case S::Swap:expected=Dispatch::Stale;break;
        case S::BadRom:b.rom[512]^=1;expected=Dispatch::OldImage;break;
        case S::BadTail:b.rom.back()^=1;expected=Dispatch::OldImage;break;
        case S::ChangedSave:b.save[0]^=1;expected=Dispatch::Backup;break;
        case S::Missing:std::filesystem::remove(path());expected=Dispatch::Backup;break;
        case S::Truncated:std::filesystem::resize_file(path(),190);expected=Dispatch::Backup;break;
        default:break;
        }
        check(src.dispatch(ordinary.file,fs)==expected,"dispatch outcome");
        if(scenario==S::BadRom)b.rom[512]^=1;
        if(scenario==S::BadTail)b.rom.back()^=1;
        b.save[0]=originalByte;stop={};monitor.seen=s;
        const auto words=b.words,reads=b.reads;
        check(src.dispatch(ordinary.file,fs)==Dispatch::Unavailable,"every result consumes attempt");
        check(sb::verifyPrerequisite(fs,src,r.attempt,&copy)==sb::Status::Stale,"copied receipt cannot revive");
        check(words==b.words && reads==b.reads,"no bus reads after consumption");
        const unsigned count=(scenario==S::Ok || scenario==S::Error)?1u:0u;
        check(cmd.calls==count && b.saveWrites==count,"exact first-command count");
        b.saveWrites=0;
        clean();
    }
    // Run the actual Quick implementation with a synthetic Slot-2 bus.
    // Change state after Quick's CHECK ROM, immediately before preparation.
    enum class Fault { Stable, Cancel, Generation, Target, OldTail, Backup, Save, Geometry };
    struct Injection {
        Fault fault;Device& dev;Monitor& monitor;WriteStop& stop;
        FILE* target;std::string path;bool fired=false;
    };
    static Injection* inject=nullptr;
    auto progress=[](const char* label,uint32_t done,uint32_t){
        auto& i=*inject;
        if(done || i.fired || (strcmp(label,"SAVE QUICK") && strcmp(label,"NOR MARK")))return;
        i.fired=true;
        switch(i.fault){
        case Fault::Cancel:i.stop.requested=true;break;
        case Fault::Generation:++i.monitor.seen.generation;break;
        case Fault::Target:
            check(!fseek(i.target,512,SEEK_SET) && fputc(0,i.target)==0 && !fflush(i.target),"late SD mutation");
            break;
        case Fault::OldTail:
            if(!strcmp(label,"SAVE CLEAR"))i.dev.rom[512]^=1;
            else i.dev.rom.back()^=1;
            break;
        case Fault::Backup:std::filesystem::resize_file(i.path,189);break;
        case Fault::Save:i.dev.save.back()^=1;break;
        default:break;
        }
    };
    QuickSession session(s.session);
    for(unsigned mode:{0u,1u})for(auto f:{Fault::Stable,Fault::Cancel,Fault::Generation,
                                        Fault::Target,Fault::OldTail,Fault::Backup,Fault::Save}){
        Device dev;
        auto scan=inspect(dev,true,nullptr,false);
        const auto writes=dev.romWrites;
        dev.limit=SaveWindow;
        Image target(dev,mode), prior(dev,1-mode);
        auto selected=analyzeRom(target.file);
        ++s.operation;
        Monitor mon{&dev,&scan,s};WriteStop stop;Cart work;
        Injection injection{f,dev,mon,stop,target.file,path()};
        inject=&injection;
        QuickBackup q(dev,scan,s,Monitor::live,&mon,stop,fs,prior.file,target.file,selected);
        bool ok=q.run(session,{profile},path(),work,progress);
        check(injection.fired,"reached actual Quick preparation");
        if(f==Fault::Stable){
            if(!ok)std::cerr<<work.operation<<" dispatch "<<int(q.dispatchResult())<<'\n';
            check(ok && work.programmed && q.dispatchResult()==Dispatch::Started,"Quick completed");
            check(dev.romWrites>writes && dev.erasures && (mode?!dev.saveWrites:dev.saveWrites>0),"correct route");
            std::vector<uint8_t> expected(MiB);rewind(target.file);
            check(fread(expected.data(),1,MiB,target.file)==MiB && dev.matchesRom(0,MiB/2,expected.data()),"verified target");
        }else{
            check(!ok && !work.programmed && q.dispatchResult()!=Dispatch::Started,"Quick rejected");
            check(dev.romWrites==writes && !dev.saveWrites && !dev.erasures &&
                  !dev.programs && !dev.serial && !dev.bufferCount,"no active command escaped");
        }
        if(f==Fault::Stable){
            // Same physical contents, a new scan and insertion epoch. Reuse
            // the existing files in reverse order, never reinstall a fixture.
            const auto initialErase=dev.erasures;
            auto nextScan=inspect(dev,true,nullptr,false);
            Observation next=s;next.session+=100;next.operation=1;
            QuickSession fresh(next.session);
            Monitor nextMon{&dev,&nextScan,next};WriteStop nextStop;Cart nextWork;
            QuickBackup second(dev,nextScan,next,Monitor::live,&nextMon,nextStop,fs,
                               target.file,prior.file,analyzeRom(prior.file));
            const auto nextPath=std::string(tmp)+"/R000000"+std::to_string(mode)+".BAK";
            check(second.run(fresh,{profile},nextPath,nextWork) && nextWork.programmed,"second Quick on same cartridge");
            std::vector<uint8_t> expected(MiB);rewind(prior.file);
            check(fread(expected.data(),1,MiB,prior.file)==MiB && dev.matchesRom(0,MiB/2,expected.data()),"second target exact");
            check(dev.erasures>initialErase && std::filesystem::exists(nextPath),"second independent backup");
            check(initialErase==72 && dev.erasures-initialErase==73 &&
                  nextWork.norFirstPassSkipped==63 && nextWork.norMarkerBaseWord==65535,
                  "one nonblank high site sector on second pass");
            auto thirdScan=inspect(dev,true,nullptr,false);
            ++next.session;
            Monitor thirdMon{&dev,&thirdScan,next};
            SramSource third(dev,thirdScan,next,Monitor::live,&thirdMon);
            auto thirdResult=third.capture({profile},prior.file,fs,std::string(tmp)+"/H000000"+std::to_string(mode)+".BAK");
            check(thirdResult.state==State::Captured && thirdResult.rom.tail==old_rom::Tail::High,
                  "high markers left by actual second Quick");
            std::cout<<"repeat mode "<<mode<<" erases "<<initialErase<<" then "<<dev.erasures-initialErase<<std::endl;
        }
        const auto before=dev.words;
        mon.seen=s;stop={};
        QuickBackup again(dev,scan,s,Monitor::live,&mon,stop,fs,prior.file,target.file,selected);
        check(!again.run(session,{profile},path(),work) && dev.words==before,"no replay across instances");
    }
    // The old SRAM contents are already gone at both boundaries. Compare
    // the backup to its original payload, never to the new test pattern.
    struct Boundary {
        Fault fault;Device& dev;Monitor& mon;WriteStop& stop;FILE* target;Cart& scan;
        std::string path;const char* label;
        unsigned rom=0,save=0;
        bool fired=false;
    };
    static Boundary* edge=nullptr;
    auto change=[](const char* label,uint32_t done,uint32_t){
        auto& i=*edge;
        if(done || i.fired || strcmp(label,i.label))return;
        i.fired=true;i.rom=i.dev.romWrites;i.save=i.dev.saveWrites;
        switch(i.fault){
        case Fault::Cancel:i.stop.requested=true;break;
        case Fault::Generation:++i.mon.seen.generation;break;
        case Fault::Geometry:i.scan.device^=1;break;
        case Fault::Target:
            check(!fseek(i.target,512,SEEK_SET) && fputc(0,i.target)==0 && !fflush(i.target),"late target mutation");
            break;
        case Fault::OldTail:
            if(!strcmp(label,"SAVE CLEAR"))i.dev.rom[512]^=1;
            else i.dev.rom.back()^=1;
            break;
        case Fault::Backup:{
            std::fstream file(i.path,std::ios::in|std::ios::out|std::ios::binary);
            file.seekg(188);const int before=file.get();
            check(before!=EOF,"payload present");
            file.seekp(188);file.put(char(before^1));
            check(bool(file),"damage backup");break;
        }
        default:break;
        }
    };
    for(bool clear:{false,true})for(auto fault:{Fault::Generation,Fault::Target,Fault::OldTail,
                                               Fault::Backup,Fault::Geometry,Fault::Cancel}){
        Device dev;auto scan=inspect(dev,true,nullptr,false);
        const auto commandsBefore=dev.romWrites;
        dev.limit=SaveWindow;
        Image target(dev,0),prior(dev,1);
        const auto originalSave=dev.save;
        auto selected=analyzeRom(target.file);
        ++s.operation;
        Monitor mon{&dev,&scan,s};WriteStop stop;Cart work;
        Boundary event{fault,dev,mon,stop,target.file,scan,path(),clear?"SAVE CLEAR":"NOR MARK"};
        edge=&event;
        QuickBackup q(dev,scan,s,Monitor::live,&mon,stop,fs,prior.file,target.file,selected);
        bool ok=q.run(session,{profile},path(),work,change);
        check(event.fired && event.save && q.dispatchResult()==Dispatch::Started,"transition after SAVE test");
        check(clear ? event.rom>commandsBefore : event.rom==commandsBefore,"right operation boundary");
        if(ok || work.programmed)std::cerr<<event.label<<" fault="<<int(fault)<<"\n";
        check(!ok && !work.programmed,"reject changed evidence after first command");
        check(dev.romWrites==event.rom && dev.saveWrites==event.save,"zero further writes");
        if(fault!=Fault::Backup){
            auto saved=bytes(path());
            check(saved.size()==192+originalSave.size() &&
                  std::equal(originalSave.begin(),originalSave.end(),saved.begin()+188),"old SAVE preserved");
        }
    }
    // The NOR test and the first probe/erase use the same bus domain.
    // Inject after the final source analysis, at the last UI callback.
    unsigned denied=0;
    for(bool probe:{false,true})for(unsigned mode:{0u,1u})
    for(auto fault:{Fault::Generation,Fault::Backup,Fault::Cancel,Fault::Geometry,
                    Fault::Target,Fault::OldTail,Fault::Stable}){
        Device dev;auto scan=inspect(dev,true,nullptr,false);
        scan.bufferAllowed=probe;
        check(canBuffer(scan)==probe,"synthetic buffer capability");
        dev.limit=SaveWindow;
        Image target(dev,mode),prior(dev,1-mode);
        auto selected=analyzeRom(target.file);
        ++s.operation;
        Monitor mon{&dev,&scan,s};WriteStop stop;Cart work;
        Boundary event{fault,dev,mon,stop,target.file,scan,path(),probe?"BUFFER PROBE":"WRITE"};
        edge=&event;
        QuickBackup q(dev,scan,s,Monitor::live,&mon,stop,fs,prior.file,target.file,selected);
        bool ok=q.run(session,{profile},path(),work,change);
        check(event.fired && event.rom && q.dispatchResult()==Dispatch::Started,"after NOR before programming");
        if(fault==Fault::Stable){
            check(ok && work.programmed && work.romTest.passed,"stable after NOR");
            check(dev.romWrites>event.rom && (mode?dev.saveWrites==0:dev.saveWrites>event.save),"complete correct route");
        }else{
            check(!ok && !work.programmed && !work.romTest.passed,"revoke program after NOR");
            check(dev.romWrites==event.rom && dev.saveWrites==event.save,"no probe, erase, reset or SAVE after veto");
            ++denied;
        }
    }
    check(denied==24,"all NOR-to-program vetoes");
    // Generate marker sets with the production algorithms, not with the
    // reader's own formula. Only the synthetic game sectors are replaced.
    {
        Device dev;
        auto scan=inspect(dev,true,nullptr,false);
        dev.limit=SaveWindow;
        Image game(dev,0);
        constexpr uint32_t start=MiB/2, span=128*KiB/2;
        const std::vector<uint16_t> prefix(dev.rom.begin(),dev.rom.begin()+start);
        auto marked=[&](bool disjoint){
            auto tmpCart=scan;
            if(disjoint)check(testNorAuto(dev,tmpCart,nullptr),"create disjoint markers");
            else check(testNor(dev,tmpCart,false,nullptr),"create ordinary markers");
            std::copy(prefix.begin(),prefix.end(),dev.rom.begin());
            return dev.rom;
        };
        const auto low=marked(false);
        const auto both=marked(true);
        const auto writes=dev.romWrites;
        auto probe=[&](old_rom::Tail expected,bool valid){
            ++s.operation;Monitor mon{&dev,&scan,s};
            SramSource src(dev,scan,s,Monitor::live,&mon);
            const auto reads=dev.reads;
            const auto result=src.capture({profile},game.file,fs,path());
            if(valid){
                check(result.state==State::Captured && result.rom.tail==expected,"complete layout");
            }else{
                check(result.rom.status==old_rom::Status::NonErasedTail &&
                      dev.reads==reads && !std::filesystem::exists(path()),"block before SAVE");
            }
            check(dev.romWrites==writes && !dev.saveWrites && !dev.serial,"scan is read only");
        };
        using Tail=old_rom::Tail;
        probe(Tail::Disjoint,true);
        dev.rom.back()^=1;probe(Tail::Disjoint,false);
        dev.rom=both;dev.rom[start+123]=0x4241;probe(Tail::Disjoint,false);
        dev.rom=both;std::copy_n(low.begin()+start,span,dev.rom.begin()+start);
        probe(Tail::Disjoint,false); // switching layouts between sectors
        dev.rom=low;probe(Tail::Low,true);
        ++s.operation;Monitor mon{&dev,&scan,s};WriteStop stop;
        FirstAction action{nullptr,[](void*,const Bus&,const Cart&,const sb::Attempt&){return true;},
                           [](void*,Bus&){return true;}};
        SramSource bound(dev,scan,s,Monitor::live,&mon,&stop,action);
        check(bound.capture({profile},game.file,fs,path()).state==State::Captured,"bind low markers");
        dev.rom=both;
        check(bound.dispatch(game.file,fs)==Dispatch::OldImage,"other valid layout is not the same observation");
        dev.rom=low;
        dev.rom[start+2]=0xffff;probe(Tail::Low,false);
        dev.rom=low;dev.rom.back()=0x5341;probe(Tail::Low,false);
        dev.rom=low;std::fill(dev.rom.begin()+start+span,dev.rom.end(),0xffff);
        probe(Tail::Low,false);
        std::fill(dev.rom.begin()+start+1,dev.rom.end(),0xffff);
        probe(Tail::Low,false); // one correct marker is insufficient
        old_rom::TailCheck partial(MiB-2,128*KiB);
        check(!partial.accept(MiB-2,0x5407),"never allow a marker inside partial sector");
        const old_rom::Lease lease{s.session,s.generation,s.operation,8*MiB,8*MiB,true,true};
        old_rom::BusReader reader(dev,lease,[](void*,const old_rom::Lease&){return true;},nullptr);
        dev.rom=low;
        check(old_rom::verify(reader,lease,game.file).status==old_rom::Status::NonErasedTail,
              "default reader stays strict");
        check(old_rom::verify(reader,lease,game.file,nullptr,nullptr,6144).status==old_rom::Status::InvalidLease,
              "invalid sector size");
    }
    std::filesystem::remove_all(tmp);
    std::cout<<"PASS #88 SRAM source: "<<cases<<" checks, synthetic board, real B2SV files, one-shot FakeBus dispatch\n";
}
