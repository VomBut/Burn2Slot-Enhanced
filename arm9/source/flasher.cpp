// SPDX-License-Identifier: GPL-3.0-or-later
#include "flasher.h"
#include <algorithm>
#include <vector>
#include <cstring>
namespace b2se {
bool canTestNor(const Cart& c){
    bool ordinary=c.driver!=NorDriver::None&&c.matches==1;
    return c.commanded&&c.restored&&c.idValid&&ordinary&&c.cfi.valid&&
        c.cfi.commandSet==2&&c.cfi.count==1&&c.cfi.stride==1&&
        ((c.driver==NorDriver::AmdDirect&&c.probeGroup==1)||(c.driver==NorDriver::AmdSwap01&&c.probeGroup==2))&&c.cfi.encoding==unsigned(c.probeGroup-1)&&
        c.cfi.bytes<=MaxRom&&c.profileMin&&c.romLimit&&
        c.cfi.regions[0].bytes>=4096&&c.cfi.regions[0].bytes<=512*KiB&&
        !(c.cfi.regions[0].bytes&(c.cfi.regions[0].bytes-1))&&
        uint64_t(c.cfi.regions[0].count)*c.cfi.regions[0].bytes==c.cfi.bytes&&
        c.romLimit%c.cfi.regions[0].bytes==0&&c.romLimit<=c.cfi.bytes&&c.romLimit<=c.profileMin;
}
// Physical CFI size controls the EEPROM overlap even if a profile or
// mirror reduced romLimit. None describes the game, never the board.
bool norWindowSafe(const Cart& c){
    if(c.cfi.bytes!=MaxRom)return c.cfi.bytes>0&&c.cfi.bytes<MaxRom;
    const auto& t=c.saveTest;
    const auto type=c.save.type;
    return (type==SaveType::Sram||type==SaveType::Flash64K||type==SaveType::Flash128K)&&
        canClearSave(c.save)&&t.attempted&&t.passed&&t.bytes==c.save.bytes&&
        !t.badBytes&&!t.badBits;
}
bool canProgram(const Cart& c,const RomInfo& r){
    return canTestNor(c)&&norWindowSafe(c)&&c.romTest.passed&&c.romTest.bytes==c.romLimit&&
        !c.capacityUncertain&&compatibility(c,r)==Fit::Compatible&&!r.rtcHint;
}
bool canBuffer(const Cart& c){
    // Exact standard 0x25/0x29 sequences in supplied FlashGBX configs.
    // Unswapped commands only until byte-count wiring tested on hardware.
    const auto n=c.cfi.bufferBytes;
    return canTestNor(c)&&c.probeGroup==1&&n>=16&&n<=512&&!(n&(n-1))&&
        c.bufferAllowed;
}
// Exclusive buckets. Sample only at phase boundaries, never within a
// command/poll sequence. Flush the active bucket on every early return.
class PrepClock {
    Bus& bus;
    NorPrep* stats;
    const MemoryTest& test;
    const WriteStop* stop;
    uint32_t last=0;
    uint32_t NorPrep::*bucket=&NorPrep::otherMs;
public:
    PrepClock(Bus& b,Metrics* m,const MemoryTest& t,const WriteStop* s):
        bus(b),stats(m?&m->prep:nullptr),test(t),stop(s){
        if(stats){*stats={};last=bus.clockMs();}
    }
    void phase(uint32_t NorPrep::*next){
        if(!stats||next==bucket)return;
        const auto now=bus.clockMs();
        (stats->*bucket)+=now-last;
        last=now;bucket=next;
    }
    void verified(){if(stats)++stats->verifiedErases;}
    ~PrepClock(){
        if(!stats)return;
        phase(nullptr);
        stats->status=test.passed?"complete":stop&&stop->stopped?"cancelled":"failed";
    }
};
class Nor {
    Bus& b;unsigned enc;Metrics* metrics;
public:
    Nor(Bus& bus,unsigned e,Metrics* m=nullptr):b(bus),enc(e),metrics(m){}
    void cmd(uint32_t w,uint16_t v){b.writeRom(w,encode(v,enc));}
    void unlock(){cmd(0x555,0xaa);cmd(0x2aa,0x55);}
    void reset(){cmd(0,0xf0);}
    bool wait(uint32_t w,uint16_t v,unsigned budget){
        while(budget--){if(b.readRom(w)==v&&b.readRom(w)==v&&b.readRom(w)==v&&b.readRom(w)==v)return true;}return false;
    }
    bool erase(uint32_t byte,uint32_t size,PrepClock* prep=nullptr){
        if(prep)prep->phase(&NorPrep::eraseMs);
        uint32_t start=metrics?b.clockMs():0;
        unlock();cmd(0x555,0x80);unlock();cmd(byte/2,0x30);
        if(!wait(byte/2,0xffff,0x1000000)){reset();return false;}
        reset();
        if(prep)prep->phase(&NorPrep::blankMs);
        if(!b.matchesRom(byte/2,size/2,nullptr))return false;
        if(prep)prep->verified();
        if(metrics){metrics->eraseMs+=b.clockMs()-start;metrics->eraseBytes+=size;++metrics->erases;}
        return true;
    }
    bool buffer(uint32_t w,uint32_t sectorWord,const uint8_t* bytes,uint32_t count){
        if(!count||count%2||count>512)return false;
        unlock();cmd(sectorWord,0x25);cmd(sectorWord,uint16_t(count/2-1));
        for(uint32_t i=0;i<count;i+=2)b.writeRom(w+i/2,uint16_t(bytes[i])|uint16_t(bytes[i+1])<<8);
        cmd(sectorWord,0x29);
        uint16_t last=uint16_t(bytes[count-2])|uint16_t(bytes[count-1])<<8;
        if(!wait(w+count/2-1,last,0x100000)){reset();return false;}
        return true;
    }
    bool write(uint32_t w,uint16_t v){
        if(v==0xffff)return b.readRom(w)==v;
        unlock();cmd(0x555,0xa0);b.writeRom(w,v);
        if(!wait(w,v,0x10000)){reset();return false;}return true;
    }
};
static void diff(MemoryTest& t,uint32_t addr,uint16_t e,uint16_t got){
    uint16_t d=e^got;if(!d)return;
    t.badBytes+=bool(d&255)+bool(d&0xff00);t.firstBad=std::min(t.firstBad,addr+(!(d&255)));
    while(d){++t.badBits;d&=d-1;}
}
static uint16_t marker(uint32_t sectorIndex,unsigned pass){return uint16_t((0x5400u|sectorIndex)^(pass?0xffff:0));}
struct Site {uint32_t offset;uint16_t value;};
static std::vector<Site> markerSites(uint32_t words,uint32_t index,unsigned pass){
    const uint32_t high=words-1;
    std::vector<Site> v;
    const uint32_t base=pass?high:0;
    v.push_back({base,marker(index,pass)});
    v.push_back({base^1u,uint16_t(~marker(index,pass))});
    for(uint32_t bit=2,j=0;bit<words;bit*=2,++j)
        v.push_back({base^bit,uint16_t((0x3900u|j)^(pass?0xffffu:0u))});
    return v;
}
static uint16_t fullPattern(uint32_t w,unsigned p){
    // Separate low and high address bits, plus their complements and fixed patterns.
    // Two 16-bit words of address information cover every mapped word in six passes.
    switch(p){case 0:return 0x5555;case 1:return 0xaaaa;case 2:return w;case 3:return ~w;case 4:return w>>16;default:return ~(w>>16);}
}
// XOR with the last word mirrors every walking address bit, including bit
// zero (complementary pair). Test both orientations without writing first.
static bool markerSitesBlank(Bus& b,uint32_t start,uint32_t sector,uint32_t base){
    auto blank=[&](uint32_t off){uint32_t w=start/2+(base^(off/2));return b.readRom(w)==0xffff&&b.readRom(w)==0xffff;};
    if(!blank(0)||!blank(2))return false;
    for(uint32_t off=4;off<sector;off*=2)if(!blank(off))return false;
    return true;
}
bool testNor(Bus& b,Cart& c,bool full,Progress cb,Metrics* metrics,bool lean,WriteStop* stop,NorProgress detail){
    if(metrics)metrics->prep={};
    c.romTest=MemoryTest{};auto& t=c.romTest;t.attempted=true;c.fullRomTest=false;c.programmed=false;c.norMarkerBaseWord=0;c.norFirstPassSkipped=0;c.norDisjointMarkers=false;c.norSecondPassNoErase=0;
    if(!canTestNor(c)){t.reason="unsupported NOR geometry/algorithm";return false;}
    if(!norWindowSafe(c)){t.reason="32 MiB: SAVE mapping unverified";return false;}
    c.capacityUncertain=true;
    Nor n(b,c.probeGroup-1,metrics);
    uint32_t sector=c.cfi.regions[0].bytes, limit=std::min(c.cfi.bytes,c.profileMin);
    // A passive mirror hint is not authoritative; test the whole safe CFI/profile intersection.
    if(limit>MaxRom||limit%sector||limit/sector>1024){t.reason="unsupported marker geometry";return false;}
    uint32_t sectors=limit/sector, found=0;
    PrepClock timer(b,full?nullptr:metrics,t,stop);
    timer.phase(&NorPrep::verifyMs);
    lean=lean&&!full;
    uint32_t base=0;
    if(lean){
        uint32_t lo=0,hi=0;
        for(uint32_t i=0;i<sectors;++i){
            lo+=markerSitesBlank(b,i*sector,sector,0);
            hi+=markerSitesBlank(b,i*sector,sector,sector/2-1);
        }
        if(hi>lo)base=sector/2-1;
    }
    c.norMarkerBaseWord=base;
    auto site=[&](uint32_t a,uint32_t off){return a/2+(base^(off/2));};
    for(unsigned p=0;p<2;++p){
        const NorStep step=p?NorStep::EraseSecond:NorStep::MarkFirst;
        timer.phase(&NorPrep::otherMs);
        if(detail)detail(step,0,sectors);
        for(uint32_t i=0;i<sectors;++i){
            if(stopWrite(stop)){n.reset();t.reason="NOR cancelled";return false;}
            uint32_t a=i*sector;
            // Pass two ALWAYS erases and checks every word in each sector.
            // Pass one needs only the exact marker sites to start erased.
            timer.phase(&NorPrep::verifyMs);
            bool skip=lean&&p==0&&markerSitesBlank(b,a,sector,base);
            if(skip)++c.norFirstPassSkipped;
            if(!skip&&!n.erase(a,sector,&timer)){
                t.firstBad=a;t.reason="NOR marker erase/program failed";n.reset();return false;
            }
            timer.phase(&NorPrep::markMs);
            if(!n.write(site(a,0),marker(i,p))||!n.write(site(a,2),uint16_t(~marker(i,p)))){
                t.firstBad=a;t.reason="NOR marker erase/program failed";n.reset();return false;
            }
            // Walking address lines inside each sector, unique pair at each used offset.
            for(uint32_t off=4,j=0;off<sector;off*=2,++j){
                uint16_t v=uint16_t((0x3900|j)^(p?0xffff:0));
                if(!n.write(site(a,off),v)){t.firstBad=2*site(a,off);t.reason="NOR address marker failed";return false;}
            }
            timer.phase(&NorPrep::otherMs);
            if(detail)detail(step,i+1,sectors);
            if(cb)cb("NOR MARK",p*sectors+i+1,2*sectors);
        }
        if(detail)detail(NorStep::Mapping,0,0);
        timer.phase(&NorPrep::verifyMs);
        // Exact modulo alias models only. No inference based on weak similarity.
        uint32_t cap=0;
        for(uint32_t possible=1;possible<=sectors;possible*=2){
            if(sectors%possible)continue;
            bool match=true;
            for(uint32_t i=0;i<sectors&&match;++i){
                uint32_t last=i%possible+sectors-possible;uint16_t v=marker(last,p);
                if(b.readRom(site(i*sector,0))!=v||b.readRom(site(i*sector,2))!=uint16_t(~v))match=false;
                for(uint32_t off=4,j=0;off<sector&&match;off*=2,++j)
                    if(b.readRom(site(i*sector,off))!=uint16_t((0x3900|j)^(p?0xffff:0)))match=false;
            }
            if(match){cap=possible*sector;break;}
        }
        if(!cap||(found&&found!=cap)){t.reason="NOR non-linear or inconsistent markers";return false;}
        found=cap;++t.passes;
    }
    t.bytes=found;t.mirror=found<limit?found:0;
    // Read-only check above validated range, informative only (no programming beyond CFI).
    if(!t.mirror&&found<MaxRom){
        bool alias=true;for(uint32_t i=0;i<found/sector&&i*sector+found<MaxRom;++i)
            for(unsigned j=0;j<2;++j)if(b.readRom(site(i*sector+found,2*j))!=b.readRom(site(i*sector,2*j)))alias=false;
        if(alias)t.mirror=found;
    }
    if(full){
        for(unsigned p=0;p<6;++p){
            for(uint32_t pos=0;pos<found;pos+=sector){
                if(!n.erase(pos,sector)){t.reason="NOR full erase failed";t.firstBad=pos;return false;}
                for(uint32_t off=0;off<sector;off+=2){uint32_t w=(pos+off)/2;
                    if(!n.write(w,fullPattern(w,p))){t.reason="NOR full write failed";t.firstBad=pos+off;return false;}}
                if(cb)cb("NOR FULL W",p*found+pos+sector,6*found);
            }
            for(uint32_t pos=0;pos<found;pos+=sector){
                for(uint32_t off=0;off<sector;off+=2){uint32_t w=(pos+off)/2;diff(t,pos+off,fullPattern(w,p),b.readRom(w));}
                if(cb)cb("NOR FULL R",p*found+pos+sector,6*found);
            }
            ++t.passes;if(t.badBytes){t.reason="NOR full verify mismatch";return false;}
        }
        c.fullRomTest=true;
    }
    c.romLimit=found;c.capacityUncertain=false;t.passed=true;
    t.reason=full?"NOR full six patterns OK":"NOR address markers OK; not full cell test";
    return true;
}
// Auto-only one-erase address test. Each marker word is programmed once
// from FFFF; the two disjoint walking sets use complementary data. This
// is NOT the manual test which inverts data at the same physical sites.
bool testNorAuto(Bus& b,Cart& c,Progress cb,Metrics* metrics,WriteStop* stop,NorProgress detail){
    if(metrics)metrics->prep={};
    c.romTest={};auto& t=c.romTest;t.attempted=true;
    c.fullRomTest=false;c.programmed=false;c.capacityUncertain=true;
    c.norMarkerBaseWord=0;c.norFirstPassSkipped=0;
    c.norDisjointMarkers=true;c.norSecondPassNoErase=0;
    if(!canTestNor(c)){t.reason="unsupported NOR geometry/algorithm";return false;}
    if(!norWindowSafe(c)){t.reason="32 MiB: SAVE mapping unverified";return false;}
    const uint32_t sector=c.cfi.regions[0].bytes,limit=std::min(c.cfi.bytes,c.profileMin);
    if(limit>MaxRom||limit%sector||limit/sector>1024){t.reason="unsupported marker geometry";return false;}
    const uint32_t sectors=limit/sector,words=sector/2,high=words-1;
    // Both sets are complete walking-address stars; disjoint for >= 4KiB.
    auto sites=[&](uint32_t index,unsigned pass){return markerSites(words,index,pass);};
    // Check disjointness explicitly, even if accepted geometry is extended.
    for(auto a:sites(0,0))for(auto z:sites(0,1))if(a.offset==z.offset){
        t.reason="NOR test marker sets overlap";return false;
    }
    Nor n(b,c.probeGroup-1,metrics);
    PrepClock timer(b,metrics,t,stop);
    if(detail)detail(NorStep::EraseMark,0,sectors);
    // At least one actual erase, with EVERY word checked blank, per logical
    // sector. Never infer blankness from only marker words.
    for(uint32_t i=0;i<sectors;++i){
        if(stopWrite(stop)){n.reset();t.reason="NOR cancelled";return false;}
        uint32_t pos=i*sector;
        if(!n.erase(pos,sector,&timer)){t.firstBad=pos;t.reason="NOR first erase failed";return false;}
        timer.phase(&NorPrep::markMs);
        for(auto s:sites(i,0))if(!n.write(pos/2+s.offset,s.value)){
            t.firstBad=pos+2*s.offset;t.reason="NOR first marker failed";n.reset();return false;
        }
        timer.phase(&NorPrep::otherMs);
        if(detail)detail(NorStep::EraseMark,i+1,sectors);
        if(cb)cb("NOR MARK",i+1,3*sectors);
    }
    if(detail)detail(NorStep::Mapping,0,0);
    timer.phase(&NorPrep::verifyMs);
    uint32_t physical=0;
    // Determine exact modulo mapping before making any decision to omit
    // duplicate writes into aliased sectors. Check ALL logical first markers.
    for(uint32_t possible=1;possible<=sectors;possible*=2){
        if(sectors%possible)continue;
        bool match=true;
        for(uint32_t i=0;i<sectors&&match;++i)
            for(auto s:sites(i%possible+sectors-possible,0))
                if(b.readRom(i*words+s.offset)!=s.value){match=false;break;}
        if(match){physical=possible;break;}
    }
    if(!physical){t.reason="NOR non-linear first markers";return false;}
    t.passes=1;
    // Validate each alias's second-set sites before writing anything there.
    // Each physical site must still be blank; no reprogramming NOR words.
    // Fail rather than assume the first set proved every address.
    for(uint32_t i=0;i<sectors;++i)for(auto s:sites(i%physical+sectors-physical,1)){
        uint32_t w=i*words+s.offset;
        if(b.readRom(w)!=0xffff||b.readRom(w)!=0xffff){
            t.firstBad=w*2;t.reason="NOR second marker site not blank";return false;
        }
    }
    timer.phase(&NorPrep::otherMs);
    if(detail)detail(NorStep::MarkSecond,0,physical);
    // One write per proven physical sector. All logical aliases are checked
    // again below for the *same* modulo mapping, both sets, and blank remainder.
    for(uint32_t i=0;i<physical;++i){
        if(stopWrite(stop)){n.reset();t.reason="NOR cancelled";return false;}
        timer.phase(&NorPrep::markMs);
        for(auto s:sites(i+sectors-physical,1))if(!n.write(i*words+s.offset,s.value)){
            t.firstBad=2*(i*words+s.offset);t.reason="NOR second marker failed";n.reset();return false;
        }
        timer.phase(&NorPrep::otherMs);
        ++c.norSecondPassNoErase;
        if(detail)detail(NorStep::MarkSecond,i+1,physical);
        if(cb)cb("NOR MARK",sectors+(i+1)*sectors/physical,3*sectors);
    }
    if(detail)detail(NorStep::Verify,0,sectors);
    // Re-verify both marker sets + every other word in EVERY logical sector.
    // Catches wrong aliasing, collateral programming and first marker damage.
    std::vector<uint16_t> expected(words,0xffff);
    for(uint32_t i=0;i<sectors;++i){
        if(stopWrite(stop)){n.reset();t.reason="NOR cancelled";return false;}
        timer.phase(&NorPrep::verifyMs);
        const uint32_t last=i%physical+sectors-physical;
        auto a=sites(last,0),z=sites(last,1);
        for(auto s:a)expected[s.offset]=s.value;
        for(auto s:z)expected[s.offset]=s.value;
        MarkerFailure failure;
        if(!b.matchesMarkers(i*words,words,expected.data(),failure)){
            if(failure.offset>=words){t.reason="NOR verification range invalid";return false;}
            diff(t,2*(i*words+failure.offset),expected[failure.offset],failure.actual);
            t.reason="NOR joint marker/blank verify failed";return false;
        }
        for(auto s:a)expected[s.offset]=0xffff;
        for(auto s:z)expected[s.offset]=0xffff;
        timer.phase(&NorPrep::otherMs);
        if(detail)detail(NorStep::Verify,i+1,sectors);
        if(cb)cb("NOR MARK",2*sectors+i+1,3*sectors);
    }
    timer.phase(&NorPrep::verifyMs);
    const uint32_t found=physical*sector;
    t.passes=2;t.bytes=found;t.mirror=found<limit?found:0;
    if(!t.mirror&&found<MaxRom){
        bool alias=true;
        for(uint32_t i=0;i<physical&&i*sector+found<MaxRom;++i)
            for(unsigned j=0;j<2;++j)
                if(b.readRom((i+physical)*words+(high^j))!=b.readRom(i*words+(high^j)))alias=false;
        if(alias)t.mirror=found;
    }
    // The same independent nonuniform word pair used by the buffer guard.
    c.norMarkerBaseWord=high;c.romLimit=found;c.capacityUncertain=false;t.passed=true;
    t.reason="NOR disjoint complementary address markers and blank remainder OK; not full cell test";
    return true;
}
static uint16_t wordAt(const std::vector<uint8_t>& buf,uint32_t i){
    return uint16_t(buf[i])|uint16_t(buf[i+1])<<8;
}
// After a timeout, never erase blindly. Require two complete stable read-array
// matches against known nonuniform pre-command data before permitting fallback.
static bool sectorMatches(Bus& b,uint32_t pos,const std::vector<uint8_t>& buf,uint32_t prefix){
    for(uint32_t i=0;i<buf.size();i+=2)
        if(b.readRom((pos+i)/2)!=(i<prefix?wordAt(buf,i):0xffff))return false;
    return true;
}
enum class ProbeResult { Fast, Slow, Stop };
static ProbeResult probeBuffer(Bus& b,Nor& n,uint32_t sector,uint32_t chunk,WriteTrace& t,bool fresh,WriteStop* stop){
    t.probe="probe started";
    std::vector<uint8_t> before(sector,0xff),pattern(chunk);
    uint32_t positions[]={chunk,sector/2,sector-2*chunk};
    if(fresh){
        // Only after the exact 16 MiB quick test, with no alias inside the
        // tested window. Rebuild sector zero from the two independent sets.
        for(unsigned pass=0;pass<2;++pass)for(auto site:markerSites(sector/2,0,pass)){
            before[site.offset*2]=uint8_t(site.value);
            before[site.offset*2+1]=uint8_t(site.value>>8);
        }
        positions[0]=3*chunk;positions[1]=sector/2+3*chunk;positions[2]=sector-4*chunk;
        for(auto pos:positions)for(uint32_t i=0;i<chunk;++i)
            if(before[pos+i]!=0xff){t.probe="probe overlaps marker";return ProbeResult::Stop;}
        if(!sectorMatches(b,0,before,sector)||!sectorMatches(b,0,before,sector)){
            t.probe="NOR markers changed before probe";return ProbeResult::Stop;
        }
    }else{
        if(!n.erase(0,sector)){
            t.probe="probe erase/word guard failed";return ProbeResult::Stop;
        }
        if(stopWrite(stop)){n.reset();t.probe="write cancelled";return ProbeResult::Stop;}
        if(!n.write(0,0x36c9)){
            t.probe="probe erase/word guard failed";return ProbeResult::Stop;
        }
        if(stopWrite(stop)){n.reset();t.probe="write cancelled";return ProbeResult::Stop;}
        if(!n.write(sector/2-1,0xa53c)){
            t.probe="probe erase/word guard failed";return ProbeResult::Stop;
        }
        before[0]=0xc9;before[1]=0x36;before[sector-2]=0x3c;before[sector-1]=0xa5;
    }
    for(uint32_t pos:positions){
        // Only poll between verified commands, never inside a NOR transaction.
        if(stopWrite(stop)){n.reset();t.probe="write cancelled";return ProbeResult::Stop;}
        for(uint32_t i=0;i<chunk;++i)pattern[i]=uint8_t(0x5a^(i*37u)^(pos/chunk));
        // The poll word must be non-FFFF, including for an ignored buffer command.
        pattern[chunk-2]=0x69;pattern[chunk-1]=0x96;
        bool ready=n.buffer(pos/2,0,pattern.data(),chunk);
        n.reset();
        if(!ready){
            if(sectorMatches(b,0,before,sector)&&sectorMatches(b,0,before,sector)){
                t.probe="buffer ignored; pre-probe data restored";t.fallback="probe ignored";t.fallbackSector=0;return ProbeResult::Slow;
            }
            t.probe="buffer probe timeout; state unproven";return ProbeResult::Stop;
        }
        std::copy(pattern.begin(),pattern.end(),before.begin()+pos);
        if(!sectorMatches(b,0,before,sector)){
            // A completed command gave incorrect data. Verify the two known
            // word-programmed guards still read stably before restarting by word.
            for(unsigned pass=0;pass<4;++pass)
                if(b.readRom(0)!=wordAt(before,0)||b.readRom(sector/2-1)!=wordAt(before,sector-2)){
                    t.probe="probe guard damaged; stop";return ProbeResult::Stop;
                }
            // Neither probe may erase evidence of a write outside this chunk.
            for(uint32_t i=0;i<sector;i+=2)
                if((i<pos||i>=pos+chunk)&&b.readRom(i/2)!=wordAt(before,i)){
                    t.probe="probe changed unrelated data";return ProbeResult::Stop;
                }
            t.probe="buffer contents mismatch";t.fallback="probe mismatch";t.fallbackSector=0;return ProbeResult::Slow;
        }
    }
    t.probe=fresh?"three full buffers verified on NOR markers":"three full buffers verified";return ProbeResult::Fast;
}
// A separate sector supplies nonuniform read-array evidence. Captured before
// the current erase and checked after a failed buffer command.
struct ReadGuard {
    uint32_t w=0;uint16_t a=0xffff,z=0xffff;bool valid=false;
    ReadGuard(Bus& b,uint32_t pos,uint32_t sector,uint32_t limit,bool enabled,uint32_t markerBase){
        if(!enabled||limit<=sector)return;
        w=(pos+sector<limit?pos+sector:0)/2+(markerBase&~1u);
        a=b.readRom(w);z=b.readRom(w+1);
        valid=a!=z&&b.readRom(w)==a&&b.readRom(w+1)==z;
    }
    bool matches(Bus& b)const{
        if(!valid)return false;
        for(unsigned i=0;i<4;++i)if(b.readRom(w)!=a||b.readRom(w+1)!=z)return false;
        return true;
    }
};
// Manual admission is based on a previous destructive NOR test. Re-read its
// address patterns before sending even query commands to a possible replacement.
// This detects changed evidence, not two indistinguishable physical boards.
static bool manualMarkers(Bus& b,const Cart& c){
    const uint32_t sector=c.cfi.regions[0].bytes,words=sector/2;
    const uint32_t limit=std::min(c.cfi.bytes,c.profileMin);
    const uint32_t sectors=limit/sector,physical=c.romLimit/sector;
    if(!physical||limit%sector||sectors>1024||sectors%physical||
       !c.romTest.attempted||c.romTest.passes!=(c.fullRomTest?8u:2u)||
       (c.norMarkerBaseWord!=0&&c.norMarkerBaseWord!=words-1))return false;
    for(uint32_t i=0;i<sectors;++i){
        const uint32_t last=i%physical+sectors-physical;
        for(unsigned pass=c.norDisjointMarkers?0:1;pass<2;++pass){
            for(auto s:markerSites(words,last,pass)){
                // Legacy pass two can use either end of the sector.
                if(pass&&!c.norMarkerBaseWord)s.offset^=words-1;
                const uint32_t w=i*words+s.offset;
                const uint16_t want=c.fullRomTest?fullPattern(w%(c.romLimit/2),5):s.value;
                if(b.readRom(w)!=want||b.readRom(w)!=want)return false;
            }
        }
    }
    return true;
}
static bool manualCurrent(Bus& b,const Cart& c){
    if(!manualMarkers(b,c))return false;
    // Reuse the existing ID/CFI decoder. No SAVE sampling or active SAVE test.
    ExternalProfiles extra;
    if(c.externalProfile)extra.push_back({"manual",c.profileMin,c.cfi.regions[0].bytes,
        {c.maker,c.device,c.extended1,c.extended2}});
    const Cart now=inspect(b,true,extra.empty()?nullptr:&extra,false);
    return canTestNor(now)&&now.driver==c.driver&&now.probeGroup==c.probeGroup&&
        now.externalProfile==c.externalProfile&&now.maker==c.maker&&now.device==c.device&&
        now.extended1==c.extended1&&now.extended2==c.extended2&&
        now.profileMin==c.profileMin&&now.profileMax==c.profileMax&&
        now.cfi.bytes==c.cfi.bytes&&now.cfi.regions[0].bytes==c.cfi.regions[0].bytes&&
        now.cfi.bufferBytes==c.cfi.bufferBytes&&(!c.bufferAllowed||now.bufferAllowed)&&
        manualMarkers(b,c);
}
static bool programRomImpl(Bus& b,const Cart& c,FILE* fp,const RomInfo& r,Progress cb,const char*& reason,bool buffered,QuickObserver observer,WriteTrace* adaptive,Metrics* metrics,WriteStop* stop,bool fresh,bool manual){
    if(adaptive)*adaptive=WriteTrace{};
    reason="preflight rejected";if(!fp||!canProgram(c,r)||(buffered&&!canBuffer(c)))return false;
    RomInfo re=analyzeRom(fp,cb,"CHECK ROM",stop);
    if(stopWrite(stop)){reason="write cancelled";return false;}
    if(!re.ok||re.bytes!=r.bytes||re.crc!=r.crc||re.save.type!=r.save.type||re.save.bytes!=r.save.bytes||!canProgram(c,re)||fseek(fp,0,SEEK_SET))return false;
    Nor n(b,c.probeGroup-1,metrics);
    const uint32_t sector=c.cfi.regions[0].bytes,end=((r.bytes+sector-1)/sector)*sector;
    if(end>c.romLimit)return false;
    std::vector<uint8_t> buf(sector);
    auto cancelled=[&](){
        if(!stopWrite(stop))return false;
        n.reset();reason="write cancelled";return true;
    };
    // The buffer probe itself erases sector zero. Check after the last
    // progress callback and, for word writes, after the first SD read.
    bool pending=manual;
    auto admitted=[&](){
        if(!pending)return true;
        if(!manualCurrent(b,c)){
            if(stop)stop->norChanged=true;
            reason="NOR changed; restart diagnostics";
            return false;
        }
        pending=false;
        return true;
    };
    if(adaptive){
        buffered=false;
        if(canBuffer(c)){
            if(cb)cb("BUFFER PROBE",0,1);
            if(cancelled())return false;
            if(!admitted())return false;
            auto probe=probeBuffer(b,n,sector,c.cfi.bufferBytes,*adaptive,fresh,stop);
            if(probe==ProbeResult::Stop){reason=adaptive->probe;return false;}
            if(cancelled())return false;
            buffered=probe==ProbeResult::Fast;
        }else adaptive->probe="not supported by profile/CFI";
        adaptive->mode=buffered?"buffered":"word";
    }
    if(cb)cb("WRITE",0,end);
    for(uint32_t pos=0;pos<end;pos+=sector){
        if(cancelled())return false;
        uint32_t count=std::min(sector,r.bytes-pos);
        std::fill(buf.begin(),buf.end(),0xff);
        if(fread(buf.data(),1,count,fp)!=count||ferror(fp)){reason="SD read failed";return false;}
        // Validate the expected end before erasing the last sector. The
        // later seek/verify checks the stream again after all writes.
        if(pos+count==r.bytes&&(fgetc(fp)!=EOF||ferror(fp))){
            reason="source length changed or read error during write";return false;
        }
        bool verified=false;
        ReadGuard guard(b,pos,sector,c.romLimit,adaptive&&buffered,c.norMarkerBaseWord);
        // At most 3 attempts. A timeout is not a verified ready state: abort, never retry blindly.
        for(unsigned attempt=0;attempt<3&&!verified;++attempt){
            if(cancelled())return false;
            if(!admitted())return false;
            if(!n.erase(pos,sector)){reason="erase failed; stop";return false;}
            bool restartWord=false;
            if(buffered){
                for(uint32_t i=0;i<sector;i+=c.cfi.bufferBytes){
                    if(i%4096==0&&cancelled())return false;
                    uint32_t size=c.cfi.bufferBytes;
                    while(size&&buf[i+size-1]==255&&buf[i+size-2]==255)size-=2;
                    if(!size)continue;
                    if(!n.buffer((pos+i)/2,pos/2,buf.data()+i,size)){
                        // An ignored command can be retried only when the known
                        // prefix, erased remainder AND independent guard agree.
                        if(adaptive&&guard.matches(b)&&sectorMatches(b,pos,buf,i)&&sectorMatches(b,pos,buf,i)){
                            adaptive->fallback="buffer ignored during write";restartWord=true;break;
                        }
                        reason="buffer program timeout; state unproven; stop";return false;
                    }
                    if(cb&&i%16384==0)cb("WRITE",pos+i,end);
                }
            }else for(uint32_t i=0;i<sector;i+=2){uint16_t v=uint16_t(buf[i])|uint16_t(buf[i+1])<<8;
                if(i%4096==0&&cancelled())return false;
                if(!n.write((pos+i)/2,v)){reason="program timeout; stop";return false;}
                if(cb&&i%16384==0)cb("WRITE",pos+i,end);}
            n.reset();
            verified=b.matchesRom(pos/2,sector/2,buf.data())&&!restartWord;
            if(adaptive&&buffered&&!verified){
                if(!guard.matches(b)){reason="buffer verify failed; read guard unproven";return false;}
                if(cancelled())return false;
                if(!restartWord)adaptive->fallback="buffer sector mismatch";
                adaptive->fallbackSector=pos;adaptive->mode="buffer then word";buffered=false;
                if(cb)cb("WORD FALLBACK",pos,end);
                if(cancelled())return false;
            }
            if(!verified&&cb)cb("RETRY",attempt+1,3);
        }
        if(!verified){reason="sector verify failed";return false;}
        if(cb)cb("WRITE",pos+sector,end);
    }
    if(observer){observer(QuickStage::Write,QuickState::Passed);observer(QuickStage::Verify,QuickState::Running);}
    uint32_t crc=0xffffffffu;
    n.reset();if(fseek(fp,0,SEEK_SET)){reason="verify seek failed";return false;}
    if(cb)cb("VERIFY",0,end);
    for(uint32_t pos=0;pos<end;pos+=sector){
        if(cancelled())return false;
        uint32_t count=std::min(sector,r.bytes-pos);
        std::fill(buf.begin(),buf.end(),0xff);
        if(fread(buf.data(),1,count,fp)!=count||ferror(fp)){reason="verify SD failed";return false;}
        crc=crc32Update(crc,buf.data(),count);
        if(!b.matchesRom(pos/2,sector/2,buf.data())){reason="final ROM verify mismatch";return false;}
        if(cb)cb("VERIFY",pos+sector,end);
    }
    // Read through the expected end after the final progress callback.
    // A complete prefix alone is not a verified source. Do not report
    // success (or let quick mode initialize SRAM) on extra bytes or I/O errors.
    if(fgetc(fp)!=EOF||ferror(fp)){reason="source length changed or read error during verify";return false;}
    if((crc^0xffffffffu)!=r.crc){reason="source changed during write";return false;}
    if(cancelled())return false;
    reason=buffered?"verified (buffered)":"verified (word)";return true;
}
bool programRom(Bus& b,const Cart& c,FILE* fp,const RomInfo& r,Progress cb,const char*& reason,bool buffered,QuickObserver observer,WriteTrace* adaptive,Metrics* metrics,WriteStop* stop){
    // Explicit manual buffer requests must use the same proof/fallback path
    // as automatic writes, even when the caller doesn't request a trace.
    // A plain word request with no adaptive trace keeps the word-only path.
    WriteTrace localTrace;
    if(buffered&&!adaptive)adaptive=&localTrace;
    return programRomImpl(b,c,fp,r,cb,reason,buffered,observer,adaptive,metrics,stop,false,true);
}
// Single-operation workflow for manually confirmed plain NOR + SRAM/FRAM hardware.
// No SAVE protocol guessing or patching; buffer support is probed only after preflight.
static bool quickFileEligible(const RomInfo& r){
    return explicitNoSave(r)||(r.ok&&r.headerOk&&!r.rtcHint&&r.save.type==SaveType::Sram&&knownSaveSize(r.save));
}
// Roll out the new protocol only to the exact geometry and raw ID seen in
// B3140001.TXT. All other supported carts keep v0.3.14's two-erase path.
// This is NOT a capacity assertion; testNorAuto still proves the mapping.
static bool oneEraseEligible(const Cart& c){
    return canBuffer(c)&&!c.externalProfile&&c.maker==0x0001&&c.device==0x227e&&
        c.extended1==0x2221&&c.extended2==0x2201&&c.profileMin==32*MiB&&
        c.profileMax==32*MiB&&c.cfi.bytes==16*MiB&&c.cfi.bufferBytes==32&&
        c.cfi.regions[0].count==128&&c.cfi.regions[0].bytes==128*KiB;
}
static bool quickProgramChecked(Bus& b,Cart& c,FILE* fp,const RomInfo& r,Progress cb,QuickObserver observer,WriteStop* stop=nullptr,NorProgress detail=nullptr){
    auto stage=[&](QuickStage n,QuickState state){if(observer)observer(n,state);};
    c.programmed=false;c.writeTrace={};c.saveTrace={};c.operation="quick: preflight rejected";
    
    if(!fp||!canTestNor(c)||!quickFileEligible(r)||r.bytes>c.romLimit)return false;
    const bool romOnly=explicitNoSave(r);
    // With no SAVE protocol test, the top of a full 32 MiB window is
    // deliberately excluded until EEPROM mapping is independently confirmed.
    if(romOnly&&c.cfi.bytes>=MaxRom){
        c.operation="quick: no SAVE 32 MiB window blocked";return false;
    }
    // Confirm the selected file after detection, before destructive SAVE/NOR
    // preparation. Keep the later programRomImpl recheck and final VERIFY:
    // the SD source can still change after this checkpoint.
    const auto re=analyzeRom(fp,cb,"CHECK ROM",stop);
    if(stopWrite(stop)){
        c.romTest.passed=false;c.operation="write cancelled";return false;
    }
    if(!quickFileEligible(re)||re.bytes!=r.bytes||re.crc!=r.crc||
       re.save.type!=r.save.type||re.save.bytes!=r.save.bytes){
        c.romTest.passed=false;c.operation="quick: source changed before preparation";return false;
    }
    stage(QuickStage::File,QuickState::Passed);
    if(romOnly){
        c.save={};c.saveTest={};c.saveTrace={};c.saveTrace.mode="skipped: ROM has no SAVE";
        stage(QuickStage::Save,QuickState::Skipped);
    }else{
    stage(QuickStage::Save,QuickState::Running);
    if(cb)cb("SAVE QUICK",0,2);
    if(stopWrite(stop))return false;
    c.save=testSramAdaptive(b,c.saveTest,c.saveTrace,cb,stop);
    if(!c.saveTest.passed||!c.save.tested||c.save.bytes<r.save.bytes){
        c.operation="quick: SAVE failed or too small";return false;
    }
    stage(QuickStage::Save,QuickState::Passed);
    }
    stage(QuickStage::Nor,QuickState::Running);
    if(cb)cb("NOR MARK",0,1);
    if(stopWrite(stop))return false;
    const bool exact=oneEraseEligible(c);
    if(!(exact?testNorAuto(b,c,cb,&c.timing,stop,detail):testNor(b,c,false,cb,&c.timing,true,stop,detail))){c.operation=c.romTest.reason;return false;}
    if(stopWrite(stop)){c.romTest.passed=false;return false;}
    if(!canProgram(c,r)){c.operation="quick: detected ROM/SAVE incompatible";return false;}
    stage(QuickStage::Nor,QuickState::Passed);
    stage(QuickStage::Write,QuickState::Running);
    const char* why=nullptr;
    const bool fresh=exact&&c.romLimit==16*MiB&&c.norDisjointMarkers&&c.norSecondPassNoErase==128;
    if(!programRomImpl(b,c,fp,r,cb,why,false,observer,&c.writeTrace,&c.timing,stop,fresh,false)){c.operation=why;c.romTest.passed=false;return false;}
    stage(QuickStage::Verify,QuickState::Passed);
    if(romOnly){
        stage(QuickStage::Init,QuickState::Skipped);
        if(stopWrite(stop)){c.romTest.passed=false;c.operation="write cancelled";return false;}
        c.programmed=true;c.operation=std::string("quick: ")+c.writeTrace.mode+" ROM verified; SAVE not required";return true;
    }
    stage(QuickStage::Init,QuickState::Running);
    if(cb)cb("SAVE CLEAR",0,1);
    if(stopWrite(stop)){c.romTest.passed=false;return false;}
    auto& init=c.session.saveInit;
    init.attempted=true;
    init.passed=clearSave(b,c.save); // finish the protocol and verification first
    if(init.passed){
        if(cb)cb("SAVE CLEAR",1,1);
        stage(QuickStage::Init,QuickState::Passed);
    }
    init.stopRequested=stopWrite(stop);
    if(!init.passed){c.romTest.passed=false;c.operation="quick: SAVE init failed";return false;}
    if(init.stopRequested){c.romTest.passed=false;c.operation="SAVE init cancelled after completion";return false;}
    c.programmed=true;c.operation=std::string("quick: ")+c.writeTrace.mode+" ROM verified; SRAM initialized";return true;
}
// Cached-content entry point retains its full preflight reanalysis.
bool quickProgramSram(Bus& b,Cart& c,FILE* fp,const RomInfo& r,Progress cb,QuickObserver observer){
    c.timing.prep={};c.session.saveInit={};
    c.programmed=false;c.writeTrace={};c.saveTrace={};c.operation="quick: preflight rejected";
    if(observer)observer(QuickStage::File,QuickState::Running);
    if(!fp||!canTestNor(c)||!quickFileEligible(r)||r.bytes>c.romLimit)return false;
    return quickProgramChecked(b,c,fp,r,cb,observer);
}
// UI path: classify before the active scan, recheck before preparation,
// and revalidate again in programRomImpl before programming.
bool quickProgramSramFromFile(Bus& b,Cart& c,FILE* fp,RomInfo& result,Progress cb,QuickObserver observer,QuickDetect detect,WriteStop* stop,NorProgress detail){
    c.timing.prep={};c.session.saveInit={};
    auto stage=[&](QuickStage n,QuickState state){if(observer)observer(n,state);};
    c.programmed=false;c.operation="invalid ROM or SD read failed";
    stage(QuickStage::ReadSD,QuickState::Running);
    result=analyzeRom(fp,cb,"READ ROM",stop);
    if(stopWrite(stop))return false;
    if(!result.ok)return false;
    stage(QuickStage::ReadSD,QuickState::Passed);
    if(!quickFileEligible(result)){
        stage(QuickStage::File,QuickState::Failed);
        c.operation=result.rtcHint?"RTC blocked":"auto requires known SRAM/FRAM or no SAVE";return false;
    }
    stage(QuickStage::Detect,QuickState::Running);
    if((detect&&!detect())||!canTestNor(c)){c.operation="quick: unsupported NOR geometry/profile or bus failure";return false;}
    stage(QuickStage::Detect,QuickState::Passed);
    stage(QuickStage::File,QuickState::Running);
    return quickProgramChecked(b,c,fp,result,cb,observer,stop,detail);
}
}
