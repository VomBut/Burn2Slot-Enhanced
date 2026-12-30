// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include <algorithm>
namespace b2se {
static unsigned width(uint32_t bytes){return bytes==512?6:bytes==8192?14:0;}
static unsigned addressBits(uint16_t* stream,unsigned bits,uint32_t block,bool write){
    unsigned n=0;stream[n++]=1;stream[n++]=write?0:1;
    for(unsigned i=bits;i>0;--i)stream[n++]=(block>>(i-1))&1;
    return n;
}
static bool readBlock(Bus& b,unsigned bits,uint32_t block,uint8_t* data){
    uint16_t request[17],response[68];unsigned n=addressBits(request,bits,block,false);request[n++]=0;
    if(!b.eepromWriteBits(request,n)||!b.eepromReadBits(response,68))return false;
    for(unsigned j=0;j<8;++j){data[j]=0;for(unsigned i=0;i<8;++i)data[j]=uint8_t((data[j]<<1)|(response[4+j*8+i]&1));}
    return true;
}
static bool writeBlock(Bus& b,unsigned bits,uint32_t block,const uint8_t* data){
    uint16_t request[81];unsigned n=addressBits(request,bits,block,true);
    for(unsigned j=0;j<8;++j)for(unsigned i=8;i>0;--i)request[n++]=(data[j]>>(i-1))&1;
    request[n++]=0;
    return b.eepromWriteBits(request,n)&&b.eepromReady();
}
static uint8_t pattern(uint32_t a,unsigned p){
    switch(p){case 0:return 0x55;case 1:return 0xaa;case 2:return a;case 3:return ~a;case 4:return a>>8;default:return ~(a>>8);}
}
SaveInfo testEeprom(Bus& b,uint32_t bytes,MemoryTest& t,Progress cb){
    t=MemoryTest{};t.attempted=true;unsigned w=width(bytes);SaveInfo s;
    if(!w){t.reason="unsupported EEPROM size";s.source=t.reason;return s;}
    t.bytes=bytes;uint8_t data[8];
    // Known type, selected by operator. Do not blindly send both address lengths.
    for(unsigned p=0;p<6;++p){
        for(uint32_t a=0;a<bytes;a+=8){
            for(unsigned i=0;i<8;++i)data[i]=pattern(a+i,p);
            if(!writeBlock(b,w,a/8,data)){t.firstBad=a;t.reason="EEPROM write timeout/transport";s.source=t.reason;return s;}
            if(cb&&!(a%128))cb("EEPROM W",p*bytes+a,bytes*6);
        }
        for(uint32_t a=0;a<bytes;a+=8){
            // Preserve an earlier verified mismatch while reporting the transport failure.
            if(!readBlock(b,w,a/8,data)){t.firstBad=std::min(t.firstBad,a);t.reason="EEPROM read transport";s.source=t.reason;return s;}
            for(unsigned i=0;i<8;++i){uint8_t d=data[i]^pattern(a+i,p);if(!d)continue;
                ++t.badBytes;t.firstBad=std::min(t.firstBad,a+i);while(d){++t.badBits;d&=d-1;}}
        }
        ++t.passes;if(t.badBytes)break;
    }
    t.passed=t.passes==6&&!t.badBytes;t.reason=t.passed?"EEPROM selected window verified":"EEPROM mismatch";
    s.source=t.reason;if(t.passed){s.type=bytes==512?SaveType::Eeprom4K:SaveType::Eeprom64K;s.bytes=bytes;s.tested=true;}return s;
}
SaveInitTrace clearEepromChecked(Bus& b,uint32_t bytes,Progress cb,WriteStop* stop){
    SaveInitTrace t;t.attempted=true;
    unsigned w=width(bytes);if(!w)return t;
    // An 8-byte write includes its ready poll; a read includes BOTH
    // request and response. Never poll controls halfway through either.
    auto cancel=[&](){
        t.stopRequested=stopWrite(stop);
        if(t.stopRequested)t.cancelled=true;
        return t.cancelled;
    };
    auto failed=[&](){
        t.stopRequested=stopWrite(stop); // protocol failure wins over B
        return t;
    };
    if(cancel())return t;
    uint8_t data[8]={255,255,255,255,255,255,255,255};
    for(uint32_t a=0;a<bytes;a+=8){
        if(!writeBlock(b,w,a/8,data))return failed();
        t.writtenBytes=a+8;
        if(cb&&(!(t.writtenBytes%128)||t.writtenBytes==bytes))cb("SAVE CLEAR",t.writtenBytes,bytes*2);
        if(cancel())return t;
    }
    for(uint32_t a=0;a<bytes;a+=8){
        if(!readBlock(b,w,a/8,data))return failed();
        for(uint8_t x:data)if(x!=255)return failed();
        t.verifiedBytes=a+8;
        if(cb&&(!(t.verifiedBytes%128)||t.verifiedBytes==bytes))cb("SAVE CLEAR",bytes+t.verifiedBytes,bytes*2);
        if(t.verifiedBytes==bytes){
            // All bytes were verified. Preserve PASS for init itself even
            // if B at this boundary cancels the overall write operation.
            t.passed=true;t.stopRequested=stopWrite(stop);return t;
        }
        if(cancel())return t;
    }
    return t;
}
bool clearEeprom(Bus& b,uint32_t bytes){
    return clearEepromChecked(b,bytes,nullptr,nullptr).passed;
}
}
