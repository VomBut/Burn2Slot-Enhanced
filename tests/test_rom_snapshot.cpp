// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only: mutate synthetic source files at deterministic progress boundaries.
#include "flasher.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <unistd.h>
#include <vector>
using namespace b2se;

static unsigned failures=0, checks=0;
static void expect(bool ok,const char* label){
    ++checks;
    if(!ok){++failures;fprintf(stderr,"FAIL QA-01: %s\n",label);}
}
static void checksum(std::vector<uint8_t>& v){
    uint8_t sum=0;for(unsigned i=0xa0;i<=0xbc;++i)sum-=v[i];v[0xbd]=sum-0x19;
}
static std::vector<uint8_t> rom(size_t size){
    std::vector<uint8_t> v(size,0xff);
    if(size>=0xc0){memcpy(v.data()+0xa0,"QA SYNTH ROM",12);v[0xb2]=0x96;checksum(v);}
    if(size>=0x110)memcpy(v.data()+0x100,"SRAM_V113",9);
    return v;
}
static FILE* create(const std::vector<uint8_t>& v){
    auto f=tmpfile();assert(f&&setvbuf(f,nullptr,_IONBF,0)==0);
    assert(fwrite(v.data(),1,v.size(),f)==v.size()&&fflush(f)==0);return f;
}
enum class Fault{None,Header,Title,AppendStart,AppendEnd,Truncate,CancelEnd};
static FILE* source=nullptr;
static Fault fault=Fault::None;
static bool mutated=false;
static WriteStop* stop=nullptr;
static void progress(const char*,uint32_t done,uint32_t total){
    if(mutated)return;
    int fd=fileno(source);
    if(!done&&(fault==Fault::Header||fault==Fault::Title)){
        auto data=rom(total);
        if(fault==Fault::Header)data[0xb2]^=1;
        else{data[0xa0]='X';checksum(data);}
        assert(pwrite(fd,data.data(),0xc0,0)==0xc0);mutated=true;
    }
    if((!done&&fault==Fault::AppendStart)||(done==total&&fault==Fault::AppendEnd)){
        uint8_t x=0x42;assert(pwrite(fd,&x,1,total)==1);mutated=true;
    }
    if(done==16384&&fault==Fault::Truncate){assert(ftruncate(fd,done)==0);mutated=true;}
    if(done==total&&fault==Fault::CancelEnd){assert(stop);stop->requested=true;mutated=true;}
}
static void setup(FILE* f,Fault mode,WriteStop* s=nullptr){source=f;fault=mode;mutated=false;stop=s;}

class NoBus final: public Bus{
public:
    unsigned calls=0;
    uint16_t readRom(uint32_t)override{++calls;return 0xffff;}
    void writeRom(uint32_t,uint16_t)override{++calls;}
    uint8_t readSave(uint32_t)override{++calls;return 0xff;}
    void writeSave(uint32_t,uint8_t)override{++calls;}
    bool eepromWriteBits(const uint16_t*,size_t)override{++calls;return false;}
    bool eepromReadBits(uint16_t*,size_t)override{++calls;return false;}
};
static unsigned detects=0;
// Never allows active probing or writing, even on the old faulty implementation.
static bool detect(){++detects;return false;}

struct Cookie{
    std::vector<uint8_t> v;
    off64_t pos=0;
    unsigned seeksToStart=0;
    bool failRewind=false,failEof=false;
};
static ssize_t cookieRead(void* ptr,char* data,size_t len){
    auto& c=*static_cast<Cookie*>(ptr);
    if(c.pos>=off64_t(c.v.size())){if(c.failEof){errno=EIO;return -1;}return 0;}
    size_t n=std::min(len,c.v.size()-size_t(c.pos));memcpy(data,c.v.data()+c.pos,n);c.pos+=n;return n;
}
static int cookieSeek(void* ptr,off64_t* offset,int whence){
    auto& c=*static_cast<Cookie*>(ptr);
    off64_t p=(whence==SEEK_END?off64_t(c.v.size()):whence==SEEK_CUR?c.pos:0)+*offset;
    if(p<0){errno=EINVAL;return -1;}
    if(whence==SEEK_SET&&p==0&&++c.seeksToStart==2&&c.failRewind){errno=EIO;return -1;}
    c.pos=p;*offset=p;return 0;
}
static FILE* openCookie(Cookie& c){
    cookie_io_functions_t io{};io.read=cookieRead;io.seek=cookieSeek;
    FILE* f=fopencookie(&c,"r",io);assert(f&&setvbuf(f,nullptr,_IONBF,0)==0);return f;
}

int main(){
    constexpr size_t size=32769;
    const auto data=rom(size);
    const auto wantedCrc=crc32Update(0xffffffffu,data.data(),data.size())^0xffffffffu;
    FILE* f=create(data);setup(f,Fault::None);
    auto good=analyzeRom(f,progress);
    expect(good.ok&&good.headerOk&&good.bytes==size&&good.crc==wantedCrc&&good.save.type==SaveType::Sram,"unchanged source accepted");
    // Successful end-of-file probe must remain compatible with a subsequent analysis.
    auto again=analyzeRom(f);
    expect(again.ok&&again.crc==wantedCrc,"same stream can be analysed again");
    fclose(f);
    const Fault changes[]={Fault::Header,Fault::Title,Fault::AppendStart,Fault::AppendEnd,Fault::Truncate,Fault::CancelEnd};
    const char* labels[]={"invalid header swapped after first read","different valid title after first read",
        "file appended before scan","file appended at last callback","file truncated during scan","cancelled at last callback"};
    for(unsigned i=0;i<sizeof(changes)/sizeof(changes[0]);++i){
        f=create(data);WriteStop cancel{};setup(f,changes[i],&cancel);
        auto r=analyzeRom(f,progress,"READ ROM",&cancel);
        expect(mutated&&!r.ok&&!r.exactDb&&r.save.type==SaveType::Unknown,labels[i]);
        fclose(f);
        // Same fault must not even reach the active detection callback.
        f=create(data);WriteStop quickCancel{};setup(f,changes[i],&quickCancel);
        NoBus b;Cart c;RomInfo parsed;detects=0;
        bool pass=quickProgramSramFromFile(b,c,f,parsed,progress,nullptr,detect,&quickCancel);
        expect(!pass&&!parsed.ok&&!detects&&!b.calls&&!c.programmed,labels[i]);
        fclose(f);
    }
    for(size_t n:{size_t(0),size_t(1),size_t(0xbf),size_t(0xc0),size_t(0xc1),size_t(16383),size_t(16384),size_t(16385)}){
        f=create(rom(n));auto r=analyzeRom(f);expect(r.ok==(n>=0xc0),"header/chunk length boundary");fclose(f);
    }
    f=create(data);assert(ftruncate(fileno(f),off_t(MaxRom)+1)==0);
    expect(!analyzeRom(f).ok,"oversize source rejected");fclose(f);
    for(unsigned i:{0xb2u,0xbdu}){
        auto bad=data;bad[i]^=1;f=create(bad);expect(!analyzeRom(f).ok,"initial invalid header rejected");fclose(f);
    }
    Cookie io{data};io.failEof=true;f=openCookie(io);
    expect(!analyzeRom(f).ok,"source error at EOF probe");fclose(f);
    io={data};io.failRewind=true;f=openCookie(io);
    expect(!analyzeRom(f).ok,"failed rewind rejected");fclose(f);
    // Verify all possible marker splits around 16 KiB remain supported.
    struct Mark{const char* text;SaveType type;bool rtc;};
    const Mark marks[]={{"SRAM_V113",SaveType::Sram,false},{"SRAM_F_V110",SaveType::Sram,false},
      {"EEPROM_V124",SaveType::EepromUnknown,false},{"FLASH_V126",SaveType::Flash64K,false},
      {"FLASH512_V131",SaveType::Flash64K,false},{"FLASH1M_V103",SaveType::Flash128K,false},
      {"AGB_8MDACS_DL_V123",SaveType::Dacs,false},{"SIIRTC_V001",SaveType::Unknown,true}};
    for(const auto& mark:marks)for(size_t split=0;split<=strlen(mark.text);++split){
        auto bytes=data;std::fill(bytes.begin()+0x100,bytes.begin()+0x109,0xff);
        memcpy(bytes.data()+16384-split,mark.text,strlen(mark.text));
        f=create(bytes);auto r=analyzeRom(f);
        expect(r.ok&&r.save.type==mark.type&&r.rtcHint==mark.rtc,"marker across chunk boundary");fclose(f);
    }
    if(failures){fprintf(stderr,"QA-01 rejected baseline: %u of %u checks failed\n",failures,checks);return 1;}
    printf("PASS QA-01: %u checks; header/size mutation, EOF and seek faults, cancellation, marker splits, zero active detection or bus calls on failures\n",checks);
}
