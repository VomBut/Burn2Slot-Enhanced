#include "readback.h"
#include "flasher.h"
#include <cassert>
#include <cstring>
#include <unistd.h>
#include <vector>
using namespace b2se;
struct ReadOnlyBus:Bus{
    std::vector<uint8_t> data;
    unsigned reads=0;
    explicit ReadOnlyBus(std::vector<uint8_t> d):data(std::move(d)){}
    uint16_t readRom(uint32_t w)override{
        assert(w<MaxRom/2);++reads;size_t i=size_t(w)*2;assert(i<data.size());
        return uint16_t(data[i])|(uint16_t(i+1<data.size()?data[i+1]:0x42)<<8);
    }
    void writeRom(uint32_t,uint16_t)override{assert(false&&"ROM write");}
    uint8_t readSave(uint32_t)override{assert(false&&"SAVE read");return 0;}
    void writeSave(uint32_t,uint8_t)override{assert(false&&"SAVE write");}
    bool eepromWriteBits(const uint16_t*,size_t)override{assert(false);return false;}
    bool eepromReadBits(uint16_t*,size_t)override{assert(false);return false;}
};
static FILE* create(const std::vector<uint8_t>& data){
    auto* f=tmpfile();assert(f);assert(setvbuf(f,nullptr,_IONBF,0)==0);assert(fwrite(data.data(),1,data.size(),f)==data.size());return f;
}
static uint32_t progressDone=0,progressTotal=0;
static FILE* truncateOnProgress=nullptr;
static void progress(const char* phase,uint32_t done,uint32_t total){
    assert(!strcmp(phase,"READBACK"));assert(done>=progressDone&&done<=total);progressDone=done;progressTotal=total;
    if(truncateOnProgress&&done==4096)assert(ftruncate(fileno(truncateOnProgress),4096)==0);
}
int main(){
    std::vector<uint8_t> data(8193);
    for(size_t i=0;i<data.size();++i)data[i]=uint8_t((i*31u)^(i>>3));
    memcpy(data.data()+0xa0,"SYNTH RB    ",12);data[0xb2]=0x96;
    uint8_t sum=0;for(unsigned i=0xa0;i<=0xbc;++i)sum-=data[i];data[0xbd]=sum-0x19;
    FILE* f=create(data);const auto r=analyzeRom(f);assert(r.ok);
    Cart c;ReadOnlyBus bus(data);
    assert(!canProgram(c,r));
    auto out=compareRom(bus,c,f,r,progress);
    assert(out.attempted&&out.complete&&out.passed&&out.checkedBytes==data.size()&&out.badBytes==0&&out.firstBad==0xffffffffu);
    assert(out.fileCrc==r.crc&&out.cartCrc==r.crc&&progressDone==progressTotal&&bus.reads==(data.size()+1)/2);
    assert(!canProgram(c,r)&&!c.programmed&&!c.romTest.attempted);
    c.readback=out;auto rep=formatReport(c,&r);assert(rep.find("READBACK_passed=1")!=std::string::npos&&rep.find("ROM_program_verified=0")!=std::string::npos);
    bus.data[1]^=1;bus.data[4096]^=1;bus.data.back()^=1;
    out=compareRom(bus,c,f,r);assert(out.complete&&!out.passed&&out.badBytes==3&&out.firstBad==1&&out.checkedBytes==data.size()&&out.cartCrc!=r.crc);
    bus.data=data;auto wrong=r;wrong.crc^=1;
    out=compareRom(bus,c,f,wrong);assert(out.complete&&!out.passed&&out.badBytes==0&&!strcmp(out.reason,"source changed since analysis"));
    unsigned reads=bus.reads;
    out=compareRom(bus,c,nullptr,r);assert(!out.complete&&!out.passed&&bus.reads==reads);
    wrong=r;wrong.bytes=MaxRom+1;out=compareRom(bus,c,f,wrong);assert(!out.passed&&bus.reads==reads);
    wrong=r;wrong.bytes=0xc0-1;out=compareRom(bus,c,f,wrong);assert(!out.passed&&bus.reads==reads);
    c.capacityUncertain=false;c.romLimit=4096;
    out=compareRom(bus,c,f,r);assert(!out.passed&&bus.reads==reads);
    c.capacityUncertain=true;c.restored=false;out=compareRom(bus,c,f,r);assert(!out.passed&&bus.reads==reads);
    c.restored=true;
    assert(fseek(f,0,SEEK_END)==0&&fputc(1,f)!=EOF);out=compareRom(bus,c,f,r);assert(!out.passed&&bus.reads==reads);
    fclose(f);f=create(data);truncateOnProgress=f;progressDone=0;out=compareRom(bus,c,f,r,progress);truncateOnProgress=nullptr;
    assert(!out.complete&&!out.passed&&out.checkedBytes==4096);
    fclose(f);
    // Typical actual cartridge size, checked in full to the final byte.
    data.resize(8*MiB);
    for(size_t i=8193;i<data.size();++i)data[i]=uint8_t((i*73u)^(i>>12));
    f=create(data);auto large=analyzeRom(f);assert(large.ok&&large.bytes==8*MiB);
    ReadOnlyBus big(data);Cart cold;
    out=compareRom(big,cold,f,large);
    assert(out.passed&&out.checkedBytes==8*MiB&&big.reads==4*MiB);
    big.data.back()^=1;out=compareRom(big,cold,f,large);
    assert(out.complete&&!out.passed&&out.firstBad==8*MiB-1&&out.badBytes==1);
    fclose(f);
    puts("PASS readback: 8 MiB full compare, byte/CRC match, odd size, mismatches, stale source, invalid bounds, short read, no ROM/SAVE writes or eligibility changes");
}
