// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>
using namespace b2se;

enum class Fault { None, ReadRequest, ReadResponse, WriteRequest, Ready };
struct SerialBus:Bus {
    std::vector<uint8_t> data;
    Fault fault;
    unsigned target, address=0, writes=0, reads=0, responses=0, polls=0;
    unsigned otherCalls=0, afterFailure=0, framingErrors=0;
    bool mismatch, failed=false;
    SerialBus(unsigned size,Fault f,unsigned block,bool corrupt):data(size,0x39),fault(f),target(block),mismatch(corrupt){}
    uint16_t readRom(uint32_t) override {++otherCalls;return 0;}
    void writeRom(uint32_t,uint16_t) override {++otherCalls;}
    uint8_t readSave(uint32_t) override {++otherCalls;return 0;}
    void writeSave(uint32_t,uint8_t) override {++otherCalls;}
    bool reject(){failed=true;return false;}
    bool enter(){if(failed){++afterFailure;return false;}return true;}
    bool eepromWriteBits(const uint16_t* v,size_t n) override {
        if(!enter())return false;
        unsigned w=data.size()==512?6:14;
        if(n<3||v[0]!=1||v[1]>1||v[n-1]!=0||n!=(v[1]?w+3:w+67)){
            ++framingErrors;return reject();
        }
        for(size_t i=0;i<n;++i)if(v[i]>1){++framingErrors;return reject();}
        address=0;for(unsigned i=0;i<w;++i)address=(address<<1)|v[i+2];
        if(address>=data.size()/8){++framingErrors;return reject();}
        if(v[1]){
            ++reads;
            if(fault==Fault::ReadRequest&&address==target)return reject();
            return true;
        }
        ++writes;
        if(fault==Fault::WriteRequest&&address==target)return reject();
        for(unsigned j=0;j<8;++j){
            uint8_t x=0;for(unsigned i=0;i<8;++i)x=(x<<1)|v[2+w+j*8+i];data[address*8+j]=x;
        }
        return true;
    }
    bool eepromReadBits(uint16_t* v,size_t n) override {
        if(!enter())return false;
        ++responses;
        if(fault==Fault::ReadResponse&&address==target)return reject();
        if(n!=68){++framingErrors;return reject();}
        std::fill(v,v+4,0);
        for(unsigned i=0;i<64;++i)v[4+i]=(data[address*8+i/8]>>(7-i%8))&1;
        if(mismatch&&address==0)v[4+3*8+7]^=1;
        return true;
    }
    bool eepromReady() override {
        if(!enter())return false;
        ++polls;
        return !(fault==Fault::Ready&&address==target)||reject();
    }
};
static unsigned cases=0, failures=0;
static void run(unsigned size,Fault fault,unsigned target,bool mismatch){
    SerialBus b(size,fault,target,mismatch);MemoryTest t;SaveInfo s=testEeprom(b,size,t);
    const unsigned blocks=size/8;
    const bool good=fault==Fault::None&&!mismatch;
    const bool writeFault=fault==Fault::WriteRequest||fault==Fault::Ready;
    const bool readFault=fault==Fault::ReadRequest||fault==Fault::ReadResponse;
    const char* reason=good?"EEPROM selected window verified":writeFault?"EEPROM write timeout/transport":readFault?"EEPROM read transport":"EEPROM mismatch";
    const unsigned first=good?0xffffffffu:mismatch?3u:target*8;
    const unsigned passes=good?6u:fault==Fault::None?1u:0u;
    const unsigned writes=good?blocks*6:writeFault?target+1:blocks;
    const unsigned polls=writes-(fault==Fault::WriteRequest?1:0);
    const unsigned reads=good?blocks*6:writeFault?0:readFault?target+1:blocks;
    const unsigned responses=reads-(fault==Fault::ReadRequest?1:0);
    Cart c;c.save=s;c.saveTest=t;
    const auto report=formatReport(c,nullptr);
    char firstLine[55];std::snprintf(firstLine,sizeof(firstLine),"SAVE_test_first_bad=%08X\n",first);
    bool ok=t.attempted&&t.passed==good&&s.tested==good&&t.bytes==size&&t.passes==passes&&t.firstBad==first
        &&t.badBytes==unsigned(mismatch)&&t.badBits==unsigned(mismatch)&&!std::strcmp(t.reason,reason)&&!std::strcmp(s.source,reason)
        &&s.type==(good?(size==512?SaveType::Eeprom4K:SaveType::Eeprom64K):SaveType::Unknown)&&s.bytes==(good?size:0)
        &&b.writes==writes&&b.polls==polls&&b.reads==reads&&b.responses==responses&&b.failed==(fault!=Fault::None)
        &&!b.otherCalls&&!b.afterFailure&&!b.framingErrors&&report.find(firstLine)!=std::string::npos
        &&report.find(std::string("SAVE_test_reason=")+reason+"\n")!=std::string::npos;
    ++cases;if(!ok)++failures;
    std::printf("%s size=%u fault=%u block=%u mixed=%d first=%08X expected=%08X W/R=%u/%u\n",ok?"PASS":"FAIL",size,unsigned(fault),target,mismatch,t.firstBad,first,b.writes,b.reads);
}
int main(){
    for(unsigned size:{512u,8192u}){
        run(size,Fault::None,0,false);run(size,Fault::None,0,true);
        for(auto f:{Fault::ReadRequest,Fault::ReadResponse,Fault::WriteRequest,Fault::Ready}){
            for(unsigned block:{0u,size/16,size/8-1})run(size,f,block,false);
        }
        for(auto f:{Fault::ReadRequest,Fault::ReadResponse})for(unsigned block:{size/16,size/8-1})run(size,f,block,true);
    }
    for(unsigned size:{0u,1024u,8193u}){
        SerialBus b(512,Fault::None,0,false);MemoryTest t;auto s=testEeprom(b,size,t);
        bool ok=t.attempted&&!s.tested&&!t.passed&&s.type==SaveType::Unknown&&t.firstBad==0xffffffffu
            &&!std::strcmp(t.reason,"unsupported EEPROM size")&&!b.writes&&!b.reads&&!b.responses&&!b.polls&&!b.otherCalls;
        ++cases;if(!ok)++failures;std::printf("%s unsupported size=%u\n",ok?"PASS":"FAIL",size);
    }
    std::printf("EEPROM TRANSPORT %u/%u\n",cases-failures,cases);
    return failures?1:0;
}
