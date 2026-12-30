// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include <algorithm>
#include <cstring>
namespace b2se {
static void mismatch(MemoryTest& t,uint32_t a,uint8_t x,uint8_t y){
    if(x==y)return;
    ++t.badBytes; for(uint8_t v=x^y;v;v&=v-1)++t.badBits;
    t.firstBad=std::min(t.firstBad,a);
}
static uint8_t pattern(uint32_t a,unsigned p){
    switch(p){case 0:return 0x55;case 1:return 0xaa;case 2:return a;case 3:return ~a;case 4:return a>>8;case 5:return ~(a>>8);default:return (a>>16)?0xa5:0x5a;}
}
static SaveInfo finish(MemoryTest& t,SaveType type,uint16_t id=0){
    SaveInfo s;s.rawId=id;s.source=t.reason;
    if(t.passed){s.type=type;s.bytes=t.bytes;s.tested=true;}return s;
}
static SaveInfo testSramPasses(Bus& b,MemoryTest& t,Progress cb,bool quick,uint32_t expectedCap=0,WriteStop* stop=nullptr){
    t=MemoryTest{};t.attempted=true;
    if(stopWrite(stop)){t.reason="SAVE cancelled";return finish(t,SaveType::Unknown);}
    // Only after explicit user selection of SRAM/FRAM. First establish a reproducible power-of-two alias.
    uint32_t cap=SaveWindow;
    for(uint32_t step=256;step<SaveWindow;step*=2){
        unsigned aliases=0,independent=0;
        for(uint32_t base:{0x11u,0x8bu,0xe3u})for(unsigned p=0;p<2;++p){
            uint8_t a=p?0x96:0x69,z=~a;
            b.writeSave(base,a);b.writeSave(base+step,z);
            uint8_t x=b.readSave(base),y=b.readSave(base+step);
            if(y==z&&x==z)++aliases;else if(y==z&&x==a)++independent;
            else {t.reason="SRAM address probe failed";return finish(t,SaveType::Unknown);}
        }
        if(aliases==6){cap=step;break;}
        if(independent!=6){t.reason="SRAM inconsistent alias";return finish(t,SaveType::Unknown);}
    }
    t.bytes=cap;t.mirror=cap<SaveWindow?cap:0;
    if(expectedCap&&cap!=expectedCap){t.reason="SRAM capacity changed; stop";return finish(t,SaveType::Unknown);}
    // Six passes: complementary bit patterns and both bytes of the 16-bit address, each inverted.
    // Fill entire physical span BEFORE verifying entire mapped window, not alternating writes/reads.
    const unsigned passes=quick?2:6;
    // Quick mode still touches ALL physical bytes twice and verifies the entire
    // mapped window. Address XOR and its complement exercise both bit states
    // and single address-line aliases, not all possible multi-line alias faults.
    auto value=[&](uint32_t a,unsigned p)->uint8_t{
        return quick?uint8_t((a^(a>>8)^0x5a)^(p?0xff:0)):pattern(a,p);
    };
    for(unsigned p=0;p<passes;++p){
        if(stopWrite(stop)){t.reason=t.badBytes?"SRAM/FRAM mismatches":"SAVE cancelled";return finish(t,SaveType::Unknown);}
        for(uint32_t a=0;a<cap;++a)b.writeSave(a,value(a,p));
        for(uint32_t a=0;a<SaveWindow;++a)mismatch(t,a,b.readSave(a),value(a%cap,p));
        ++t.passes;if(cb)cb(quick?"SAVE QUICK":"SAVE",p+1,passes);
        // The completion callback can observe B even on the last pass.
        // Do not certify a cancelled test; keep any observed mismatch as
        // the primary failure while acknowledging the stop request.
        if(stopWrite(stop)){t.reason=t.badBytes?"SRAM/FRAM mismatches":"SAVE cancelled";return finish(t,SaveType::Unknown);}
    }
    t.passed=t.badBytes==0;t.reason=t.passed?(quick?"SRAM/FRAM quick two passes OK":"SRAM/FRAM six passes OK"):"SRAM/FRAM mismatches";
    return finish(t,SaveType::Sram);
}
SaveInfo testSram(Bus& b,MemoryTest& t,Progress cb){
    return testSramPasses(b,t,cb,false);
}
SaveInfo testSramAdaptive(Bus& b,MemoryTest& t,SaveTrace& trace,Progress cb,WriteStop* stop){
    trace=SaveTrace{};trace.mode="quick";
    auto result=testSramPasses(b,t,cb,true,0,stop);
    if(stop&&stop->stopped)return result;
    if(result.tested)return result;
    if(!t.bytes){trace.mode="capacity unknown; stop";return result;}
    // Recover only within a confirmed SRAM/FRAM protocol and stable capacity.
    // Preserve the first failure in the report even if the extended test passes.
    trace.quickBadBytes=t.badBytes;trace.quickFirstBad=t.firstBad;
    uint32_t cap=t.bytes;
    trace.mode="extended";trace.fullAttempted=true;
    if(cb)cb("SAVE FULL",0,6);
    result=testSramPasses(b,t,cb,false,cap,stop);
    if(!result.tested)return result;
    if(result.bytes!=cap){t.passed=false;t.reason="SRAM capacity changed; stop";return finish(t,SaveType::Unknown);}
    MemoryTest repeat;
    if(cb)cb("SAVE RECHECK",0,2);
    auto confirmed=testSramPasses(b,repeat,cb,true,cap,stop);
    trace.repeatPassed=confirmed.tested&&confirmed.bytes==cap;
    if(!trace.repeatPassed){
        trace.mode="extended + recheck failed";
        // Retain cancellation, changed geometry, address-probe failure or
        // exact mismatch evidence rather than replacing the recorded cause.
        t=repeat;t.passed=false;return finish(t,SaveType::Unknown);
    }
    trace.mode="extended + recheck";
    t.reason="SRAM/FRAM full + quick recheck OK";
    result.source=t.reason;return result;
}
static void unlock(Bus& b){b.writeSave(0x5555,0xaa);b.writeSave(0x2aaa,0x55);}
static void cmd(Bus& b,uint8_t c){unlock(b);b.writeSave(0x5555,c);}
static void bank(Bus& b,unsigned n){cmd(b,0xb0);b.writeSave(0,n);}
static uint16_t flashId(Bus& b,bool& restored){
    uint16_t before=(uint16_t(b.readSave(0))<<8)|b.readSave(1);
    cmd(b,0x90);uint16_t id=(uint16_t(b.readSave(0))<<8)|b.readSave(1);cmd(b,0xf0);
    uint16_t after=(uint16_t(b.readSave(0))<<8)|b.readSave(1);
    restored=before==after;
    return restored&&before!=id?id:0;
}
static uint32_t flashSize(uint16_t id){
    switch(id){case 0xbfd4:case 0xc21c:case 0x321b:return SaveWindow;
    case 0xc209:case 0x6213:return 2*SaveWindow;default:return 0;}
}
static bool waitSave(Bus& b,uint32_t a,uint8_t v,unsigned budget){
    while(budget--){if(b.readSave(a)==v&&b.readSave(a)==v)return true;}
    return false;
}
static bool eraseFlashChip(Bus& b){
    cmd(b,0x80);cmd(b,0x10);
    if(!waitSave(b,0,0xff,0x1000000)){cmd(b,0xf0);return false;}
    cmd(b,0xf0);
    return true;
}
static bool blankFlashWindow(Bus& b){
    for(uint32_t a=0;a<SaveWindow;++a)if(b.readSave(a)!=0xff)return false;
    return true;
}
static bool eraseFlash(Bus& b,uint32_t size){
    if(!eraseFlashChip(b))return false;
    for(uint32_t off=0;off<size;off+=SaveWindow){if(size>SaveWindow)bank(b,off/SaveWindow);
        if(!blankFlashWindow(b)){if(size>SaveWindow)bank(b,0);return false;}}
    if(size>SaveWindow)bank(b,0);
    return true;
}
SaveInfo testFlashSave(Bus& b,MemoryTest& t,Progress cb){
    t=MemoryTest{};t.attempted=true;
    bool restored=false;uint16_t id=flashId(b,restored);uint32_t size=flashSize(id);
    if(!restored){t.reason="FLASH reset mismatch";return finish(t,SaveType::Unknown,id);}
    if(!size){t.reason="unknown/unsupported FLASH ID";return finish(t,SaveType::Unknown,id);}
    t.bytes=size;unsigned passes=size>SaveWindow?7:6;
    for(unsigned p=0;p<passes;++p){
        if(!eraseFlash(b,size)){t.reason="FLASH erase/verify failed";return finish(t,SaveType::Unknown,id);}
        // Write both banks then verify both banks, so an aliased bank cannot pass.
        for(uint32_t off=0;off<size;off+=SaveWindow){
            if(size>SaveWindow)bank(b,off/SaveWindow);
            for(uint32_t a=0;a<SaveWindow;++a){
                uint8_t v=pattern(off+a,p);if(v==0xff)continue;
                cmd(b,0xa0);b.writeSave(a,v);
                if(!waitSave(b,a,v,0x10000)){cmd(b,0xf0);if(size>SaveWindow)bank(b,0);t.reason="FLASH program timeout";t.firstBad=off+a;return finish(t,SaveType::Unknown,id);}
            }
        }
        for(uint32_t off=0;off<size;off+=SaveWindow){if(size>SaveWindow)bank(b,off/SaveWindow);
            for(uint32_t a=0;a<SaveWindow;++a)mismatch(t,off+a,b.readSave(a),pattern(off+a,p));}
        ++t.passes;if(cb)cb("FLASH SAVE",p+1,passes);
        if(t.badBytes)break;
    }
    if(size>SaveWindow){
        bank(b,0);
        // Pass 7 distinguishes the physical banks across their full windows.
        // A returned command is not evidence of a completed switch.
        if(!t.badBytes&&t.passes==passes){
            for(uint32_t a=0;a<SaveWindow;++a)mismatch(t,a,b.readSave(a),pattern(a,passes-1));
            if(t.badBytes){t.reason="FLASH bank 0 return failed";return finish(t,SaveType::Unknown,id);}
        }
    }
    t.passed=t.badBytes==0&&t.passes==passes;t.reason=t.passed?"FLASH full test OK":"FLASH mismatches";
    return finish(t,size>SaveWindow?SaveType::Flash128K:SaveType::Flash64K,id);
}
SaveInfo testSaveAuto(Bus& b,MemoryTest& t,Progress cb){
    // Operator must first establish this is a normal SRAM/FRAM or 8-bit FLASH board.
    // No automatic commands on EEPROM or unknown/nonlinear hardware.
    bool restored=false;uint16_t id=flashId(b,restored);
    if(!restored){t=MemoryTest{};t.attempted=true;t.reason="FLASH reset mismatch";return finish(t,SaveType::Unknown,id);}
    if(flashSize(id))return testFlashSave(b,t,cb);
    if(id){t=MemoryTest{};t.attempted=true;t.reason="unsupported FLASH ID; stop";return finish(t,SaveType::Unknown,id);}
    return testSram(b,t,cb);
}
// Blank banks cannot authenticate a bank switch. After the ordinary erase,
// place a witness in the selected bank 0, prove bank 1 entirely blank while
// the witness distinguishes the two, then prove bank 0 is selected again.
// Remove the witness with the supported chip erase without another bank
// selection and verify the full current window. The other bank was already
// proven blank and no program command touches it after that proof. This
// relies on normal NOR erase semantics (erase cannot program bits to zero)
// and the supported command mapping, not protection against arbitrary faults.
static bool clearFlash128(Bus& b){
    if(!eraseFlash(b,2*SaveWindow))return false;
    if(b.readSave(0)!=0xff)return false;
    cmd(b,0xa0);b.writeSave(0,0);
    if(!waitSave(b,0,0,0x10000)){cmd(b,0xf0);return false;}
    bank(b,1);
    bool otherBlank=blankFlashWindow(b);
    bank(b,0);
    if(!otherBlank||b.readSave(0)!=0)return false;
    // No further bank command after the distinguished return.
    return eraseFlashChip(b)&&blankFlashWindow(b);
}
// Reject contradictory metadata before issuing any SAVE operation.
bool canClearSave(const SaveInfo& s){
    if(!s.tested||!knownSaveSize(s))return false;
    switch(s.type){
    case SaveType::Sram:
    case SaveType::Eeprom4K:
    case SaveType::Eeprom64K:return s.rawId==0;
    case SaveType::Flash64K:
    case SaveType::Flash128K:return flashSize(s.rawId)==s.bytes;
    default:return false;
    }
}
bool clearSave(Bus& b,const SaveInfo& s){
    if(!canClearSave(s))return false;
    if(s.type==SaveType::Eeprom4K||s.type==SaveType::Eeprom64K)return clearEeprom(b,s.bytes);
    if(s.type==SaveType::Sram){
        for(uint32_t a=0;a<s.bytes;++a)b.writeSave(a,0xff);
        for(uint32_t a=0;a<SaveWindow;++a)if(b.readSave(a)!=0xff)return false;
        return true;
    }
    if(s.type==SaveType::Flash64K)return eraseFlash(b,s.bytes);
    if(s.type==SaveType::Flash128K)return clearFlash128(b);
    return false;
}
}
