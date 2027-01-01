// SPDX-License-Identifier: GPL-3.0-or-later
// #221 standalone HOST, synthetic data only. Run from repository root:
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/save_backup.cpp tests/test_save_container_read.cpp -o /tmp/b2s-container-read && /tmp/b2s-container-read
#include "save_container_read.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <unistd.h>

namespace d=b2se::save_container_read;
namespace w=b2se::save_backup;
using Bytes=std::vector<uint8_t>;
static unsigned cases=0, checks=0;
static void check(bool ok,const char* what) {
    ++checks;
    if(!ok) { std::cerr<<"FAIL case "<<cases<<" check "<<checks<<": "<<what<<'\n'; std::exit(1); }
}
static void put(Bytes& b,size_t offset,uint64_t v,size_t n=4) {
    for(size_t i=0;i<n;++i) b[offset+i]=uint8_t(v>>(i*8));
}
static uint32_t independentCrc(const Bytes& b) {
    uint32_t c=0xffffffffu;
    for(uint8_t x:b) {
        c^=x;
        for(unsigned i=0;i<8;++i) c=(c>>1)^((c&1)?0xedb88320u:0u);
    }
    return c^0xffffffffu;
}
static Bytes pattern(size_t n) {
    Bytes b(n);
    for(size_t i=0;i<n;++i) b[i]=uint8_t(17*i+41);
    return b;
}
// Independent literal offsets and fixture from #181, not decoder constants.
static Bytes fixture(uint32_t kind=3,uint32_t size=512,uint32_t medium=1) {
    Bytes b(188);
    std::copy_n("B2SV",4,b.data());
    put(b,4,1);put(b,8,medium);put(b,12,kind);put(b,16,0x10abcdef);
    put(b,20,8u*1024u*1024u);put(b,24,size);
    put(b,28,7,8);put(b,36,9,8);put(b,44,11,8);
    put(b,52,2);put(b,56,8);
    std::copy_n("P1",2,b.data()+60);std::copy_n("linear-1",8,b.data()+124);
    auto payload=pattern(size);b.insert(b.end(),payload.begin(),payload.end());
    const size_t end=b.size();b.resize(end+4);put(b,end,independentCrc(payload));
    return b;
}
struct Memory : d::Source {
    const Bytes& b;
    size_t limit,fragment,pos=0,calls=0,maxRequest=0;
    size_t faultAt=std::numeric_limits<size_t>::max();
    bool overreport=false;
    Memory(const Bytes& bytes,size_t length,size_t chunk=1024)
        : b(bytes),limit(length),fragment(chunk) { check(length<=b.size(),"fixture limit"); }
    std::ptrdiff_t read(uint8_t* out,size_t n)override {
        ++calls;maxRequest=std::max(maxRequest,n);
        check(n>0&&n<=1024,"bounded nonzero request");
        if(pos==faultAt) return overreport?std::ptrdiff_t(n+1):-1;
        size_t k=std::min({n,fragment,limit-pos});
        if(pos<faultAt) k=std::min(k,faultAt-pos);
        if(k) std::copy_n(b.data()+pos,k,out);
        pos+=k;return std::ptrdiff_t(k);
    }
};
static d::Result run(Memory& source,d::Status expected) {
    ++cases;
    auto r=d::decode(source);
    check(r.status==expected,"exact status");
    check(bool(r.container)==(expected==d::Status::Parsed),"no partial result on failure");
    check(source.pos<=source.limit&&source.maxRequest<=1024,"bounded source");
    return r;
}
static void reject(const Bytes& b,d::Status expected,bool headerOnly=false) {
    Memory m(b,b.size());
    run(m,expected);
    if(headerOnly) check(m.pos==188,"invalid header rejected before payload");
}
static void good(const Bytes& b,uint32_t kind,uint32_t size,uint32_t medium,size_t fragment=1024) {
    Memory m(b,b.size(),fragment);auto r=run(m,d::Status::Parsed);
    auto& c=*r.container;
    check(c.recordedIdentity.romCrc==0x10abcdef&&c.recordedIdentity.romBytes==8u*1024u*1024u,
          "recorded ROM fields");
    check(uint32_t(c.recordedIdentity.medium)==medium&&uint32_t(c.recordedIdentity.payload)==kind&&
          c.recordedIdentity.bytes==size,"recorded shape");
    check(c.recordedIdentity.profile=="P1"&&c.recordedIdentity.layout=="linear-1","recorded tags");
    check(c.recordedSession==7&&c.recordedGeneration==9&&c.recordedOperation==11,"recorded tokens");
    check(c.payload==pattern(size)&&c.payloadCrc==independentCrc(c.payload),"payload/CRC");
    check(m.pos==b.size(),"consumed exactly container");
}
static void cutsAndTransport() {
    const auto b=fixture();check(b.size()==704,"#181 length");
    good(b,3,512,1,7);good(b,3,512,1,1);good(b,3,512,1);
    for(size_t end=0;end<b.size();++end) {
        Memory m(b,end,7);run(m,d::Status::Truncated);
    }
    // Every byte boundary, including the terminal EOF probe: I/O failure
    // and an invalid overreported count must never be taken as EOF/success.
    for(size_t at=0;at<=b.size();++at) for(bool oversize:{false,true}) {
        Memory m(b,b.size(),7);m.faultAt=at;m.overreport=oversize;
        run(m,d::Status::ReadError);
    }
}
static void shapes() {
    for(uint32_t medium:{1u,2u}) for(uint32_t kind:{1u,2u,3u})
        for(uint32_t n:{0u,1u,255u,256u,511u,512u,513u,1024u,2048u,4096u,
                         8192u,16384u,32768u,65535u,65536u,65537u,131072u,131073u,0xffffffffu}) {
            const bool ok=kind==1?(n>=256&&n<=65536&&(n&(n-1))==0):
                medium!=2&&(kind==2?(n==65536||n==131072):(n==512||n==8192));
            if(!ok) {
                auto b=fixture();put(b,8,medium);put(b,12,kind);put(b,24,n);
                reject(b,d::Status::InvalidShape,true);continue;
            }
            auto b=fixture(kind,n,medium);good(b,kind,n,medium,127);
            for(size_t end:{size_t(0),size_t(187),size_t(188),size_t(189),size_t(188+n/2),
                            b.size()-5,b.size()-4,b.size()-1}) {
                Memory m(b,end);run(m,d::Status::Truncated);
            }
            auto extra=b;extra.push_back(0);reject(extra,d::Status::TrailingData);
        }
}
static void mutations() {
    auto b=fixture();
    for(size_t offset=0;offset<4;++offset) {
        auto bad=b;bad[offset]^=0x80;reject(bad,d::Status::BadMagic,true);
    }
    for(uint32_t v:{0u,2u,0x100u,0xffffffffu}) {
        auto bad=b;put(bad,4,v);reject(bad,d::Status::UnsupportedVersion,true);
    }
    for(size_t offset:{size_t(8),size_t(12)}) for(uint32_t v:{0u,4u,0xffffffffu}) {
        auto bad=b;put(bad,offset,v);reject(bad,d::Status::InvalidShape,true);
    }
    {auto bad=b;put(bad,8,3);reject(bad,d::Status::InvalidShape,true);}
    {auto bad=b;put(bad,12,4);reject(bad,d::Status::InvalidShape,true);}
    for(uint32_t v:{0u,32u*1024u*1024u+1,0xffffffffu}) {
        auto bad=b;put(bad,20,v);reject(bad,d::Status::InvalidMetadata,true);
    }
    for(size_t offset:{size_t(28),size_t(36),size_t(44)}) {
        auto bad=b;put(bad,offset,0,8);reject(bad,d::Status::InvalidMetadata,true);
    }
    for(size_t offset:{size_t(52),size_t(56)}) for(uint32_t n:{0u,65u,0xffffffffu}) {
        auto bad=b;put(bad,offset,n);reject(bad,d::Status::InvalidMetadata,true);
    }
    for(size_t offset:{size_t(60),size_t(124)}) {
        size_t length=offset==60?2:8;
        for(size_t at=0;at<64;++at) {
            auto bad=b;bad[offset+at]=at<length?0:0xff;
            reject(bad,d::Status::InvalidMetadata,true);
        }
        auto bad=b;std::fill_n(bad.begin()+offset,length,' ');
        reject(bad,d::Status::InvalidMetadata,true);
        bad=b;for(size_t i=0;i<length;++i)bad[offset+i]=uint8_t(" \t\r\n"[i%4]);
        reject(bad,d::Status::InvalidMetadata,true);
    }
    // All payload and CRC bytes, each individually corrupted.
    for(size_t offset=188;offset<b.size();++offset) {
        auto bad=b;bad[offset]^=0x80;reject(bad,d::Status::CrcMismatch);
    }
    // Correct CRC is not a signature: a structurally valid modified ROM CRC,
    // tag, or token still parses. The caller must independently verify origin.
    auto changed=b;put(changed,16,0);put(changed,20,32u*1024u*1024u);
    put(changed,28,0x0123456789abcdefULL,8);
    put(changed,36,0xfedcba9876543210ULL,8);
    put(changed,44,0xffffffffffffffffULL,8);
    put(changed,52,64);put(changed,56,64);
    std::fill_n(changed.begin()+60,64,'P');std::fill_n(changed.begin()+124,64,'L');
    Memory m(changed,changed.size());auto r=run(m,d::Status::Parsed);
    auto& c=*r.container;
    check(c.recordedIdentity.romCrc==0&&c.recordedIdentity.romBytes==32u*1024u*1024u&&
          c.recordedIdentity.profile==std::string(64,'P')&&c.recordedIdentity.layout==std::string(64,'L'),
          "metadata is recorded, not authenticated");
    check(c.recordedSession==0x0123456789abcdefULL&&c.recordedGeneration==0xfedcba9876543210ULL&&
          c.recordedOperation==0xffffffffffffffffULL,"64-bit little endian tokens");
    check(c.payload==pattern(512),"changed metadata does not change body");
    // Length field still legal but inconsistent with real payload.
    auto bad=b;put(bad,24,8192);reject(bad,d::Status::Truncated);
    bad=b;bad.push_back(0);reject(bad,d::Status::TrailingData);
    bad=b;bad.insert(bad.end(),b.begin(),b.end());reject(bad,d::Status::TrailingData);
}
struct Temp {
    std::filesystem::path dir;
    Temp(){char path[]="/tmp/b2s-container-read-XXXXXX";auto p=mkdtemp(path);check(p!=nullptr,"temp");dir=p;}
    ~Temp(){std::error_code ec;std::filesystem::remove_all(dir,ec);}
};
struct WriterSource : w::ReadOnlySource {
    Bytes bytes;
    explicit WriterSource(size_t n):bytes(pattern(n)){}
    bool current(const w::Attempt&)override{return true;}
    std::ptrdiff_t readAt(uint32_t off,uint8_t* p,size_t n)override{
        if(off>=bytes.size()) return 0;
        n=std::min(n,bytes.size()-off);std::copy_n(bytes.data()+off,n,p);return std::ptrdiff_t(n);
    }
};
struct FileSource : d::Source {
    std::FILE* f;
    explicit FileSource(const std::filesystem::path& p):f(std::fopen(p.c_str(),"rb")){check(f!=nullptr,"read-only open");}
    ~FileSource(){if(f)std::fclose(f);}
    std::ptrdiff_t read(uint8_t* p,size_t n)override {
        auto got=std::fread(p,1,n,f);
        return std::ferror(f)?-1:std::ptrdiff_t(got);
    }
    bool close(){auto p=f;f=nullptr;return std::fclose(p)==0;}
};
static Bytes readFile(const std::filesystem::path& path) {
    std::ifstream f(path,std::ios::binary);check(bool(f),"read test fixture");
    return Bytes(std::istreambuf_iterator<char>(f),{});
}
static void writerAndFiles() {
    Temp tmp;
    unsigned i=0;
    // Every accepted writer shape, including both media for each SRAM size.
    for(uint32_t medium:{1u,2u}) for(uint32_t kind:{1u,2u,3u})
        for(uint32_t n:{256u,512u,1024u,2048u,4096u,8192u,16384u,32768u,65536u,131072u}) {
            bool ok=kind==1?n<=65536:medium==1&&(kind==2?n>=65536:(n==512||n==8192));
            if(!ok)continue;
            auto path=tmp.dir/("V"+std::to_string(1000000+i++)+".BAK");
            w::Attempt a{{0x10abcdef,8u*1024u*1024u,static_cast<w::Medium>(medium),
                         static_cast<w::Payload>(kind),n,"P1","linear-1"},7,9,11,true,false};
            WriterSource src(n);w::PosixFiles fs;auto cap=w::capture(fs,src,a,path.string());
            check(cap.status==w::Status::Verified&&cap.receipt.valid(),"actual writer accepted");
            const auto bytes=readFile(path);const auto stamp=std::filesystem::last_write_time(path);
            check(bytes==fixture(kind,n,medium),"writer byte-exact parity with independent fixture");
            FileSource f(path);++cases;auto r=d::decode(f);check(f.close(),"read-only close");
            check(r.status==d::Status::Parsed&&r.container&&r.container->payload==src.bytes&&
                  r.container->payloadCrc==cap.receipt.crc(),"actual writer decoded");
            check(readFile(path)==bytes&&std::filesystem::last_write_time(path)==stamp,"file unmodified");
        }
    check(i==22,"all writer shapes");
    auto broken=tmp.dir/"BROKEN.BAK";auto bytes=fixture();bytes.pop_back();
    {std::ofstream f(broken,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());f.close();check(bool(f),"synthetic truncated file");}
    const auto stamp=std::filesystem::last_write_time(broken);
    FileSource f(broken);++cases;auto r=d::decode(f);
    check(f.close()&&r.status==d::Status::Truncated&&!r.container,"real truncated file rejected");
    check(readFile(broken)==bytes&&std::filesystem::last_write_time(broken)==stamp,"broken file unmodified");
    check(size_t(std::distance(std::filesystem::directory_iterator(tmp.dir),std::filesystem::directory_iterator()))==23,"no extra files");
}
int main() {
    check(independentCrc(Bytes{'1','2','3','4','5','6','7','8','9'})==0xcbf43926u,"known CRC32");
    cutsAndTransport();
    shapes();
    mutations();
    writerAndFiles();
    std::cout<<"PASS #221: "<<cases<<" cases, "<<checks<<" assertions; 704 cutpoints; 1410 I/O/overreport faults; 22 writer shapes\n";
}
