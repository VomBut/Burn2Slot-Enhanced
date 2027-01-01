// SPDX-License-Identifier: GPL-3.0-or-later
// #222 standalone HOST; all data synthetic, no actual Bus/Slot-2 access.
// From repository root:
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_eeprom_save_codec.cpp -o /tmp/b2s-eeprom-codec && /tmp/b2s-eeprom-codec
#include "eeprom_save_codec.h"
// Exercise the unchanged internal readBlock/writeBlock on a strictly fake
// transport. Include in this translation unit so no production visibility
// or shared runner needs changing. Do not also link eeprom.cpp.
#include "../arm9/source/eeprom.cpp"
#include <bitset>
#include <cstdlib>
#include <iostream>
#include <limits>

namespace c=b2se::eeprom_save_codec;
using b2se::SaveType;
using c::Bytes;
static size_t cases=0, checks=0, parity=0, coordinates=0;
static void check(bool ok,const char* what) {
    ++checks;if(!ok){std::cerr<<"FAIL case "<<cases<<", check "<<checks<<": "<<what<<'\n';std::exit(1);}
}
static c::Mapping mapping(size_t size,c::Layout layout) {
    return {size==512?SaveType::Eeprom4K:SaveType::Eeprom64K,size,layout,true};
}
static Bytes pattern(size_t n) {
    // Distinguish high addresses as well as all byte/bit positions.
    Bytes data(n);
    for(size_t i=0;i<n;++i) data[i]=uint8_t((i*19)^(i>>8)^0x31);
    return data;
}
static c::Response oracle(const c::Block& b,bool noisy=false) {
    // Independent oracle from #143: binary strings, not shift/accumulate.
    c::Response samples{};
    if(noisy) { samples[0]=0xffff;samples[1]=0xa5a0;samples[2]=1;samples[3]=0x8000; }
    size_t i=4;
    for(auto value:b)
        for(char ch:std::bitset<8>(value).to_string())
            samples[i++]=uint16_t((noisy?0xfffe:0)|(ch=='1'?1:0));
    return samples;
}
static void verifyBlock(const c::Block& b) {
    ++cases;
    auto enc=c::responseFromBlock(b.data(),b.size());
    check(enc&&*enc==oracle(b),"canonical MSB-first response oracle");
    auto noisy=oracle(b,true);
    auto dec=c::blockFromResponse(noisy.data(),noisy.size());
    check(dec&&*dec==b,"dummy and high bits ignored");
    auto round=c::blockFromResponse(enc->data(),enc->size());
    check(round&&*round==b,"canonical roundtrip");
}
static void primitiveTests() {
    for(unsigned value=0;value<256;++value) {
        c::Block b{};b.fill(uint8_t(value));verifyBlock(b);
    }
    for(size_t bit=0;bit<64;++bit) {
        c::Block b{};b[bit/8]=uint8_t(1u<<(7-bit%8));verifyBlock(b);
        for(auto& x:b)x=uint8_t(~x);
        verifyBlock(b);
    }
    verifyBlock({0x01,0x80,0xaa,0x55,0,0xff,0x13,0xc7});
    std::array<uint8_t,10> bytes{};
    for(size_t length=0;length<=bytes.size();++length) {
        ++cases;check(bool(c::responseFromBlock(bytes.data(),length))==(length==8),"exact block byte length");
    }
    std::array<uint16_t,70> samples{};
    for(size_t length=0;length<=samples.size();++length) {
        ++cases;check(bool(c::blockFromResponse(samples.data(),length))==(length==68),"exact sample count");
    }
    ++cases;check(!c::responseFromBlock(nullptr,8)&&!c::blockFromResponse(nullptr,68),"null rejected");
    check(!c::responseFromBlock(bytes.data(),std::numeric_limits<size_t>::max())&&
          !c::blockFromResponse(samples.data(),std::numeric_limits<size_t>::max()),"huge length rejected");
}
static void fullImages() {
    for(size_t size:{size_t(512),size_t(8192)}) {
        auto mb=mapping(size,c::Layout::Blocks),ms=mapping(size,c::Layout::Samples);
        auto data=pattern(size);
        const size_t count=size==512?64:1024;
        auto g=c::geometry(mb);
        ++cases;check(g&&g->blocks==count&&g->addressBits==(size==512?6u:14u),"exact geometry");
        auto blocks=c::toBlocks(mb,data);
        auto samples=c::toSamples(ms,data);
        check(blocks&&samples&&blocks->size()==count&&samples->size()==count,"complete image count");
        for(size_t index=0;index<count;++index) {
            ++cases;
            c::Block expected{};
            std::copy_n(data.begin()+index*8,8,expected.begin());
            auto b=c::blockAt(mb,data,index);
            check(b&&*b==expected,"exact logical block");
            check((*blocks)[index].index==index&&(*blocks)[index].data==Bytes(expected.begin(),expected.end()),"marked block");
            auto resp=oracle(expected);
            check((*samples)[index].index==index&&(*samples)[index].data==std::vector<uint16_t>(resp.begin(),resp.end()),"marked response");
            auto noisy=oracle(expected,true);
            (*samples)[index].data.assign(noisy.begin(),noisy.end());
            for(size_t j=0;j<8;++j) {
                const size_t offset=index*8+j;
                auto p=c::location(ms,offset);auto inv=c::logicalOffset(mb,index,j);
                check(p&&p->block==index&&p->local==j,"location");
                check(inv&&*inv==offset,"inverse");++coordinates;
            }
        }
        ++cases;
        auto decodedBytes=c::fromBlocks(mb,*blocks),decodedSamples=c::fromSamples(ms,*samples);
        check(decodedBytes&&*decodedBytes==data&&decodedSamples&&*decodedSamples==data,"whole logical image roundtrip");
        check(!c::location(mb,size)&&!c::logicalOffset(mb,count,0)&&!c::logicalOffset(mb,0,8),"one past end");
        check(!c::blockAt(mb,data,count),"invalid block");
        check(!c::logicalOffset(mb,std::numeric_limits<size_t>::max(),0)&&
              !c::location(ms,std::numeric_limits<size_t>::max()),"no address wrap");
        for(size_t index:{size_t(0),size_t(63),size_t(64),size_t(1023),size_t(1024),size_t(16383)}) {
            ++cases;auto off=c::logicalOffset(mb,index,0);
            check(bool(off)==(index<count),"6/14 bit width must not extend payload");
            if(off)check(*off==index*8,"boundary exact");
        }
        for(size_t wrong:{size_t(0),size-1,size+1,size==512?size_t(8192):size_t(512)}) {
            ++cases;Bytes bad(wrong);
            check(!c::toBlocks(mb,bad)&&!c::toSamples(ms,bad)&&!c::blockAt(mb,bad,0),"no truncation/padding");
        }
        // Reject mismatched explicit layouts; no size-based interpretation.
        check(!c::toBlocks(ms,data)&&!c::toSamples(mb,data)&&
              !c::fromBlocks(ms,*blocks)&&!c::fromSamples(mb,*samples),"explicit layout");
        // All-FF/zero/equal blocks are valid data, not evidence of mapping.
        for(uint8_t v:{uint8_t(0),uint8_t(255)}) {
            ++cases;Bytes uniform(size,v);auto enc=c::toSamples(ms,uniform);
            check(enc&&c::fromSamples(ms,*enc)==std::optional<Bytes>(uniform),"uniform data roundtrip");
        }
        auto badB=*blocks;auto badS=*samples;
        badB.pop_back();badS.pop_back();++cases;
        check(!c::fromBlocks(mb,badB)&&!c::fromSamples(ms,badS),"missing final part");
        badB=*blocks;badS=*samples;badB.push_back(badB.back());badS.push_back(badS.back());++cases;
        check(!c::fromBlocks(mb,badB)&&!c::fromSamples(ms,badS),"extra part");
        for(size_t at:{size_t(0),count/2,count-1}) {
            badB=*blocks;badS=*samples;badB[at].index=count;badS[at].index=count;++cases;
            check(!c::fromBlocks(mb,badB)&&!c::fromSamples(ms,badS),"out-of-range label");
            badB=*blocks;badS=*samples;const size_t other=(at+1)%count;
            badB[at]=badB[other];badS[at]=badS[other];++cases;
            check(!c::fromBlocks(mb,badB)&&!c::fromSamples(ms,badS),"duplicate label");
            badB=*blocks;badS=*samples;std::swap(badB[at],badB[other]);std::swap(badS[at],badS[other]);++cases;
            check(!c::fromBlocks(mb,badB)&&!c::fromSamples(ms,badS),"out-of-order parts");
            for(size_t n:{size_t(0),size_t(7),size_t(9)}) {
                badB=*blocks;badB[at].data.resize(n);++cases;
                check(!c::fromBlocks(mb,badB),"incomplete/extra payload part");
            }
            for(size_t n:{size_t(0),size_t(4),size_t(64),size_t(67),size_t(69)}) {
                badS=*samples;badS[at].data.resize(n);++cases;
                check(!c::fromSamples(ms,badS),"incomplete/extra response part");
            }
        }
    }
}
static void invalidMappings() {
    const auto mb=mapping(512,c::Layout::Blocks),ms=mapping(512,c::Layout::Samples);
    const auto bytes=pattern(512);
    const auto blocks=*c::toBlocks(mb,bytes);
    const auto samples=*c::toSamples(ms,bytes);
    for(auto kind:{SaveType::Unknown,SaveType::None,SaveType::Eeprom4K,SaveType::Eeprom64K,
                   SaveType::EepromUnknown,SaveType::Sram,SaveType::Flash64K,SaveType::Flash128K,
                   SaveType::Dacs,SaveType::Batteryless,static_cast<SaveType>(255)})
        for(size_t size:{size_t(0),size_t(511),size_t(512),size_t(513),size_t(8191),size_t(8192),
                         size_t(8193),std::numeric_limits<size_t>::max()})
            for(auto layout:{c::Layout::Unknown,c::Layout::Blocks,c::Layout::Samples,static_cast<c::Layout>(99)})
                for(bool verified:{false,true}) {
                    c::Mapping m{kind,size,layout,verified};
                    bool ok=verified&&(layout==c::Layout::Blocks||layout==c::Layout::Samples)&&
                        ((kind==SaveType::Eeprom4K&&size==512)||(kind==SaveType::Eeprom64K&&size==8192));
                    ++cases;check(bool(c::geometry(m))==ok,"mapping must be explicit, exact and verified");
                    if(!ok)check(!c::location(m,0)&&!c::logicalOffset(m,0,0)&&!c::blockAt(m,bytes,0)&&
                                 !c::toBlocks(m,bytes)&&!c::toSamples(m,bytes)&&
                                 !c::fromBlocks(m,blocks)&&!c::fromSamples(m,samples),"invalid mapping rejects every image API");
                }
}
// Host-only fake: check actual internal firmware functions independently.
// No hardware, no physical commands; all virtual calls terminate here.
struct FakeBus final:b2se::Bus {
    unsigned width;uint32_t index;
    c::Block expected;
    c::Response response;
    unsigned readReq=0,writeReq=0,reads=0,polls=0,other=0;
    FakeBus(unsigned w,uint32_t i,c::Block b):width(w),index(i),expected(b),response(oracle(b,true)){}
    uint16_t readRom(uint32_t)override{++other;return 0;}
    void writeRom(uint32_t,uint16_t)override{++other;}
    uint8_t readSave(uint32_t)override{++other;return 0;}
    void writeSave(uint32_t,uint8_t)override{++other;}
    bool eepromWriteBits(const uint16_t* v,size_t n)override{
        if(!v||n<3)return false;
        const bool read=v[1]==1;
        if(v[0]!=1||v[1]>1||v[n-1]!=0||n!=(read?width+3:width+67))return false;
        for(size_t i=0;i<n;++i)if(v[i]>1)return false;
        uint32_t addr=0;for(unsigned i=0;i<width;++i)addr=addr*2+v[2+i];
        if(addr!=index)return false;
        if(read){++readReq;return true;}
        ++writeReq;
        // Compare payload-only region against independent oracle; no
        // request construction or decoding in the new codec.
        auto canonical=oracle(expected);
        return std::equal(v+2+width,v+2+width+64,canonical.begin()+4);
    }
    bool eepromReadBits(uint16_t* v,size_t n)override{
        if(n!=68||readReq!=reads+1)return false;
        ++reads;std::copy(response.begin(),response.end(),v);return true;
    }
    bool eepromReady()override{++polls;return true;}
};
static void firmwareParity() {
    for(size_t size:{size_t(512),size_t(8192)}) {
        auto m=mapping(size,c::Layout::Samples);
        unsigned width=size==512?6:14;
        auto data=pattern(size);
        for(size_t i=0;i<size/8;++i) {
            auto b=c::blockAt(m,data,i);
            check(bool(b),"block to compare");
            // Every valid address, plus dense asymmetric/walking-bit
            // patterns at first and last blocks and the 63/64 boundary.
            auto compare=[&](const c::Block& p){
                ++cases;++parity;FakeBus fake(width,uint32_t(i),p);
                c::Block received{};
                check(b2se::readBlock(fake,width,uint32_t(i),received.data()),"actual readBlock fake transport");
                auto decoded=c::blockFromResponse(fake.response.data(),fake.response.size());
                check(decoded&&*decoded==received&&received==p,"actual readBlock parity");
                check(b2se::writeBlock(fake,width,uint32_t(i),p.data()),"actual writeBlock fake transport");
                auto encoded=c::responseFromBlock(p.data(),p.size());
                check(encoded&&*encoded==oracle(p),"actual writeBlock payload parity");
                check(fake.readReq==1&&fake.reads==1&&fake.writeReq==1&&fake.polls==1&&!fake.other,"exact fake transport only");
            };
            compare(*b);
            if(i==0||i==63||i==64||i==size/8-1) {
                compare({1,128,170,85,255,0,0x73,0xc1});
                for(size_t bit=0;bit<64;++bit) {
                    c::Block one{};one[bit/8]=uint8_t(1u<<(7-bit%8));compare(one);
                }
            }
        }
    }
}
int main() {
    primitiveTests();fullImages();invalidMappings();firmwareParity();
    std::cout<<"PASS #222: "<<cases<<" cases, "<<checks<<" assertions, "<<coordinates
             <<" logical coordinates, "<<parity<<" FakeBus writer/readBlock parity cases\n";
}
