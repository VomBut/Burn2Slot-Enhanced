// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include <algorithm>
#include <cstring>
#include <vector>
#include <cstdarg>
#include <cstdlib>
#include <cctype>

namespace b2se {
struct Command {uint32_t address; uint16_t value;};
struct ProbeSeq {unsigned count; Command cmd[3];};
struct Profile {unsigned group; const char* name; uint32_t bytes; bool special; unsigned len; uint8_t offsets[8], id[8]; NorDriver driver; bool buffer;};
struct GameEntry {uint32_t crc, bytes; uint8_t type; uint32_t saveBytes;};
#include "profile_db.inc"
#include "game_db.inc"
template<class T,size_t N> constexpr size_t countof(const T(&)[N]) { return N; }
unsigned signatureCount(){return countof(profiles);}
unsigned gameCount(){return countof(games);}
unsigned profileCount(){
    unsigned n=0; for(size_t i=0;i<countof(profiles);++i){bool seen=false;for(size_t j=0;j<i;++j)if(!strcmp(profiles[i].name,profiles[j].name))seen=true;if(!seen)++n;}return n;
}
const char* saveName(SaveType t){
    switch(t){
    case SaveType::None:return "None";
    case SaveType::Eeprom4K:return "EEPROM 512 B";
    case SaveType::Eeprom64K:return "EEPROM 8 KiB";
    case SaveType::EepromUnknown:return "EEPROM size unknown";
    case SaveType::Sram:return "SRAM/FRAM";
    case SaveType::Flash64K:return "FLASH 64 KiB";
    case SaveType::Flash128K:return "FLASH 128 KiB";
    case SaveType::Dacs:return "DACS";
    case SaveType::Batteryless:return "Batteryless";
    default:return "Unknown";
    }
}
const char* fitName(Fit f){
    switch(f){
    case Fit::Invalid:return "Invalid ROM";
    case Fit::TooLarge:return "ROM too large";
    case Fit::SaveTooSmall:return "SAVE too small";
    case Fit::NeedsPatch:return "SAVE protocol mismatch";
    case Fit::Compatible:return "ROM/SAVE fit";
    default:return "Not established";
    }
}
uint32_t crc32Update(uint32_t state,const uint8_t* data,size_t n){
    static uint32_t table[256]; static bool ready=false;
    if(!ready){for(unsigned i=0;i<256;++i){uint32_t x=i;for(int b=0;b<8;++b)x=(x>>1)^((x&1)?0xedb88320u:0);table[i]=x;}ready=true;}
    while(n--)state=(state>>8)^table[(state^*data++)&255];
    return state;
}
bool validHeader(const uint8_t* p,size_t n){
    if(n<0xc0 || p[0xb2]!=0x96)return false;
    uint8_t s=0;for(unsigned i=0xa0;i<=0xbc;++i)s-=p[i];return uint8_t(s-0x19)==p[0xbd];
}
static const uint8_t maps[2][16]={{15,7,14,6,13,5,12,4,0,8,1,9,2,10,3,11},{0,8,1,9,6,14,7,15,2,10,3,11,4,12,5,13}};
static uint16_t swap01(uint16_t x){return x^(((x^(x>>1))&1)*3);}
static uint16_t swap67(uint16_t x){return x^(((x^(x>>1))&0x40)*3);}
uint16_t encode(uint16_t v,unsigned m){
    if(m==1)return swap01(v);
    if(m==6)return swap67(swap01(v));
    if(m==4)return (v&255)*0x101;
    if(m==5)return swap01((v&255)*0x101);
    if(m==2||m==3){uint16_t z=0;for(unsigned i=0;i<16;++i)z|=uint16_t((v>>i)&1)<<maps[m-2][i];return z;}
    return v;
}
uint16_t decode(uint16_t v,unsigned m){
    if(m==1||m==5)return swap01(v);
    if(m==6)return swap01(swap67(v));
    if(m==2||m==3){uint16_t z=0;for(unsigned i=0;i<16;++i)z|=uint16_t((v>>maps[m-2][i])&1)<<i;return z;}
    return v;
}
static uint16_t le16(const uint8_t* p){return uint16_t(p[0])|(uint16_t(p[1])<<8);}
Cfi parseCfi(const uint8_t* p,size_t n){
    Cfi c;
    if(n<0x2d||memcmp(p+0x10,"QRY",3)!=0)return c;
    uint8_t e=p[0x27], nr=p[0x2c];
    if(e<16||e>29||nr==0||nr>8||n<size_t(0x2d+4*nr))return c;
    c.bytes=uint32_t(1)<<e;c.commandSet=le16(p+0x13);c.count=nr;
    if(!c.commandSet||c.commandSet==0xffff)return Cfi{};
    uint16_t be=le16(p+0x2a); if(be<=16)c.bufferBytes=uint32_t(1)<<be;
    uint64_t total=0;
    for(unsigned i=0;i<nr;++i){const uint8_t* r=p+0x2d+4*i; c.regions[i].count=uint32_t(le16(r))+1;
        uint32_t z=le16(r+2);c.regions[i].bytes=z?z*256u:128u;
        total+=uint64_t(c.regions[i].count)*c.regions[i].bytes;}
    if(total!=c.bytes)return Cfi{};
    c.valid=true;return c;
}
static void reset(Bus& b,unsigned m){
    b.writeRom(0,encode(0xf0,m));b.writeRom(0,encode(0xff,m));
}
static void snapshot(Bus& b,uint16_t* w,size_t n){for(size_t i=0;i<n;++i)w[i]=b.readRom(i);}
static bool same(Bus& b,const uint16_t* w,size_t n){for(size_t i=0;i<n;++i)if(b.readRom(i)!=w[i])return false;return true;}
static uint8_t byteRom(Bus& b,uint32_t a){return uint8_t(b.readRom(a/2)>>(8*(a&1)));}
static void logBytes(Cart& cart,const char* kind,unsigned a,unsigned b,const uint8_t* data,size_t n){
    char prefix[60];snprintf(prefix,sizeof(prefix),"%s %u %u: ",kind,a,b);cart.probeLog+=prefix;
    for(size_t i=0;i<n;++i){char h[4];snprintf(h,sizeof(h),"%02X",data[i]);cart.probeLog+=h;}
    cart.probeLog+="\n";
}
static uint32_t mirror(Bus& b){
    // A hint only. Repeated filler or mirrored game contents do not prove capacity.
    const uint32_t offs[]={0xa0,0x1342,0x4212,0x13022,0x27182,0x3a104};
    for(uint32_t s=MiB;s<MaxRom;s*=2){
        bool eq=true;unsigned changes=0;uint16_t distinct[8]={};unsigned nd=0;
        for(uint32_t o:offs)for(unsigned j=0;j<16;++j){
            uint16_t x=b.readRom(o/2+j);
            if(x!=0&&x!=0xffff){++changes;if(nd<8&&std::find(distinct,distinct+nd,x)==distinct+nd)distinct[nd++]=x;}
            if(x!=b.readRom((s+o)/2+j))eq=false;
        }
        if(eq&&changes>=24&&nd>=8)return s;
    }return 0;
}
static void passiveSave(Bus& b,Cart& c){
    bool repeat=true,uniform=true,stable=true;uint8_t first=b.readSave(0x100);
    for(unsigned i=0;i<128;++i){uint32_t a=0x100+i*199;uint8_t x=b.readSave(a);if(b.readSave(a)!=x)stable=false;if(x!=first)uniform=false;if(x!=b.readSave(a+32*KiB))repeat=false;}
    c.saveHint=!stable?"unstable reads":uniform?"uniform/empty/absent":repeat?"32 KiB mirror hint":"halves differ (not proof)";
}
// Strict ASCII v1 profile format, no arbitrary bus commands or replacement of built-ins.
bool loadProfiles(FILE* fp,ExternalProfiles& result){
    result.clear(); if(!fp)return false;
    ExternalProfiles parsed; char line[160]; unsigned lines=0;
    for(;;){
        // Read actual bytes before introducing our own C-string terminator.
        // Keep the previous bound: at most 158 non-LF bytes per line.
        size_t len=0; int ch;
        while((ch=fgetc(fp))!=EOF&&ch!='\n'){
            if(ch==0||len>=sizeof(line)-2)return false;
            line[len++]=static_cast<char>(ch);
        }
        if(ch==EOF){
            if(ferror(fp))return false;
            if(!len)break;
        }
        if(++lines>128)return false;
        line[len]='\0';
        char* tok[8]={}; unsigned n=0;
        for(char* t=strtok(line," \t\r\n");t;t=strtok(nullptr," \t\r\n")){
            if(*t=='#')break;
            if(n==8)return false;
            tok[n++]=t;
        }
        if(!n)continue;
        if(n!=8||strcmp(tok[0],"AMD_LINEAR_V1")||strlen(tok[1])>31||parsed.size()>=32)return false;
        for(const char* t=tok[1];*t;++t)if(!isalnum(static_cast<unsigned char>(*t))&&*t!='_'&&*t!='-')return false;
        auto number=[](const char* t,unsigned base,unsigned max,unsigned& out){
            if(!*t||strlen(t)>8)return false;
            for(const char* p=t;*p;++p)if(!(base==16?isxdigit(static_cast<unsigned char>(*p)):isdigit(static_cast<unsigned char>(*p))))return false;
            unsigned long v=strtoul(t,nullptr,base);if(v>max)return false;out=unsigned(v);return true;
        };
        ExternalProfile p;p.name=tok[1];unsigned cap=0,sec=0;
        if(!number(tok[2],10,32,cap)||!cap||(cap&(cap-1))||!number(tok[3],10,512,sec)||sec<4||(sec&(sec-1))||sec>cap*1024)return false;
        p.bytes=cap*MiB;p.sectorBytes=sec*KiB;
        for(unsigned i=0;i<4;++i){unsigned v=0;if(strlen(tok[4+i])!=4||!number(tok[4+i],16,65535,v))return false;p.id[i]=uint16_t(v);}
        if(!p.id[0]||p.id[0]==0xffff||!p.id[1]||p.id[1]==0xffff)return false;
        for(const auto& q:parsed)if(q.name==p.name||!memcmp(q.id,p.id,sizeof(p.id)))return false;
        parsed.push_back(p);
    }
    if(ferror(fp))return false;
    result.swap(parsed);return true;
}
Cart inspect(Bus& b,bool commands,const ExternalProfiles* extra,bool sampleSave){
    Cart c;uint8_t hdr[0xc0];for(unsigned i=0;i<sizeof(hdr);++i)hdr[i]=byteRom(b,i);c.headerOk=validHeader(hdr,sizeof(hdr));
    c.mirrorHint=mirror(b);if(sampleSave)passiveSave(b,c);
    if(!commands)return c;
    c.commanded=true; uint16_t before[128];snapshot(b,before,countof(before));
    // CFI query commands are not erase/program commands. Still only for explicitly selected NOR carts.
    for(unsigned m=0;m<7&&!c.cfi.valid;++m){
        for(unsigned stride=1;stride<=2&&!c.cfi.valid;++stride){
            const uint32_t entries[]={0x55u*stride,0u};
            for(uint32_t entry:entries){
                b.writeRom(entry,encode(0x98,m));
                uint8_t q[80];for(unsigned i=0;i<sizeof(q);++i)q[i]=uint8_t(decode(b.readRom(i*stride),m));
                const bool changed=!same(b,before,countof(before));
                Cfi candidate=parseCfi(q,sizeof(q));
                if(changed)logBytes(c,"CFI mode/stride",m,stride,q,sizeof(q));
                reset(b,m);
                if(!same(b,before,countof(before))){c.restored=false;return c;}
                if(changed&&candidate.valid){candidate.encoding=m;candidate.stride=stride;c.cfi=candidate;break;}
            }
        }
    }
    // Exact raw IDs with their own unlock sequence; raw bytes preserve wiring transforms.
    // Probe only standard low-address NOR query sequences; custom/high-address boards are inventory only.
    uint16_t extraId[4]={};bool extraSeen=false;
    for(unsigned g=0;g<countof(probeSeqs);++g){
        const auto& seq=probeSeqs[g];if(seq.cmd[0].address>0x5555)continue;
        for(unsigned j=0;j<seq.count;++j)b.writeRom(seq.cmd[j].address,seq.cmd[j].value);
        uint8_t raw[64];for(unsigned j=0;j<64;++j)raw[j]=byteRom(b,j);
        uint16_t ext1=b.readRom(0xe),ext2=b.readRom(0xf);
        bool changed=!same(b,before,countof(before));
        if(changed)logBytes(c,"JEDEC group/raw",g,0,raw,sizeof(raw));
        unsigned mode=(seq.count==3&&seq.cmd[0].value>255)?4:0;
        reset(b,mode);
        if(!same(b,before,countof(before))){c.restored=false;return c;}
        if(!changed)continue;
        if(!c.idValid){c.maker=le16(raw);c.device=le16(raw+2);c.extended1=ext1;c.extended2=ext2;}
        if(g==1){extraSeen=true;extraId[0]=le16(raw);extraId[1]=le16(raw+2);extraId[2]=ext1;extraId[3]=ext2;}
        unsigned thisMatch=0;
        for(const auto& p:profiles){
            if(p.group!=g)continue;
            bool match=true;for(unsigned j=0;j<p.len;++j)if(raw[p.offsets[j]]!=p.id[j])match=false;
            if(!match)continue;
            if(c.profiles.find(std::string(p.name)+";")==std::string::npos){
                c.profiles+=std::string(p.name)+";";++c.matches;
            }
            if(!thisMatch){c.driver=p.driver;c.bufferAllowed=p.buffer;}
            else {if(c.driver!=p.driver)c.driver=NorDriver::None;c.bufferAllowed&=p.buffer;}
            ++thisMatch;c.special|=p.special;
            if(p.bytes){if(!c.profileMin||p.bytes<c.profileMin)c.profileMin=p.bytes;c.profileMax=std::max(c.profileMax,p.bytes);}
        }
        if(thisMatch){
            if(c.matches!=1){c.driver=NorDriver::None;c.bufferAllowed=false;}
            c.idValid=true;c.probeGroup=g;c.maker=le16(raw);c.device=le16(raw+2);c.extended1=ext1;c.extended2=ext2;break;
        }
    }
    if(!c.idValid&&extraSeen&&extra)for(const auto& p:*extra){
        if(memcmp(extraId,p.id,sizeof(extraId)))continue;
        c.externalProfile=true;c.idValid=true;c.matches=1;c.profiles=p.name+";";
        c.maker=extraId[0];c.device=extraId[1];c.extended1=extraId[2];c.extended2=extraId[3];
        c.probeGroup=1;c.profileMin=c.profileMax=p.bytes;
        // Recognition is not write permission. Exact direct AMD CFI and sector geometry required.
        if(c.cfi.valid&&c.cfi.commandSet==2&&c.cfi.encoding==0&&c.cfi.stride==1&&c.cfi.count==1&&c.cfi.bytes==p.bytes&&c.cfi.regions[0].bytes==p.sectorBytes)
            c.driver=NorDriver::AmdDirect;
        c.probeLog+="External profile: unvalidated hardware; word driver only.\n";break;
    }
    // Additional Intel-family device codes observed in Burn2Slot/GBABF.
    // Diagnostic-only: device code alone does not identify board geometry.
    static const uint16_t intelHints[]={0x8902,0x8904,0x887d,0x887e,0x88b0,0x88c6,0x88c4,0x880d,0x8813,0x880f,0x8812,0x8816,0x8815,0x8810,0x880e,0x8855,0x8857};
    if(!c.idValid&&c.cfi.valid&&(c.cfi.commandSet==1||c.cfi.commandSet==3)&&c.maker==0x89&&
       std::find(intelHints,intelHints+countof(intelHints),c.device)!=intelHints+countof(intelHints)){
        c.special=true;c.profiles="Intel legacy ID hint (GBABF/Burn2Slot);";
        c.probeLog+="Diagnostic hint only: geometry and algorithm not confirmed.\n";
    }
    // A size from a physical CFI chip is NOT proof of a linear board or wired address lines.
    if(c.cfi.valid){
        c.romLimit=std::min(c.cfi.bytes,MaxRom);
        if(c.profileMin)c.romLimit=std::min(c.romLimit,c.profileMin);
        c.capacityUncertain=true;
        if(c.idValid&&!c.special&&c.profileMin==c.cfi.bytes&&c.profileMax==c.cfi.bytes&&c.cfi.stride==1)
            c.capacityUncertain=false; // corroborated nominal window, not full destructive validation
    }else if(c.idValid&&c.profileMin&&c.profileMin==c.profileMax){
        c.romLimit=std::min(c.profileMin,MaxRom);c.capacityUncertain=true;
    }
    if(c.mirrorHint&&c.romLimit>c.mirrorHint){c.romLimit=c.mirrorHint;c.capacityUncertain=true;}
    return c;
}
static SaveInfo makeSave(SaveType t,uint32_t b,const char* src,bool tested=false){SaveInfo s;s.type=t;s.bytes=b;s.source=src;s.tested=tested;return s;}
static SaveInfo dbSave(const GameEntry& g){
    const SaveType types[]={SaveType::None,SaveType::Eeprom4K,SaveType::Eeprom64K,SaveType::Sram,SaveType::Flash64K,SaveType::Flash128K,SaveType::Dacs,SaveType::Sram,SaveType::Sram,SaveType::Batteryless};
    if(g.type>=countof(types))return {};
    return makeSave(types[g.type],g.saveBytes,"CRC32+length database");
}
RomInfo analyzeRom(FILE* fp,Progress cb,const char* phase,WriteStop* stop){
    RomInfo r;if(!fp||ferror(fp)||fseek(fp,0,SEEK_END))return r;long size=ftell(fp);
    if(size<0xc0||size>long(MaxRom)||fseek(fp,0,SEEK_SET))return r;
    r.bytes=uint32_t(size);uint8_t hdr[0xc0];if(fread(hdr,1,sizeof(hdr),fp)!=sizeof(hdr)||ferror(fp))return r;
    r.headerOk=validHeader(hdr,sizeof(hdr));if(!r.headerOk)return r;
    for(int i=0;i<12;++i)r.title[i]=(hdr[0xa0+i]>=32&&hdr[0xa0+i]<=126)?char(hdr[0xa0+i]):' ';
    // Do not classify bytes from a stream whose second seek failed.
    if(fseek(fp,0,SEEK_SET))return r;
    uint32_t crc=0xffffffffu;unsigned flags=0;
    struct Mark {const char* text;unsigned bit;size_t len;};
    const Mark marks[]={{"SRAM_V",1,6},{"SRAM_F_V",1,8},{"EEPROM_V",2,8},{"FLASH_V",4,7},{"FLASH512_V",4,10},{"FLASH1M_V",8,9},{"AGB_8MDACS_DL_V",16,15},{"SIIRTC_V",32,8}};
    const size_t tail=24, chunk=16384;std::vector<uint8_t> buf(chunk+tail);size_t carry=0;uint32_t read=0;
    if(cb)cb(phase,0,r.bytes);
    while(read<r.bytes){
        if(stopWrite(stop))return {};
        size_t want=std::min<size_t>(chunk,r.bytes-read), got=fread(buf.data()+carry,1,want,fp);if(got!=want||ferror(fp))return r;
        // Header/title and SAVE classification must describe the same scanned bytes.
        if(!read&&(got<sizeof(hdr)||memcmp(hdr,buf.data()+carry,sizeof(hdr)))){r.headerOk=false;return r;}
        crc=crc32Update(crc,buf.data()+carry,got);read+=got;
        size_t n=carry+got;
        for(size_t i=0;i<n;++i){if(buf[i]!='S'&&buf[i]!='E'&&buf[i]!='F'&&buf[i]!='A')continue;
            for(auto &m:marks){size_t len=m.len;if(buf[i]==m.text[0]&&i+len+3<=n&&!memcmp(buf.data()+i,m.text,len)&&buf[i+len]>='0'&&buf[i+len]<='9'&&buf[i+len+1]>='0'&&buf[i+len+1]<='9'&&buf[i+len+2]>='0'&&buf[i+len+2]<='9')flags|=m.bit;}
        }
        carry=std::min(tail,n);memmove(buf.data(),buf.data()+n-carry,carry);
        if(cb)cb(phase,read,r.bytes);
    }
    // A completion callback may cancel or the source may have grown. A
    // successful CRC of a prefix is not a successful scan of the whole file.
    if(stopWrite(stop))return {};
    if(fgetc(fp)!=EOF||ferror(fp))return r;
    r.crc=crc^0xffffffffu;r.ok=true;r.rtcHint=(flags&32)!=0;
    auto it=std::lower_bound(games,games+countof(games),r.crc,[](const GameEntry& e,uint32_t value){return e.crc<value;});
    for(;it!=games+countof(games)&&it->crc==r.crc;++it)if(it->bytes==r.bytes){r.save=dbSave(*it);r.exactDb=true;return r;}
    switch(flags&31){
    case 1:r.save=makeSave(SaveType::Sram,32*KiB,"ROM library marker");break;
    case 2:r.save=makeSave(SaveType::EepromUnknown,0,"EEPROM size not encoded");break;
    case 4:r.save=makeSave(SaveType::Flash64K,64*KiB,"ROM library marker");break;
    case 8:r.save=makeSave(SaveType::Flash128K,128*KiB,"ROM library marker");break;
    case 16:r.save=makeSave(SaveType::Dacs,MiB,"ROM library marker");break;
    default:r.save.source=(flags&31)?"conflicting ROM markers":"no marker (not proof of no save)";break;
    }return r;
}
Fit compatibility(const Cart& c,const RomInfo& r){
    if(!r.ok||!r.headerOk)return Fit::Invalid;
    if(c.romLimit&&r.bytes>c.romLimit&&!c.capacityUncertain)return Fit::TooLarge;
    if(!c.romLimit||r.bytes>c.romLimit||c.capacityUncertain||!c.restored||!c.romTest.passed)return Fit::Unknown;
    if(r.save.type==SaveType::None)return knownSaveSize(r.save)?Fit::Compatible:Fit::Unknown;
    if(!c.save.tested||r.save.type==SaveType::Unknown||r.save.type==SaveType::EepromUnknown||r.save.type==SaveType::Batteryless)return Fit::Unknown;
    if(c.save.bytes<r.save.bytes)return Fit::SaveTooSmall;
    if(c.save.type!=r.save.type)return Fit::NeedsPatch;
    return knownSaveSize(c.save)&&knownSaveSize(r.save)?Fit::Compatible:Fit::Unknown;
}
static void appendFormat(std::string& s,const char* fmt,...){
    va_list a;va_start(a,fmt);va_list copy;va_copy(copy,a);
    int len=vsnprintf(nullptr,0,fmt,a);va_end(a);
    if(len>=0){std::vector<char> buf(size_t(len)+1);vsnprintf(buf.data(),buf.size(),fmt,copy);s.append(buf.data(),size_t(len));}
    va_end(copy);
}
std::string formatReport(const Cart& c,const RomInfo* r,const char* copyInitial){
    std::string result;
    appendFormat(result,"Burn2Slot Enhanced v0.6.9 EXPERIMENTAL\nHardware validation: pending\ncommand_probe=%d\nrestored=%d\nheader_ok=%d\nmirror_hint_bytes=%lu\nCFI_valid=%d\nCFI_bytes=%lu\nCFI_command_set=%04X\nCFI_encoding=%u\nCFI_stride=%u\nCFI_buffer=%lu\n",
      c.commanded,c.restored,c.headerOk,(unsigned long)c.mirrorHint,c.cfi.valid,(unsigned long)c.cfi.bytes,c.cfi.commandSet,c.cfi.encoding,c.cfi.stride,(unsigned long)c.cfi.bufferBytes);
    for(unsigned i=0;i<c.cfi.count;++i)appendFormat(result,"CFI_region_%u=%lu x %lu\n",i,(unsigned long)c.cfi.regions[i].count,(unsigned long)c.cfi.regions[i].bytes);
    appendFormat(result,"ID_match=%d\nJEDEC_raw=%04X:%04X:%04X:%04X\nprofile_matches=%u\nprofiles=%s\nprofile_min=%lu\nprofile_max=%lu\nROM_limit=%lu\ncapacity_uncertain=%d\nspecial=%d\nSAVE_hint=%s\nSAVE_type=%s\nSAVE_bytes=%lu\nSAVE_tested=%d\nSAVE_source=%s\nSAVE_raw_id=%04X\n",
      c.idValid,c.maker,c.device,c.extended1,c.extended2,c.matches,c.profiles.c_str(),(unsigned long)c.profileMin,(unsigned long)c.profileMax,(unsigned long)c.romLimit,c.capacityUncertain,c.special,c.saveHint,saveName(c.save.type),(unsigned long)c.save.bytes,c.save.tested,c.save.source,c.save.rawId);
    appendFormat(result,"NOR_driver=%s\nprofile_external=%d\nprofile_buffer_candidate=%d\n",c.driver==NorDriver::AmdDirect?"AMD direct":c.driver==NorDriver::AmdSwap01?"AMD swap D0/D1":"none",c.externalProfile,c.bufferAllowed);
    for(unsigned i=0;i<2;++i){const auto& t=i?c.saveTest:c.romTest;const char* key=i?"SAVE":"ROM";
        appendFormat(result,"%s_test_attempted=%d\n%s_test_passed=%d\n%s_test_bytes=%lu\n%s_test_passes=%lu\n%s_test_bad_bytes=%lu\n%s_test_bad_bits=%lu\n%s_test_first_bad=%08lX\n%s_test_mirror=%lu\n%s_test_reason=%s\n",key,t.attempted,key,t.passed,key,(unsigned long)t.bytes,key,(unsigned long)t.passes,key,(unsigned long)t.badBytes,key,(unsigned long)t.badBits,key,(unsigned long)t.firstBad,key,(unsigned long)t.mirror,key,t.reason);
        appendFormat(result,"%s_elapsed_ms=%lu\n",key,(unsigned long)t.elapsedMs);
    }
    appendFormat(result,"ROM_full_test=%d\nROM_program_verified=%d\noperation=%s\n",c.fullRomTest,c.programmed,c.operation.c_str());
    appendFormat(result,"WRITE_probe=%s\nWRITE_mode=%s\nWRITE_fallback=%s\nWRITE_fallback_sector=%08lX\nWRITE_elapsed_ms=%lu\n",c.writeTrace.probe,c.writeTrace.mode,c.writeTrace.fallback,(unsigned long)c.writeTrace.fallbackSector,(unsigned long)c.writeTrace.elapsedMs);
    appendFormat(result,"SAVE_mode=%s\nSAVE_quick_bad_bytes=%lu\nSAVE_quick_first_bad=%08lX\nSAVE_full_attempted=%d\nSAVE_repeat_passed=%d\n",c.saveTrace.mode,(unsigned long)c.saveTrace.quickBadBytes,(unsigned long)c.saveTrace.quickFirstBad,c.saveTrace.fullAttempted,c.saveTrace.repeatPassed);
    appendFormat(result,"CLOCK_ok=%d\nCLOCK_sample_ms=%lu\nNOR_marker_base_word=%lu\nNOR_first_pass_skipped=%lu\n",
        c.clockOk,(unsigned long)c.clockSampleMs,(unsigned long)c.norMarkerBaseWord,(unsigned long)c.norFirstPassSkipped);
    appendFormat(result,"NOR_disjoint_markers=%d\nNOR_second_pass_no_erase=%lu\n",c.norDisjointMarkers,(unsigned long)c.norSecondPassNoErase);
    appendFormat(result,"SD_cache_mode=%s\n",c.sdCacheBypass?"bypass":"default");
    const auto& session=c.session;
    appendFormat(result,"SESSION_mode=%s\nSESSION_SD_attempted=%d\nSESSION_SD_passed=%d\nSESSION_SD_created=%u\nSESSION_SD_rechecked=%u\nSESSION_SD_ms=%lu\nSESSION_SD_last=%s\nSESSION_SD_stage=%s\nSESSION_SD_error=%d\n",
        session.mode,session.sdAttempted,session.sdPassed,session.sdCreated,session.sdVerified,
        (unsigned long)session.sdMs,session.sdFile.c_str(),session.sdStage,session.sdError);
    appendFormat(result,"SESSION_SOURCE_CLOSE=%s\nSESSION_SOURCE_CLOSE_errno=%d\n",
        session.sourceCloseAttempted?(session.sourceCloseError?"FAIL":"PASS"):"SKIP",session.sourceCloseError);
    if(!strcmp(session.mode,"quick_write")&&session.quickDirect)
        appendFormat(result,"QUICK_choice=DISCARD\nQUICK_backup=SKIP_BY_USER\n");
    if(!strcmp(session.mode,"manual_write"))
        appendFormat(result,"MANUAL_ROM_result=%s\nMANUAL_result=%s\nMANUAL_stop=%d\n",
            session.manualRomResult,session.manualResult,session.manualStop);
    const auto& init=session.saveInit;
    appendFormat(result,"SAVE_INIT_result=%s\nSAVE_INIT_stop=%d\n",
        init.attempted?(init.passed?"PASS":init.cancelled?"CANCELLED":"FAIL"):"SKIP",init.stopRequested);
    if(init.attempted&&(c.save.type==SaveType::Eeprom4K||c.save.type==SaveType::Eeprom64K))
        appendFormat(result,"EEPROM_INIT_written_bytes=%lu\nEEPROM_INIT_verified_bytes=%lu\n",
            (unsigned long)init.writtenBytes,(unsigned long)init.verifiedBytes);
    // Report describes states BEFORE its own save; receipt is only available
    // after successful sync/close/reopen. Never claim that in advance.
    result+=session.stages;
    // Explicit SaveReport re-export: retain the first attempt, never claim
    // that this new file has been stored before its receipt exists.
    if(copyInitial)appendFormat(result,"REPORT_export=copy\nREPORT_initial=%s\n",copyInitial);
    if(!strcmp(session.mode,"review")){
        appendFormat(result,"PREVIOUS_report=%s\nPREVIOUS_valid=%d\nPREVIOUS_rom_bytes=%lu\nPREVIOUS_rom_crc=%08lX\nPREVIOUS_source_matches=%d\n",
            session.priorName.c_str(),session.priorValid,(unsigned long)session.priorBytes,
            (unsigned long)session.priorCrc,session.priorMatched);
        result+=session.priorSummary;
    }
    const auto& m=c.timing;
    if(m.active){
        const char* labels[]={"SD_READ","DETECT","CHECK","SAVE","NOR","WRITE","VERIFY","INIT","READBACK"};
        for(unsigned i=0;i<9;++i)appendFormat(result,"AUTO_%s_ms=%lu\n",labels[i],(unsigned long)m.stageMs[i]);
        appendFormat(result,"AUTO_before_report_ms=%lu\nERASE_verified_count=%lu\nERASE_verified_ms=%lu\nERASE_verified_KiBs=%lu\n",
            (unsigned long)m.runMs,(unsigned long)m.erases,(unsigned long)m.eraseMs,(unsigned long)rateKiB(m.eraseBytes,m.eraseMs));
        const auto& prep=m.prep;
        if(strcmp(prep.status,"not started"))
            appendFormat(result,"NOR_PREP_status=%s\nNOR_PREP_total_ms=%lu\nNOR_PREP_erase_ms=%lu\nNOR_PREP_blank_ms=%lu\nNOR_PREP_mark_ms=%lu\nNOR_PREP_verify_ms=%lu\nNOR_PREP_other_ms=%lu\nNOR_PREP_verified_erases=%lu\n",
                prep.status,(unsigned long)prep.total(),(unsigned long)prep.eraseMs,(unsigned long)prep.blankMs,
                (unsigned long)prep.markMs,(unsigned long)prep.verifyMs,(unsigned long)prep.otherMs,(unsigned long)prep.verifiedErases);
        if(r)appendFormat(result,"SD_analysis_KiBs=%lu\nWRITE_effective_KiBs=%lu\nREADBACK_KiBs=%lu\n",
            (unsigned long)rateKiB(r->bytes,m.readMs),(unsigned long)(c.programmed?rateKiB(r->bytes,m.stageMs[5]):0),
            (unsigned long)rateKiB(c.readback.checkedBytes,m.stageMs[8]));
    }
    const auto& rb=c.readback;
    appendFormat(result,"READBACK_attempted=%d\nREADBACK_complete=%d\nREADBACK_passed=%d\nREADBACK_expected_bytes=%lu\nREADBACK_checked_bytes=%lu\nREADBACK_expected_crc=%08lX\nREADBACK_file_crc=%08lX\nREADBACK_cart_crc=%08lX\nREADBACK_bad_bytes=%lu\nREADBACK_first_bad=%08lX\nREADBACK_reason=%s\n",rb.attempted,rb.complete,rb.passed,(unsigned long)rb.expectedBytes,(unsigned long)rb.checkedBytes,(unsigned long)rb.expectedCrc,(unsigned long)rb.fileCrc,(unsigned long)rb.cartCrc,(unsigned long)rb.badBytes,(unsigned long)rb.firstBad,rb.reason);
    appendFormat(result,"ui_single=%d\nui_russian=%d\nui_switches=%u\n",c.uiSingle,c.uiRussian,c.uiSwitches);
    appendFormat(result,"\nPROBE_LOG\n%s\n",c.probeLog.c_str());
    if(r)appendFormat(result,"ROM_file_bytes=%lu\nROM_crc=%08lX\nROM_save=%s\nROM_save_bytes=%lu\nROM_save_source=%s\nROM_RTC_hint=%d\ncompatibility=%s\n",(unsigned long)r->bytes,(unsigned long)r->crc,saveName(r->save.type),(unsigned long)r->save.bytes,r->save.source,r->rtcHint,fitName(compatibility(c,*r)));
    result+="\n";
    auto bodyCrc=crc32Update(0xffffffffu,(const uint8_t*)result.data(),result.size())^0xffffffffu;
    appendFormat(result,"BODY_CRC32=%08lX\nREPORT_END\n",(unsigned long)bodyCrc);
    return result;
}
bool exportReport(FILE* f,const Cart& c,const RomInfo* r){
    if(!f)return false;
    auto s=formatReport(c,r);
    return fwrite(s.data(),1,s.size(),f)==s.size()&&fflush(f)==0&&!ferror(f);
}
}
