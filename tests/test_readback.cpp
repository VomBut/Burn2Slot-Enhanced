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
static WriteStop* cancelStop=nullptr;
static FILE* eofTarget=nullptr;
static uint32_t cancelAt=0xffffffffu;
static bool afterEof=false,pollAtEnd=false,eofPolled=false;
extern "C" int __real_fgetc(FILE*);
extern "C" int __wrap_fgetc(FILE* f){
    int c=__real_fgetc(f);
    if(f==eofTarget){afterEof=true;}
    return c;
}
static void pollCancel(){
    if(afterEof){eofPolled=true;cancelStop->requested=true;}
    if(pollAtEnd&&progressDone==progressTotal&&progressTotal)cancelStop->requested=true;
}
static FILE* appendOnFinal=nullptr;
static FILE* truncateOnProgress=nullptr;
static void progress(const char* phase,uint32_t done,uint32_t total){
    assert(!strcmp(phase,"READBACK"));assert(done>=progressDone&&done<=total);progressDone=done;progressTotal=total;
    if(cancelStop&&done==cancelAt)cancelStop->requested=true;
    if(appendOnFinal&&done==total)assert(pwrite(fileno(appendOnFinal),"x",1,total)==1);
    if(truncateOnProgress&&done==4096)assert(ftruncate(fileno(truncateOnProgress),4096)==0);
}
// QA-03: use actual readback, real stdio and a wrapped EOF boundary.
// Return diagnostics rather than abort at the first regression, so the old
// implementation exposes all broken final boundaries.
static unsigned cancellationCases=0,cancellationFailures=0;
static void cancellationCase(const std::vector<uint8_t>& bytes,const char* label,
                             uint32_t at,bool pollFinal,bool eof,bool append,bool mismatch,bool wrongCrc,
                             bool expectCancel,uint32_t expectedChecked){
    FILE* f=create(bytes);auto info=analyzeRom(f);assert(info.ok);
    ReadOnlyBus bus(bytes);Cart cart;
    if(mismatch)bus.data.back()^=1;
    if(wrongCrc)info.crc^=1;
    WriteStop stop;stop.poll=pollCancel;
    cancelStop=&stop;cancelAt=at;pollAtEnd=pollFinal;
    eofTarget=eof?f:nullptr;appendOnFinal=append?f:nullptr;
    afterEof=eofPolled=false;progressDone=progressTotal=0;
    auto result=compareRom(bus,cart,f,info,progress,&stop);
    ++cancellationCases;
    bool ok=result.attempted&&result.checkedBytes==expectedChecked&&
        bus.reads==(expectedChecked+1)/2&&!cart.programmed&&!canProgram(cart,info);
    if(expectCancel)ok=ok&&stop.requested&&stop.stopped&&!result.complete&&!result.passed&&
        !strcmp(result.reason,"readback cancelled")&&!result.fileCrc&&!result.cartCrc;
    else if(append)ok=ok&&!result.complete&&!result.passed&&!stop.stopped&&
        !strcmp(result.reason,"source length changed or read error");
    else if(mismatch||wrongCrc)ok=ok&&result.complete&&!result.passed&&!stop.stopped&&
        !strcmp(result.reason,wrongCrc?"source changed since analysis":"ROM differs");
    else ok=ok&&result.complete&&result.passed&&!stop.stopped&&result.fileCrc==info.crc&&result.cartCrc==info.crc;
    if(eof&&expectCancel)ok=ok&&afterEof&&eofPolled;
    if(!ok){++cancellationFailures;fprintf(stderr,"FAIL QA-03 %s: checked=%u requested=%d stopped=%d complete=%d passed=%d reason=%s\n",
        label,result.checkedBytes,stop.requested,stop.stopped,result.complete,result.passed,result.reason);}
    cancelStop=nullptr;cancelAt=0xffffffffu;pollAtEnd=false;eofTarget=nullptr;
    appendOnFinal=nullptr;afterEof=eofPolled=false;
    fclose(f);
}
static void testCancellation(std::vector<uint8_t> bytes){
    constexpr uint32_t never=0xffffffffu;
    for(uint32_t n:{192u,193u,4096u,4097u,8192u,8193u}){
        bytes.resize(n);
        cancellationCase(bytes,"start",0,false,false,false,false,false,true,0);
        if(n>4096)cancellationCase(bytes,"middle",4096,false,false,false,false,false,true,4096);
        cancellationCase(bytes,"final progress",n,false,false,false,false,false,true,n);
        cancellationCase(bytes,"final poll",never,true,false,false,false,false,true,n);
        cancellationCase(bytes,"EOF poll",never,false,true,false,false,false,true,n);
        cancellationCase(bytes,"ordinary success",never,false,false,false,false,false,false,n);
        cancellationCase(bytes,"extra byte + cancel",n,false,false,true,false,false,false,n);
        cancellationCase(bytes,"ROM mismatch + cancel",n,false,false,false,true,false,false,n);
        cancellationCase(bytes,"source CRC mismatch + cancel",n,false,false,false,false,true,false,n);
    }
    printf("QA-03 readback matrix: %u cases; %u unexpected results\n",cancellationCases,cancellationFailures);
    assert(!cancellationFailures);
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
    testCancellation(data);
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
