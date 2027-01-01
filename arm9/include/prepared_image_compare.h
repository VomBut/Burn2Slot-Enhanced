// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// M06-07 / #252. Compare an already prepared synthetic image with its
// original and an independently checked, ordered plan. Read-only streams:
// no patch application, file creation, publication, cart access or receipt.
// CRC32 is an integrity check, NOT independent ROM identity/provenance.
// #110 owns separately established file identity, close/reopen, SHA-256,
// freshness, backup and remaining gates. #132/#133/#223 own the plan,
// application and source recipe checks; no real instructions/recipes here.
namespace b2se::prepared_image_compare {
constexpr size_t ReadChunk=1024;
struct Identity {
    uint64_t bytes=0;
    uint32_t crc=0;
};
struct Edit {
    uint64_t offset=0;
    std::vector<uint8_t> before, after;
};
struct Plan {
    Identity original{}, prepared{};
    bool independentlyReviewed=false;
    std::vector<Edit> edits; // ascending, nonoverlapping, half-open spans
};
// Independently established distinct, stable, opened read-only objects at
// byte zero (not two wrappers around one mutable file or a subrange).
// Caller owns successful open/close, actual EOF, stability of both streams
// and of the plan for the whole comparison. A positive result is just a
// diagnosis of observed bytes, never an authorization or reusable receipt.
class Source {
public:
    virtual std::ptrdiff_t read(uint8_t* out,size_t count)=0;
    virtual ~Source()=default;
};
class Stop {
public:
    virtual bool cancelled()=0;
    virtual ~Stop()=default;
};
enum class Status {
    VerifiedForReview, Unproven, SameStream, InvalidSize, InvalidEdit,
    InvalidOrderOrOverlap, Cancelled, OriginalReadError, PreparedReadError,
    OriginalShort, PreparedShort, OriginalTrailing, PreparedTrailing,
    BeforeMismatch, AfterMismatch, UnplannedDifference,
    OriginalCrcMismatch, PreparedCrcMismatch
};
struct Result {
    Status status=Status::Unproven;
    uint64_t offset=0; // first mismatch / read boundary, size on final checks
    uint64_t compared=0; // contiguous bytes compared successfully, no receipt
};

namespace detail {
inline bool stopped(Stop* stop) { return stop && stop->cancelled(); }
inline Status shape(const Plan& p) {
    if(!p.original.bytes || p.original.bytes>b2se::MaxRom ||
       p.original.bytes!=p.prepared.bytes) return Status::InvalidSize;
    uint64_t end=0;
    for(const auto& e:p.edits) {
        const auto n=e.before.size();
        // Bound before addition: reject wraparound, empty and resizing/no-op.
        if(!n || n!=e.after.size() || e.offset>=p.original.bytes ||
           n>p.original.bytes-e.offset || e.before==e.after)
            return Status::InvalidEdit;
        if(e.offset<end) return Status::InvalidOrderOrOverlap;
        end=e.offset+n;
    }
    // Empty plan is explicitly an unchanged-image control, not a patch.
    return Status::VerifiedForReview;
}
inline Result exact(Source& src,uint8_t* out,size_t want,uint64_t pos,
                    Status readError,Status shortRead,Stop* stop) {
    size_t done=0;
    while(done<want) {
        if(stopped(stop)) return {Status::Cancelled,pos+done,pos};
        const size_t remaining=want-done;
        const auto n=src.read(out+done,remaining);
        if(n<0 || size_t(n)>remaining) return {readError,pos+done,pos};
        if(!n) return {shortRead,pos+done,pos};
        done+=size_t(n);
    }
    return {Status::VerifiedForReview,pos+done,pos};
}
inline Status eof(Source& src,Status readError,Status trailing,Stop* stop) {
    if(stopped(stop)) return Status::Cancelled;
    uint8_t extra=0;
    const auto n=src.read(&extra,1);
    if(n<0 || n>1) return readError;
    return n?trailing:Status::VerifiedForReview;
}
} // namespace detail

// Core memory: two fixed 1024-byte buffers + scalars, caller-owned plan and
// streams excluded. Each byte examined once; short positive I/O may have
// different fragmentation on the two streams. No whole-image copy/allocation.
inline Result compare(Source& original,Source& prepared,const Plan& p,
                      bool distinctStableStreams,Stop* stop=nullptr) {
    using namespace detail;
    const auto good=Status::VerifiedForReview;
    if(&original==&prepared) return {Status::SameStream,0,0};
    if(!distinctStableStreams || !p.independentlyReviewed) return {Status::Unproven,0,0};
    const auto valid=shape(p);
    if(valid!=good) return {valid,0,0};
    std::array<uint8_t,ReadChunk> a{},b{};
    uint64_t pos=0;
    size_t index=0;
    uint32_t crcA=0xffffffffu,crcB=0xffffffffu;
    while(pos<p.original.bytes) {
        const auto want=size_t(std::min<uint64_t>(ReadChunk,p.original.bytes-pos));
        auto r=exact(original,a.data(),want,pos,Status::OriginalReadError,Status::OriginalShort,stop);
        if(r.status!=good) return r;
        r=exact(prepared,b.data(),want,pos,Status::PreparedReadError,Status::PreparedShort,stop);
        if(r.status!=good) return r;
        for(size_t k=0;k<want;++k) {
            const uint64_t at=pos+k;
            if(index<p.edits.size() && at>=p.edits[index].offset) {
                const auto& e=p.edits[index];
                const auto rel=size_t(at-e.offset);
                if(a[k]!=e.before[rel]) return {Status::BeforeMismatch,at,at};
                if(b[k]!=e.after[rel]) return {Status::AfterMismatch,at,at};
                if(rel+1==e.before.size()) ++index;
            } else if(a[k]!=b[k]) {
                return {Status::UnplannedDifference,at,at};
            }
        }
        crcA=b2se::crc32Update(crcA,a.data(),want);
        crcB=b2se::crc32Update(crcB,b.data(),want);
        pos+=want;
    }
    // Independent one-byte EOF probes; a full-length prefix is insufficient.
    auto end=eof(original,Status::OriginalReadError,Status::OriginalTrailing,stop);
    if(end!=good) return {end,pos,pos};
    end=eof(prepared,Status::PreparedReadError,Status::PreparedTrailing,stop);
    if(end!=good) return {end,pos,pos};
    if((crcA^0xffffffffu)!=p.original.crc) return {Status::OriginalCrcMismatch,pos,pos};
    if((crcB^0xffffffffu)!=p.prepared.crc) return {Status::PreparedCrcMismatch,pos,pos};
    if(index!=p.edits.size()) return {Status::InvalidEdit,pos,pos};
    if(stopped(stop)) return {Status::Cancelled,pos,pos};
    return {good,pos,pos};
}
} // namespace b2se::prepared_image_compare
