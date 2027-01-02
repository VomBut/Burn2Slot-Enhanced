// SPDX-License-Identifier: GPL-3.0-or-later
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_batteryless_layout_check.cpp -o /tmp/b2s-layout && /tmp/b2s-layout
#include "batteryless_layout_check.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>
using namespace b2se::batteryless_layout_check;
static unsigned checks=0;
#define CHECK(x) do { ++checks; if (!(x)) { std::cerr<<"FAIL line "<<__LINE__<<": "<<#x<<'\n'; std::exit(1); } } while(false)
static constexpr uint64_t max64=std::numeric_limits<uint64_t>::max();
static bool eq(Span a,Span b) { return a.start==b.start && a.length==b.length; }
static void expect(const Profile& p,const Layout& l,Verdict v) {
    auto r=check(p,l);
    CHECK(r.verdict==v);
    if(v!=Verdict::Candidate) {
        CHECK(eq(r.romErase,{})); CHECK(eq(r.patchErase,{}));
        CHECK(eq(r.minSlotExtent[0],{})); CHECK(eq(r.minSlotExtent[1],{}));
    }
}
struct Fixture {
    std::array<Region,4> regions{};
    std::array<Span,2> slots{};
    Profile p{};
    Layout l{};
    Fixture(uint64_t cap=8*MiB,uint64_t unit=64*KiB,uint64_t save=512,uint64_t meta=64) {
        regions[0]={cap/unit,unit};
        p={cap,cap,{regions.data(),1},true,true,true,true,true,true,64*KiB};
        uint64_t footprint=((save+meta+unit-1)/unit)*unit;
        slots={Span{cap-2*footprint,footprint},Span{cap-footprint,footprint}};
        l={Mode::Batteryless,true,save,meta,{0,slots[0].start-1024},
           {slots[0].start-1024,1024},{slots.data(),2},{}};
    }
    Fixture(const Fixture&)=delete;
    Fixture& operator=(const Fixture&)=delete;
};
static void uniformMatrix() {
    for (auto cap:{8*MiB,16*MiB,32*MiB})
    for (auto unit:{4*KiB,32*KiB,64*KiB,128*KiB,512*KiB})
    for (uint64_t save:{256u,512u,8192u,65536u}) {
        Fixture f(cap,unit,save);
        for (int d:{-1,0,1}) {
            auto l=f.l; l.patch.length=uint64_t(1024+d);
            expect(f.p,l,d>0?Verdict::OverlapRefused:Verdict::Candidate);
            if(d<=0) {
                auto r=check(f.p,l);
                CHECK(eq(r.romErase,{0,f.slots[0].start}));
                CHECK(eq(r.patchErase,{f.slots[0].start-unit,unit}));
                CHECK(eq(r.minSlotExtent[0],f.slots[0]));
                CHECK(eq(r.minSlotExtent[1],f.slots[1]));
            }
        }
        CHECK(f.slots[1].start+f.slots[1].length==cap);
        std::swap(f.slots[0],f.slots[1]);
        expect(f.p,f.l,Verdict::Candidate);
    }
}
static void mixed() {
    Fixture f;
    f.regions={Region{8,8*KiB},Region{127,64*KiB}};
    f.p.regions.count=2;
    f.slots={Span{48*KiB,8*KiB},Span{56*KiB,72*KiB}};
    f.l.rom={0,46*KiB}; f.l.patch={46*KiB,2*KiB};
    auto r=check(f.p,f.l);
    CHECK(r.verdict==Verdict::Candidate);
    CHECK(eq(r.romErase,{0,48*KiB}));
    CHECK(eq(r.patchErase,{40*KiB,8*KiB}));
    CHECK(eq(r.minSlotExtent[1],{56*KiB,8*KiB}));
    f.l.saveBytes=8*KiB; // needs 8 KiB + metadata, first independent slot too short
    expect(f.p,f.l,Verdict::CapacityRefused);
    // A payload+metadata crossing the small/large transition needs the
    // entire large unit, even though only one further byte would suffice.
    f.l.rom={0,31*KiB}; f.l.patch={31*KiB,KiB};
    f.slots={Span{32*KiB,16*KiB},Span{56*KiB,72*KiB}};
    r=check(f.p,f.l);
    CHECK(r.verdict==Verdict::Candidate);
    CHECK(eq(r.minSlotExtent[0],{32*KiB,16*KiB}));
    CHECK(eq(r.minSlotExtent[1],{56*KiB,72*KiB}));
    f.l.saveBytes=512;
    f.slots[1]={56*KiB,16*KiB}; expect(f.p,f.l,Verdict::EraseRefused);
    f.slots[1]={56*KiB,72*KiB};
    f.regions[1].count=126; expect(f.p,f.l,Verdict::GeometryRefused);
    f.regions[1].count=128; expect(f.p,f.l,Verdict::GeometryRefused);
    // Second region starts at an offset not divisible by its unit size.
    f.regions={Region{1,4*KiB},Region{127,64*KiB},Region{15,4*KiB}};
    f.p.regions.count=3;
    f.l.rom={0,4000}; f.l.patch={4000,96};
    f.slots={Span{4*KiB,64*KiB},Span{68*KiB,64*KiB}};
    r=check(f.p,f.l);
    CHECK(r.verdict==Verdict::Candidate);
    CHECK(eq(r.minSlotExtent[0],f.slots[0]));
    CHECK(eq(r.minSlotExtent[1],f.slots[1]));
    f.slots[0]={64*KiB,64*KiB}; expect(f.p,f.l,Verdict::EraseRefused);
}
static void capacityAndOverlap() {
    Fixture f(16*MiB,64*KiB,64*KiB);
    const auto a=f.slots[0], b=f.slots[1];
    f.slots[0]={a.start,64*KiB}; expect(f.p,f.l,Verdict::CapacityRefused);
    f.slots[0]=a; f.slots[1]={b.start,64*KiB}; expect(f.p,f.l,Verdict::CapacityRefused);
    f.slots[1]=b;
    f.l.metadataBytes=64*KiB; expect(f.p,f.l,Verdict::Candidate);
    ++f.l.metadataBytes; expect(f.p,f.l,Verdict::CapacityRefused);
    for(auto n:{uint64_t(0),uint64_t(1)<<32,max64}) {
        f.l.metadataBytes=n; expect(f.p,f.l,Verdict::MetadataRefused);
    }
    f.l.metadataBytes=64; f.l.saveBytes=512;
    auto r=check(f.p,f.l);
    CHECK(r.verdict==Verdict::Candidate);
    CHECK(eq(r.minSlotExtent[0],{a.start,64*KiB}));
    CHECK(eq(r.minSlotExtent[1],{b.start,64*KiB}));
    for(auto location:{a.start,a.start+a.length-1,b.start,b.start+b.length-1}) {
        Span used{location,1}; f.l.occupied={&used,1};
        expect(f.p,f.l,Verdict::OverlapRefused);
    }
    f.l.occupied={};
    f.slots[1]=a; expect(f.p,f.l,Verdict::OverlapRefused); f.slots[1]=b;
    f.slots[0]={a.start+1,a.length-1}; expect(f.p,f.l,Verdict::EraseRefused);
    f.slots[0]={a.start,a.length-1}; expect(f.p,f.l,Verdict::EraseRefused);
    f.slots[0]=a;
    auto l=f.l; l.patch.length+=a.length; expect(f.p,l,Verdict::OverlapRefused);
    l=f.l; l.patch={a.start,1}; expect(f.p,l,Verdict::OverlapRefused);
    l=f.l; ++l.rom.length; expect(f.p,l,Verdict::OverlapRefused);
    // ROM can collide with a slot even when its patch is in a separate gap.
    l=f.l; l.rom.length=a.start+1; l.patch={a.start+a.length,1};
    f.slots[1]={b.start+64*KiB,64*KiB};
    expect(f.p,l,Verdict::OverlapRefused);
    f.slots[1]=b;
    // Adjacent immutable ranges in the same sector are valid; byte-overlap is not.
    l=f.l; l.rom.length-=3;
    std::array<Span,2> used{{{l.rom.length+2,1},{l.rom.length,2}}};
    l.occupied={used.data(),2}; expect(f.p,l,Verdict::Candidate);
    used[1].length=3; expect(f.p,l,Verdict::OverlapRefused);
    used[1]={l.rom.length-1,1}; expect(f.p,l,Verdict::OverlapRefused);
    used[1]={l.patch.start,1}; expect(f.p,l,Verdict::OverlapRefused);
    f.slots={Span{b.start,1024},Span{b.start+1024,1024}};
    expect(f.p,f.l,Verdict::EraseRefused);
}
static void refusals() {
    Fixture f(32*MiB,128*KiB);
    for(auto field:{&Profile::confirmed,&Profile::fresh,&Profile::independent,
                    &Profile::gbaAccess,&Profile::occupancyComplete}) {
        auto p=f.p; p.*field=false; expect(p,f.l,Verdict::ProfileRefused);
    }
    auto p=f.p; p.sramVerified=false; expect(p,f.l,Verdict::SramRefused);
    for(uint64_t n:{0u,255u,513u,65537u,131072u}) {
        p=f.p;p.sramBytes=n;expect(p,f.l,Verdict::SramRefused);
    }
    p=f.p;p.sramBytes=256;expect(p,f.l,Verdict::SramRefused);
    for(auto mode:{Mode::Unknown,Mode::Native,Mode::Cancelled,static_cast<Mode>(99)}) {
        auto l=f.l;l.mode=mode;expect(f.p,l,Verdict::ModeRefused);
    }
    auto l=f.l;l.gameCertain=false;expect(f.p,l,Verdict::SaveRefused);
    for(auto n:{uint64_t(0),uint64_t(255),uint64_t(513),128*KiB,max64}) {
        l=f.l;l.saveBytes=n;expect(f.p,l,Verdict::SaveRefused);
    }
    for(auto n:{16*MiB,32*MiB+1,max64}) {
        p=f.p;p.mappedBytes=n;expect(p,f.l,Verdict::GeometryRefused);
    }
    p=f.p;p.physicalBytes=64*MiB;p.mappedBytes=64*MiB;expect(p,f.l,Verdict::GeometryRefused);
    for(Region region: {Region{0,128*KiB},Region{1,0},Region{1,3*KiB},Region{max64,128*KiB},
                        Region{1,max64},Region{257,128*KiB},Region{255,128*KiB}}) {
        p=f.p;p.regions={&region,1};expect(p,f.l,Verdict::GeometryRefused);
    }
    for(View<Region> map: {View<Region>{},View<Region>{nullptr,1},
                          View<Region>{f.regions.data(),MaxRegions+1}}) {
        p=f.p;p.regions=map;expect(p,f.l,Verdict::GeometryRefused);
    }
    for(View<Span> slots: {View<Span>{},View<Span>{nullptr,2},
                          View<Span>{f.slots.data(),1},View<Span>{f.slots.data(),3}}) {
        l=f.l;l.slots=slots;expect(f.p,l,Verdict::ShapeRefused);
    }
    l=f.l;l.rom.start=1;expect(f.p,l,Verdict::ShapeRefused);
    l=f.l;l.occupied={nullptr,1};expect(f.p,l,Verdict::ShapeRefused);
    l=f.l;l.occupied={f.slots.data(),MaxOccupied+1};expect(f.p,l,Verdict::ShapeRefused);
    for(Span bad: {Span{max64,2},Span{32*MiB,1},Span{32*MiB-1,2},
                   Span{0,0},Span{0,max64},Span{1,max64},Span{0xffffffffu,2},Span{0,1ull<<32}}) {
        l=f.l;l.patch=bad;expect(f.p,l,Verdict::BoundsRefused);
        l=f.l;l.occupied={&bad,1};expect(f.p,l,Verdict::BoundsRefused);
        auto a=f.slots[0];f.slots[0]=bad;expect(f.p,f.l,Verdict::BoundsRefused);f.slots[0]=a;
    }
}
static void differential() {
    // Independent oracle explicitly expands small synthetic CFI region map
    // into physical boundaries, unlike production check's run arithmetic.
    Fixture f;
    f.regions={Region{1,4*KiB},Region{127,64*KiB},Region{15,4*KiB}};
    f.p.regions.count=3;
    std::vector<uint64_t> cuts{0};
    for(std::size_t i=0;i<f.p.regions.count;++i)
        for(uint64_t j=0;j<f.regions[i].count;++j) cuts.push_back(cuts.back()+f.regions[i].unitBytes);
    CHECK(cuts.back()==f.p.physicalBytes);
    // Sweep every real boundary for both possible slot lengths.
    for(std::size_t i=1;i+2<cuts.size();++i) {
        f.l.rom={0,cuts[i]-1};f.l.patch={cuts[i]-1,1};
        f.slots={Span{cuts[i],cuts[i+1]-cuts[i]},Span{cuts[i+1],cuts[i+2]-cuts[i+1]}};
        auto r=check(f.p,f.l); CHECK(r.verdict==Verdict::Candidate);
        CHECK(eq(r.romErase,{0,cuts[i]}));
        CHECK(eq(r.patchErase,{cuts[i-1],cuts[i]-cuts[i-1]}));
        CHECK(eq(r.minSlotExtent[0],f.slots[0]));CHECK(eq(r.minSlotExtent[1],f.slots[1]));
        ++f.slots[0].start;--f.slots[0].length;
        expect(f.p,f.l,Verdict::EraseRefused);
    }
    // At the explicit upper bound of supported occupancy list, validate
    // non-overlapping single-byte reservations and reject one extra entry.
    Fixture uniform;
    uniform.l.rom={0,1};uniform.l.patch={1,1};
    std::array<Span,MaxOccupied+1> used{};
    for(std::size_t i=0;i<used.size();++i)used[i]={i+2,1};
    uniform.l.occupied={used.data(),MaxOccupied};expect(uniform.p,uniform.l,Verdict::Candidate);
    uniform.l.occupied.count++;expect(uniform.p,uniform.l,Verdict::ShapeRefused);
}
int main() {
    uniformMatrix(); mixed(); capacityAndOverlap(); refusals(); differential();
    std::cout<<"batteryless_layout_check: 5 groups, "<<checks<<" checks PASS\n";
}
