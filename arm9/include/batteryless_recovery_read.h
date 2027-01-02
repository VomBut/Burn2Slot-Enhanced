// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

// M06-11 / #225: read-only selector for the experimental SIM1 envelope of
// #111 (not a cartridge format or a compatibility promise). Layout, old data
// protection, physical reads, immutable snapshots and current game identity
// are supplied by the caller. No flash commands, writes, repair, reclamation
// or fresh-install permission. CRC32 is not protection from arbitrary damage
// or collisions. SlotView describes exactly the logical record extent, not
// the physical erase region or its unused tail (#224).
namespace b2se::batteryless_recovery_read {
constexpr std::size_t HeaderBytes = 32, CrcBytes = 4, CommitBytes = 4;
constexpr std::size_t Overhead = HeaderBytes+CrcBytes+CommitBytes;
constexpr uint32_t MaxPayload = 64u*1024u;
constexpr std::array<uint8_t,4> Magic{{'S','I','M','1'}};
constexpr std::array<uint8_t,4> Commit{{0x5a,0xa5,0x3c,0xc3}};
// SIM1 fixed little-endian layout: magic[4], expected game/format revision
// u32, identity[16], generation u32, payload length u32, payload, CRC32 of
// entire header+payload, final exact four-byte commit marker.
struct Context {
    std::array<uint8_t,16> identity{};
    uint32_t version=0, payloadBytes=0;
    bool identityConfirmed=false;
};
struct SlotView {
    const uint8_t* data=nullptr;
    std::size_t size=0;
    // True only when caller obtained the supplied immutable snapshot.
    // A transport failure/missing observation is NOT a corrupt or blank slot.
    bool acquired=false;
};
enum class SlotStatus {
    NotChecked, Unavailable, WrongSize, Blank, CommitMismatch, MagicMismatch,
    VersionMismatch, IdentityMismatch, LengthMismatch, CrcMismatch, Valid
};
enum class Status { InvalidContext, InvalidInput, Unavailable, Blank, RecoveryRequired, Ambiguous, Selected };
enum class Index { None, First, Second };
struct SlotInfo {
    SlotStatus status=SlotStatus::NotChecked;
    uint32_t generation=0; // meaningful only for Valid
};
struct Result {
    Status status=Status::InvalidContext;
    std::array<SlotInfo,2> slots{};
    Index index=Index::None;
    uint32_t generation=0;
    std::size_t payloadOffset=0, payloadBytes=0;
};

namespace detail {
inline bool contextValid(const Context& c) {
    return c.identityConfirmed && c.version && c.payloadBytes && c.payloadBytes<=MaxPayload;
}
inline uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1])<<8) |
           (uint32_t(p[2])<<16) | (uint32_t(p[3])<<24);
}
inline uint32_t crc32(const uint8_t* data,std::size_t size) {
    uint32_t crc=0xffffffffu;
    for(std::size_t i=0;i<size;++i) {
        crc^=data[i];
        for(unsigned bit=0;bit<8;++bit)
            crc=(crc>>1) ^ ((crc&1u)?0xedb88320u:0u);
    }
    return crc^0xffffffffu;
}
template<std::size_t N> inline bool equal(const uint8_t* p,const std::array<uint8_t,N>& expected) {
    for(std::size_t i=0;i<N;++i) if(p[i]!=expected[i]) return false;
    return true;
}
inline bool blank(const uint8_t* p,std::size_t size) {
    for(std::size_t i=0;i<size;++i) if(p[i]!=0xff) return false;
    return true;
}
inline SlotInfo inspect(const Context& c,SlotView s) {
    // Fixed, validated length bounds precede all indexing and CRC. Caller
    // guarantees backing allocation covers size for acquired nonnull views.
    if(!s.acquired || !s.data) return {SlotStatus::Unavailable,0};
    const std::size_t expected=Overhead+std::size_t(c.payloadBytes);
    if(s.size!=expected) return {SlotStatus::WrongSize,0};
    if(blank(s.data,expected)) return {SlotStatus::Blank,0};
    const std::size_t body=HeaderBytes+std::size_t(c.payloadBytes);
    if(!equal(s.data+body+CrcBytes,Commit)) return {SlotStatus::CommitMismatch,0};
    if(!equal(s.data,Magic)) return {SlotStatus::MagicMismatch,0};
    if(le32(s.data+4)!=c.version) return {SlotStatus::VersionMismatch,0};
    if(!equal(s.data+8,c.identity)) return {SlotStatus::IdentityMismatch,0};
    if(le32(s.data+28)!=c.payloadBytes) return {SlotStatus::LengthMismatch,0};
    if(crc32(s.data,body)!=le32(s.data+body)) return {SlotStatus::CrcMismatch,0};
    return {SlotStatus::Valid,le32(s.data+24)};
}
inline uint32_t next(uint32_t g) {
    // #111 permits only the adjacent wrap MAX -> 0, not a general modular
    // "newer than" heuristic. All equal/nonadjacent pairs are ambiguous.
    return g==std::numeric_limits<uint32_t>::max()?0:g+1u;
}
} // namespace detail

inline Result select(const Context& c,const SlotView* views,std::size_t count) {
    Result r;
    if(!detail::contextValid(c)) return r;
    if(count!=2 || !views) {r.status=Status::InvalidInput;return r;}
    r.slots={detail::inspect(c,views[0]),detail::inspect(c,views[1])};
    const auto a=r.slots[0],b=r.slots[1];
    if(a.status==SlotStatus::Unavailable || b.status==SlotStatus::Unavailable) {
        r.status=Status::Unavailable;return r;
    }
    const bool validA=a.status==SlotStatus::Valid,validB=b.status==SlotStatus::Valid;
    if(!validA && !validB) {
        r.status=a.status==SlotStatus::Blank && b.status==SlotStatus::Blank?
            Status::Blank:Status::RecoveryRequired;
        return r;
    }
    Index choice=Index::None;
    if(validA && !validB) choice=Index::First;
    else if(validB && !validA) choice=Index::Second;
    else if(detail::next(a.generation)==b.generation) choice=Index::Second;
    else if(detail::next(b.generation)==a.generation) choice=Index::First;
    else {r.status=Status::Ambiguous;return r;}
    r.status=Status::Selected;
    r.index=choice;
    r.generation=choice==Index::First?a.generation:b.generation;
    r.payloadOffset=HeaderBytes;
    r.payloadBytes=c.payloadBytes;
    return r;
}
inline Result select(const Context& c,const std::array<SlotView,2>& views) {
    return select(c,views.data(),views.size());
}
} // namespace b2se::batteryless_recovery_read
