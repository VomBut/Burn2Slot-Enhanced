// SPDX-License-Identifier: GPL-3.0-or-later
// M05-01a: change the source, not the cartridge, at exact write boundaries.
// All bytes are synthetic; the only target is FakeBus. No DS/SD required.
#include "flasher.h"
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#ifdef NDEBUG
#error This test requires assertions
#endif

using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
constexpr uint32_t Sector = 128 * KiB;
constexpr uint32_t Length = Sector + 8193;
constexpr uint32_t Previous = 8192, Next = Sector + 123;

enum class Mode { Word, Buffer, Quick };
enum class Fault { Stable, BeforeRecheck, WriteStart, BetweenPrevious, BetweenNext };

struct TestBus final : FakeBus {
    TestBus() : FakeBus(16 * MiB) {
        maker = 1; device = 0x227e; ext1 = 0x2221; ext2 = 0x2201;
        cfiTable(cfi, 24);
    }
    uint8_t byteAt(uint32_t pos) const {
        return uint8_t(rom.at(pos / 2) >> (8 * (pos % 2)));
    }
};

// Counts distinguish word-program and successful buffer command sequences
// from all NOR writes (including control/reset commands).
struct Counts {
    unsigned erases, words, buffers, romCommands, saveWrites;
    Counts operator-(Counts old) const {
        return {erases-old.erases, words-old.words, buffers-old.buffers,
                romCommands-old.romCommands, saveWrites-old.saveWrites};
    }
    bool noWrites() const {
        return !erases && !words && !buffers && !romCommands && !saveWrites;
    }
};
Counts counts(const TestBus& bus) {
    return {bus.erasures, bus.programs, bus.bufferCount, bus.romWrites, bus.saveWrites};
}

struct Source {
    std::vector<uint8_t> bytes;
    off64_t pos = 0;
};
ssize_t readCookie(void* ptr, char* dst, size_t count) {
    auto& s = *static_cast<Source*>(ptr);
    if (s.pos >= off64_t(s.bytes.size())) return 0;
    const size_t n = std::min(count, s.bytes.size() - size_t(s.pos));
    std::memcpy(dst, s.bytes.data() + s.pos, n);
    s.pos += n;
    return n;
}
int seekCookie(void* ptr, off64_t* offset, int whence) {
    auto& s = *static_cast<Source*>(ptr);
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) {
        errno = EINVAL; return -1;
    }
    const off64_t dest = (whence == SEEK_END ? off64_t(s.bytes.size()) :
                          whence == SEEK_CUR ? s.pos : 0) + *offset;
    if (dest < 0) { errno = EINVAL; return -1; }
    *offset = s.pos = dest;
    return 0;
}
FILE* openSource(Source& s) {
    cookie_io_functions_t io{};
    io.read = readCookie;
    io.seek = seekCookie;
    FILE* f = fopencookie(&s, "r", io);
    assert(f && setvbuf(f, nullptr, _IONBF, 0) == 0);
    return f;
}
uint32_t crc(const std::vector<uint8_t>& bytes) {
    return crc32Update(0xffffffffu, bytes.data(), bytes.size()) ^ 0xffffffffu;
}

struct Experiment {
    Source& src;
    TestBus& bus;
    Fault fault;
    Counts start{}, admit{}, write{}, changedAt{}, verify{};
    std::vector<uint8_t> saveAtAdmission;
    bool admitted = false, writing = false, verifying = false;
    unsigned mutations = 0, initStages = 0;
    uint32_t verifyDone = 0;

    Experiment(Source& s, TestBus& b, Fault f)
        : src(s), bus(b), fault(f), start(counts(b)) {}
    void admission() {
        assert(!admitted);
        admitted = true;
        admit = counts(bus);
        saveAtAdmission = bus.save;
    }
    void mutate(uint32_t pos) {
        assert(!mutations && pos < src.bytes.size());
        changedAt = counts(bus);
        src.bytes[pos] ^= 1;
        ++mutations;
    }
};
Experiment* active = nullptr;

void observe(QuickStage stage, QuickState state) {
    auto& e = *active;
    // In the actual quick entry point this event is after the first
    // analyzeRom, but before active NOR/SAVE preparation and reanalysis.
    if (stage == QuickStage::ReadSD && state == QuickState::Passed &&
        e.fault == Fault::BeforeRecheck)
        e.mutate(Previous);
    if (stage == QuickStage::Write && state == QuickState::Running)
        e.admission();
    if (stage == QuickStage::Init && state == QuickState::Running)
        ++e.initStages;
}
void progress(const char* label, uint32_t done, uint32_t total) {
    auto& e = *active;
    if (!std::strcmp(label, "WRITE")) {
        assert(total == 2 * Sector && e.admitted);
        if (!e.writing) {
            assert(done == 0 && e.src.pos == 0);
            e.writing = true;
            e.write = counts(e.bus); // buffer probe, if any, already occurred
            if (e.fault == Fault::WriteStart) e.mutate(Previous);
        }
        if (done == Sector && !e.mutations &&
            (e.fault == Fault::BetweenPrevious || e.fault == Fault::BetweenNext)) {
            assert(e.src.pos == Sector);
            // This is after the first sector's erase/program/readback.
            assert(e.bus.erasures == e.write.erases + 1);
            assert(e.bus.byteAt(Previous) == e.src.bytes[Previous]);
            e.mutate(e.fault == Fault::BetweenPrevious ? Previous : Next);
        }
    } else if (!std::strcmp(label, "VERIFY")) {
        assert(e.writing && total == 2 * Sector);
        if (!e.verifying) {
            assert(done == 0);
            e.verifying = true;
            e.verify = counts(e.bus);
        }
        e.verifyDone = done;
    }
}

const char* name(Mode m) {
    switch (m) {
    case Mode::Word: return "word";
    case Mode::Buffer: return "buffer";
    case Mode::Quick: return "quick";
    }
    return "?";
}
const char* name(Fault f) {
    switch (f) {
    case Fault::Stable: return "unchanged";
    case Fault::BeforeRecheck: return "after analysis / before recheck";
    case Fault::WriteStart: return "after recheck / before first sector read";
    case Fault::BetweenPrevious: return "between sectors / previous byte";
    case Fault::BetweenNext: return "between sectors / next byte";
    }
    return "?";
}

void run(Mode mode, Fault fault, const std::vector<uint8_t>& original,
         const TestBus& baseline, const Cart& admittedCart) {
    const bool quick = mode == Mode::Quick;
    TestBus bus = quick ? TestBus{} : baseline;
    Cart cart = quick ? inspect(bus, true) : admittedCart;
    Source src{original};
    FILE* fp = openSource(src);
    RomInfo parsed;
    Experiment e(src, bus, fault);
    // The manual modes start with the admitted original fingerprint.
    if (!quick) {
        parsed = analyzeRom(fp);
        assert(parsed.ok && parsed.headerOk && canProgram(cart, parsed));
        e.admission();
        if (fault == Fault::BeforeRecheck) e.mutate(Previous);
    }
    active = &e;
    const char* reason = nullptr;
    WriteStop stop{};
    const bool ok = quick ? quickProgramSramFromFile(bus, cart, fp, parsed,
                        progress, observe, nullptr, &stop) :
        programRom(bus, cart, fp, parsed, progress, reason, mode == Mode::Buffer,
                   nullptr, nullptr, nullptr, &stop);
    active = nullptr;
    if (quick) reason = cart.operation.c_str();

    // Reanalyse the final source to prove it retained length, valid header,
    // and identical SAVE classification rather than testing a format fault.
    const auto finalSource = analyzeRom(fp);
    assert(fclose(fp) == 0);
    assert(parsed.ok && parsed.headerOk && parsed.bytes == Length &&
           parsed.crc == crc(original) && parsed.save.type == SaveType::Sram);
    assert(finalSource.ok && finalSource.headerOk && finalSource.bytes == Length &&
           finalSource.save.type == parsed.save.type && finalSource.save.bytes == parsed.save.bytes);
    assert(finalSource.crc == crc(src.bytes));
    assert(e.mutations == unsigned(fault != Fault::Stable));
    assert((finalSource.crc != parsed.crc) == (fault != Fault::Stable));
    assert(reason && !stop.stopped);
    if (quick && fault == Fault::BeforeRecheck) {
        // Admission must now fail before active SAVE/NOR preparation.
        assert(!ok && !e.admitted && !e.writing && !e.verifying && !e.initStages);
        assert(!cart.programmed && !cart.romTest.passed && !cart.session.saveInit.attempted);
        assert((counts(bus)-e.start).noWrites());
        assert(bus.save == TestBus{}.save && bus.rom == TestBus{}.rom);
        assert(std::strcmp(reason,"quick: source changed before preparation") == 0);
        puts("quick | after analysis / before preparation | STOP | zero ROM/SAVE commands");
        return;
    }
    assert(e.admitted);

    const Counts total = counts(bus) - e.start;
    const Counts prep = e.admit - e.start;
    const Counts afterAdmission = counts(bus) - e.admit;
    const Counts duringWrite = e.writing ? ((e.verifying ? e.verify : counts(bus)) - e.write) : Counts{};
    const Counts beforeWrite = e.writing ? (e.write - e.admit) : afterAdmission;
    const Counts atMutation = e.mutations ? e.changedAt - e.start : Counts{};
    std::printf("%s | %s | %s | %s | total E/W/B/C/S=%u/%u/%u/%u/%u "
                "prep E/W/B=%u/%u/%u probe E/W/B=%u/%u/%u write E/W/B=%u/%u/%u "
                "mutation E/W/B=%u/%u/%u verify_progress=%u init=%u\n",
                name(mode), name(fault), ok ? "PASS" : "STOP", reason,
                total.erases,total.words,total.buffers,total.romCommands,total.saveWrites,
                prep.erases,prep.words,prep.buffers,
                beforeWrite.erases,beforeWrite.words,beforeWrite.buffers,
                duringWrite.erases,duringWrite.words,duringWrite.buffers,
                atMutation.erases,atMutation.words,atMutation.buffers,
                e.verifyDone,e.initStages);
    std::fflush(stdout);
    const bool success = fault == Fault::Stable;
    assert(ok == success);
    if (fault == Fault::BeforeRecheck) {
        assert(!e.writing && !e.verifying && std::strcmp(reason,"preflight rejected") == 0);
        // Quick may already have completed its separately approved preparation;
        // after admission/recheck there must be no proof/program/erase commands.
        assert(afterAdmission.noWrites());
        if (!quick) assert(total.noWrites() && bus.rom == baseline.rom);
    } else {
        assert(e.writing && e.verifying && duringWrite.erases == 2);
        if (mode == Mode::Word) assert(duringWrite.words && !duringWrite.buffers);
        else assert(duringWrite.buffers && !duringWrite.words);
        assert((counts(bus)-e.verify).erases == 0);
        assert((counts(bus)-e.verify).words == 0 && (counts(bus)-e.verify).buffers == 0);
        if (fault == Fault::BetweenPrevious) {
            assert(std::strcmp(reason,"final ROM verify mismatch") == 0 && e.verifyDone == 0);
        } else {
            assert(e.verifyDone == 2 * Sector);
            if (!success) assert(std::strcmp(reason,"source changed during write") == 0);
        }
        // If the changed byte had already been loaded, ROM retained the
        // original byte; otherwise the changed source reached the model.
        // No rollback is expected: verify the exact programmed data.
        const auto& programmed = fault == Fault::BetweenPrevious ? original : src.bytes;
        for (uint32_t pos=0; pos<Length; ++pos)
            assert(bus.byteAt(pos) == programmed[pos]);
    }
    if (quick) {
        assert(cart.programmed == success &&
               cart.session.saveInit.attempted == success && e.initStages == unsigned(success));
        if (success) assert(cart.session.saveInit.passed && afterAdmission.saveWrites > 0);
        else assert(!cart.romTest.passed && !afterAdmission.saveWrites && bus.save == e.saveAtAdmission);
    } else {
        assert(!e.initStages && !afterAdmission.saveWrites && bus.save == baseline.save);
    }
}
// Independent pre-preparation checks: a fresh detected-board boundary and
// B during the extra file scan. The synthetic detect callback sends no commands.
enum class GateFault { AfterDetect, CancelRecheck };
static Source* gateSource=nullptr;
static WriteStop* gateStop=nullptr;
static GateFault gateFault;
static unsigned gateDetects=0;
static bool fakeDetect(){++gateDetects;return true;}
static void gateObserve(QuickStage stage,QuickState state){
    if(stage==QuickStage::Detect&&state==QuickState::Passed&&gateFault==GateFault::AfterDetect)
        gateSource->bytes[Previous]^=1;
    assert(stage!=QuickStage::Save&&stage!=QuickStage::Nor&&stage!=QuickStage::Write&&stage!=QuickStage::Init);
}
static void gateProgress(const char* label,uint32_t done,uint32_t total){
    if(gateFault==GateFault::CancelRecheck&&!std::strcmp(label,"CHECK ROM")&&done>0&&done<total)
        gateStop->requested=true;
}
static void testPreparationGate(const std::vector<uint8_t>& original){
    for(auto mode:{GateFault::AfterDetect,GateFault::CancelRecheck}){
        TestBus bus;Cart cart=inspect(bus,true);
        Source src{original};FILE* fp=openSource(src);RomInfo parsed;WriteStop stop{};
        const auto before=counts(bus);const auto nor=bus.rom;const auto save=bus.save;
        gateFault=mode;gateSource=&src;gateStop=&stop;gateDetects=0;
        assert(!quickProgramSramFromFile(bus,cart,fp,parsed,gateProgress,gateObserve,fakeDetect,&stop));
        assert(fclose(fp)==0&&gateDetects==1);
        assert((counts(bus)-before).noWrites()&&bus.rom==nor&&bus.save==save);
        assert(!cart.programmed&&!cart.romTest.passed&&!cart.session.saveInit.attempted);
        assert(stop.stopped==(mode==GateFault::CancelRecheck));
        assert(cart.operation==(mode==GateFault::CancelRecheck?"write cancelled":"quick: source changed before preparation"));
    }
    puts("PASS pre-preparation gate: detect-boundary mutation and B during recheck, zero extra NOR/SAVE commands");
}
} // namespace

int main() {
    std::vector<uint8_t> original(Length);
    for (uint32_t i=0; i<Length; ++i) original[i] = uint8_t(1+i%251);
    header(original);
    std::memcpy(original.data()+512,"SRAM_V113",9);
    TestBus baseline;
    Cart known = inspect(baseline,true);
    assert(canTestNor(known) && canBuffer(known) && testNorAuto(baseline,known,nullptr));
    known.save = testSramAdaptive(baseline,known.saveTest,known.saveTrace);
    assert(known.romTest.passed && known.saveTest.passed);
    FILE* control = romFile(original);
    assert(canProgram(known,analyzeRom(control)));
    assert(fclose(control) == 0);
    unsigned passed=0;
    for (auto mode : {Mode::Word,Mode::Buffer,Mode::Quick})
        for (auto fault : {Fault::Stable,Fault::BeforeRecheck,Fault::WriteStart,
                          Fault::BetweenPrevious,Fault::BetweenNext}) {
            run(mode,fault,original,baseline,known);
            ++passed;
        }
    testPreparationGate(original);
    std::printf("PASS M05-01a: %u cases (3 unchanged, 3 preflight rejected, 9 late mutations rejected)\n",passed);
}
