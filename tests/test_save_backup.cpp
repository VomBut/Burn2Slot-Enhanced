// SPDX-License-Identifier: GPL-3.0-or-later
// #98 real temporary POSIX files, injected I/O faults, synthetic read-only
// source/game evidence. Does NOT execute cartridge commands or prove FAT.
#include "save_backup.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
#include <unistd.h>
using namespace b2se::save_backup;
using Bytes=std::vector<uint8_t>;
static unsigned checks=0;
static void check(bool ok,const char* what) {
    ++checks;if(!ok){std::cerr<<"FAIL "<<checks<<": "<<what<<'\n';std::exit(1);}
}
static Attempt attempt(Payload p=Payload::Eeprom,uint32_t n=512,Medium m=Medium::Separate) {
    return {{0x12345678,1024*1024,m,p,n,"board-rev-A","exact-format-v1"},11,22,33,true,false};
}
static Bytes pattern(size_t n) {
    Bytes b(n);for(size_t i=0;i<n;++i)b[i]=uint8_t(i^(i>>8));return b;
}
static bool same(const Attempt& a,const Attempt& b) {
    return a.session==b.session&&a.generation==b.generation&&a.operation==b.operation&&
        a.old.romCrc==b.old.romCrc&&a.old.romBytes==b.old.romBytes&&a.old.medium==b.old.medium&&
        a.old.payload==b.old.payload&&a.old.bytes==b.old.bytes&&a.old.profile==b.old.profile&&
        a.old.layout==b.old.layout&&a.safeRead==b.safeRead&&a.oldNoSaveProven==b.oldNoSaveProven;
}
struct FakeReadOnly : ReadOnlySource {
    Attempt expected;
    Bytes bytes;
    bool live=true;
    unsigned calls=0, dataReads=0, eofReads=0, unsafeRead=0, fakeWrites=0;
    unsigned failCall=0, cancelCall=0, mutateCall=0, oversizedCall=0;
    FakeReadOnly(Attempt a,Bytes b):expected(a),bytes(std::move(b)){}
    bool current(const Attempt& a)override{return live&&same(expected,a);}
    std::ptrdiff_t readAt(uint32_t offset,uint8_t* out,size_t n)override{
        ++calls;
        if(!expected.safeRead||expected.old.medium==Medium::None){++unsafeRead;return -1;}
        if(failCall==calls)return -1;
        if(oversizedCall==calls)return std::ptrdiff_t(n+1);
        if(cancelCall==calls)live=false;
        if(mutateCall==calls&&!bytes.empty())bytes[0]^=0x80;
        if(offset>=bytes.size()){++eofReads;return 0;}
        ++dataReads;
        size_t count=std::min<size_t>(n,bytes.size()-offset);
        std::copy_n(bytes.data()+offset,count,out);
        return std::ptrdiff_t(count);
    }
};
struct Temp {
    std::string dir;
    Temp(){char name[]="/tmp/b2s-backup-XXXXXX";auto p=mkdtemp(name);check(p!=nullptr,"temp dir");dir=p;}
    ~Temp(){std::error_code ec;std::filesystem::remove_all(dir,ec);}
    std::string file(unsigned i)const{return dir+"/V"+std::to_string(1000000+i)+".BAK";}
};
static Bytes readFile(const std::string& p) {
    std::ifstream f(p,std::ios::binary);return Bytes(std::istreambuf_iterator<char>(f),{});
}
static void writeFile(const std::string& p,const Bytes& b) {
    std::ofstream f(p,std::ios::binary|std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));
    f.close();check(bool(f),"fault fixture write");
}
enum class Fault {None,Create,Write,ZeroWrite,Sync,CloseWrite,Reopen,Read,ReadEof,Short,Long,
                  Header,Data,Tail,CloseRead,CancelWriteClose,CancelOpen,CancelReadClose,
                  ShortPositiveIO};
struct FaultFiles: FileOps {
    PosixFiles real; FakeReadOnly& source; Fault fault;
    bool writing=false; unsigned opened=0,closed=0,writes=0;
    std::string path;
    explicit FaultFiles(FakeReadOnly& s,Fault f):source(s),fault(f){}
    int createExclusive(const char* p)override{
        path=p;if(fault==Fault::Create)return -1;
        int fd=real.createExclusive(p);if(fd>=0){writing=true;++opened;}return fd;
    }
    int openRead(const char* p)override{
        if(fault==Fault::Reopen)return -1;
        int fd=real.openRead(p);if(fd>=0){writing=false;++opened;}
        if(fault==Fault::CancelOpen)source.live=false;
        return fd;
    }
    std::ptrdiff_t write(int fd,const uint8_t* b,size_t n)override{
        ++writes;
        if(writes>=2&&fault==Fault::Write)return -1;
        if(writes>=2&&fault==Fault::ZeroWrite)return 0;
        return real.write(fd,b,fault==Fault::ShortPositiveIO?std::min<size_t>(n,13):n);
    }
    std::ptrdiff_t read(int fd,uint8_t* b,size_t n)override{
        if(fault==Fault::Read||(fault==Fault::ReadEof&&n==1))return -1;
        return real.read(fd,b,fault==Fault::ShortPositiveIO?std::min<size_t>(n,17):n);
    }
    bool sync(int fd)override{return fault!=Fault::Sync&&real.sync(fd);}
    bool close(int fd)override{
        bool wasWriting=writing;writing=false;++closed;
        bool ok=real.close(fd);
        if(wasWriting&&ok){
            if(fault==Fault::CancelWriteClose)source.live=false;
            if(fault==Fault::Short||fault==Fault::Long||fault==Fault::Header||
               fault==Fault::Data||fault==Fault::Tail){
                auto b=readFile(path);check(b.size()>192,"complete file before fault");
                switch(fault){
                case Fault::Short:b.pop_back();break;
                case Fault::Long:b.push_back(0);break;
                case Fault::Header:b[28]^=1;break;
                case Fault::Data:b[188]^=1;break;
                case Fault::Tail:b.back()^=1;break;
                default:break;
                }
                writeFile(path,b);
            }
            if(fault==Fault::CloseWrite)return false;
        }else if(!wasWriting){
            if(fault==Fault::CancelReadClose)source.live=false;
            if(fault==Fault::CloseRead)return false;
        }
        return ok;
    }
};
// Only a fake consumer of the prerequisite for negative-path tests.
// All other actual write gates and the one-time consumption belong to #88.
static bool fakeDangerous(FileOps& f,FakeReadOnly& src,const Attempt& a,const Receipt* r){
    if(!prerequisitePassed(verifyPrerequisite(f,src,a,r)))return false;
    ++src.fakeWrites;return true;
}
static void roundtrips(Temp& t,unsigned& index) {
    const Attempt fixtures[]={
        attempt(Payload::Sram,256), attempt(Payload::Sram,16*1024),
        attempt(Payload::Sram,32*1024),attempt(Payload::Sram,64*1024),
        attempt(Payload::Flash,65536),attempt(Payload::Flash,131072),
        attempt(Payload::Eeprom,512),attempt(Payload::Eeprom,8192),
        attempt(Payload::Sram,32768,Medium::BatterylessNor)
    };
    for(auto a:fixtures){
        FakeReadOnly src(a,pattern(a.old.bytes));PosixFiles f;auto path=t.file(index++);
        check(!fakeDangerous(f,src,a,nullptr)&&src.fakeWrites==0,"no receipt no fake dangerous call");
        auto result=capture(f,src,a,path);
        check(result.status==Status::Verified&&result.receipt.valid(),"actual file capture");
        check(result.receipt.path()==path,"actual path");
        auto file=readFile(path);
        check(file.size()==188u+a.old.bytes+4u,"file exact length");
        check(std::equal(src.bytes.begin(),src.bytes.end(),file.begin()+188),"actual payload");
        check(std::equal(file.begin(),file.begin()+4,"B2SV"),"container magic");
        check(src.eofReads==2&&src.unsafeRead==0,"two capture EOF checks");
        check(src.fakeWrites==0,"capture only reads");
        check(fakeDangerous(f,src,a,&result.receipt)&&src.fakeWrites==1,"fresh verified prerequisite");
        check(src.eofReads==3,"gate rereads logical source");
        auto before=file;auto repeated=capture(f,src,a,path);
        check(repeated.status==Status::CreateFailed&&!repeated.receipt.valid(),"exclusive create");
        check(readFile(path)==before,"existing file unchanged");
    }
    auto a=attempt();Bytes known(512);for(unsigned i=0;i<known.size();++i)known[i]=uint8_t(i);
    FakeReadOnly src(a,known);PosixFiles f;auto result=capture(f,src,a,t.file(index++));
    check(result.receipt.valid()&&result.receipt.crc()==0x1c613576u,"known CRC32 vector");
}
static void injected(Temp& t,unsigned& index) {
    auto a=attempt(Payload::Flash,131072);PosixFiles f;
    FakeReadOnly original(a,pattern(a.old.bytes));auto old=t.file(index++);
    auto first=capture(f,original,a,old);check(first.receipt.valid(),"previous copy");
    const auto preserved=readFile(old);
    const Fault faults[]={Fault::Create,Fault::Write,Fault::ZeroWrite,Fault::Sync,Fault::CloseWrite,
       Fault::Reopen,Fault::Read,Fault::ReadEof,Fault::Short,Fault::Long,Fault::Header,Fault::Data,
       Fault::Tail,Fault::CloseRead,Fault::CancelWriteClose,Fault::CancelOpen,Fault::CancelReadClose};
    for(auto fail:faults){
        auto fresh=a;fresh.operation++;
        FakeReadOnly src(fresh,pattern(fresh.old.bytes));FaultFiles files(src,fail);
        const auto path=t.file(index++);auto r=capture(files,src,fresh,path);
        if(r.receipt.valid()||prerequisitePassed(r.status)){
            std::cerr<<"unexpected fault success "<<int(fail)<<"\n";std::exit(1);
        }
        check(!r.receipt.valid()&&!prerequisitePassed(r.status),"fault no valid receipt");
        check(!fakeDangerous(f,src,fresh,&r.receipt)&&src.fakeWrites==0,"fault no fake writes");
        check(!fakeDangerous(f,src,fresh,&first.receipt)&&src.fakeWrites==0,"old receipt not reused");
        check(readFile(old)==preserved,"old bytes preserved");
        check(files.opened==files.closed,"all descriptors closed");
        if(std::filesystem::exists(path)){
            auto partial=readFile(path);src.live=true;
            check(capture(f,src,fresh,path).status==Status::CreateFailed,"partial no overwrite");
            check(readFile(path)==partial,"partial preserved");
        }
    }
    FakeReadOnly src(a,pattern(a.old.bytes));FaultFiles partial(src,Fault::ShortPositiveIO);
    auto r=capture(partial,src,a,t.file(index++));
    check(r.status==Status::Verified&&r.receipt.valid(),"positive partial writes and reads");
    check(partial.opened==partial.closed,"partial descriptors closed");
    check(verifyPrerequisite(partial,src,a,&r.receipt)==Status::Verified,"partial I/O verified");
}
static void sourceFaults(Temp& t,unsigned& index) {
    auto a=attempt();PosixFiles f;
    for(unsigned k=0;k<10;++k){
        auto data=pattern(a.old.bytes);
        if(k==0)data.pop_back();
        if(k==1)data.push_back(0);
        FakeReadOnly src(a,data);
        if(k==2)src.failCall=1;
        if(k==3)src.failCall=2; // source EOF error
        if(k==4)src.cancelCall=1;
        if(k==5)src.cancelCall=3; // reopened comparison
        if(k==6)src.mutateCall=3; // data altered during reread
        if(k==7)src.live=false;
        if(k==8)src.oversizedCall=1;
        if(k==9)src.oversizedCall=2;
        auto r=capture(f,src,a,t.file(index++));
        check(!r.receipt.valid()&&!prerequisitePassed(r.status),"short, long, failed, cancelled or changed source");
        check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"source fault blocked");
    }
    for(unsigned k=0;k<12;++k){
        auto bad=a;
        switch(k){
        case 0:bad.session=0;break;case 1:bad.generation=0;break;case 2:bad.operation=0;break;
        case 3:bad.old.medium=Medium::Unknown;break;case 4:bad.old.romBytes=0;break;
        case 5:bad.old.profile="";break;case 6:bad.old.layout=std::string(65,'x');break;
        case 7:bad.old.bytes=0;break;case 8:bad.old.bytes=513;break;
        case 9:bad.safeRead=false;break;case 10:bad.oldNoSaveProven=true;break;
        case 11:bad.old.medium=Medium::BatterylessNor;break;
        }
        FakeReadOnly src(bad,pattern(512));auto path=t.file(index++);
        auto r=capture(f,src,bad,path);
        check(!r.receipt.valid()&&!prerequisitePassed(r.status),"invalid metadata");
        check(!std::filesystem::exists(path)&&src.calls==0,"rejected before read or file create");
    }
}
static void revalidation(Temp& t,unsigned& index){
    PosixFiles f;auto a=attempt();FakeReadOnly src(a,pattern(512));
    auto path=t.file(index++);auto r=capture(f,src,a,path);check(r.receipt.valid(),"valid capture");
    auto original=readFile(path);
    for(size_t offset:{size_t(0),size_t(4),size_t(8),size_t(12),size_t(16),size_t(20),size_t(24),
                      size_t(28),size_t(36),size_t(44),size_t(52),size_t(56),size_t(60),size_t(124),
                      size_t(188),original.size()-1}){
        auto bad=original;bad[offset]^=1;writeFile(path,bad);
        check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"modified receipt file blocked");
        writeFile(path,original);
    }
    // Corrupt contents and replace trailer by an independently computed CRC:
    // self-consistent file metadata cannot substitute for the captured receipt.
    auto bad=original;bad[188]^=0x20;
    uint32_t crc=0xffffffffu;
    for(size_t pos=188;pos<188+a.old.bytes;++pos){
        crc^=bad[pos];for(unsigned bit=0;bit<8;++bit)crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    crc^=0xffffffffu;
    for(unsigned k=0;k<4;++k)bad[188+a.old.bytes+k]=uint8_t(crc>>(8*k));
    writeFile(path,bad);
    check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"self-consistent altered data blocked");
    bad=original;bad.push_back(0);writeFile(path,bad);
    check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"trailing byte blocked");
    bad=original;bad.pop_back();writeFile(path,bad);
    check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"truncated file blocked");
    std::filesystem::remove(path);
    check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"removed file blocked");
    writeFile(path,original);
    for(unsigned k=0;k<8;++k){
        auto changed=a;
        switch(k){
        case 0:changed.session++;break;case 1:changed.generation++;break;case 2:changed.operation++;break;
        case 3:changed.old.romCrc++;break;case 4:changed.old.romBytes++;break;
        case 5:changed.old.profile="other";break;case 6:changed.old.layout="other";break;
        case 7:changed.old.medium=Medium::BatterylessNor;changed.old.payload=Payload::Sram;break;
        }
        FakeReadOnly other(changed,src.bytes);
        check(!fakeDangerous(f,other,changed,&r.receipt)&&other.fakeWrites==0,"changed identity receipt blocked");
        check(other.calls==0,"stale receipt does not read");
    }
    for(auto fault:{Fault::Read,Fault::ReadEof,Fault::Reopen,Fault::CloseRead,Fault::CancelReadClose}){
        FakeReadOnly fresh(a,src.bytes);FaultFiles broken(fresh,fault);
        check(!fakeDangerous(broken,fresh,a,&r.receipt)&&fresh.fakeWrites==0,"gate read fault blocked");
        check(broken.opened==broken.closed,"gate descriptors closed");
    }
    src.bytes[100]^=1;
    check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"changed old source even same token blocked");
    src.bytes[100]^=1;src.live=false;
    check(!fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==0,"cart disconnected");
    src.live=true;
    check(fakeDangerous(f,src,a,&r.receipt)&&src.fakeWrites==1,"unchanged source verified");
}
static void noSave(Temp& t,unsigned& index){
    PosixFiles f;auto none=attempt(Payload::None,0,Medium::None);
    none.safeRead=false;none.oldNoSaveProven=true;
    FakeReadOnly src(none,{});auto p=t.file(index++);
    auto r=capture(f,src,none,p);
    check(r.status==Status::NoOldSave&&!r.receipt.valid()&&!std::filesystem::exists(p),"old None no file");
    check(verifyPrerequisite(f,src,none,nullptr)==Status::NoOldSave&&src.calls==0,"old None no bus");
    auto noProof=none;noProof.oldNoSaveProven=false;FakeReadOnly unknown(noProof,{});
    check(!fakeDangerous(f,unknown,noProof,nullptr)&&unknown.calls==0,"old None without proof blocked");
    auto old=attempt(Payload::Sram,32768,Medium::BatterylessNor);old.operation=99;
    FakeReadOnly battery(old,Bytes(32768,0xff)); // new ROM None does not identify old storage
    check(!fakeDangerous(f,battery,old,nullptr)&&battery.fakeWrites==0,"old batteryless requires receipt");
    auto saved=capture(f,battery,old,t.file(index++));
    check(saved.receipt.valid()&&verifyPrerequisite(f,battery,old,&saved.receipt)==Status::Verified,"old batteryless backup");
    check(verifyPrerequisite(f,src,none,&saved.receipt)==Status::ReceiptMismatch,"unrelated receipt not accepted for None");
    for(uint8_t fill:{uint8_t(0),uint8_t(0xff)}){
        auto a=attempt();FakeReadOnly blank(a,Bytes(512,fill));
        check(!fakeDangerous(f,blank,a,nullptr),"blank bytes not absence");
        auto savedBlank=capture(f,blank,a,t.file(index++));
        check(savedBlank.receipt.valid(),"blank content exact backup");
    }
}
int main(){
    Temp t;unsigned index=0;
    roundtrips(t,index);injected(t,index);sourceFaults(t,index);revalidation(t,index);noSave(t,index);
    std::cout<<"PASS #98: "<<checks<<" assertions; real temporary files, read-only fake source, old copy retained; no physical write authorization\n";
}
