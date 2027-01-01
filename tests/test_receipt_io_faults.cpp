// SPDX-License-Identifier: GPL-3.0-or-later
// #200: exercise production Receipt::storedIntact over real temporary B2SV
// files. FileOps injects read-only faults; no physical bus or SD is used.
#include "save_backup.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <unistd.h>

using namespace b2se::save_backup;
using Bytes = std::vector<uint8_t>;

namespace {
constexpr size_t Header = 188, Block = 1024, Trailer = 4;
constexpr size_t Unlimited = std::numeric_limits<size_t>::max();
unsigned checks = 0, refusals = 0, controls = 0;
std::string context;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) throw std::runtime_error(context + ": " + what);
}

struct Temp {
    std::filesystem::path dir;
    Temp() {
        char name[] = "/tmp/b2s-receipt-XXXXXX";
        const char* p = mkdtemp(name);
        check(p != nullptr, "temp directory");
        dir = p;
    }
    ~Temp() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string file(unsigned i) const {
        return (dir / ("V" + std::to_string(1000000 + i) + ".BAK")).string();
    }
};

Bytes readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    check(f.is_open(), "read fixture file");
    Bytes bytes(std::istreambuf_iterator<char>(f), {});
    check(!f.bad(), "read complete fixture");
    return bytes;
}

Attempt fixture(Payload type, uint32_t bytes, unsigned i) {
    return {{0x12345678, 1024*1024, Medium::Separate, type, bytes,
             "synthetic-board", "exact-format-v1"}, 11, 22, 33+i, true, false};
}

struct Source final : ReadOnlySource {
    const Attempt expected;
    const Bytes data;
    unsigned reads = 0, outside = 0;

    Source(const Attempt& a, const Bytes& b) : expected(a), data(b) {}
    bool current(const Attempt& a) override {
        const auto& x = a.old;
        const auto& y = expected.old;
        return a.session == expected.session && a.generation == expected.generation &&
            a.operation == expected.operation && a.safeRead == expected.safeRead &&
            a.oldNoSaveProven == expected.oldNoSaveProven &&
            x.romCrc == y.romCrc && x.romBytes == y.romBytes && x.medium == y.medium &&
            x.payload == y.payload && x.bytes == y.bytes &&
            x.profile == y.profile && x.layout == y.layout;
    }
    std::ptrdiff_t readAt(uint32_t off, uint8_t* p, size_t n) override {
        ++reads;
        if (off == data.size()) return 0;
        if (off > data.size() || n > data.size()-off) {
            ++outside;
            return -1;
        }
        std::copy_n(data.data()+off, n, p);
        return std::ptrdiff_t(n);
    }
};

enum class Fault { None, Open, ReadError, EarlyEof, OversizedCount };

// Return faults without changing fixture bytes. A reported close failure
// occurs after the actual descriptor has been closed: callers must not retry.
struct ReadFiles final : FileOps {
    PosixFiles real;
    const std::string path;
    const Fault fault;
    const size_t faultAt, maxTransfer;
    const bool failClose;
    int active = -1;
    size_t offset = 0;
    unsigned openCalls = 0, opened = 0, readCalls = 0, closeCalls = 0;
    unsigned shortReads = 0, injected = 0, afterFault = 0, wrongFd = 0;
    unsigned actualCloses = 0, eofReads = 0, unexpectedMutations = 0;
    bool wrongPath = false;

    ReadFiles(std::string p, Fault f = Fault::None, size_t at = Unlimited,
              size_t cap = Unlimited, bool badClose = false)
        : path(std::move(p)), fault(f), faultAt(at), maxTransfer(cap), failClose(badClose) {}
    ~ReadFiles() override {
        // On a failed assertion only, release a leaked HOST descriptor.
        if (active >= 0) real.close(active);
    }

    int createExclusive(const char*) override {
        ++unexpectedMutations;
        return -1;
    }
    int openRead(const char* p) override {
        ++openCalls;
        if (path != p || active >= 0) {
            wrongPath = true;
            return -1;
        }
        if (fault == Fault::Open) {
            ++injected;
            errno = EIO;
            return -1;
        }
        active = real.openRead(p);
        if (active >= 0) ++opened;
        return active;
    }
    std::ptrdiff_t write(int, const uint8_t*, size_t) override {
        ++unexpectedMutations;
        return -1;
    }
    std::ptrdiff_t read(int fd, uint8_t* p, size_t n) override {
        ++readCalls;
        if (active < 0 || fd != active) {
            ++wrongFd;
            return -1;
        }
        if (injected) ++afterFault;
        const bool readFault = fault == Fault::ReadError || fault == Fault::EarlyEof ||
                               fault == Fault::OversizedCount;
        if (readFault && offset >= faultAt) {
            ++injected;
            if (fault == Fault::EarlyEof) return 0;
            if (fault == Fault::OversizedCount) return std::ptrdiff_t(n+1);
            errno = EIO;
            return -1;
        }
        size_t count = std::min(n, maxTransfer);
        if (readFault) count = std::min(count, faultAt-offset);
        const auto got = real.read(fd, p, count);
        if (got == 0) ++eofReads;
        if (got > 0) {
            offset += size_t(got);
            if (size_t(got) < n) ++shortReads;
        }
        return got;
    }
    bool sync(int) override {
        ++unexpectedMutations;
        return false;
    }
    bool close(int fd) override {
        ++closeCalls;
        if (active < 0 || fd != active) {
            ++wrongFd;
            return false;
        }
        const bool ok = real.close(fd);
        active = -1;
        if (ok) ++actualCloses;
        if (failClose) {
            errno = EIO;
            return false;
        }
        return ok;
    }
};

void runCase(const Receipt& receipt, const Bytes& before, ReadFiles& f,
             const std::string& label, bool expected) {
    context = label + " size=" + std::to_string(before.size());
    const auto originalPath = receipt.path();
    const auto originalCrc = receipt.crc();
    const bool intact = receipt.storedIntact(f);
    check(intact == expected, expected ? "clean read rejected" : "false intact result");
    check(f.openCalls == 1 && !f.wrongPath, "open exact receipt path once");
    const unsigned opens = f.fault == Fault::Open ? 0 : 1;
    check(f.opened == opens && f.closeCalls == opens && f.actualCloses == opens &&
          f.active == -1 && f.wrongFd == 0, "close each opened descriptor exactly once");
    check(f.unexpectedMutations == 0, "storedIntact never creates, writes or syncs");
    check(f.afterFault == 0, "no read after injected fault");
    if (f.fault != Fault::None) check(f.injected == 1, "exactly one injected fault");
    if (f.fault == Fault::Open) {
        check(f.readCalls == 0 && f.offset == 0, "failed open does not read");
    } else if (f.fault != Fault::None) {
        check(f.offset == f.faultAt, "read reached exact fault offset");
        check(f.eofReads == 0, "no genuine EOF before injected fault");
    } else {
        check(f.offset == before.size() && f.eofReads == 1, "complete read including exact EOF");
        if (f.maxTransfer != Unlimited) check(f.shortReads > 0, "positive short reads exercised");
    }
    // Receipt validity is historical provenance, not a successful read or an
    // authorization to write. Failures must not mutate the trusted file.
    check(receipt.valid() && receipt.path() == originalPath && receipt.crc() == originalCrc,
          "receipt metadata unchanged");
    check(readFile(originalPath) == before, "B2SV unchanged byte-for-byte");
    if (expected) ++controls;
    else ++refusals;
    std::cout << "PASS " << context << " -> " << (intact ? "intact" : "refused") << '\n';
}

void testFixture(const Temp& temp, const Attempt& a, unsigned index) {
    context = "capture fixture";
    Bytes data(a.old.bytes);
    for (size_t i=0; i<data.size(); ++i) data[i] = uint8_t(i ^ (i>>8) ^ 0xA5);
    Source src(a, data);
    const auto path = temp.file(index);
    PosixFiles real;
    const auto cap = capture(real, src, a, path);
    check(cap.status == Status::Verified && cap.receipt.valid(), "capture verified file");
    const auto before = readFile(path);
    const size_t total = Header + data.size() + Trailer;
    check(before.size() == total && std::equal(data.begin(), data.end(), before.begin()+Header),
          "fixture has expected payload and size");
    const auto reads = src.reads;

    { ReadFiles f(path); runCase(cap.receipt, before, f, "normal", true); }
    { ReadFiles f(path, Fault::None, Unlimited, 7);
      runCase(cap.receipt, before, f, "positive shorts", true); }
    { ReadFiles f(path, Fault::Open); runCase(cap.receipt, before, f, "open EIO", false); }

    // Both an I/O error and an unexpected EOF after a positive short or at
    // the exact boundary of a header, payload block or CRC trailer.
    const size_t offsets[] = {0, 1, Header-1, Header, Header+Block, Header+Block+1,
        Header+data.size()/2, Header+data.size()-1, total-4, total-3, total-2, total-1};
    for (size_t off : offsets) {
        { ReadFiles f(path, Fault::ReadError, off);
          runCase(cap.receipt, before, f, "read EIO at " + std::to_string(off), false); }
        { ReadFiles f(path, Fault::EarlyEof, off);
          runCase(cap.receipt, before, f, "premature EOF at " + std::to_string(off), false); }
    }
    // The final EOF probe itself must succeed, not be mistaken for EOF.
    { ReadFiles f(path, Fault::ReadError, total);
      runCase(cap.receipt, before, f, "EIO at expected EOF", false); }
    { ReadFiles f(path, Fault::OversizedCount, Header);
      runCase(cap.receipt, before, f, "invalid oversized read return", false); }
    { ReadFiles f(path, Fault::None, Unlimited, Unlimited, true);
      runCase(cap.receipt, before, f, "close EIO after full read", false); }
    { ReadFiles f(path, Fault::ReadError, Header+1, Unlimited, true);
      runCase(cap.receipt, before, f, "read and close EIO", false); }
    { ReadFiles f(path); runCase(cap.receipt, before, f, "clean retry after faults", true); }
    check(src.reads == reads && src.outside == 0, "storedIntact never consults source");
}

} // namespace

int main() {
    try {
        Temp temp;
        testFixture(temp, fixture(Payload::Eeprom, 8192, 0), 0);
        testFixture(temp, fixture(Payload::Sram, 32768, 1), 1);
        testFixture(temp, fixture(Payload::Flash, 131072, 2), 2);
        // A receipt never issued by capture must not access even a valid path.
        Receipt empty;
        ReadFiles f(temp.file(0));
        context = "default receipt";
        check(!empty.storedIntact(f) && f.openCalls == 0 && f.readCalls == 0 &&
              f.closeCalls == 0 && f.unexpectedMutations == 0, "invalid receipt no I/O");
        ++refusals;
        std::cout << "PASS #200: " << refusals << " refusals, " << controls
                  << " controls, " << checks << " checks; files unchanged\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << checks << ": " << e.what() << '\n';
        return 1;
    }
}
