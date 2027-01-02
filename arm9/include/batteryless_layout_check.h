// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

// M06-09 / #224, #109: validate a proposed synthetic layout, not a placement
// algorithm or a physical detector. All addresses are absolute byte offsets
// from the beginning of NOR, with half-open intervals. No modulo mapping.
// Caller supplies live, independently established evidence and valid backing
// storage for each View for this call. A candidate is NOT a write permit;
// old data protection, fresh physical checks and existing gates are separate.
namespace b2se::batteryless_layout_check {
constexpr uint64_t KiB = 1024, MiB = 1024*KiB;
constexpr std::size_t MaxRegions = 32*MiB/(4*KiB);
// Bound pairwise checks and RAM/time requirements for the independent model.
// An unrepresentable occupancy list is refused, never truncated.
constexpr std::size_t MaxOccupied = 256;

template<class T> struct View {
    const T* data = nullptr;
    std::size_t count = 0;
};
struct Span { uint64_t start = 0, length = 0; };
struct Region { uint64_t count = 0, unitBytes = 0; };
enum class Mode { Unknown, Native, Batteryless, Cancelled };
struct Profile {
    uint64_t physicalBytes = 0, mappedBytes = 0;
    View<Region> regions{}; // consecutive units, full physical map, no gaps
    bool confirmed = false, fresh = false, independent = false,
         gbaAccess = false, occupancyComplete = false, sramVerified = false;
    uint64_t sramBytes = 0;
};
struct Layout {
    Mode mode = Mode::Unknown;
    bool gameCertain = false;
    uint64_t saveBytes = 0, metadataBytes = 0;
    Span rom{}, patch{};
    View<Span> slots{}, occupied{};
};
enum class Verdict {
    ModeRefused, SaveRefused, SramRefused, ProfileRefused, GeometryRefused,
    ShapeRefused, BoundsRefused, EraseRefused, MetadataRefused,
    CapacityRefused, OverlapRefused, Candidate
};
struct Result {
    Verdict verdict = Verdict::ProfileRefused;
    // Erase envelopes of the immutable ROM/patch, which may share sectors.
    // Only populated for Candidate. The requested slots themselves are whole
    // erase envelopes. minSlotExtent describes capacity for contiguous
    // save+metadata from the start (not the future serialization/commit ABI).
    Span romErase{}, patchErase{};
    std::array<Span, 2> minSlotExtent{};
};

namespace detail {
inline bool pow2In(uint64_t n, uint64_t low, uint64_t high) {
    return n >= low && n <= high && !(n & (n-1));
}
inline bool validSave(uint64_t n) { return pow2In(n,256,64*KiB); }
template<class T> inline bool viewValid(View<T> v, std::size_t limit) {
    return v.count <= limit && (!v.count || v.data);
}
inline bool bounded(Span s, uint64_t limit) {
    return s.start < limit && s.length && s.length <= limit-s.start;
}
inline uint64_t end(Span s) { return s.start+s.length; } // validated spans only
inline bool overlap(Span a, Span b) {
    return a.start < end(b) && b.start < end(a);
}
inline bool geometryValid(const Profile& p) {
    if ((p.physicalBytes != 8*MiB && p.physicalBytes != 16*MiB &&
         p.physicalBytes != 32*MiB) || p.mappedBytes != p.physicalBytes ||
        !viewValid(p.regions,MaxRegions) || !p.regions.count)
        return false;
    uint64_t cursor = 0;
    for (std::size_t i=0; i<p.regions.count; ++i) {
        const auto r = p.regions.data[i];
        if (!pow2In(r.unitBytes,4*KiB,512*KiB) || !r.count ||
            r.count > (p.physicalBytes-cursor)/r.unitBytes)
            return false;
        cursor += r.count*r.unitBytes; // bounded before multiplication
    }
    return cursor == p.physicalBytes;
}
// Only called after geometry and span validation. Round relative to each
// *actual* region origin, not a single largest/nominal sector size.
inline Span eraseEnvelope(const Profile& p, Span s) {
    uint64_t cursor=0, first=0, last=0;
    const uint64_t finalByte=end(s)-1;
    for (std::size_t i=0; i<p.regions.count; ++i) {
        const auto r=p.regions.data[i];
        const uint64_t next=cursor+r.count*r.unitBytes;
        if (s.start>=cursor && s.start<next)
            first=cursor+((s.start-cursor)/r.unitBytes)*r.unitBytes;
        if (finalByte>=cursor && finalByte<next) {
            last=cursor+((finalByte-cursor)/r.unitBytes+1)*r.unitBytes;
            break;
        }
        cursor=next;
    }
    return {first,last-first};
}
inline bool same(Span a,Span b) {
    return a.start==b.start && a.length==b.length;
}
inline Result refuse(Verdict v) { Result r; r.verdict=v; return r; }
} // namespace detail

inline Result check(const Profile& p, const Layout& l) {
    using namespace detail;
    if (l.mode != Mode::Batteryless) return refuse(Verdict::ModeRefused);
    if (!l.gameCertain || !validSave(l.saveBytes)) return refuse(Verdict::SaveRefused);
    if (!p.sramVerified || !validSave(p.sramBytes) || l.saveBytes>p.sramBytes)
        return refuse(Verdict::SramRefused);
    if (!p.confirmed || !p.fresh || !p.independent || !p.gbaAccess ||
        !p.occupancyComplete) return refuse(Verdict::ProfileRefused);
    if (!geometryValid(p)) return refuse(Verdict::GeometryRefused);
    if (l.rom.start!=0 || l.slots.count!=2 || !viewValid(l.slots,2) ||
        !viewValid(l.occupied,MaxOccupied)) return refuse(Verdict::ShapeRefused);
    const auto a=l.slots.data[0], b=l.slots.data[1];
    if (!bounded(l.rom,p.physicalBytes) || !bounded(l.patch,p.physicalBytes) ||
        !bounded(a,p.physicalBytes) || !bounded(b,p.physicalBytes))
        return refuse(Verdict::BoundsRefused);
    for (std::size_t i=0;i<l.occupied.count;++i)
        if (!bounded(l.occupied.data[i],p.physicalBytes)) return refuse(Verdict::BoundsRefused);
    if (!same(eraseEnvelope(p,a),a) || !same(eraseEnvelope(p,b),b))
        return refuse(Verdict::EraseRefused);
    if (!l.metadataBytes || l.metadataBytes>p.physicalBytes)
        return refuse(Verdict::MetadataRefused);
    for (auto s : {a,b})
        if (l.saveBytes>s.length || l.metadataBytes>s.length-l.saveBytes)
            return refuse(Verdict::CapacityRefused);
    const auto romErase=eraseEnvelope(p,l.rom), patchErase=eraseEnvelope(p,l.patch);
    // Byte-disjoint immutable/reserved spans may share a sector, but no
    // mutable slot may share *any* of their erase units.
    if (overlap(l.rom,l.patch) || overlap(a,b) ||
        overlap(a,romErase) || overlap(b,romErase) ||
        overlap(a,patchErase) || overlap(b,patchErase))
        return refuse(Verdict::OverlapRefused);
    for (std::size_t i=0;i<l.occupied.count;++i) {
        const auto s=l.occupied.data[i];
        const auto erase=eraseEnvelope(p,s);
        if (overlap(s,l.rom) || overlap(s,l.patch) || overlap(a,erase) || overlap(b,erase))
            return refuse(Verdict::OverlapRefused);
        for (std::size_t j=0;j<i;++j)
            if (overlap(s,l.occupied.data[j])) return refuse(Verdict::OverlapRefused);
    }
    // Sum is safe after capacity checks; full slots, including unused tail,
    // remained reserved throughout, even if actual data needs fewer units.
    const uint64_t need=l.saveBytes+l.metadataBytes;
    Result r;
    r.verdict=Verdict::Candidate;
    r.romErase=romErase; r.patchErase=patchErase;
    r.minSlotExtent={eraseEnvelope(p,{a.start,need}),eraseEnvelope(p,{b.start,need})};
    return r;
}
} // namespace b2se::batteryless_layout_check
