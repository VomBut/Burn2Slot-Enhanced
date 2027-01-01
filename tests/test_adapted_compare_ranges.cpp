// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone synthetic HOST acceptance for #253. No device or SAVE I/O.
#include "adapted_compare_ranges.h"
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace b2se::adapted_compare;
namespace {
unsigned checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
constexpr uint32_t UMax = std::numeric_limits<uint32_t>::max();
struct Fixture {
    Range slots[2]{{5,4},{19,5}};
    Range receiptSlots[2]{{5,4},{19,5}};
    Image image{33,{},7,true};
    Target target{1,2,4,3,64,48,true};
    Layout layout{8,slots,2};
    Receipt receipt{1,true,image,target,{8,receiptSlots,2}};
    Fixture() { image.sha256[31] = 42; receipt.image = image; }
    Decision run(Range r, Mode m=Mode::AfterPlay, bool played=true) const {
        return classify(m,image,target,played,&layout,&receipt,r);
    }
    void invalid() const {
        // Reject even a wholly immutable request as an invalid AfterPlay
        // policy. Exact Compare remains a separate explicit mode.
        for (Range r : {Range{0,1},Range{5,1},Range{19,1},Range{47,1}})
            CHECK(run(r)==Decision::Invalid);
        CHECK(run({5,1},Mode::Verify)==Decision::Exact);
        CHECK(run({5,1},Mode::BeforePlay)==Decision::Exact);
    }
};
void allSpans(const Fixture& f, const std::array<unsigned,48>& oracle) {
    for (uint32_t s=0; s<48; ++s) {
        for (uint32_t n=1; n<=48-s; ++n) {
            // Independent byte labels: zero = immutable, distinct labels
            // for each slot. No use of production interval arithmetic.
            unsigned label=oracle[s];
            bool uniform=true;
            for (uint32_t k=0;k<n;++k) uniform &= oracle[s+k]==label;
            Decision expected=!uniform ? Decision::Split :
                label ? Decision::MutableSlot : Decision::Exact;
            CHECK(f.run({s,n})==expected);
            CHECK(f.run({s,n},Mode::Verify)==Decision::Exact);
            CHECK(f.run({s,n},Mode::BeforePlay)==Decision::Exact);
            CHECK(f.run({s,n},Mode::AfterPlay,false)==Decision::Invalid);
            CHECK(classify(Mode::Verify,f.image,f.target,false,nullptr,nullptr,{s,n})==Decision::Exact);
        }
    }
}
void spans() {
    Fixture f;
    std::array<unsigned,48> labels{};
    for (unsigned i : {5u,6u,7u,8u}) labels[i]=1;
    for (unsigned i : {19u,20u,21u,22u,23u}) labels[i]=2;
    allSpans(f,labels);
    f.slots[0]=f.receiptSlots[0]={0,1};
    f.slots[1]=f.receiptSlots[1]={32,1};
    labels={}; labels[0]=1; labels[32]=2;
    allSpans(f,labels);
    f.slots[0]=f.receiptSlots[0]={5,4};
    f.slots[1]=f.receiptSlots[1]={9,2};
    labels={}; for(unsigned i : {5u,6u,7u,8u}) labels[i]=1;
    labels[9]=labels[10]=2;
    allSpans(f,labels);
    f.layout.count=f.receipt.layout.count=0;
    f.layout.slots=f.receipt.layout.slots=nullptr;
    allSpans(f,{});
}
void invalidLayouts() {
    for (Range r : {Range{5,0}, {32,2}, {33,1}, {48,1}, {UMax,2},
                    {1,UMax}, {0,UMax}, {0,33}}) {
        Fixture f;
        f.slots[0]=f.receiptSlots[0]=r;
        f.layout.count=f.receipt.layout.count=1;
        f.invalid();
    }
    for (Range r : {Range{8,2},{5,4},{0,1}}) {
        Fixture f;
        f.slots[1]=f.receiptSlots[1]=r;
        f.invalid();
    }
    {
        Fixture f; f.slots[0]=f.receiptSlots[0]={0,16};
        f.slots[1]=f.receiptSlots[1]={16,17};
        f.invalid();
    }
    { Fixture f; f.layout.version=f.receipt.layout.version=0; f.invalid(); }
    { Fixture f; f.layout.slots=f.receipt.layout.slots=nullptr; f.invalid(); }
    { Fixture f; f.layout.count=f.receipt.layout.count=33; f.invalid(); }
    { Fixture f; f.layout.count=f.receipt.layout.count=UMax; f.invalid(); }
}
void invalidReceipts() {
    // Change each binding separately, including receipt-only slot widening.
    for (unsigned k=0;k<19;++k) {
        Fixture f;
        switch(k) {
        case 0: f.receipt.schema=0; break;
        case 1: f.receipt.schema=2; break;
        case 2: f.receipt.complete=false; break;
        case 3: f.receipt.image.length=32; break;
        case 4: f.receipt.image.sha256[0]^=1; break;
        case 5: f.receipt.image.transform++; break;
        case 6: f.receipt.image.verified=false; break;
        case 7: f.receipt.target.identity++; break;
        case 8: f.receipt.target.session++; break;
        case 9: f.receipt.target.generation++; break;
        case 10: f.receipt.target.geometry++; break;
        case 11: f.receipt.target.capacity--; break;
        case 12: f.receipt.target.touchedExtent--; break;
        case 13: f.receipt.target.current=false; break;
        case 14: f.receipt.layout.version++; break;
        case 15: f.receipt.layout.count--; break;
        case 16: f.receiptSlots[0].start--; break;
        case 17: f.receiptSlots[1].length++; break;
        case 18: f.receipt.layout.slots=nullptr; break;
        }
        f.invalid();
    }
    Fixture f;
    CHECK(classify(Mode::AfterPlay,f.image,f.target,true,nullptr,&f.receipt,{5,1})==Decision::Invalid);
    CHECK(classify(Mode::AfterPlay,f.image,f.target,true,&f.layout,nullptr,{5,1})==Decision::Invalid);
    CHECK(classify(Mode::AfterPlay,f.image,f.target,true,nullptr,nullptr,{0,1})==Decision::Invalid);
    CHECK(f.run({5,1},static_cast<Mode>(99))==Decision::Invalid);
    // First a valid result; then revoke/change independent live evidence.
    CHECK(f.run({5,1})==Decision::MutableSlot);
    f.target.generation++; f.invalid();
    f.receipt.target=f.target;
    CHECK(f.run({5,1})==Decision::MutableSlot);
    f.layout.version++; f.invalid();
}
void invalidContextAndQueries() {
    for(unsigned k=0;k<13;++k) {
        Fixture f;
        switch(k) {
        case 0: f.image.verified=false; break;
        case 1: f.image.transform=0; break;
        case 2: f.image.sha256={}; break;
        case 3: f.image.length=0; break;
        case 4: f.image.length=49; break;
        case 5: f.target.current=false; break;
        case 6: f.target.identity=0; break;
        case 7: f.target.session=0; break;
        case 8: f.target.geometry=0; break;
        case 9: f.target.touchedExtent=0; break;
        case 10: f.target.capacity=47; break;
        case 11: f.target.capacity=MaxImage+1; break;
        case 12: f.target.capacity=0; break;
        }
        f.receipt.image=f.image; f.receipt.target=f.target;
        for(Mode mode:{Mode::Verify,Mode::BeforePlay,Mode::AfterPlay})
            CHECK(f.run({5,1},mode)==Decision::Invalid);
    }
    Fixture f;
    for (Mode mode:{Mode::Verify,Mode::BeforePlay,Mode::AfterPlay})
        for (Range q:{Range{0,0},{47,0},{48,1},{47,2},{0,49},{UMax,1},{1,UMax},{UMax,UMax}})
            CHECK(f.run(q,mode)==Decision::Invalid);
}
void limits() {
    for(uint32_t cap:{8u*1024u*1024u,16u*1024u*1024u,MaxImage}) {
        Fixture f;
        f.image.length=cap-1;
        f.target.capacity=f.target.touchedExtent=cap;
        f.target.generation=0; // #121 permits zero as initial generation.
        f.receipt.image=f.image; f.receipt.target=f.target;
        f.slots[0]=f.receiptSlots[0]={0,1};
        f.slots[1]=f.receiptSlots[1]={cap-2,1};
        CHECK(f.run({0,1})==Decision::MutableSlot);
        CHECK(f.run({1,cap-3})==Decision::Exact);
        CHECK(f.run({cap-2,1})==Decision::MutableSlot);
        CHECK(f.run({cap-1,1})==Decision::Exact);
        CHECK(f.run({cap-2,2})==Decision::Split);
        CHECK(f.run({0,cap})==Decision::Split);
        CHECK(f.run({0,cap},Mode::Verify)==Decision::Exact);
        CHECK(f.run({cap,1})==Decision::Invalid);
        // The final byte is maskable only if actually part of the image.
        f.image.length=cap; f.receipt.image=f.image;
        f.slots[1]=f.receiptSlots[1]={cap-1,1};
        CHECK(f.run({cap-1,1})==Decision::MutableSlot);
        CHECK(f.run({cap-1,1},Mode::BeforePlay)==Decision::Exact);
        f.slots[1]=f.receiptSlots[1]={cap-1,2};
        CHECK(f.run({cap-1,1})==Decision::Invalid);
    }
    Fixture f;
    f.image.length=f.target.touchedExtent=1;
    f.layout.count=f.receipt.layout.count=0;
    f.receipt.image=f.image; f.receipt.target=f.target;
    CHECK(f.run({0,1})==Decision::Exact);
    f.layout.count=f.receipt.layout.count=1;
    f.slots[0]=f.receiptSlots[0]={0,1};
    CHECK(f.run({0,1})==Decision::Invalid);
}
}
int main() {
    spans();
    invalidLayouts();
    invalidReceipts();
    invalidContextAndQueries();
    limits();
    std::printf("#253 range policy: PASS (%u checks, 4704 exhaustive spans); SAVE persistence BLOCKED\n",checks);
}
