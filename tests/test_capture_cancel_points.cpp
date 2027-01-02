// SPDX-License-Identifier: GPL-3.0-or-later
// #202: cancel at boundaries of the real SramSource capture and recheck.
// Synthetic Bus and temporary files only. No hardware commands in any case.
#include "old_save_source.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace b2se;
using namespace b2se::old_save;
using Bytes = std::vector<uint8_t>;

namespace {
constexpr uint32_t ImageBytes = MiB, Physical = 2*MiB, Sector = 128*KiB, SramBytes = 32*KiB;
constexpr uint32_t Header = 188, Block = 1024, Trailer = 4;
constexpr uint32_t OldCrc = 0x27f7b403u;
unsigned checks = 0, negatives = 0, controls = 0;
std::string context;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) throw std::runtime_error(context + ": " + what);
}

struct Temp {
    std::filesystem::path dir;
    Temp() {
        char name[] = "/tmp/b2s-capture-cancel-XXXXXX";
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
    check(bool(f), "open test copy");
    Bytes bytes(std::istreambuf_iterator<char>(f), {});
    check(!f.bad(), "read test copy");
    return bytes;
}

Bytes syntheticImage() {
    // Same synthetic CRC/length fixture as test_old_save_source.cpp:
    // no actual game bytes, just a test header, FF and four fixture bytes.
    Bytes data(ImageBytes, 0xff);
    std::memcpy(data.data()+0xa0, "SYNTH TEST  ", 12);
    data[0xb2] = 0x96;
    uint8_t sum = 0;
    for (unsigned i=0xa0; i<=0xbc; ++i) sum -= data[i];
    data[0xbd] = sum-0x19;
    const uint8_t tail[] = {0x3e, 0xe4, 0xfd, 0xc3};
    std::copy(std::begin(tail), std::end(tail), data.end()-4);
    return data;
}

struct CloseFile { void operator()(FILE* f) const { std::fclose(f); } };
using File = std::unique_ptr<FILE, CloseFile>;
File reference(const Bytes& data) {
    File f(std::tmpfile());
    check(bool(f) && std::fwrite(data.data(), 1, data.size(), f.get()) == data.size() &&
          !std::fflush(f.get()) && !std::fseek(f.get(), 0, SEEK_SET), "synthetic reference");
    return f;
}

enum class Point { None, FileLast, TailBoundary, TailLast, SramInner,
                   SramLast, Reopen, ReopenRead, ReopenClose };
const char* name(Point p) {
    switch (p) {
    case Point::None: return "control";
    case Point::FileLast: return "last file block";
    case Point::TailBoundary: return "ROM/tail boundary";
    case Point::TailLast: return "last tail block";
    case Point::SramInner: return "inside SRAM read";
    case Point::SramLast: return "last SRAM byte";
    case Point::Reopen: return "backup reopen";
    case Point::ReopenRead: return "backup reread";
    case Point::ReopenClose: return "backup read close";
    }
    return "unknown";
}

struct Cancel {
    WriteStop stop;
    Point point = Point::None;
    unsigned hits = 0;
    uint32_t romReads = 0, saveReads = 0, romAtCancel = 0, saveAtCancel = 0;
    void hit() {
        ++hits;
        romAtCancel = romReads;
        saveAtCancel = saveReads;
        stop.requested = true;
    }
};

// No command implementation. Even a regression that invokes a command
// can only increment a test counter, not change the simulated contents.
struct Device final : Bus {
    const Bytes rom, save;
    Cancel& cancel;
    unsigned romWrites = 0, saveWrites = 0, serialCalls = 0;
    static Bytes padded(Bytes data) { data.resize(Physical, 0xff); return data; }
    static Bytes payload() {
        Bytes b(SramBytes);
        for (size_t i=0; i<b.size(); ++i) b[i] = uint8_t(i*37u+(i>>8));
        return b;
    }
    explicit Device(const Bytes& image, Cancel& c) : rom(padded(image)), save(payload()), cancel(c) {}
    uint16_t readRom(uint32_t w) override {
        if (w >= rom.size()/2) check(false, "ROM read out of bounds");
        ++cancel.romReads;
        return uint16_t(rom[2*w]) | (uint16_t(rom[2*w+1]) << 8);
    }
    uint8_t readSave(uint32_t a) override {
        if (a >= save.size()) check(false, "SRAM read out of bounds");
        ++cancel.saveReads;
        if ((cancel.point == Point::SramInner && cancel.saveReads == 17) ||
            (cancel.point == Point::SramLast && cancel.saveReads == SramBytes)) cancel.hit();
        return save[a];
    }
    void writeRom(uint32_t, uint16_t) override { ++romWrites; }
    void writeSave(uint32_t, uint8_t) override { ++saveWrites; }
    bool eepromWriteBits(const uint16_t*, size_t) override { ++serialCalls; return false; }
    bool eepromReadBits(uint16_t*, size_t) override { ++serialCalls; return false; }
    bool eepromReady() override { ++serialCalls; return false; }
    bool noCommands() const { return romWrites == 0 && saveWrites == 0 && serialCalls == 0; }
};

// Independent evidence is supplied only as a synthetic fixture, not a real
// cartridge profile. The normal SramSource mapping checks still execute.
Cart scan() {
    Cart c;
    c.commanded = c.restored = c.idValid = true;
    c.capacityUncertain = false;
    c.driver = NorDriver::AmdDirect;
    c.matches = 1; c.probeGroup = 1;
    c.maker = 0x1234; c.device = 0x5678;
    c.profileMin = c.profileMax = c.romLimit = Physical;
    c.cfi.valid = true; c.cfi.bytes = Physical; c.cfi.commandSet = 2;
    c.cfi.count = c.cfi.stride = 1; c.cfi.encoding = 0;
    c.cfi.regions[0] = {Physical/Sector, Sector};
    return c;
}

struct Monitor {
    const Device& device;
    const Cart& cart;
    const Observation expected;
    static bool live(void* ctx, const Bus& b, const Cart& c, const Observation& s) {
        const auto& m = *static_cast<Monitor*>(ctx);
        const auto& e = m.expected;
        return &b == &m.device && &c == &m.cart && s.board == e.board && s.revision == e.revision &&
            s.session == e.session && s.generation == e.generation && s.operation == e.operation &&
            s.independent && s.stable && !s.conflict && s.readArray;
    }
};

Cancel* progressContext = nullptr; // callbacks are single-threaded in production
void progress(const char* phase, uint32_t done, uint32_t total) {
    auto& c = *progressContext;
    if ((c.point == Point::FileLast && std::strcmp(phase, "OLD ROM FILE") == 0 &&
         done == total && done == ImageBytes) ||
        (std::strcmp(phase, "OLD ROM COMPARE") == 0 &&
         ((c.point == Point::TailBoundary && done == ImageBytes) ||
          (c.point == Point::TailLast && done == total && done == Physical)))) c.hit();
}

struct Files final : sb::FileOps {
    sb::PosixFiles real;
    Cancel& cancel;
    unsigned creates = 0, opens = 0, closes = 0;
    unsigned reads = 0, writes = 0, syncs = 0;
    bool reading = false;
    explicit Files(Cancel& c) : cancel(c) {}
    int createExclusive(const char* path) override {
        const int fd = real.createExclusive(path);
        if (fd >= 0) { ++creates; reading = false; }
        return fd;
    }
    int openRead(const char* path) override {
        const int fd = real.openRead(path);
        if (fd >= 0) {
            ++opens; reading = true;
            if (cancel.point == Point::Reopen) cancel.hit();
        }
        return fd;
    }
    std::ptrdiff_t write(int fd, const uint8_t* p, size_t n) override {
        ++writes;
        return real.write(fd,p,n);
    }
    std::ptrdiff_t read(int fd, uint8_t* p, size_t n) override {
        ++reads;
        const auto r = real.read(fd,p,n);
        if (cancel.point == Point::ReopenRead && reading && r > 0 && cancel.hits == 0) cancel.hit();
        return r;
    }
    bool sync(int fd) override { ++syncs; return real.sync(fd); }
    bool close(int fd) override {
        const bool wasReading = reading;
        reading = false;
        ++closes;
        const bool ok = real.close(fd);
        if (cancel.point == Point::ReopenClose && wasReading) cancel.hit();
        return ok;
    }
};

struct Action {
    unsigned policies = 0, calls = 0;
    static bool allowed(void* p, const Bus&, const Cart&, const sb::Attempt&) {
        ++static_cast<Action*>(p)->policies; return true;
    }
    static bool first(void* p, Bus&) { ++static_cast<Action*>(p)->calls; return true; }
};

sb::Attempt expectedAttempt(const Observation& obs) {
    return {{OldCrc, ImageBytes, sb::Medium::Separate, sb::Payload::Sram, SramBytes,
             obs.board+"/"+obs.revision,"sram-linear-v1"}, obs.session, obs.generation,
             obs.operation,true,false};
}

bool isRomPoint(Point p) {
    return p == Point::FileLast || p == Point::TailBoundary || p == Point::TailLast;
}

void run(const Temp& temp, const Bytes& image, unsigned index, Point p, bool recheck) {
    context = std::string(recheck ? "dispatch: " : "capture: ")+name(p);
    Cancel c;
    progressContext = &c;
    Device bus(image,c);
    const auto cart = scan();
    check(canTestNor(cart), "synthetic mapping fixture valid");
    const Revision profile{"test","A",{cart.maker,cart.device,0,0},Physical,Sector,
                           NorDriver::AmdDirect,sd::Kind::SramFram,SramBytes,true,true};
    const Observation obs{"test","A",1,2,100+index,true,true,false,true};
    Monitor m{bus,cart,obs};
    Action action;
    SramSource src(bus,cart,obs,Monitor::live,&m,&c.stop,{&action,Action::allowed,Action::first});
    Files files(c);
    auto old = reference(image);
    const auto path = temp.file(index);
    check(!std::filesystem::exists(path), "fresh B2SV name");
    if (!recheck) c.point = p;
    const auto result = src.capture({profile},old.get(),files,path,progress);
    Bytes captured;
    if (recheck || p == Point::None) {
        check(result.state == State::Captured && result.rom.status == old_rom::Status::Matched &&
              result.backup.status == sb::Status::Verified && result.backup.receipt.valid(),
              "clean initial capture");
        check(c.saveReads == 2*SramBytes, "capture and independent SRAM compare");
        captured = readFile(path);
        check(captured.size() == Header+SramBytes+Trailer &&
              std::equal(bus.save.begin(),bus.save.end(),captured.begin()+Header), "exact backup payload");
        check(!action.policies && !action.calls && bus.noCommands(), "capture read-only");
        // Recheck counters relative to the clean initial capture.
        c.romReads = c.saveReads = 0;
        c.point = p;
        const auto d = src.dispatch(old.get(),files,progress);
        if (p == Point::None) {
            check(d == Dispatch::Started && action.policies == 1 && action.calls == 1,
                  "clean dispatch reaches mock action only");
            check(c.saveReads == SramBytes && c.hits == 0, "complete clean recheck");
        } else {
            check(d == (isRomPoint(p) ? Dispatch::OldImage : Dispatch::Backup),
                  "cancelled dispatch refused at expected stage");
            check(!action.policies && !action.calls, "cancelled dispatch no action");
        }
        check(readFile(path) == captured, "verified copy unchanged");
    } else {
        check(!result.backup.receipt.valid() &&
              result.state == (isRomPoint(p) ? State::OldImage : State::Backup),
              "cancelled capture no valid receipt");
        if (isRomPoint(p)) {
            check(result.rom.status == old_rom::Status::Cancelled && !files.creates &&
                  c.saveReads == 0 && !std::filesystem::exists(path), "cancel ROM before SAVE or copy");
        } else {
            check(result.rom.status == old_rom::Status::Matched &&
                  result.backup.status == sb::Status::Stale && files.creates == 1,
                  "cancel backup revokes transaction");
            captured = readFile(path);
            size_t expected = Header+SramBytes+Trailer;
            if (p == Point::SramInner) expected = Header;
            if (p == Point::SramLast) expected = Header+SramBytes-Block;
            check(captured.size() == expected, "partial/full copy retained without receipt");
        }
        check(!action.policies && !action.calls, "capture never invokes action");
    }
    check(files.closes == files.creates+files.opens, "all opened descriptors closed");
    if (p != Point::None) {
        check(c.hits == 1 && c.stop.requested, "exact cancellation point hit");
        check(c.romReads == c.romAtCancel && c.saveReads == c.saveAtCancel,
              "no extra bus reads after cancellation");
        // Dispatch performs a 96-word retained header veto before file scan.
        const uint32_t headerVeto = recheck ? 96 : 0;
        if (p == Point::FileLast) check(c.romReads == headerVeto && c.saveReads == 0, "cancel after file before ROM compare");
        if (p == Point::TailBoundary) check(c.romReads == headerVeto+ImageBytes/2 && !c.saveReads, "no tail read");
        if (p == Point::TailLast) check(c.romReads == headerVeto+Physical/2 && !c.saveReads, "cancel before SAVE");
        if (p == Point::SramInner) check(c.saveReads == 17, "stop inside first SRAM block");
        if (p == Point::SramLast) check(c.saveReads == SramBytes, "stop at final SRAM byte");
        if (p == Point::Reopen || p == Point::ReopenRead)
            check(c.saveReads == (recheck ? 0u : SramBytes), "no SRAM compare after reopen cancel");
        if (p == Point::ReopenClose)
            check(c.saveReads == (recheck ? SramBytes : 2*SramBytes), "cancel after last compare");
        ++negatives;
    } else ++controls;
    // Clear BOTH flags and restore the same observation. Revoked/spent
    // operation must still be unusable, including a retry of capture.
    c.stop.requested = c.stop.stopped = false;
    c.point = Point::None;
    const auto romReads = c.romReads, saveReads = c.saveReads;
    const auto openCount = files.opens, createCount = files.creates, writeCount = files.writes;
    uint8_t byte = 0;
    check(!src.current(expectedAttempt(obs)) && src.readAt(0,&byte,1) < 0,
          "clearing cancellation cannot revive source");
    check(src.dispatch(old.get(),files,progress) == Dispatch::Unavailable, "no redispatch");
    check(src.capture({profile},old.get(),files,path,progress).state == State::Stale, "no recapture");
    check(c.romReads == romReads && c.saveReads == saveReads && files.opens == openCount &&
          files.creates == createCount && files.writes == writeCount, "stale retry performs no I/O");
    check(bus.noCommands(), "zero NOR/SAVE/EEPROM commands");
    check(action.calls == (p==Point::None ? 1u : 0u), "action not repeated");
    if (std::filesystem::exists(path)) check(readFile(path) == captured, "copy unchanged after retry");
    progressContext = nullptr;
    std::cout << "PASS " << context << '\n';
}
} // namespace

int main() {
    try {
        Temp temp;
        const auto image = syntheticImage();
        unsigned index = 0;
        const Point points[] = {Point::FileLast,Point::TailBoundary,Point::TailLast,Point::SramInner,
                                Point::SramLast,Point::Reopen,Point::ReopenRead,Point::ReopenClose};
        for (Point p : points) run(temp,image,index++,p,false);
        for (Point p : points) run(temp,image,index++,p,true);
        run(temp,image,index++,Point::None,true);
        std::cout << "PASS #202: " << negatives << " cancellation scenarios, " << controls
                  << " fresh control, " << checks << " checks; zero bus write commands\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << checks << ": " << e.what() << '\n';
        return 1;
    }
}
