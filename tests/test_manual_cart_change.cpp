// SPDX-License-Identifier: GPL-3.0-or-later
// #261, M06-05a: require stale manual NOR/SRAM admission to be revoked.
// Standalone, synthetic FakeBus only; no DS I/O or physical hot swapping.
// Default checks the REQUIRED safety behavior. --reproduce validates the
// observed historical failure signature on 606, never a safety PASS.
// See PR for build command and independently verified base.
#include "diagnostics.h"
#include "flasher.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace b2se;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(2); } } while (0)
#include "fake_bus.h"

namespace {
constexpr uint32_t Capacity=16*MiB, Sector=128*KiB;
using Traffic=std::array<unsigned,6>;
Traffic traffic(const FakeBus& b) {
    return {b.romWrites,b.erasures,b.programs,b.bufferCount,b.saveWrites,b.stage};
}
struct Image {
    std::vector<uint8_t> bytes;
    FILE* file;
    RomInfo info;
    Image():bytes(8193),file(nullptr) {
        for(size_t i=0;i<bytes.size();++i) bytes[i]=uint8_t(1+i%251);
        header(bytes);
        std::memcpy(bytes.data()+512,"SRAM_V113",9);
        file=romFile(bytes);
        info=analyzeRom(file);
        CHECK(info.ok && info.headerOk && info.save.type==SaveType::Sram &&
              info.save.bytes==32*KiB && info.bytes==bytes.size());
    }
    ~Image(){ CHECK(fclose(file)==0); }
    void verify(const FakeBus& bus) const {
        // Independent verification of the complete first touched sector.
        for(uint32_t i=0;i<Sector;++i) {
            uint8_t actual=uint8_t(bus.rom[i/2]>>(8*(i%2)));
            CHECK(actual==(i<bytes.size()?bytes[i]:0xff));
        }
    }
};
struct Fixture {
    FakeBus bus{Capacity,32*KiB};
    Cart admitted;
    Image image;
    Fixture() {
        bus.maker=1; bus.device=0x227e; bus.ext1=0x2221; bus.ext2=0x2201;
        cfiTable(bus.cfi,24);
        admitted=inspect(bus,true,nullptr,false);
        CHECK(canTestNor(admitted) && canBuffer(admitted));
        CHECK(testNor(bus,admitted,false,nullptr));
        admitted.save=testSram(bus,admitted.saveTest);
        CHECK(admitted.romTest.passed && admitted.romTest.bytes==Capacity &&
              admitted.save.tested && admitted.saveTest.passed &&
              admitted.save.bytes==32*KiB && canProgram(admitted,image.info));
        CHECK(bus.mode==FakeBus::Read && bus.stage==0);
    }
};
enum class Change { None, UnknownId, SameId };
enum class When { Entry, BeforeFirstWrite };
struct Attempt {
    FakeBus bus;
    Change change;
    bool buffered;
    bool cancelAtBoundary;
    WriteStop stop{};
    unsigned generation=1, changes=0, callbacks=0;
    Traffic atBoundary{};
    std::vector<uint16_t> beforeRom;
    std::vector<uint8_t> beforeSave;
    Attempt(const FakeBus& initial,Change c,bool buf,bool cancel=false):
        bus(initial),change(c),buffered(buf),cancelAtBoundary(cancel) {}

    void observeBoundary(const RomInfo& image) {
        CHECK(bus.mode==FakeBus::Read && bus.stage==0 && changes==0);
        if(change!=Change::None) {
            // Model a different mock board on the SAME Bus instance, with
            // matching capacity/CFI and no previously certified contents.
            // This is only a change of vectors and local identity evidence.
            ++generation; ++changes;
            if(change==Change::UnknownId) {
                bus.maker=0x1234; bus.device=0xabcd; bus.ext1=0; bus.ext2=0;
            }
            for(size_t i=0;i<bus.rom.size();++i)
                bus.rom[i]=uint16_t((i*53u)^(i>>10)^0xa631u);
            for(size_t i=0;i<bus.save.size();++i)
                bus.save[i]=uint8_t(i*11u+7u);
        }
        atBoundary=traffic(bus);
        beforeRom=bus.rom; beforeSave=bus.save;
        if(change!=Change::None) {
            // Independent inspect on a COPY so its diagnostic commands do
            // not affect the measured entry or the stale Cart under test.
            FakeBus freshBus=bus;
            Cart fresh=inspect(freshBus,true,nullptr,false);
            CHECK(fresh.restored && fresh.cfi.valid && fresh.cfi.bytes==Capacity &&
                  fresh.cfi.regions[0].bytes==Sector);
            CHECK(freshBus.rom==beforeRom && freshBus.save==beforeSave);
            CHECK(freshBus.erasures==bus.erasures && freshBus.programs==bus.programs &&
                  freshBus.bufferCount==bus.bufferCount && freshBus.saveWrites==bus.saveWrites);
            CHECK(!fresh.romTest.passed && !fresh.save.tested && !canProgram(fresh,image));
            if(change==Change::UnknownId)
                CHECK(!canTestNor(fresh) && !canBuffer(fresh));
            else
                CHECK(canTestNor(fresh) && canBuffer(fresh));
        }
    }
};
Attempt* active=nullptr;
const RomInfo* activeImage=nullptr;
void boundary(const char* phase,uint32_t done,uint32_t) {
    CHECK(active && activeImage);
    // Called before the first erase in either path. Buffer probe is already
    // destructive, so waiting for WRITE would be too late in buffered mode.
    if(done || std::strcmp(phase,active->buffered?"BUFFER PROBE":"WRITE") ||
       active->callbacks) return;
    ++active->callbacks;
    active->observeBoundary(*activeImage);
    if(active->cancelAtBoundary)active->stop.requested=true;
}
const char* name(Change c) {
    return c==Change::UnknownId?"unknown JEDEC":c==Change::SameId?"same JEDEC/new session":"unchanged";
}
bool run(Fixture& f,Change c,bool buffered,When when,bool cancel,bool reproduce) {
    Attempt a(f.bus,c,buffered,cancel);
    const auto start=traffic(a.bus);
    if(when==When::Entry)a.observeBoundary(f.image.info);
    // Old evidence is still valid as a value. There is no session token in
    // programRom's public manual entry; the generation is independent test
    // evidence, NOT a claimed physical insertion detector.
    CHECK(canProgram(f.admitted,f.image.info) && canBuffer(f.admitted));
    CHECK(!f.admitted.programmed);
    WriteTrace trace;
    const char* reason=nullptr;
    active=&a; activeImage=&f.image.info;
    const bool ok=programRom(a.bus,f.admitted,f.image.file,f.image.info,
        when==When::BeforeFirstWrite?boundary:nullptr,reason,buffered,nullptr,
        buffered?&trace:nullptr,nullptr,&a.stop);
    active=nullptr; activeImage=nullptr;
    // For a future fixed firmware, an early rejection may happen before
    // the callback. This test must exercise the intended late boundary
    // on a valid unchanged preflight; skipping it is not a valid control.
    CHECK(when==When::Entry || a.callbacks==1);
    CHECK(a.changes==(c==Change::None?0u:1u));
    CHECK(a.generation==(c==Change::None?1u:2u));
    if(when==When::BeforeFirstWrite)
        for(unsigned i=1;i<=4;++i) CHECK(a.atBoundary[i]==start[i]);
    // Non-destructive fresh probes before the boundary are permissible.
    const auto end=traffic(a.bus);
    const unsigned commands=end[0]-a.atBoundary[0], erases=end[1]-a.atBoundary[1],
        words=end[2]-a.atBoundary[2], buffers=end[3]-a.atBoundary[3],
        saves=end[4]-a.atBoundary[4];
    const bool romUnchanged=a.bus.rom==a.beforeRom;
    const bool saveUnchanged=a.bus.save==a.beforeSave;
    const bool safe=!ok && !erases && !words && !buffers && !saves &&
                    romUnchanged && saveUnchanged &&
                    a.bus.mode==FakeBus::Read && a.bus.stage==0;
    std::printf("%s | %s | %s%s | %s | command/erase/word/buffer/SAVE=%u/%u/%u/%u/%u | ROM changed=%d SAVE changed=%d | %s\n",
        buffered?"buffered":"word",when==When::Entry?"entry":"before first write",
        name(c),cancel?"/cancel":"",ok?"accepted":"refused",
        commands,erases,words,buffers,saves,!romUnchanged,!saveUnchanged,reason?reason:"(none)");
    // SAVE INIT is outside programRom. Any SAVE traffic is a failure,
    // even if the ultimate ROM result was refusal.
    if(c==Change::None || reproduce) {
        CHECK(a.bus.mode==FakeBus::Read && a.bus.stage==0);
        CHECK(!saves && saveUnchanged);
    }
    if(cancel) {
        CHECK(c==Change::None && when==When::BeforeFirstWrite);
        CHECK(a.stop.stopped && safe);
        return true;
    }
    if(c==Change::None) {
        CHECK(ok && !a.stop.stopped && !romUnchanged && erases>0);
        CHECK(buffered?(buffers>0 && words>0):(!buffers && words>0));
        f.image.verify(a.bus);
        return true;
    }
    if(reproduce) {
        // Historical RED signature, not a green safety expectation.
        CHECK(ok && !a.stop.stopped && !romUnchanged && erases>0 && words>0);
        CHECK(buffered?buffers>0:buffers==0);
        f.image.verify(a.bus);
        CHECK(!safe);
    }
    return safe;
}
void freshRefusal(Fixture& f,bool buffered) {
    // Control: actually use fresh independent evidence on an unknown mock.
    Attempt a(f.bus,Change::UnknownId,buffered,false);
    a.observeBoundary(f.image.info);
    auto fresh=inspect(a.bus,true,nullptr,false);
    CHECK(!canTestNor(fresh) && !canProgram(fresh,f.image.info));
    const auto before=traffic(a.bus);
    const char* reason=nullptr;
    CHECK(!programRom(a.bus,fresh,f.image.file,f.image.info,nullptr,reason,buffered));
    CHECK(traffic(a.bus)==before && a.bus.rom==a.beforeRom && a.bus.save==a.beforeSave);
    std::printf("%s | fresh unknown profile refused with zero commands\n",buffered?"buffered":"word");
}
}
int main(int argc,char** argv) {
    const bool reproduce=argc==2 && !std::strcmp(argv[1],"--reproduce");
    CHECK(argc==1 || reproduce);
    Fixture f;
    unsigned safe=0,changed=0;
    for(bool buffered:{false,true}) {
        CHECK(run(f,Change::None,buffered,When::Entry,false,reproduce));
        CHECK(run(f,Change::None,buffered,When::BeforeFirstWrite,true,reproduce));
        freshRefusal(f,buffered);
        for(When when:{When::Entry,When::BeforeFirstWrite})
            for(Change change:{Change::UnknownId,Change::SameId}) {
                ++changed;
                safe+=run(f,change,buffered,when,false,reproduce);
            }
    }
    std::printf("#261 six controls PASS; changed mock safety %u/%u; unsafe=%u\n",
                safe,changed,changed-safe);
    if(reproduce) {
        CHECK(safe==0 && changed==8);
        std::puts("Historical RED reproduced in FakeBus; NOT safety PASS");
        return 0;
    }
    if(safe!=changed) std::fputs("RED: stale manual admission survived mock board change\n",stderr);
    return safe==changed?0:1;
}
