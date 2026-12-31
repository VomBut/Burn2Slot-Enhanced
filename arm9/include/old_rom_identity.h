// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <cstring>

// M06-05a-11, first integration boundary. Identify the OLD image by exact
// comparison to a separately supplied reference, not the new ROM selection.
// Neither a NOR ID, an erased-looking tail, nor this result establishes the
// physical SAVE protocol, layout, or permission to erase.
namespace b2se::old_rom {
struct Lease {
    uint64_t session = 0, generation = 0, operation = 0;
    uint32_t physicalBytes = 0, mappedBytes = 0;
    // Independent evidence, not passive mirror hints or an untested CFI limit.
    bool geometryVerified = false, readArrayVerified = false;
};
inline bool valid(const Lease& l) {
    // The unmapped EEPROM-at-32MiB case remains blocked, even if a
    // caller asks to scan only the smaller mapped window.
    return l.session && l.generation && l.operation &&
           l.geometryVerified && l.readArrayVerified &&
           l.physicalBytes >= 0xc0 && !(l.physicalBytes & 1) &&
           l.physicalBytes < MaxRom && l.mappedBytes == l.physicalBytes;
}
class ReadOnlyRom {
public:
    // Current must link the independent geometry/read-mode proof to this
    // insertion, source selection and operation, and revoke on changes,
    // cancellation or errors. The DS producer is NOT implemented here.
    virtual bool current(const Lease&) = 0;
    virtual bool readWord(uint32_t word, uint16_t& value) = 0;
    virtual ~ReadOnlyRom() = default;
};
// Access exactly the established word window via Bus::readRom; this adapter
// does not sample SAVE, switch modes, reset NOR or issue any probe commands.
// The independent live-check must be supplied by the integration layer.
class BusReader final : public ReadOnlyRom {
public:
    using Current = bool(*)(void*, const Lease&);
    BusReader(Bus& bus, const Lease& lease, Current check, void* ctx)
        : bus_(bus), lease_(lease), check_(check), ctx_(ctx) {}
    bool current(const Lease& l) override {
        return valid(lease_) && valid(l) && l.session == lease_.session &&
               l.generation == lease_.generation && l.operation == lease_.operation &&
               l.physicalBytes == lease_.physicalBytes && l.mappedBytes == lease_.mappedBytes &&
               check_ && check_(ctx_, l);
    }
    bool readWord(uint32_t word, uint16_t& value) override {
        if (word >= lease_.mappedBytes / 2 || !current(lease_)) return false;
        value = bus_.readRom(word);
        return true;
    }
private:
    Bus& bus_;
    Lease lease_;
    Current check_;
    void* ctx_;
};

enum class Status {
    Matched, InvalidLease, Stale, Cancelled, InvalidReference, UnknownGame,
    UnsupportedGame, ReferenceTooLarge, ReferenceChanged, ReadFailed,
    ImageMismatch, NonErasedTail
};
// Only the independently mapped, separate SRAM path supplies a sector
// size. Default verification still requires an entirely erased tail.
// Match testNor pass 2 (low or high) or testNorAuto (both sets), never
// mixing layouts between sectors. This proves content, not provenance.
enum class Tail : uint8_t { Erased=1, Low=2, High=4, Disjoint=8 };
class TailCheck {
    uint32_t sector_,start_;
    static constexpr unsigned all=unsigned(Tail::Erased)|unsigned(Tail::Low)|
                                  unsigned(Tail::High)|unsigned(Tail::Disjoint);
    unsigned possible_=all;
    static uint16_t mark(uint32_t index,uint32_t delta) {
        if(!delta) return uint16_t(0x5400u|index);
        if(delta==1) return uint16_t(~(0x5400u|index));
        unsigned bit=0;
        while(delta>2){delta>>=1;++bit;}
        return uint16_t(0x3900u|bit);
    }
public:
    TailCheck(uint32_t bytes,uint32_t sector):sector_(sector),
        start_(sector?((bytes+sector-1)/sector)*sector:bytes){}
    bool accept(uint32_t offset,uint16_t got) {
        if(!sector_ || offset<start_) return got==0xffff;
        const uint32_t low=(offset & (sector_-1))/2;
        const uint32_t high=(sector_/2-1)^low;
        const bool a=!(low & (low-1)), b=!(high & (high-1));
        if(!a && !b) return got==0xffff;
        // Marker sites are disjoint for the validated sector sizes.
        const uint16_t v=mark(offset/sector_,a?low:high);
        unsigned keep=0;
        if(got==0xffff) keep=unsigned(Tail::Erased)|unsigned(a?Tail::High:Tail::Low);
        if(got==uint16_t(~v))
            keep|=a ? unsigned(Tail::Low) : (unsigned(Tail::High)|unsigned(Tail::Disjoint));
        if(a && got==v) keep|=unsigned(Tail::Disjoint);
        possible_&=keep;
        return possible_!=0;
    }
    // After all words of at least one whole sector exactly one bit
    // survives. No whole sectors means only erased padding was checked.
    Tail layout() const {return possible_==all?Tail::Erased:Tail(possible_);}
};
struct Result {
    Status status = Status::InvalidLease;
    // Only Matched contains a RomInfo; never turn a partial scan into a receipt.
    RomInfo image{};
    uint32_t offset = 0; // first failing/unread byte, or full scan length
    Tail tail=Tail::Erased;
};
inline const char* statusText(Status s) {
    switch (s) {
    case Status::Matched: return "old ROM reference matched";
    case Status::InvalidLease: return "old ROM mapping not verified";
    case Status::Stale: return "old ROM identity expired";
    case Status::Cancelled: return "old ROM check cancelled";
    case Status::InvalidReference: return "invalid old ROM reference";
    case Status::UnknownGame: return "old ROM not in exact database";
    case Status::UnsupportedGame: return "old ROM SAVE/RTC unsupported";
    case Status::ReferenceTooLarge: return "old ROM outside verified window";
    case Status::ReferenceChanged: return "old ROM reference changed";
    case Status::ReadFailed: return "old ROM read failed";
    case Status::ImageMismatch: return "old ROM differs from reference";
    case Status::NonErasedTail: return "unknown data beyond old ROM";
    }
    return "old ROM check failed";
}

// An exact, known ordinary OLD game is a candidate for subsequent SAVE
// evidence. Require independent verified full geometry and compare all
// words, including erased padding. A patched/unknown image, corrupt file,
// unexplained tail (possible Batteryless SAVE), RTC or 32MiB mapping is held.
// This intentionally does not return oldNoSaveProven: even exact None/0
// of the old game is not evidence that physical SAVE bytes are disposable.
// A match must be re-established against current evidence before first
// destructive action; never persist/reuse this result across operations.
inline Result verify(ReadOnlyRom& source, const Lease& lease, FILE* reference,
                     Progress progress = nullptr, WriteStop* stop = nullptr,
                     uint32_t sectorBytes = 0) {
    auto fail = [](Status s, uint32_t off = 0) { return Result{s, {}, off}; };
    if (!valid(lease) || (sectorBytes && (sectorBytes<4096 || sectorBytes>512*KiB ||
        (sectorBytes & (sectorBytes-1)) || lease.physicalBytes%sectorBytes ||
        lease.physicalBytes/sectorBytes>1024))) return fail(Status::InvalidLease);
    if (stopWrite(stop)) return fail(Status::Cancelled);
    if (!source.current(lease)) return fail(Status::Stale);
    const RomInfo image = analyzeRom(reference, progress, "OLD ROM FILE", stop);
    if (stopWrite(stop)) return fail(Status::Cancelled);
    if (!source.current(lease)) return fail(Status::Stale);
    if (!image.ok || !image.headerOk || (image.bytes & 1))
        return fail(Status::InvalidReference);
    if (image.bytes > lease.physicalBytes) return fail(Status::ReferenceTooLarge);
    if (!image.exactDb) return fail(Status::UnknownGame);
    if (image.rtcHint || !knownSaveSize(image.save)) return fail(Status::UnsupportedGame);
    if (fseek(reference, 0, SEEK_SET) || ferror(reference)) return fail(Status::ReferenceChanged);

    const bool ordinary=explicitNoSave(image) || image.save.type==SaveType::Sram;
    TailCheck tail(image.bytes,ordinary?sectorBytes:0);
    constexpr uint32_t Chunk = 4096;
    std::array<uint8_t, Chunk> bytes{};
    uint32_t crc = 0xffffffffu, off = 0;
    // RTC is part of the actual compared byte stream, not merely the first
    // file analysis. A CRC/length collision must not hide an RTC marker or
    // change the analyzed header. Keep enough rolling bytes across chunks.
    constexpr char RtcMarker[] = "SIIRTC_V";
    constexpr size_t RtcLen = sizeof(RtcMarker)-1+3;
    std::array<uint8_t, RtcLen> rtc{};
    size_t rtcCount = 0;
    if (progress) progress("OLD ROM COMPARE", 0, lease.physicalBytes);
    while (off < lease.physicalBytes) {
        if (stopWrite(stop)) return fail(Status::Cancelled, off);
        if (!source.current(lease)) return fail(Status::Stale, off);
        const uint32_t n = std::min(Chunk, lease.physicalBytes - off);
        const uint32_t inImage = off < image.bytes ? std::min(n, image.bytes - off) : 0;
        bytes.fill(0xff);
        if (ftell(reference) != long(std::min(off, image.bytes)) ||
            (inImage && (fread(bytes.data(), 1, inImage, reference) != inImage || ferror(reference))))
            return fail(Status::ReferenceChanged, off);
        if (inImage) {
            if (!off) {
                if (!validHeader(bytes.data(), inImage)) return fail(Status::ReferenceChanged, 0);
                for (size_t i=0; i<12; ++i) {
                    const uint8_t c = bytes[0xa0+i];
                    if ((c >= 32 && c <= 126 ? char(c) : ' ') != image.title[i])
                        return fail(Status::ReferenceChanged, uint32_t(0xa0+i));
                }
            }
            crc = crc32Update(crc, bytes.data(), inImage);
            // Check only candidate starts; handle a marker spanning chunks.
            // A rolling 11-byte buffer need not be shifted for ordinary data.
            for (uint32_t i=0; i<inImage; ++i) {
                const uint8_t c = bytes[i];
                if (!rtcCount && c != 'S') continue;
                rtc[rtcCount++] = c;
                if (rtcCount == RtcLen) {
                    if (!memcmp(rtc.data(), RtcMarker, sizeof(RtcMarker)-1) &&
                        rtc[8] >= '0' && rtc[8] <= '9' && rtc[9] >= '0' && rtc[9] <= '9' &&
                        rtc[10] >= '0' && rtc[10] <= '9')
                        return fail(Status::UnsupportedGame, off+i+1-uint32_t(RtcLen));
                    size_t skip = 1;
                    while (skip < rtcCount && rtc[skip] != 'S') ++skip;
                    rtcCount -= skip;
                    memmove(rtc.data(), rtc.data()+skip, rtcCount);
                }
            }
        }
        for (uint32_t i = 0; i < n; i += 2) {
            uint16_t got = 0;
            if (!source.readWord((off+i)/2, got))
                return fail(source.current(lease) ? Status::ReadFailed : Status::Stale, off+i);
            const uint16_t want = uint16_t(bytes[i]) | (uint16_t(bytes[i+1]) << 8);
            if (off+i>=image.bytes && sectorBytes) {
                if (!tail.accept(off+i,got)) return fail(Status::NonErasedTail,off+i);
            } else if (got != want) {
                const uint32_t bad = off+i+((got & 0xff) == (want & 0xff) ? 1u : 0u);
                return fail(bad < image.bytes ? Status::ImageMismatch : Status::NonErasedTail, bad);
            }
        }
        off += n;
        if (progress) progress("OLD ROM COMPARE", off, lease.physicalBytes);
    }
    // The reference was scanned once by analyzeRom; compare-time CRC and EOF
    // must still describe exactly that file, including any mutation since.
    if (ftell(reference) != long(image.bytes) || fgetc(reference) != EOF || ferror(reference) ||
        (crc ^ 0xffffffffu) != image.crc)
        return fail(Status::ReferenceChanged, off);
    if (stopWrite(stop)) return fail(Status::Cancelled, off);
    if (!source.current(lease)) return fail(Status::Stale, off);
    return {Status::Matched, image, off, tail.layout()};
}
} // namespace b2se::old_rom
