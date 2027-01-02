// SPDX-License-Identifier: GPL-3.0-or-later
// #252 standalone HOST; artificial bytes only, no ROM/SAVE files.
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp tests/test_prepared_image_compare.cpp -o /tmp/b2s-prepared-compare && /tmp/b2s-prepared-compare
#include "prepared_image_compare.h"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <utility>

namespace m=b2se::prepared_image_compare;
using m::Status;using Bytes=std::vector<uint8_t>;
static size_t cases=0,checks=0;
constexpr uint64_t Never=std::numeric_limits<uint64_t>::max();
static void check(bool ok,const char* why) {
    ++checks;if(!ok){std::cerr<<"FAIL case "<<cases<<", check "<<checks<<": "<<why<<'\n';std::exit(1);}
}
// Independent bitwise CRC32 reference.
static uint32_t crc(const Bytes& b) {
    uint32_t c=0xffffffffu;
    for(auto x:b){c^=x;for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);}
    return c^0xffffffffu;
}
static uint8_t pattern(uint64_t i) {
    return uint8_t(i*37u^(i>>8)^(i>>16)^((i>>24)*71u)^0x73u);
}
static Bytes bytes(size_t n) {
    Bytes a(n);for(size_t i=0;i<n;++i)a[i]=pattern(i);return a;
}
struct Memory:m::Source {
    const Bytes& data;
    uint64_t pos=0,limit,fragment,calls=0,maxRequest=0,fault=Never,eofReads=0;
    bool overreport=false;
    explicit Memory(const Bytes& d,size_t frag=1024):data(d),limit(d.size()),fragment(frag){}
    std::ptrdiff_t read(uint8_t* out,size_t n) override {
        ++calls;maxRequest=std::max<uint64_t>(maxRequest,n);
        check(n&&n<=m::ReadChunk,"bounded read");
        if(pos==fault)return overreport?std::ptrdiff_t(n+1):-1;
        auto take=std::min<uint64_t>({n,fragment,limit-pos});
        if(pos<fault)take=std::min(take,fault-pos);
        check(pos+take<=data.size(),"fixture bounds");
        if(take)std::memcpy(out,data.data()+pos,size_t(take));
        if(!take && pos==limit)++eofReads;
        pos+=take;return std::ptrdiff_t(take);
    }
};
struct Fixture {
    Bytes a,b;
    m::Plan p;
    Fixture(size_t n,std::initializer_list<std::pair<size_t,size_t>> spans):a(bytes(n)),b(a) {
        p.independentlyReviewed=true;
        for(auto [at,len]:spans) {
            check(at+len<=n,"fixture edit bounds");
            Bytes old(a.begin()+at,a.begin()+at+len),after=old;
            for(auto& x:after)x^=0xa7;
            p.edits.push_back({at,old,after});
            std::copy(after.begin(),after.end(),b.begin()+at); // independent full oracle
        }
        reseal();
    }
    void reseal() { p.original={a.size(),crc(a)};p.prepared={b.size(),crc(b)}; }
};
static m::Result run(m::Source& a,m::Source& b,const m::Plan& p,Status want,
                     uint64_t offset=Never,bool proof=true,m::Stop* stop=nullptr) {
    ++cases;auto r=m::compare(a,b,p,proof,stop);
    if(r.status!=want)std::cerr<<"expected "<<int(want)<<", got "<<int(r.status)<<" at "<<r.offset<<'\n';
    check(r.status==want,"status");
    check(r.compared<=r.offset&&r.compared<=p.original.bytes,"bounded diagnostic");
    if(offset!=Never)check(r.offset==offset,"exact offset");
    if(want==Status::VerifiedForReview)check(r.compared==p.original.bytes&&r.offset==p.original.bytes,"full comparison");
    return r;
}
static void expect(const Fixture& f,Status want,uint64_t offset=Never,size_t fragA=1024,size_t fragB=1024) {
    Memory a(f.a,fragA),b(f.b,fragB);run(a,b,f.p,want,offset);
    if(want==Status::VerifiedForReview) {
        check(a.pos==f.a.size()&&b.pos==f.b.size(),"both streams exhausted");
        check(a.maxRequest<=m::ReadChunk&&b.maxRequest<=m::ReadChunk,"request bounds");
    }
}
static void positivesAndPlan() {
    Fixture f(4099,{{0,1},{1023,4},{1027,1},{2045,1031},{4097,2}});
    for(size_t a:{1u,3u,17u,1024u})for(size_t b:{1u,7u,1000u,1024u})
        expect(f,Status::VerifiedForReview,f.a.size(),a,b);
    Fixture unchanged(2051,{});expect(unchanged,Status::VerifiedForReview,unchanged.a.size());
    Fixture one(1,{{0,1}});expect(one,Status::VerifiedForReview,1);
    auto invalid=[&](m::Plan p,Status want,bool proof=true){
        Memory a(f.a),b(f.b);run(a,b,p,want,0,proof);check(!a.calls&&!b.calls,"metadata rejected before I/O");
    };
    invalid(f.p,Status::Unproven,false);
    {auto p=f.p;p.independentlyReviewed=false;invalid(p,Status::Unproven);}
    {Memory a(f.a);run(a,a,f.p,Status::SameStream,0);check(!a.calls,"same stream rejected");}
    for(uint64_t n:{uint64_t(0),uint64_t(b2se::MaxRom)+1,Never}) {
        auto p=f.p;p.original.bytes=p.prepared.bytes=n;invalid(p,Status::InvalidSize);
    }
    {auto p=f.p;--p.prepared.bytes;invalid(p,Status::InvalidSize);}
    {auto p=f.p;++p.original.bytes;invalid(p,Status::InvalidSize);}
    {auto p=f.p;p.edits.front().before.clear();p.edits.front().after.clear();invalid(p,Status::InvalidEdit);}
    {auto p=f.p;p.edits.front().after.push_back(0);invalid(p,Status::InvalidEdit);}
    {auto p=f.p;p.edits.front().after=p.edits.front().before;invalid(p,Status::InvalidEdit);}
    for(uint64_t at:{uint64_t(f.a.size()),Never,Never-1}) {
        auto p=f.p;p.edits.back().offset=at;invalid(p,Status::InvalidEdit);
    }
    {auto p=f.p;++p.edits.back().offset;invalid(p,Status::InvalidEdit);}
    {auto p=f.p;--p.edits[2].offset;invalid(p,Status::InvalidOrderOrOverlap);}
    {auto p=f.p;std::swap(p.edits[0],p.edits[1]);invalid(p,Status::InvalidOrderOrOverlap);}
    {auto p=f.p;p.edits.insert(p.edits.begin()+1,p.edits.front());invalid(p,Status::InvalidOrderOrOverlap);}
    // Wrong expected checksum with otherwise exact observations.
    {auto a=f;a.p.original.crc^=1;expect(a,Status::OriginalCrcMismatch,a.a.size());}
    {auto a=f;a.p.prepared.crc^=1;expect(a,Status::PreparedCrcMismatch,a.a.size());}
    // Both streams changed identically outside edits: byte-equality alone is
    // not enough; the independent original CRC must still match.
    {auto a=f;a.a[5]^=1;a.b[5]^=1;expect(a,Status::OriginalCrcMismatch,a.a.size());}
    {auto a=f;a.a[5]^=1;a.b[5]^=1;a.p.original.crc=crc(a.a);expect(a,Status::PreparedCrcMismatch,a.a.size());}
}
static void everyByte() {
    Fixture f(1031,{{0,2},{511,3},{1023,5},{1030,1}});
    auto isEdit=[&](uint64_t at){
        for(const auto& e:f.p.edits) {
            if(at>=e.offset&&at-e.offset<e.before.size())return true;
        }
        return false;
    };
    // Reseal CRC for each changed stream: the byte-level comparison must fail
    // independently of checksums, including every byte of the odd final tail.
    for(size_t i=0;i<f.a.size();++i) {
        auto a=f;a.a[i]^=1;a.p.original.crc=crc(a.a);
        expect(a,isEdit(i)?Status::BeforeMismatch:Status::UnplannedDifference,i,17,31);
        auto b=f;b.b[i]^=1;b.p.prepared.crc=crc(b.b);
        expect(b,isEdit(i)?Status::AfterMismatch:Status::UnplannedDifference,i,31,17);
        if(isEdit(i)) {auto both=f;both.a[i]^=1;both.b[i]^=1;both.reseal();
            expect(both,Status::BeforeMismatch,i);}
    }
    // Sparse edit with unchanged individual bytes inside its modified span.
    Fixture sparse(1031,{{1022,5}});
    sparse.p.edits[0].after[2]=sparse.p.edits[0].before[2];sparse.b[1024]=sparse.a[1024];sparse.reseal();
    expect(sparse,Status::VerifiedForReview,sparse.a.size());
    sparse.b[1024]^=1;sparse.p.prepared.crc=crc(sparse.b);expect(sparse,Status::AfterMismatch,1024);
}
static void transport() {
    Fixture f(257,{{0,1},{63,5},{256,1}});
    for(size_t pos=0;pos<=f.a.size();++pos)for(bool original:{false,true}) {
        if(pos<f.a.size()) {
            Memory a(f.a,7),b(f.b,11);(original?a:b).limit=pos;
            run(a,b,f.p,original?Status::OriginalShort:Status::PreparedShort,pos);
        }
        for(bool over:{false,true}) {
            Memory a(f.a,7),b(f.b,11);auto& src=original?a:b;src.fault=pos;src.overreport=over;
            run(a,b,f.p,original?Status::OriginalReadError:Status::PreparedReadError,pos);
        }
    }
    for(bool original:{false,true}) {
        auto a=f.a,b=f.b;(original?a:b).push_back(0);
        Memory src(a,13),dst(b,19);run(src,dst,f.p,original?Status::OriginalTrailing:Status::PreparedTrailing,f.a.size());
    }
    // Cross-block failure/truncation must report exact boundary and prefix.
    Fixture big(2051,{{1023,5},{2049,2}});
    for(size_t pos:{1023u,1024u,1025u,2048u,2050u,2051u})for(bool original:{false,true}) {
        Memory a(big.a,113),b(big.b,271);(original?a:b).fault=pos;
        auto r=run(a,b,big.p,original?Status::OriginalReadError:Status::PreparedReadError,pos);
        check(r.compared==pos/m::ReadChunk*m::ReadChunk || pos==big.a.size(),"prefix only compared");
    }
}
struct CancelAt:m::Stop {
    uint64_t limit,calls=0;
    explicit CancelAt(uint64_t n):limit(n){}
    bool cancelled()override{return calls++>=limit;}
};
struct CancelAfterEofs:m::Stop {
    const Memory& a;const Memory& b;
    CancelAfterEofs(const Memory& src,const Memory& dst):a(src),b(dst){}
    bool cancelled()override{return a.eofReads>0&&b.eofReads>0;}
};
static void cancellation() {
    Fixture f(2051,{{1023,3},{2050,1}});
    Memory a(f.a,37),b(f.b,113);CancelAt count(Never);
    run(a,b,f.p,Status::VerifiedForReview,f.a.size(),true,&count);
    check(count.calls>2,"cancellation boundaries visited");
    for(uint64_t n=0;n<count.calls;++n) {
        Memory src(f.a,37),dst(f.b,113);CancelAt stop(n);
        run(src,dst,f.p,Status::Cancelled,Never,true,&stop);
        if(!n)check(!src.calls&&!dst.calls,"cancel before reading");
    }
    // Independent external event, not a callback count derived from the
    // comparator itself. Both explicit EOF probes have already returned zero.
    Memory src(f.a,37),dst(f.b,113);CancelAfterEofs late(src,dst);
    run(src,dst,f.p,Status::Cancelled,f.a.size(),true,&late);
    check(src.eofReads==1&&dst.eofReads==1,"late cancellation after both EOF probes");
}
static void large() {
    // Full 32 MiB synthetic oracle; caller-owned fixture memory is NOT core
    // memory. Two fixed 1024-byte buffers in compare; no allocation there.
    Fixture f(b2se::MaxRom,{{0,1},{1023,5},{1028,1},{65535,3},{b2se::MaxRom-1025,1025}});
    auto originalCrc=f.p.original.crc,preparedCrc=f.p.prepared.crc;
    auto oldPlan=f.p.edits;
    Memory a(f.a,1000),b(f.b,997);
    run(a,b,f.p,Status::VerifiedForReview,b2se::MaxRom);
    check(a.pos==b2se::MaxRom&&b.pos==b2se::MaxRom,"32 MiB both EOF");
    check(a.maxRequest==m::ReadChunk&&b.maxRequest==m::ReadChunk,"32 MiB bounded requests");
    check(crc(f.a)==originalCrc&&crc(f.b)==preparedCrc,"inputs unchanged");
    check(oldPlan.size()==f.p.edits.size(),"plan unchanged");
    for(size_t i=0;i<oldPlan.size();++i)check(oldPlan[i].offset==f.p.edits[i].offset&&oldPlan[i].before==f.p.edits[i].before&&oldPlan[i].after==f.p.edits[i].after,"exact plan unchanged");
    // Far-tail mutation fails the byte-exact comparison.
    // Avoid a second expensive independent CRC pass:
    // mismatch is detected before either CRC is consulted.
    f.b.back()^=1;expect(f,Status::AfterMismatch,b2se::MaxRom-1);
    std::cout<<"32 MiB control: source CRC "<<std::hex<<originalCrc<<", prepared CRC "<<preparedCrc<<std::dec
             <<", read bound "<<m::ReadChunk<<" bytes per stream\n";
}
int main(int argc,char**) {
    positivesAndPlan();everyByte();transport();cancellation();
    if(argc==1)large();
    std::cout<<"PASS: "<<cases<<" prepared image compare cases / "<<checks<<" checks\n";
}
