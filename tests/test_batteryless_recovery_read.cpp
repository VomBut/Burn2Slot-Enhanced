// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_batteryless_recovery_read.cpp -o /tmp/b2s-recover && /tmp/b2s-recover
#include "batteryless_recovery_read.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <vector>
using namespace b2se::batteryless_recovery_read;
using Bytes=std::vector<uint8_t>;
using Pair=std::array<Bytes,2>;
static constexpr uint32_t MaxGen=0xffffffffu;
static unsigned checks=0;
#define CHECK(x) do { ++checks; if(!(x)) { std::cerr<<"FAIL line "<<__LINE__<<": "<<#x<<'\n'; std::exit(1); } } while(false)
static Context ctx(uint32_t length=32) {
    Context c;
    c.version=1;c.payloadBytes=length;c.identityConfirmed=true;
    const char id[]="synthetic-game-A";
    for(std::size_t i=0;i<16;++i)c.identity[i]=uint8_t(id[i]);
    return c;
}
// Independent table-based CRC oracle, not a call to selector internals.
static uint32_t oracleCrc(const uint8_t* p,std::size_t n) {
    static const auto table=[] {
        std::array<uint32_t,256> t{};
        for(unsigned i=0;i<256;++i) {
            uint32_t x=i;
            for(unsigned j=0;j<8;++j)x=(x%2?0xedb88320u:0u)^(x/2);
            t[i]=x;
        }
        return t;
    }();
    uint32_t crc=MaxGen;
    for(std::size_t i=0;i<n;++i)crc=table[(crc^p[i])%256]^(crc/256);
    return ~crc;
}
static void put32(Bytes& b,std::size_t offset,uint32_t n) {
    for(unsigned i=0;i<4;++i){b[offset+i]=uint8_t(n%256);n/=256;}
}
static Bytes payload(const Context& c,uint8_t seed) {
    Bytes b(c.payloadBytes);
    for(std::size_t i=0;i<b.size();++i)b[i]=uint8_t(i*17+seed);
    return b;
}
static Bytes erased(const Context& c) {return Bytes(40+c.payloadBytes,0xff);}
static void reseal(Bytes& b) {
    const auto body=b.size()-8;
    put32(b,body,oracleCrc(b.data(),body));
}
static Bytes encoded(const Context& c,uint32_t gen,const Bytes& data) {
    Bytes b(40+c.payloadBytes,0);
    b[0]='S';b[1]='I';b[2]='M';b[3]='1';put32(b,4,c.version);
    std::copy(c.identity.begin(),c.identity.end(),b.begin()+8);
    put32(b,24,gen);put32(b,28,c.payloadBytes);
    std::copy(data.begin(),data.end(),b.begin()+32);reseal(b);
    const uint8_t m[]={0x5a,0xa5,0x3c,0xc3};
    std::copy(std::begin(m),std::end(m),b.end()-4);
    return b;
}
static SlotView view(const Bytes& b){return {b.data(),b.size(),true};}
static Result choose(const Context& c,const Pair& p) {
    return select(c,std::array<SlotView,2>{view(p[0]),view(p[1])});
}
static void refused(Result r,Status s) {
    CHECK(r.status==s);CHECK(r.index==Index::None);CHECK(r.generation==0);
    CHECK(r.payloadOffset==0);CHECK(r.payloadBytes==0);
}
static void selected(const Context& c,const Pair& p,unsigned index,uint32_t generation,const Bytes& data) {
    const auto r=choose(c,p);
    CHECK(r.status==Status::Selected);
    CHECK(r.index==(index==0?Index::First:Index::Second));CHECK(r.generation==generation);
    CHECK(r.payloadOffset==32);CHECK(r.payloadBytes==data.size());
    CHECK(r.slots[index].status==SlotStatus::Valid);
    CHECK(r.slots[index].generation==generation);
    CHECK(std::equal(data.begin(),data.end(),p[index].begin()+r.payloadOffset));
}
static void interruptions() {
    unsigned snapshots=0;
    for(uint32_t len:{32u,512u})for(unsigned active:{0u,1u})
    for(uint32_t generation:{7u,MaxGen})for(bool stale:{false,true}) {
        const auto c=ctx(len);
        const auto old=payload(c,1),older=payload(c,2),fresh=payload(c,3);
        const uint32_t successor=generation==MaxGen?0:generation+1;
        const auto current=encoded(c,generation,old),intended=encoded(c,successor,fresh);
        Pair p;
        p[active]=current;p[1-active]=stale?encoded(c,generation-1,older):erased(c);
        auto sample=[&] {
            ++snapshots;CHECK(p[active]==current);
            if(p[1-active]==intended)selected(c,p,1-active,successor,fresh);
            else selected(c,p,active,generation,old);
        };
        sample();
        // Synthetic persistence snapshots only. No hardware, no writer.
        auto& target=p[1-active];
        for(auto& byte:target){byte=0xff;sample();}
        for(std::size_t i=0;i<target.size()-4;++i){target[i]&=intended[i];sample();}
        sample(); // fully observed body with erased marker, still old
        for(std::size_t i=target.size()-4;i<target.size();++i){target[i]&=intended[i];sample();}
        sample();CHECK(target==intended);
    }
    CHECK(snapshots==10032);
    std::cout<<"Interruption snapshots: "<<snapshots<<'\n';
}
static void tornMarker() {
    const auto c=ctx();const auto old=payload(c,1),fresh=payload(c,2);
    Pair p{encoded(c,5,old),encoded(c,6,fresh)};
    const auto markerOffset=p[1].size()-4;
    constexpr uint32_t marker=0xc33ca55au,zeroBits=~marker;
    unsigned states=0;
    for(uint32_t subset=zeroBits;subset;subset=(subset-1)&zeroBits) {
        put32(p[1],markerOffset,marker|subset);
        selected(c,p,0,5,old);
        CHECK(choose(c,p).slots[1].status==SlotStatus::CommitMismatch);
        ++states;
    }
    CHECK(states==65535);
    put32(p[1],markerOffset,marker);selected(c,p,1,6,fresh);
    // A verified body alone is not a commit; any additional changed marker
    // bit (including a required one erased or a forbidden zero) must fail.
    for(unsigned i=0;i<32;++i) {
        put32(p[1],markerOffset,marker^(uint32_t(1)<<i));selected(c,p,0,5,old);
    }
    std::cout<<"Incomplete marker states: "<<states<<'\n';
}
static void generations() {
    auto c=ctx();const auto a=payload(c,4),b=payload(c,5);
    constexpr uint32_t values[]={0,1,2,7,8,0x7fffffffu,0x80000000u,MaxGen-1,MaxGen};
    for(uint32_t x:values)for(uint32_t y:values){
        Pair p{encoded(c,x,a),encoded(c,y,b)};
        if(x==MaxGen && y==0)selected(c,p,1,y,b);
        else if(y==MaxGen && x==0)selected(c,p,0,x,a);
        else if(uint64_t(x)+1==y)selected(c,p,1,y,b);
        else if(uint64_t(y)+1==x)selected(c,p,0,x,a);
        else refused(choose(c,p),Status::Ambiguous);
    }
    Pair equal{encoded(c,8,a),encoded(c,8,a)};refused(choose(c,equal),Status::Ambiguous);
}
static void corruptionAndIdentity() {
    auto c=ctx();const auto a=payload(c,6),b=payload(c,7);
    const auto old=encoded(c,10,a),newest=encoded(c,11,b);
    for(std::size_t pos=0;pos<newest.size();++pos)for(unsigned bit=0;bit<8;++bit) {
        Pair p{old,newest};p[1][pos]^=uint8_t(1u<<bit);
        selected(c,p,0,10,a);CHECK(choose(c,p).slots[1].status!=SlotStatus::Valid);
        p[0][pos]^=uint8_t(1u<<bit);refused(choose(c,p),Status::RecoveryRequired);
    }
    // Wrong but correctly CRC-resealed header/identity is still refused.
    for(std::size_t pos:{0u,4u,8u,28u}) {
        Pair p{old,newest};p[1][pos]^=1;reseal(p[1]);
        const auto expected=pos==0?SlotStatus::MagicMismatch:pos==4?SlotStatus::VersionMismatch:
            pos==8?SlotStatus::IdentityMismatch:SlotStatus::LengthMismatch;
        CHECK(choose(c,p).slots[1].status==expected);selected(c,p,0,10,a);
    }
    Pair p{old,newest};p[1].pop_back();CHECK(choose(c,p).slots[1].status==SlotStatus::WrongSize);
    selected(c,p,0,10,a);
    p[1]=newest;p[1].push_back(0xff);selected(c,p,0,10,a);
    p={old,newest};p[1][32]^=1;CHECK(choose(c,p).slots[1].status==SlotStatus::CrcMismatch);
    auto other=c;other.identity[15]^=1;
    p={old,newest};refused(choose(other,p),Status::RecoveryRequired);
    other=c;other.version=2;refused(choose(other,p),Status::RecoveryRequired);
    // Same game but different expected length is not an import.
    other=c;other.payloadBytes++;refused(choose(other,p),Status::RecoveryRequired);
}
static void inputsAndFirstBoot() {
    const auto c=ctx();const auto data=payload(c,9),raw=encoded(c,0,data);
    Pair p{erased(c),erased(c)};refused(choose(c,p),Status::Blank);
    for(std::size_t i=0;i<raw.size()-1;++i) {
        p[0][i]&=raw[i];
        if(p[0]==erased(c))refused(choose(c,p),Status::Blank);
        else refused(choose(c,p),Status::RecoveryRequired);
    }
    p[0].back()=raw.back();selected(c,p,0,0,data);
    std::swap(p[0],p[1]);selected(c,p,1,0,data);
    const std::array<SlotView,2> good{view(p[0]),view(p[1])};
    for(std::size_t n:{0u,1u,3u})refused(select(c,good.data(),n),Status::InvalidInput);
    refused(select(c,nullptr,2),Status::InvalidInput);
    auto views=good;views[0].acquired=false;
    refused(select(c,views),Status::Unavailable);
    CHECK(select(c,views).slots[0].status==SlotStatus::Unavailable);
    views=good;views[1].data=nullptr;refused(select(c,views),Status::Unavailable);
    auto bad=c;bad.identityConfirmed=false;refused(select(bad,good),Status::InvalidContext);
    bad=c;bad.version=0;refused(select(bad,good),Status::InvalidContext);
    for(uint32_t n:{0u,MaxPayload+1,MaxGen}) {
        bad=c;bad.payloadBytes=n;refused(select(bad,good),Status::InvalidContext);
    }
    // Nonnull observed short view is wrong-size, not blank. A caller must
    // flag underlying transport errors as unavailable rather than acquired.
    views=good;views[0].size=0;
    CHECK(select(c,views).slots[0].status==SlotStatus::WrongSize);
    CHECK(select(c,views).index==Index::Second);
    views=good;views[0].size=std::numeric_limits<std::size_t>::max();
    CHECK(select(c,views).slots[0].status==SlotStatus::WrongSize);
    CHECK(select(c,views).index==Index::Second);
}
static void sizesAndCrc() {
    const uint8_t known[]={'1','2','3','4','5','6','7','8','9'};
    CHECK(oracleCrc(known,9)==0xcbf43926u);
    CHECK(detail::crc32(known,9)==0xcbf43926u);
    // Exact synthetic #111 Python/zlib fixture: length 32, generation 11,
    // seed 7. Compare the entire envelope, not just our two CRC implementations.
    constexpr char golden[] =
        "53494d310100000073796e7468657469632d67616d652d410b00000020000000"
        "0718293a4b5c6d7e8fa0b1c2d3e4f5061728394a5b6c7d8e9fb0c1d2e3f40516"
        "6dc9c9925aa53cc3";
    auto unhex=[](char x)->unsigned {return x>='a'?unsigned(x-'a'+10):unsigned(x-'0');};
    Bytes fixture;
    for(std::size_t i=0;i<sizeof(golden)-1;i+=2)
        fixture.push_back(uint8_t(unhex(golden[i])*16+unhex(golden[i+1])));
    const auto goldenCtx=ctx();
    const auto goldenData=payload(goldenCtx,7);
    CHECK(fixture==encoded(goldenCtx,11,goldenData));
    selected(goldenCtx,Pair{fixture,erased(goldenCtx)},0,11,goldenData);
    for(uint32_t len:{1u,32u,512u,8192u,32768u,65536u}) {
        const auto c=ctx(len);const Bytes data(len,0xff);
        Pair p{encoded(c,9,data),erased(c)};const auto original=p;
        selected(c,p,0,9,data);CHECK(p==original); // read-only
        for(std::size_t i:{std::size_t(0),std::size_t(len/2),std::size_t(len-1)}) {
            p=original;p[0][32+i]^=1;refused(choose(c,p),Status::RecoveryRequired);
        }
    }
}
int main() {
    interruptions();tornMarker();generations();corruptionAndIdentity();inputsAndFirstBoot();sizesAndCrc();
    std::cout<<"batteryless_recovery_read: 6 groups, "<<checks<<" checks PASS\n";
}
