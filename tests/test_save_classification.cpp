// SPDX-License-Identifier: GPL-3.0-or-later
// M06-01a: extend SAVE-01 with database/marker precedence and board fit.
// No game bytes, real cartridge access, or program/erase/clear commands.
#include "diagnostics.h"
#include "flasher.h"
#include <algorithm>
#include <array>
#include <cassert>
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
using T = SaveType;
using F = Fit;
constexpr const char* Db = "CRC32+length database";
constexpr const char* Marker = "ROM library marker";
constexpr const char* Missing = "no marker (not proof of no save)";
constexpr const char* Conflict = "conflicting ROM markers";
constexpr const char* EeUnknown = "EEPROM size not encoded";

struct Fixture {
    const char* name;
    const char* first;
    const char* second;
    uint32_t size;
    // Seven fixed synthetic images based on the existing QA-07/08
    // 1 MiB fixture recipe and the same three database records. These
    // literal tails keep the fixtures deterministic; no game data is used.
    std::array<uint8_t, 4> tail;
    uint32_t expectedCrc; // zero for marker-only fixtures
    bool exact;
    T type;
    uint32_t saveBytes;
    const char* source;
    bool rtc;
    bool quickDetect; // file eligibility, independently of physical board
    std::array<F, 6> fits;
    unsigned admitted; // bit per board in the order below
};

constexpr auto U = F::Unknown;
constexpr auto C = F::Compatible;
constexpr auto S = F::SaveTooSmall;
constexpr auto P = F::NeedsPatch;
// Board columns: untested SAVE, SRAM32, EEPROM512, EEPROM8192,
// FLASH64, EEPROM8192 with a synthetic 32 MiB ROM window.
const Fixture fixtures[] = {
    {"same SRAM family", "SRAM_V113", "SRAM_F_V110", 32769, {}, 0,
     false, T::Sram, 32*KiB, Marker, false, true, {U,C,S,S,P,S}, 0x02},
    {"same FLASH family", "FLASH_V126", "FLASH512_V131", 32769, {}, 0,
     false, T::Flash64K, 64*KiB, Marker, false, false, {U,S,S,S,C,S}, 0x10},
    {"EEPROM then SRAM", "EEPROM_V124", "SRAM_V113", 32769, {}, 0,
     false, T::Unknown, 0, Conflict, false, false, {U,U,U,U,U,U}, 0},
    {"RTC alone", "SIIRTC_V001", "", 32769, {}, 0,
     false, T::Unknown, 0, Missing, true, false, {U,U,U,U,U,U}, 0},
    {"ambiguous EEPROM with RTC", "EEPROM_V124", "SIIRTC_V001", 32769, {}, 0,
     false, T::EepromUnknown, 0, EeUnknown, true, false, {U,U,U,U,U,U}, 0},
    {"ambiguous EEPROM", "EEPROM_V124", "", 32769, {}, 0,
     false, T::EepromUnknown, 0, EeUnknown, false, false, {U,U,U,U,U,U}, 0},
    {"exact None, control", "", "", MiB, {0x6d,0x00,0xc5,0xf2}, 0x16e5d0f2u,
     true, T::None, 0, Db, false, true, {C,C,C,C,C,C}, 0x1f},
    {"exact None, conflicting markers", "SRAM_V113", "EEPROM_V124", MiB,
     {0x97,0x30,0xc0,0xd7}, 0x16e5d0f2u,
     true, T::None, 0, Db, false, true, {C,C,C,C,C,C}, 0x1f},
    {"exact None, RTC", "SRAM_V113", "SIIRTC_V001", MiB,
     {0x45,0x00,0x75,0x49}, 0x16e5d0f2u,
     true, T::None, 0, Db, true, false, {C,C,C,C,C,C}, 0},
    {"exact EEPROM512, conflicting markers", "FLASH_V126", "SRAM_V113", MiB,
     {0x4a,0x43,0x26,0xe1}, 0x071c3f2bu,
     true, T::Eeprom4K, 512, Db, false, false, {U,P,C,P,P,P}, 0x04},
    {"exact EEPROM8192, conflicting markers", "SRAM_V113", "EEPROM_V124", MiB,
     {0xc7,0x4a,0x51,0xd9}, 0x0b6ca48au,
     true, T::Eeprom64K, 8192, Db, false, false, {U,P,S,C,P,C}, 0x08},
    {"exact EEPROM8192, RTC", "EEPROM_V124", "SIIRTC_V001", MiB,
     {0xb1,0x59,0x86,0xdc}, 0x0b6ca48au,
     true, T::Eeprom64K, 8192, Db, true, false, {U,P,S,C,P,C}, 0},
    {"same CRC, different length", "", "", MiB+1,
     {0x30,0xcd,0xa2,0x48}, 0x16e5d0f2u,
     false, T::Unknown, 0, Missing, false, false, {U,U,U,U,U,U}, 0},
};

FILE* image(const Fixture& s) {
    assert(s.size >= 32769);
    std::vector<uint8_t> data(s.size, 0xff);
    header(data);
    // First marker crosses the SD chunk boundary; second is separate.
    std::memcpy(data.data()+16380, s.first, std::strlen(s.first));
    std::memcpy(data.data()+24576, s.second, std::strlen(s.second));
    if (s.expectedCrc)
        std::copy(s.tail.begin(), s.tail.end(), data.end()-4);
    return romFile(data);
}

struct Board {
    const char* label;
    Cart cart;
};

Board board(const Cart& nor, const char* label, T type, uint32_t size,
            bool tested, bool large = false) {
    Board b{label, nor};
    auto& c = b.cart;
    // Model evidence only: no claim that this protocol or geometry has
    // been validated on physical hardware.
    c.save = {type, size, tested, 0, "synthetic board evidence"};
    c.saveTest.attempted = c.saveTest.passed = tested;
    c.saveTest.bytes = size;
    if (large) {
        c.cfi.bytes = c.profileMin = c.profileMax = c.romLimit = MaxRom;
        c.cfi.regions[0].count = MaxRom / c.cfi.regions[0].bytes;
        c.romTest.bytes = MaxRom;
    }
    assert(canTestNor(c));
    return b;
}

unsigned detects = 0;
bool stopBeforeDetect() {
    ++detects;
    // Observe eligibility and forbid entry to active detection/preparation.
    return false;
}
} // namespace

int main() {
    FakeBus bus;
    auto nor = inspect(bus, true);
    // As in SAFE-01, construct model proof without a destructive NOR test.
    nor.romTest.attempted = nor.romTest.passed = true;
    nor.romTest.bytes = nor.romLimit;
    assert(canTestNor(nor) && !nor.capacityUncertain);
    const std::array<Board, 6> boards = {{
        board(nor, "untested SAVE", T::Unknown, 0, false),
        board(nor, "SRAM32", T::Sram, 32*KiB, true),
        board(nor, "EEPROM512", T::Eeprom4K, 512, true),
        board(nor, "EEPROM8192", T::Eeprom64K, 8192, true),
        board(nor, "FLASH64", T::Flash64K, 64*KiB, true),
        board(nor, "EEPROM8192/32MiB NOR", T::Eeprom64K, 8192, true, true),
    }};
    const auto rom = bus.rom;
    const auto save = bus.save;
    const auto beforeRom = bus.romWrites, beforeSave = bus.saveWrites;
    const auto erases = bus.erasures, words = bus.programs, buffers = bus.bufferCount;
    auto unchanged = [&]() {
        assert(bus.romWrites == beforeRom && bus.saveWrites == beforeSave);
        assert(bus.erasures == erases && bus.programs == words && bus.bufferCount == buffers);
        assert(bus.rom == rom && bus.save == save);
    };
    unsigned cases = 0, decisions = 0, denied = 0;
    for (const auto& s : fixtures) {
        FILE* f = image(s);
        const auto r = analyzeRom(f);
        std::printf("%s | %s / %u | exactDb=%d | %s | RTC=%d | quick detect=%d\n",
                    s.name, saveName(r.save.type), r.save.bytes, r.exactDb, r.save.source,
                    r.rtcHint, s.quickDetect);
        std::fflush(stdout);
        assert(r.ok && r.headerOk && r.bytes == s.size);
        assert(!s.expectedCrc || r.crc == s.expectedCrc);
        assert(r.exactDb == s.exact && r.rtcHint == s.rtc);
        assert(r.save.type == s.type && r.save.bytes == s.saveBytes && !r.save.tested);
        assert(std::strcmp(r.save.source,s.source) == 0);
        assert(explicitNoSave(r) == (s.exact && s.type == T::None && !s.rtc));

        for (size_t i=0; i<boards.size(); ++i) {
            const auto& b = boards[i];
            const auto fit = compatibility(b.cart,r);
            const bool allowed = canProgram(b.cart,r);
            const auto* reason = allowed ? "eligible (model)" : s.rtc ? "RTC blocked" :
                fit == C ? "32 MiB EEPROM window blocked" : fitName(fit);
            std::printf("  %s | fit=%s | %s\n", b.label,fitName(fit),reason);
            std::fflush(stdout);
            assert(fit == s.fits[i] && allowed == bool(s.admitted & (1u<<i)));
            if (!allowed) {
                const char* why = nullptr;
                assert(!programRom(bus,b.cart,f,r,nullptr,why));
                assert(why && !std::strcmp(why,"preflight rejected"));
                ++denied;
            }
            unchanged();
            ++decisions;
        }

        // Quick uses only the actual file's classification, not a cached
        // RomInfo. Detected eligibility never runs a fake write here.
        RomInfo fresh;
        detects = 0;
        auto c = boards[1].cart;
        assert(!quickProgramSramFromFile(bus,c,f,fresh,nullptr,nullptr,stopBeforeDetect));
        assert(!c.programmed && detects == unsigned(s.quickDetect));
        assert(fresh.ok && fresh.crc == r.crc && fresh.exactDb == r.exactDb &&
               fresh.rtcHint == r.rtcHint && fresh.save.type == r.save.type &&
               fresh.save.bytes == r.save.bytes);
        assert(std::fclose(f) == 0);
        unchanged();
        ++cases;
    }
    assert(cases == 13 && decisions == 78);
    std::printf("PASS M06-01a: %u ROM fixtures, %u board decisions, %u manual preflight refusals, "
                "%u quick file gates; zero additional bus writes\n",
                cases,decisions,denied,cases);
}
