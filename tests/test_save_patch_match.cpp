// SPDX-License-Identifier: GPL-3.0-or-later
// #223 standalone HOST, completely synthetic bytes. From repository root:
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp tests/test_save_patch_match.cpp -o /tmp/b2s-patch-match && /tmp/b2s-patch-match
#include "save_patch_match.h"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <utility>

namespace m=b2se::save_patch_match;
using Bytes=std::vector<uint8_t>;
using m::Status;
using m::Kind;
constexpr auto Huge=std::numeric_limits<uint64_t>::max();
static size_t cases=0,checks=0;
static void check(bool ok,const char* why) {
    ++checks;if(!ok){std::cerr<<"FAIL case "<<cases<<", check "<<checks<<": "<<why<<'\n';std::exit(1);}
}
static Bytes pattern(size_t n) {
    Bytes b(n);for(size_t i=0;i<n;++i)b[i]=uint8_t((i*19)^(i>>8)^(i>>16)^0x31);
    return b;
}
// Independent CRC32 reference (no project table/function).
static uint32_t crc(const Bytes& b) {
    uint32_t c=0xffffffffu;
    for(auto x:b){c^=x;for(unsigned j=0;j<8;++j)c=(c>>1)^((c&1)?0xedb88320u:0);}
    return c^0xffffffffu;
}
struct Memory:m::Source {
    const Bytes& bytes;
    size_t limit,fragment,pos=0,calls=0;
    size_t faultAt=std::numeric_limits<size_t>::max();
    bool overreport=false;
    Memory(const Bytes& b,size_t n,size_t f=1024):bytes(b),limit(n),fragment(f){check(n<=b.size(),"fixture length");}
    std::ptrdiff_t read(uint8_t* p,size_t n)override{
        ++calls;check(n>0&&n<=1024,"bounded read request");
        if(pos==faultAt)return overreport?std::ptrdiff_t(n+1):-1;
        size_t got=std::min({n,fragment,limit-pos});
        if(pos<faultAt)got=std::min(got,faultAt-pos);
        if(got)std::copy_n(bytes.data()+pos,got,p);
        pos+=got;return std::ptrdiff_t(got);
    }
};
static m::Site site(const Bytes& b,uint32_t id,uint32_t region,Kind kind,size_t off,size_t n,unsigned alignment) {
    Bytes old(b.begin()+off,b.begin()+off+n),replacement=old;
    replacement.back()^=0x80;
    return {id,region,kind,off,alignment,std::move(old),std::move(replacement)};
}
struct Fixture {
    Bytes bytes;
    m::Evidence e;
    m::Recipe r;
    explicit Fixture(size_t n=256):bytes(pattern(n)),
        e{{"synthetic-v1",n,crc(bytes)},m::SourceState::Original,true},
        r{"test-recipe","synthetic-transform-1",e.identity,true,
          {{2,Kind::Data,n/2,n-n/2},{1,Kind::Code,0,n/2}}, // deliberately unsorted
          {site(bytes,3,2,Kind::Data,n-1,1,1),site(bytes,1,1,Kind::Code,0,2,2),
           site(bytes,2,1,Kind::Code,2,2,2),site(bytes,4,2,Kind::Data,n/2,2,1)}} {}
};
static Status run(Memory& src,const m::Evidence& e,const std::vector<m::Recipe>& rs,const std::string& transform,Status expected,bool noRead=false) {
    ++cases;
    auto s=m::validate(src,e,rs,transform);
    check(s==expected,"status");
    check(src.pos<=src.limit,"source bounded");
    if(noRead)check(!src.calls,"invalid descriptor/evidence rejected before reading");
    if(s==Status::Matched)check(src.pos==src.limit&&src.pos==e.identity.bytes,"complete source matched");
    return s;
}
static void expect(const Fixture& f,Status expected,bool noRead=false,size_t fragment=1024) {
    Memory m(f.bytes,f.bytes.size(),fragment);
    run(m,f.e,{f.r},f.r.transform,expected,noRead);
}
static void sourceAndIdentity() {
    Fixture f;auto before=f.bytes;
    for(size_t frag:{size_t(1),size_t(3),size_t(7),size_t(64),size_t(1024)})
        expect(f,Status::Matched,false,frag);
    check(f.bytes==before&&f.r.sites[0].id==3&&f.r.regions[0].id==2,"immutable input/descriptor ordering");
    for(size_t end=0;end<f.bytes.size();++end) {
        Memory m(f.bytes,end,7);run(m,f.e,{f.r},f.r.transform,Status::Truncated);
    }
    for(size_t at=0;at<=f.bytes.size();++at)for(bool over:{false,true}){
        Memory m(f.bytes,f.bytes.size(),7);m.faultAt=at;m.overreport=over;
        run(m,f.e,{f.r},f.r.transform,Status::ReadError);
    }
    {auto bad=f;bad.bytes.push_back(0);expect(bad,Status::TrailingData);}
    {auto bad=f;bad.bytes[100]^=0x80;expect(bad,Status::CrcMismatch);}
    for(const auto& s:f.r.sites) for(size_t j=0;j<s.before.size();++j) {
        auto bad=f;bad.bytes[s.offset+j]^=1;expect(bad,Status::OriginalMismatch);
        // Even updated matching source CRC cannot substitute for before bytes.
        bad.e.identity.crc=crc(bad.bytes);bad.r.identity=bad.e.identity;
        expect(bad,Status::OriginalMismatch);
    }
    {auto bad=f;for(const auto& s:bad.r.sites)std::copy(s.after.begin(),s.after.end(),bad.bytes.begin()+s.offset);
     // Exact original requirements reject a second application even if the
     // caller changes the CRC and falsely calls the source Original.
     bad.e.identity.crc=crc(bad.bytes);bad.r.identity=bad.e.identity;expect(bad,Status::OriginalMismatch);}
    for(auto state:{m::SourceState::Unknown,m::SourceState::AlreadyPatched,static_cast<m::SourceState>(9)}){
        auto bad=f;bad.e.state=state;expect(bad,Status::UnverifiedSource,true);
    }
    {auto bad=f;bad.e.independentlyVerified=false;expect(bad,Status::UnverifiedSource,true);}
    for(uint64_t n:{uint64_t(0),uint64_t(b2se::MaxRom)+1,Huge}){
        auto bad=f;bad.e.identity.bytes=n;bad.r.identity=bad.e.identity;expect(bad,Status::InvalidIdentity,true);
    }
    for(std::string version:{std::string(),std::string(" \t"),std::string("v\0x",3)}){
        auto bad=f;bad.e.identity.version=version;bad.r.identity=bad.e.identity;expect(bad,Status::InvalidIdentity,true);
    }
    for(uint64_t n:{uint64_t(255),uint64_t(257)}) {
        auto bad=f;bad.e.identity.bytes=n;bad.r.identity=bad.e.identity;
        // Explicit geometry no longer reaches beyond the claimed end.
        if(n==255){bad.r.regions[0].length--;bad.r.sites.erase(bad.r.sites.begin());}
        // Claim shorter: a real trailing byte; claim longer: early EOF.
        expect(bad,n==255?Status::TrailingData:Status::Truncated);
    }
    {auto bad=f;bad.r.identity.crc^=1;expect(bad,Status::UnknownRecipe,true);}
    {auto bad=f;bad.r.identity.version="other";expect(bad,Status::UnknownRecipe,true);}
    {auto bad=f;bad.r.independentlyVerified=false;expect(bad,Status::UnverifiedRecipe,true);}
    {auto bad=f;bad.r.id=" ";expect(bad,Status::UnverifiedRecipe,true);}
    {Memory m(f.bytes,f.bytes.size());run(m,f.e,{},f.r.transform,Status::UnknownRecipe,true);}
    {Memory m(f.bytes,f.bytes.size());run(m,f.e,{f.r},"other-transform",Status::UnknownRecipe,true);}
    {Memory m(f.bytes,f.bytes.size());run(m,f.e,{f.r}," ",Status::UnknownRecipe,true);}
    {auto other=f.r;other.independentlyVerified=false;
     Memory m(f.bytes,f.bytes.size());run(m,f.e,{f.r,other},f.r.transform,Status::AmbiguousRecipe,true);}
    {Memory m(f.bytes,f.bytes.size());run(m,f.e,{f.r,f.r},f.r.transform,Status::AmbiguousRecipe,true);}
    {auto other=f.r;other.transform="different";Memory m(f.bytes,f.bytes.size());
     run(m,f.e,{other,f.r},f.r.transform,Status::Matched);}
}
static void descriptors() {
    Fixture f;
    auto region=[&](auto change,Status expected){auto bad=f;change(bad.r.regions);expect(bad,expected,true);};
    region([](auto& r){r.clear();},Status::InvalidRegion);
    region([](auto& r){r[0].id=0;},Status::InvalidRegion);
    region([](auto& r){r[0].id=r[1].id;},Status::InvalidRegion);
    region([](auto& r){r[0].kind=Kind::Unknown;},Status::InvalidRegion);
    region([](auto& r){r[0].length=0;},Status::InvalidRegion);
    region([](auto& r){r[0].offset=Huge;},Status::InvalidRegion);
    region([](auto& r){r[0].length=Huge;},Status::InvalidRegion);
    region([](auto& r){r[0].length++;},Status::InvalidRegion);
    region([](auto& r){r[0].offset--;},Status::OverlappingRegions);
    region([](auto& r){r[0].offset=r[1].offset;},Status::OverlappingRegions);
    auto sites=[&](auto change,Status expected){auto bad=f;change(bad.r.sites);expect(bad,expected,true);};
    sites([](auto& s){s.clear();},Status::InvalidSite);
    sites([](auto& s){s[0].id=0;},Status::InvalidSite);
    sites([](auto& s){s[0].id=s[1].id;},Status::InvalidSite);
    sites([](auto& s){s[0].kind=Kind::Unknown;},Status::InvalidSite);
    sites([](auto& s){s[0].kind=Kind::Code;},Status::InvalidSite);
    sites([](auto& s){s[0].region=999;},Status::InvalidSite);
    sites([](auto& s){s[0].region=1;},Status::InvalidSite);
    sites([](auto& s){s[0].before.clear();s[0].after.clear();},Status::InvalidSite);
    sites([](auto& s){s[0].after.push_back(0);},Status::InvalidSite);
    sites([](auto& s){s[0].after=s[0].before;},Status::InvalidSite);
    sites([](auto& s){s[0].offset=256;},Status::InvalidSite);
    sites([](auto& s){s[0].offset=Huge;},Status::InvalidSite);
    sites([](auto& s){s[0].offset=0xffffffffu;},Status::InvalidSite);
    sites([](auto& s){s[0].before.push_back(0);s[0].after.push_back(0);},Status::InvalidSite);
    sites([](auto& s){s[0].alignment=0;},Status::InvalidSite);
    sites([](auto& s){s[0].alignment=3;},Status::InvalidSite);
    sites([](auto& s){s[1].alignment=1;},Status::InvalidSite);
    sites([](auto& s){s[1].alignment=4;},Status::InvalidSite);
    sites([](auto& s){s[1].offset=1;},Status::InvalidSite);
    sites([](auto& s){s[2].offset=0;},Status::OverlappingSites);
    sites([](auto& s){s[3].offset=255;},Status::InvalidSite);
    sites([](auto& s){s[3].offset=254;},Status::OverlappingSites);
    sites([](auto& s){s.push_back(s[0]);s.back().id=100;},Status::OverlappingSites);

    // Independent matrix (#144 half-open boundaries): two data regions
    // split at offset 128, with exact before bytes and no transfer descriptor.
    for(uint32_t regionId:{1u,2u}) for(size_t offset=124;offset<=132;++offset)
        for(size_t n=1;n<=8;++n) for(unsigned alignment:{1u,2u,4u}) {
            auto x=f;x.r.regions[1].kind=Kind::Data;
            x.r.sites={site(x.bytes,1,regionId,Kind::Data,offset,n,alignment)};
            bool in=regionId==1?(offset+n<=128):(offset>=128);
            bool ok=in&&offset%alignment==0&&n%alignment==0;
            expect(x,ok?Status::Matched:Status::InvalidSite,!ok,7);
        }
    // Distinct/adjacent vs overlapping intervals, in reverse input order.
    for(size_t a=8;a<=12;++a)for(size_t al=1;al<=4;++al)
        for(size_t b=8;b<=16;++b)for(size_t bl=1;bl<=4;++bl){
            auto x=f;x.r.regions[1].kind=Kind::Data;
            x.r.sites={site(x.bytes,2,1,Kind::Data,b,bl,1),site(x.bytes,1,1,Kind::Data,a,al,1)};
            bool overlap=a<b+bl&&b<a+al;
            expect(x,overlap?Status::OverlappingSites:Status::Matched,overlap,17);
        }
}
// Byte/region portion of the artificial #144/#190 card. Transfer
// semantics/range descriptors are intentionally outside this matcher.
static void contractFixture() {
    Fixture f;
    for(size_t i=0;i<f.bytes.size();++i)f.bytes[i]=uint8_t(37*i+11);
    f.e.identity={"artificial-source-v1",256,crc(f.bytes)};
    f.r={"artificial-recipe@1","transform-v3",f.e.identity,true,
        {{1,Kind::Code,0,16},{2,Kind::Code,24,24},{3,Kind::Code,64,64},
         {4,Kind::Data,160,64},{5,Kind::Data,224,32}},
        {{1,2,Kind::Code,32,2,{0xab,0xd0,0xf5,0x1a},{'J','U','M','P'}},
         {2,2,Kind::Code,40,4,{0xd3,0xf8,0x1d,0x42},{'C','O','D','E'}},
         {3,4,Kind::Data,168,1,{0x53,0x78,0x9d,0xc2,0xe7},{'h','e','l','l','o'}}}};
    expect(f,Status::Matched,false,7);
    auto bad=f;bad.bytes[172]^=1;expect(bad,Status::OriginalMismatch);
    bad=f;bad.bytes[173]^=1;expect(bad,Status::CrcMismatch);
}
static void streaming() {
    Fixture f(4099);
    f.r.regions={{1,Kind::Code,0,1400},{2,Kind::Data,1400,f.bytes.size()-1400}};
    f.r.sites={site(f.bytes,4,2,Kind::Data,2047,1033,1),
               site(f.bytes,2,1,Kind::Code,1022,6,2),
               site(f.bytes,3,2,Kind::Data,1400,3,1),
               site(f.bytes,1,1,Kind::Code,1398,2,2),
               site(f.bytes,5,2,Kind::Data,4098,1,1)};
    for(size_t frag:{size_t(1),size_t(7),size_t(1023),size_t(1024)}){
        expect(f,Status::Matched,false,frag);
        for(size_t off:{size_t(1022),size_t(1024),size_t(1027),size_t(2047),size_t(2048),size_t(3079),size_t(4098)}){
            auto bad=f;bad.bytes[off]^=1;expect(bad,Status::OriginalMismatch,false,frag);
        }
    }
    // Max supported length, byte-exact full pass against a synthetic
    // pattern. Test allocates image; validator only uses fixed buffer.
    Fixture large(b2se::MaxRom);
    expect(large,Status::Matched);
    large.bytes[large.bytes.size()-2]^=1;expect(large,Status::CrcMismatch);
}
int main(){
    check(crc(Bytes{'1','2','3','4','5','6','7','8','9'})==0xcbf43926u,"known CRC32");
    sourceAndIdentity();descriptors();contractFixture();streaming();
    std::cout<<"PASS #223: "<<cases<<" cases, "<<checks<<" assertions; 256 truncations, 514 read faults, 32 MiB full pass\n";
}
