// SPDX-License-Identifier: GPL-3.0-or-later
// #198: standalone HOST check of the production B2SV write transaction.
// No real disk filling or cartridge I/O: impose a byte budget on PosixFiles.
#include "save_backup.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>
#include <unistd.h>

using namespace b2se::save_backup;
using Bytes = std::vector<uint8_t>;

namespace {
constexpr size_t Header = 188, Block = 1024, Trailer = 4;
unsigned checks = 0, scenarios = 0;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        std::cerr << "FAIL " << checks << ": " << what << '\n';
        std::exit(1);
    }
}

struct Temp {
    std::filesystem::path dir;
    Temp() {
        char name[] = "/tmp/b2s-enospc-XXXXXX";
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
    check(f.is_open(), "read test file");
    Bytes bytes(std::istreambuf_iterator<char>(f), {});
    check(!f.bad(), "read test file complete");
    return bytes;
}

Attempt fixture(Payload type, uint32_t bytes) {
    return {{0x12345678, 1024*1024, Medium::Separate, type, bytes,
             "synthetic-board", "exact-format-v1"}, 11, 22, 33, true, false};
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

struct BudgetFiles final : FileOps {
    PosixFiles real;
    const size_t budget, maxTransfer;
    size_t written = 0;
    unsigned created = 0, opened = 0, closed = 0, syncs = 0;
    unsigned writeCalls = 0, shortWrites = 0, fullErrors = 0;
    int lastError = 0;

    explicit BudgetFiles(size_t b, size_t m = size_t(-1)) : budget(b), maxTransfer(m) {}
    int createExclusive(const char* path) override {
        const int fd = real.createExclusive(path);
        if (fd >= 0) ++created;
        else lastError = errno;
        return fd;
    }
    int openRead(const char* path) override {
        const int fd = real.openRead(path);
        if (fd >= 0) ++opened;
        return fd;
    }
    std::ptrdiff_t write(int fd, const uint8_t* p, size_t n) override {
        ++writeCalls;
        if (written == budget) {
            ++fullErrors;
            errno = ENOSPC;
            lastError = errno;
            return -1;
        }
        const size_t count = std::min({n, budget-written, maxTransfer});
        const auto got = real.write(fd, p, count);
        if (got > 0) {
            written += size_t(got);
            if (size_t(got) < n) ++shortWrites;
        }
        return got;
    }
    std::ptrdiff_t read(int fd, uint8_t* p, size_t n) override {
        return real.read(fd, p, n);
    }
    bool sync(int fd) override {
        ++syncs;
        return real.sync(fd);
    }
    bool close(int fd) override {
        ++closed;
        return real.close(fd);
    }
};

void testFixture(const Temp& temp, unsigned& index, const Attempt& old) {
    Bytes data(old.old.bytes);
    for (size_t i=0; i<data.size(); ++i) data[i] = uint8_t(i ^ (i>>8) ^ 0xA5);
    const size_t total = Header + data.size() + Trailer;
    PosixFiles real;
    Source oldSource(old, data);
    const auto oldPath = temp.file(index++);
    const auto oldCapture = capture(real, oldSource, old, oldPath);
    check(oldCapture.status == Status::Verified && oldCapture.receipt.valid(), "previous verified copy");
    const auto preserved = readFile(oldPath);
    check(preserved.size() == total, "previous file length");

    Attempt fresh = old;
    ++fresh.operation;
    Source controlSource(fresh, data);
    const auto referencePath = temp.file(index++);
    // Exactly enough room, and successful short writes (no ENOSPC).
    BudgetFiles enough(total, 13);
    const auto good = capture(enough, controlSource, fresh, referencePath);
    check(good.status == Status::Verified && good.receipt.valid(), "exact quota control");
    check(enough.written == total && enough.fullErrors == 0 && enough.shortWrites > 0,
          "exact budget with positive short writes");
    check(enough.created == 1 && enough.opened == 1 && enough.closed == 2 && enough.syncs == 1,
          "successful transaction closes and reopens");
    const auto reference = readFile(referencePath);
    check(reference.size() == total, "control length");
    check(std::equal(data.begin(), data.end(), reference.begin()+Header), "control payload equal");
    check(verifyPrerequisite(real, controlSource, fresh, &good.receipt) == Status::Verified,
          "control re-verifies receipt");

    // Zero space, inside header, exact header, exact first block, one
    // byte of next block, and all four positions of the CRC trailer.
    const size_t budgets[] = {
        0, 1, Header-1, Header, Header+Block, Header+Block+1,
        total-Trailer, total-3, total-2, total-1
    };
    uint64_t operation = fresh.operation;
    for (size_t budget : budgets) {
        ++scenarios;
        fresh.operation = ++operation;
        Source src(fresh, data);
        // Independent expected prefix: the successful control has the same
        // payload and CRC, but its v1 header operation differs (bytes 44..51).
        auto expected = reference;
        for (unsigned k=0; k<8; ++k) expected[44+k] = uint8_t(fresh.operation >> (8*k));
        const auto path = temp.file(index++);
        BudgetFiles limited(budget);
        const auto failed = capture(limited, src, fresh, path);
        check(failed.status == Status::FileWrite && !failed.receipt.valid(),
              "ENOSPC yields FileWrite and no receipt");
        check(!prerequisitePassed(failed.status), "failed capture does not pass prerequisite");
        check(limited.fullErrors == 1 && limited.lastError == ENOSPC && limited.written == budget,
              "one ENOSPC at exact offset, no write retry after error");
        const bool withinWrite = budget == 1 || budget == Header-1 ||
            budget == Header+Block+1 || (budget > total-Trailer);
        check((limited.shortWrites > 0) == withinWrite, "positive-short vs boundary failure");
        check(limited.created == 1 && limited.closed == 1 && limited.opened == 0 && limited.syncs == 0,
              "failed transaction closes without sync/readback");
        const auto partial = readFile(path);
        check(partial.size() == budget, "exact partial length");
        check(std::equal(partial.begin(), partial.end(), expected.begin()), "exact partial prefix");
        check(readFile(oldPath) == preserved && oldCapture.receipt.storedIntact(real),
              "previous verified copy unchanged");

        check(verifyPrerequisite(real, src, fresh, &failed.receipt) == Status::ReceiptMismatch,
              "empty receipt rejected");
        check(verifyPrerequisite(real, src, fresh, &oldCapture.receipt) == Status::ReceiptMismatch,
              "old receipt cannot satisfy new attempt");
        check(verifyPrerequisite(real, oldSource, old, &oldCapture.receipt) == Status::Verified,
              "previous copy still verifies for original attempt");

        Attempt next = fresh;
        next.operation = ++operation;
        Source nextSrc(next, data);
        BudgetFiles retry(total);
        const auto samePath = capture(retry, nextSrc, next, path);
        check(samePath.status == Status::CreateFailed && !samePath.receipt.valid(),
              "retry cannot reuse partial filename");
        check(retry.created == 0 && retry.writeCalls == 0 && retry.closed == 0 && retry.lastError == EEXIST,
              "retry fails at exclusive create");
        check(readFile(path) == partial && readFile(oldPath) == preserved,
              "retry preserves partial and previous copy");
        // A new operation, new path, and sufficient capacity can succeed.
        BudgetFiles recovered(total);
        const auto recoveredPath = temp.file(index++);
        next.operation = ++operation;
        Source recoveredSource(next, data);
        const auto recoveredCopy = capture(recovered, recoveredSource, next, recoveredPath);
        check(recoveredCopy.status == Status::Verified && recoveredCopy.receipt.valid(),
              "fresh filename recovery succeeds");
        check(verifyPrerequisite(real, recoveredSource, next, &recoveredCopy.receipt) == Status::Verified,
              "new receipt re-verifies");
        check(readFile(path) == partial && readFile(oldPath) == preserved,
              "successful new copy leaves both older files intact");
        check(src.outside == 0 && nextSrc.outside == 0 && recoveredSource.outside == 0,
              "source never read outside logical window");
        std::cout << "PASS payload=" << data.size() << " budget=" << budget
                  << " ENOSPC partial=" << partial.size() << " retry/new path verified\n";
    }
    check(controlSource.outside == 0 && oldSource.outside == 0, "all source reads bounded");
}
} // namespace

int main() {
    Temp temp;
    unsigned index = 0;
    testFixture(temp, index, fixture(Payload::Eeprom, 8192));
    testFixture(temp, index, fixture(Payload::Sram, 32768));
    testFixture(temp, index, fixture(Payload::Flash, 131072));
    std::cout << "PASS #198: " << scenarios << " ENOSPC scenarios, 3 exact-budget controls, "
              << checks << " checks; existing and partial bytes preserved\n";
}
