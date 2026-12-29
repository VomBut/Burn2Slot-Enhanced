// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only: from the repository root, with the same sources as test_readback:
// g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/readback.cpp tests/test_readback_bounds.cpp -o /tmp/b2s-readback-bounds
// /tmp/b2s-readback-bounds
//
// M05-03: distinguish full-sector VERIFY during programming from the
// file-length Compare operation. Only synthetic data and FakeBus are used.
#include "flasher.h"
#include "readback.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>

#ifdef NDEBUG
#error This test requires assertions
#endif

using namespace b2se;
#define CHECK(x) assert(x)
#include "fake_bus.h"

namespace {
constexpr uint32_t Sector = 128 * KiB;

// Reuse the exact JEDEC/CFI model from test_nor_strategy.cpp, and count
// halfword reads only while executing the independent readback.
struct BoundsBus final : FakeBus {
    bool comparing = false;
    uint32_t nextWord = 0, expectedWords = 0;

    BoundsBus() : FakeBus(16 * MiB) {
        maker = 1; device = 0x227e; ext1 = 0x2221; ext2 = 0x2201;
        cfiTable(cfi, 24);
    }
    uint16_t readRom(uint32_t word) override {
        if (comparing) {
            assert(mode == Read && word == nextWord && word < expectedWords);
            ++nextWord;
        }
        return FakeBus::readRom(word);
    }
    void writeRom(uint32_t word, uint16_t value) override {
        assert(!comparing);
        FakeBus::writeRom(word, value);
    }
    uint8_t readSave(uint32_t address) override {
        assert(!comparing);
        return FakeBus::readSave(address);
    }
    void writeSave(uint32_t address, uint8_t value) override {
        assert(!comparing);
        FakeBus::writeSave(address, value);
    }
    bool eepromReadBits(uint16_t*, size_t) override {
        assert(!comparing);
        return false;
    }
    bool eepromWriteBits(const uint16_t*, size_t) override {
        assert(!comparing);
        return false;
    }
    bool eepromReady() override {
        assert(!comparing);
        return false;
    }
    uint8_t byteAt(uint32_t offset) const {
        return uint8_t(rom.at(offset / 2) >> (8 * (offset % 2)));
    }
    void flipByte(uint32_t offset) {
        // Inject a single bit into model storage, not a bus command.
        rom.at(offset / 2) ^= uint16_t(1u << (8 * (offset % 2)));
    }
};

struct VerifyFault {
    BoundsBus& bus;
    uint32_t offset;
    bool injected = false;
    unsigned saveWrites = 0;
    std::vector<uint8_t> saveBefore;
};
VerifyFault* activeFault = nullptr;

void injectAtVerify(const char* phase, uint32_t done, uint32_t total) {
    if (std::strcmp(phase, "VERIFY") || done) return;
    assert(activeFault && !activeFault->injected);
    auto& fault = *activeFault;
    assert(fault.offset < total);
    fault.saveWrites = fault.bus.saveWrites;
    fault.saveBefore = fault.bus.save;
    fault.bus.flipByte(fault.offset);
    fault.injected = true;
}

unsigned rejected = 0, controls = 0, inFile = 0, outsideFile = 0;

void rejectCorruption(const std::vector<uint8_t>& data, uint32_t offset) {
    const auto n = uint32_t(data.size());
    BoundsBus bus;
    Cart cart = inspect(bus, true);
    FILE* fp = romFile(data);
    RomInfo rom;
    VerifyFault fault{bus, offset, false, 0, {}};
    activeFault = &fault;
    const bool ok = quickProgramSramFromFile(bus, cart, fp, rom, injectAtVerify);
    activeFault = nullptr;
    assert(fclose(fp) == 0);

    std::printf("VERIFY n=%u flip=%u ok=%d init=%d\n",
                n, offset, ok, cart.session.saveInit.attempted);
    std::fflush(stdout);
    assert(fault.injected && rom.ok && rom.bytes == n);
    assert(!ok && !cart.programmed && !cart.romTest.passed);
    assert(cart.operation == "final ROM verify mismatch");
    assert(!cart.session.saveInit.attempted);
    assert(bus.saveWrites == fault.saveWrites && bus.save == fault.saveBefore);
    const uint8_t original = offset < n ? data[offset] : uint8_t(0xff);
    assert(bus.byteAt(offset) == (original ^ 1));
    ++rejected;
}

void checkCompare(BoundsBus& bus, const Cart& cart, FILE* fp,
                  const RomInfo& rom, bool mismatch, uint32_t firstBad) {
    const auto writes = bus.romWrites, saveWrites = bus.saveWrites;
    const auto erases = bus.erasures;
    const auto save = bus.save;
    bus.expectedWords = (rom.bytes + 1) / 2;
    bus.nextWord = 0;
    bus.comparing = true;
    const auto result = compareRom(bus, cart, fp, rom);
    bus.comparing = false;

    assert(result.attempted && result.complete && result.passed == !mismatch);
    assert(result.checkedBytes == rom.bytes && result.expectedBytes == rom.bytes);
    assert(result.fileCrc == rom.crc && result.expectedCrc == rom.crc);
    assert((result.cartCrc != rom.crc) == mismatch);
    assert(result.badBytes == unsigned(mismatch) && result.firstBad == firstBad);
    assert(bus.nextWord == bus.expectedWords);
    assert(bus.romWrites == writes && bus.erasures == erases);
    assert(bus.saveWrites == saveWrites && bus.save == save);
}

void compareBoundary(const std::vector<uint8_t>& data, uint32_t end) {
    const auto n = uint32_t(data.size());
    BoundsBus bus;
    Cart cart = inspect(bus, true);
    FILE* fp = romFile(data);
    RomInfo rom;
    assert(quickProgramSramFromFile(bus, cart, fp, rom, nullptr));
    assert(cart.programmed && rom.bytes == n);

    // The successful write must also have left the in-sector padding erased.
    for (uint32_t i = 0; i < end; ++i)
        assert(bus.byteAt(i) == (i < n ? data[i] : uint8_t(0xff)));
    checkCompare(bus, cart, fp, rom, false, 0xffffffffu);
    ++controls;

    // At an aligned file size N == E, E-1 is the final source byte.
    // At N == E-1, the first and last padding byte are the same.
    for (uint32_t offset : std::set<uint32_t>{n - 1, n, end - 1, end}) {
        const bool mismatch = offset < n;
        std::printf("COMPARE n=%u flip=%u expected=%s\n",
                    n, offset, mismatch ? "FAIL" : "PASS");
        std::fflush(stdout);
        bus.flipByte(offset);
        checkCompare(bus, cart, fp, rom, mismatch,
                     mismatch ? offset : 0xffffffffu);
        bus.flipByte(offset);
        if (mismatch) ++inFile;
        else ++outsideFile;
    }
    assert(fclose(fp) == 0);
}
}

int main() {
    for (uint32_t n : {56584u, 56585u, Sector - 1, Sector, Sector + 1}) {
        const uint32_t end = ((n + Sector - 1) / Sector) * Sector;
        std::vector<uint8_t> data(n);
        assert(data.size() > 521);
        for (uint32_t i = 0; i < n; ++i) data[i] = uint8_t(1 + i % 251);
        header(data);
        std::memcpy(data.data() + 512, "SRAM_V113", 9);

        // A payload mismatch or any mismatch in [N,E) must fail VERIFY
        // before SAVE initialization. Do not inject outside the write range.
        for (uint32_t offset : std::set<uint32_t>{n - 1, n, end - 1})
            if (offset < end) rejectCorruption(data, offset);
        compareBoundary(data, end);
    }
    assert(rejected == 12 && controls == 5 && inFile == 5 && outsideFile == 12);
    std::printf("PASS M05-03a: %u cases (VERIFY rejects %u, Compare controls %u, in-file %u, outside-file %u)\n",
                rejected + controls + inFile + outsideFile, rejected, controls, inFile, outsideFile);
}
