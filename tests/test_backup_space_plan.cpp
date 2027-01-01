// SPDX-License-Identifier: GPL-3.0-or-later
// #220: pure allocation arithmetic + actual B2SV writer size cross-check.
// No real SD, cartridge, file creation, or permission to program.
#include "backup_space_plan.h"
#include "save_backup.h"
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace ps=b2se::backup_space;
namespace sb=b2se::save_backup;
using U=uint64_t;
using Status=ps::Status;
constexpr U KiB=1024,MiB=1024*KiB,Max=std::numeric_limits<U>::max();
unsigned cases=0,checks=0;
void check(bool ok,const char* what){
    ++checks;
    if(!ok){std::cerr<<"FAIL "<<what<<" (case "<<cases<<", check "<<checks<<")\n";std::exit(1);}
}
ps::Result run(const ps::Input& in,Status expected){
    ++cases;
    const auto r=ps::plan(in);
    check(r.status==expected,"state");
    if(expected==Status::UnknownInputs||expected==Status::InvalidInput||expected==Status::Overflow){
        check(!r.saveContainerBytes&&!r.saveAllocatedBytes&&!r.romAllocatedBytes&&
            !r.retainedAllocatedBytes&&!r.additionalBytes&&!r.trackedPeakBytes&&
            !r.usableFreeBytes&&!r.shortfallBytes,"failed plan not partial");
    }
    return r;
}
// Independent count-of-clusters oracle, only for bounded matrix values.
U alloc(U n,U c){return (n/c+U(n%c!=0))*c;}
void matrix(){
    for(U save:{0u,256u,512u,1024u,2048u,4096u,8192u,16384u,32768u,65536u,131072u})
    for(U c:{512u,1024u,4096u,32768u,65536u,131072u}){
        const std::array<U,7> roms{0,1,c-1,c,c+1,3*MiB+17,32*MiB};
        for(U rom:roms){
            const U raw=save?save+192:0;
            const U a=alloc(raw,c),b=alloc(rom,c),extra=a+b;
            const U retained=alloc(c+1,c)+alloc(1,c)+alloc(32*MiB,c);
            const std::vector<U> existing{0,c+1,1,32*MiB};
            for(U free:{U(0),extra?extra-1:0,extra,extra+c-1,extra+c}){
                const U usable=(free/c)*c;
                const U missing=extra>usable?extra-usable:0;
                const Status status=!extra?Status::NoNewFiles:missing?Status::Insufficient:Status::Enough;
                const auto r=run({save,rom,c,free,existing},status);
                check(r.saveContainerBytes==raw&&r.saveAllocatedBytes==a&&r.romAllocatedBytes==b,"each new file rounded");
                check(r.additionalBytes==extra&&r.retainedAllocatedBytes==retained&&
                    r.trackedPeakBytes==extra+retained,"retained peak not double deducted");
                check(r.usableFreeBytes==usable&&r.shortfallBytes==missing,"free rounded down");
            }
        }
    }
}
void invalidAndUnknown(){
    const ps::Input baseline{512,1,4096,8192,{}};
    for(unsigned field=0;field<3;++field){
        auto in=baseline;
        if(field==0)in.savePayloadBytes.reset();
        if(field==1)in.preparedRomBytes.reset();
        if(field==2)in.clusterBytes.reset();
        run(in,Status::UnknownInputs);
    }
    for(U n:{1u,255u,257u,513u,65535u,131071u,131073u,262144u}){
        auto in=baseline;in.savePayloadBytes=n;run(in,Status::InvalidInput);
    }
    for(U n:std::array<U,2>{Max,128*KiB+1}){
        auto in=baseline;in.savePayloadBytes=n;run(in,Status::InvalidInput);
    }
    for(U n:std::array<U,2>{32*MiB+1,Max}){
        auto in=baseline;in.preparedRomBytes=n;run(in,Status::InvalidInput);
    }
    for(U c:std::array<U,7>{0,1,256,513,3072,Max,511}){
        auto in=baseline;in.clusterBytes=c;run(in,Status::InvalidInput);
    }
    auto in=baseline;in.freeBytes.reset();
    const auto missing=run(in,Status::UnknownFree);
    check(missing.additionalBytes==8192&&!missing.usableFreeBytes&&!missing.shortfallBytes,"unknown free not zero");
    in.freeBytes=0;
    const auto full=run(in,Status::Insufficient);
    check(full.usableFreeBytes==0&&full.shortfallBytes==8192,"actual zero free");
    in.savePayloadBytes=0;in.preparedRomBytes=0;
    const auto none=run(in,Status::NoNewFiles);
    check(none.additionalBytes==0&&none.saveContainerBytes==0&&none.shortfallBytes==0,"explicit absent files");
    in.freeBytes.reset();run(in,Status::UnknownFree);
    // A full SD can have existing files; no space is reclaimed just because
    // the new image has the same length or a previous partial exists.
    const auto retained=run({512,4096,4096,0,{4096,4096}},Status::Insufficient);
    check(retained.retainedAllocatedBytes==8192&&retained.additionalBytes==8192,"no implicit reuse");
    const auto net=run({512,4096,4096,8192,{4096,4096}},Status::Enough);
    check(net.trackedPeakBytes==16384&&net.shortfallBytes==0,"net free already excludes retained files");
    // If the two files together appear to fit into one cluster, each still
    // needs its own cluster; the CRC may also cross a cluster boundary.
    const auto split=run({512,1,4096,4096,{}},Status::Insufficient);
    check(split.additionalBytes==8192&&split.shortfallBytes==4096,"no shared slack");
}
void overflow(){
    const U c=512,aligned=Max-(Max%c);
    run({0,0,c,Max,{Max}},Status::Overflow);  // rounding an existing file
    run({0,0,c,Max,{aligned,1}},Status::Overflow); // sum retained allocations
    run({512,0,c,Max,{aligned}},Status::Overflow); // retained + new peak
    const auto exact=run({0,0,c,Max,{aligned}},Status::NoNewFiles);
    check(exact.trackedPeakBytes==aligned&&exact.usableFreeBytes==aligned,"largest aligned length");
    const auto almost=run({0,0,c,Max,{aligned-1}},Status::NoNewFiles);
    check(almost.trackedPeakBytes==aligned,"round near max without overflow");
    const U giant=U(1)<<63; // arithmetic stress, not a claimed real FAT cluster
    run({512,1,giant,Max,{}},Status::Overflow); // sum new allocations
    run({0,0,giant,Max,{1,1}},Status::Overflow);
    const auto one=run({512,0,giant,Max,{}},Status::Enough);
    check(one.additionalBytes==giant&&one.usableFreeBytes==giant,"one large unit");
    const auto shortOf=run({0,1,giant,giant-1,{}},Status::Insufficient);
    check(shortOf.shortfallBytes==giant&&shortOf.usableFreeBytes==0,"no wrap on free subtraction");
}

struct MemorySource:sb::ReadOnlySource{
    sb::Attempt expected;
    std::vector<uint8_t> bytes;
    explicit MemorySource(sb::Attempt a):expected(a),bytes(a.old.bytes){
        for(size_t i=0;i<bytes.size();++i)bytes[i]=uint8_t(i^(i>>8));
    }
    bool current(const sb::Attempt& a)override{
        return a.session==expected.session&&a.generation==expected.generation&&
            a.operation==expected.operation&&a.old.bytes==expected.old.bytes;
    }
    std::ptrdiff_t readAt(uint32_t off,uint8_t* out,size_t n)override{
        if(off==bytes.size())return 0;
        if(off>bytes.size()||n>bytes.size()-off)return -1;
        std::copy_n(bytes.data()+off,n,out);return n;
    }
};
struct MemoryFiles:sb::FileOps{
    std::vector<uint8_t> data;
    bool created=false,writing=false,reading=false;
    size_t pos=0;
    int createExclusive(const char*)override{
        if(created)return -1;
        created=writing=true;return 1;
    }
    int openRead(const char*)override{
        if(!created||writing||reading)return -1;
        reading=true;pos=0;return 2;
    }
    std::ptrdiff_t write(int fd,const uint8_t* p,size_t n)override{
        if(fd!=1||!writing)return -1;
        data.insert(data.end(),p,p+n);return n;
    }
    std::ptrdiff_t read(int fd,uint8_t* p,size_t n)override{
        if(fd!=2||!reading)return -1;
        const auto count=std::min(n,data.size()-pos);
        std::copy_n(data.data()+pos,count,p);pos+=count;return count;
    }
    bool sync(int fd)override{return fd==1&&writing;}
    bool close(int fd)override{
        if(fd==1&&writing){writing=false;return true;}
        if(fd==2&&reading){reading=false;return true;}
        return false;
    }
};
void writerCrossCheck(){
    struct Shape{sb::Payload p;uint32_t n;};
    std::vector<Shape> shapes;
    for(uint32_t n=256;n<=65536;n*=2)shapes.push_back({sb::Payload::Sram,n});
    shapes.insert(shapes.end(),{{sb::Payload::Eeprom,512},{sb::Payload::Eeprom,8192},
        {sb::Payload::Flash,65536},{sb::Payload::Flash,131072}});
    for(const auto& shape:shapes){
        ++cases;
        sb::Attempt a{{0x12345678,1024*1024,sb::Medium::Separate,shape.p,shape.n,"test/A","layout-v1"},
                      1,2,3,true,false};
        MemorySource src(a);MemoryFiles files;
        const auto backup=sb::capture(files,src,a,"V0000000.BAK");
        check(backup.status==sb::Status::Verified&&backup.receipt.valid()&&backup.receipt.storedIntact(files),"actual writer");
        const auto estimate=ps::plan({shape.n,0,512,Max,{}});
        check(estimate.status==Status::Enough&&estimate.saveContainerBytes==files.data.size()&&
            estimate.saveAllocatedBytes==alloc(files.data.size(),512),"format size matches writer");
        check(files.data.size()==shape.n+192&&std::equal(src.bytes.begin(),src.bytes.end(),files.data.begin()+188),"payload and trailer size");
    }
    // An independently absent OLD SAVE creates no B2SV (not a 192-byte file).
    ++cases;
    sb::Attempt absent{{0x12345678,1024*1024,sb::Medium::None,sb::Payload::None,0,"test/A","layout-v1"},
                      1,2,3,false,true};
    MemorySource src(absent);MemoryFiles files;
    const auto backup=sb::capture(files,src,absent,"V0000000.BAK");
    const auto plan=ps::plan({0,0,512,0,{}});
    check(backup.status==sb::Status::NoOldSave&&!files.created&&!backup.receipt.valid()&&
          plan.status==Status::NoNewFiles&&!plan.saveContainerBytes,"no empty container");
}
int main(){
    static_assert(ps::MaxPreparedRomBytes==b2se::MaxRom,"match project limit");
    matrix();invalidAndUnknown();overflow();writerCrossCheck();
    std::cout<<"PASS #220: "<<cases<<" cases, "<<checks<<" assertions; B2SV writer, separate cluster accounting, unknown/zero/overflow\n";
}
