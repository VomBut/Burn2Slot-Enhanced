// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "save_backup.h"
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

// M06-05c / #221. Structural B2SV v1 decoder only; no Slot-2 or file writes,
// identity proof, backup receipt, or restore permission. The v1 CRC covers
// payload bytes, NOT the header. Recorded metadata may be forged or stale.
namespace b2se::save_container_read {
constexpr size_t HeaderBytes = 188, TagBytes = 64, ReadChunk = 1024;
constexpr uint32_t MaxPayloadBytes = 128u * 1024u;

// Caller owns a stable, opened, read-only source at offset zero. A positive
// return is the number of bytes copied (never more than requested), zero
// means actual EOF, negative means error. Short positive reads are allowed.
// Caller is responsible for open/close errors and source replacement, and
// must not treat a bounded subrange of a larger file as the entire file.
class Source {
public:
    virtual std::ptrdiff_t read(uint8_t* out, size_t count) = 0;
    virtual ~Source() = default;
};

enum class Status {
    Parsed, ReadError, Truncated, BadMagic, UnsupportedVersion,
    InvalidMetadata, InvalidShape, CrcMismatch, TrailingData
};
struct Container {
    save_backup::Identity recordedIdentity;
    uint64_t recordedSession = 0, recordedGeneration = 0, recordedOperation = 0;
    uint32_t payloadCrc = 0;
    std::vector<uint8_t> payload;
};
struct Result {
    Status status=Status::ReadError;
    // Populated ONLY after header, complete payload, CRC and EOF pass.
    std::optional<Container> container;
};

namespace detail {
inline uint32_t le32(const uint8_t* p) {
    uint32_t v=0;
    for(unsigned k=0;k<4;++k) v|=uint32_t(p[k])<<(8*k);
    return v;
}
inline uint64_t le64(const uint8_t* p) {
    uint64_t v=0;
    for(unsigned k=0;k<8;++k) v|=uint64_t(p[k])<<(8*k);
    return v;
}
inline Status exact(Source& src, uint8_t* p, size_t n) {
    while(n) {
        const size_t request=std::min(n,ReadChunk);
        const auto got=src.read(p,request);
        if(got<0 || size_t(got)>request) return Status::ReadError;
        if(!got) return Status::Truncated;
        p+=size_t(got); n-=size_t(got);
    }
    return Status::Parsed;
}
inline bool tag(const uint8_t* p, uint32_t n) {
    if(!n || n>TagBytes) return false;
    bool nonSpace=false;
    for(size_t k=0;k<n;++k) {
        if(!p[k]) return false;
        if(p[k]!=' ' && p[k]!='\t' && p[k]!='\r' && p[k]!='\n') nonSpace=true;
    }
    for(size_t k=n;k<TagBytes;++k) if(p[k]) return false;
    return nonSpace;
}
inline bool shape(uint32_t medium,uint32_t kind,uint32_t n) {
    using save_backup::Medium;
    using save_backup::Payload;
    if(medium!=uint32_t(Medium::Separate) && medium!=uint32_t(Medium::BatterylessNor))
        return false;
    if(!n || n>MaxPayloadBytes) return false;
    if(medium==uint32_t(Medium::BatterylessNor) && kind!=uint32_t(Payload::Sram))
        return false;
    switch(kind) {
    case uint32_t(Payload::Sram): return n>=256 && n<=65536 && !(n&(n-1));
    case uint32_t(Payload::Flash): return n==65536 || n==131072;
    case uint32_t(Payload::Eeprom): return n==512 || n==8192;
    default: return false;
    }
}
inline Result failure(Status s) { return {s,std::nullopt}; }
} // namespace detail

// Bounded by 188 + 128 KiB + 4 bytes and a one-byte EOF probe, with requests
// <= 1024. At most one validated-size payload buffer is allocated; no
// unvalidated bytes escape on failure. A valid result owns the exact decoded
// bytes (not a reference to a mutable file). Later integration must budget
// RAM, establish source/identity and check the entire restore transaction.
inline Result decode(Source& src) {
    std::array<uint8_t,HeaderBytes> h{};
    auto s=detail::exact(src,h.data(),h.size());
    if(s!=Status::Parsed) return detail::failure(s);
    if(std::memcmp(h.data(),"B2SV",4)!=0) return detail::failure(Status::BadMagic);
    if(detail::le32(h.data()+4)!=1) return detail::failure(Status::UnsupportedVersion);

    const auto medium=detail::le32(h.data()+8), kind=detail::le32(h.data()+12);
    const auto romCrc=detail::le32(h.data()+16), romBytes=detail::le32(h.data()+20);
    const auto size=detail::le32(h.data()+24);
    const auto session=detail::le64(h.data()+28), generation=detail::le64(h.data()+36);
    const auto operation=detail::le64(h.data()+44);
    const auto profileLen=detail::le32(h.data()+52), layoutLen=detail::le32(h.data()+56);
    if(!romBytes || romBytes>b2se::MaxRom || !session || !generation || !operation ||
       !detail::tag(h.data()+60,profileLen) || !detail::tag(h.data()+124,layoutLen))
        return detail::failure(Status::InvalidMetadata);
    if(!detail::shape(medium,kind,size)) return detail::failure(Status::InvalidShape);

    Container c;
    c.recordedIdentity={romCrc,romBytes,static_cast<save_backup::Medium>(medium),
        static_cast<save_backup::Payload>(kind),size,
        std::string(reinterpret_cast<const char*>(h.data()+60),profileLen),
        std::string(reinterpret_cast<const char*>(h.data()+124),layoutLen)};
    c.recordedSession=session; c.recordedGeneration=generation; c.recordedOperation=operation;
    c.payload.resize(size);
    s=detail::exact(src,c.payload.data(),c.payload.size());
    if(s!=Status::Parsed) return detail::failure(s);
    std::array<uint8_t,4> trailer{};
    s=detail::exact(src,trailer.data(),trailer.size());
    if(s!=Status::Parsed) return detail::failure(s);
    c.payloadCrc=detail::le32(trailer.data());
    if((b2se::crc32Update(0xffffffffu,c.payload.data(),c.payload.size())^0xffffffffu)!=c.payloadCrc)
        return detail::failure(Status::CrcMismatch);
    uint8_t extra=0;
    const auto end=src.read(&extra,1);
    if(end<0 || end>1) return detail::failure(Status::ReadError);
    if(end!=0) return detail::failure(Status::TrailingData);
    return {Status::Parsed,std::move(c)};
}
} // namespace b2se::save_container_read
