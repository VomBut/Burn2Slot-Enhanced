// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <vector>
using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

struct GateBus:FakeBus {
    std::vector<uint8_t> ee;
    unsigned eeAddress=0, eeCalls=0, saveReads=0, romReads=0;
    GateBus(unsigned size=32*KiB,unsigned eepromSize=512):FakeBus(128*KiB,size),ee(eepromSize,0x39){}
    uint16_t readRom(uint32_t a) override {++romReads;return FakeBus::readRom(a);}
    uint8_t readSave(uint32_t a) override {++saveReads;return FakeBus::readSave(a);}
    bool eepromWriteBits(const uint16_t* bits,size_t n) override {
        ++eeCalls;
        unsigned width=ee.size()==512?6:14;
        if(n<3||!bits[0]||bits[n-1]||n!=(bits[1]?width+3:width+67))return false;
        unsigned block=0;
        for(unsigned i=0;i<width;++i)block=(block<<1)|bits[2+i];
        if(block>=ee.size()/8)return false;
        eeAddress=block*8;
        if(!bits[1])for(unsigned i=0;i<8;++i){
            uint8_t v=0;for(unsigned j=0;j<8;++j)v=(v<<1)|bits[2+width+i*8+j];
            ee[eeAddress+i]=v;
        }
        return true;
    }
    bool eepromReadBits(uint16_t* bits,size_t n) override {
        ++eeCalls;if(n!=68)return false;
        std::fill(bits,bits+4,0);
        for(unsigned i=0;i<64;++i)bits[4+i]=(ee[eeAddress+i/8]>>(7-i%8))&1;
        return true;
    }
    bool eepromReady() override {++eeCalls;return true;}
};
static unsigned total=0, failures=0;
static bool blank(const std::vector<uint8_t>& v){
    return std::all_of(v.begin(),v.end(),[](uint8_t x){return x==0xff;});
}
static void run(const char* name,SaveInfo s,bool allowed,unsigned physical=32*KiB,unsigned eeSize=512){
    GateBus b(physical,eeSize);
    b.flashSave=s.type==SaveType::Flash64K||s.type==SaveType::Flash128K;
    b.saveID=s.rawId;
    auto save=b.save;auto ee=b.ee;auto rom=b.rom;
    bool metadataAllowed=canClearSave(s);
    bool result=clearSave(b,s);
    bool eeprom=s.type==SaveType::Eeprom4K||s.type==SaveType::Eeprom64K;
    bool ok=metadataAllowed==allowed&&result==allowed&&b.rom==rom&&!b.romReads&&!b.romWrites;
    if(!allowed)ok=ok&&b.save==save&&b.ee==ee&&!b.saveReads&&!b.saveWrites&&!b.eeCalls;
    else if(eeprom)ok=ok&&blank(b.ee)&&b.save==save&&!b.saveWrites&&!b.saveReads&&b.eeCalls;
    else ok=ok&&blank(b.save)&&b.ee==ee&&!b.eeCalls&&b.saveWrites&&b.saveReads;
    ++total;if(!ok)++failures;
    std::printf("%s %s : result=%d parallel R/W=%u/%u EEPROM=%u\n",ok?"PASS":"FAIL",name,result,b.saveReads,b.saveWrites,b.eeCalls);
}
int main(){
    using T=SaveType;
    for(auto type:{T::Unknown,T::None,T::EepromUnknown,T::Dacs,T::Batteryless})
        run("unsupported",{type,0,true,0},false);
    for(auto type:{T::Sram,T::Eeprom4K,T::Eeprom64K,T::Flash64K,T::Flash128K})
        run("untested",{type,type==T::Sram?32768u:type==T::Eeprom4K?512u:type==T::Eeprom64K?8192u:type==T::Flash64K?65536u:131072u,false,0},false);
    for(unsigned size:{0u,1u,255u,257u,1000u,32769u,65537u})
        run("invalid SRAM size",{T::Sram,size,true,0},false);
    run("SRAM with FLASH ID",{T::Sram,32768,true,0xc209},false);
    run("EEPROM 4K declared 64K",{T::Eeprom4K,8192,true,0},false,32768,8192);
    run("EEPROM 64K declared 4K",{T::Eeprom64K,512,true,0},false);
    run("EEPROM 4K with ID",{T::Eeprom4K,512,true,0xc209},false);
    run("EEPROM 64K with ID",{T::Eeprom64K,8192,true,1},false,32768,8192);
    run("EEPROM invalid length",{T::Eeprom4K,1024,true,0},false);
    run("FLASH 64K wrong size",{T::Flash64K,131072,true,0xc21c},false);
    run("FLASH 128K wrong size",{T::Flash128K,65536,true,0xc209},false);
    run("FLASH 64K wrong ID",{T::Flash64K,65536,true,0xc209},false);
    run("FLASH 128K wrong ID",{T::Flash128K,131072,true,0xc21c},false);
    run("FLASH unknown ID",{T::Flash64K,65536,true,0},false);
    for(unsigned size:{256u,32768u,65536u})run("valid SRAM",{T::Sram,size,true,0},true,size);
    run("valid EEPROM 4K",{T::Eeprom4K,512,true,0},true);
    run("valid EEPROM 64K",{T::Eeprom64K,8192,true,0},true,32768,8192);
    for(uint16_t id:{0xbfd4,0xc21c,0x321b})run("valid FLASH 64K",{T::Flash64K,65536,true,id},true,65536);
    for(uint16_t id:{0xc209,0x6213})run("valid FLASH 128K",{T::Flash128K,131072,true,id},true,131072);
    std::printf("SAVE CLEAR GATE %u/%u\n",total-failures,total);
    return failures?1:0;
}
