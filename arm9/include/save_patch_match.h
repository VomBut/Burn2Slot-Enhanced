// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diagnostics.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

// M06-06 / #223. Read-only matcher of a prepared, independently reviewed
// synthetic recipe. No discovery, instruction encoding, patch application,
// file creation, cartridge access, or authorization. No commercial ROM data.
// CRC32/size match is NOT provenance or cryptographic source identity.
// #81/#190 supply independent identity/eligibility/review; executable
// semantics and transfer descriptors from #144 require separate validation.
namespace b2se::save_patch_match {
constexpr size_t ReadChunk=1024;

struct Identity {
    std::string version;
    uint64_t bytes=0;
    uint32_t crc=0;
};
enum class SourceState { Unknown, Original, AlreadyPatched };
struct Evidence {
    Identity identity;
    SourceState state=SourceState::Unknown;
    bool independentlyVerified=false;
};
enum class Kind { Unknown, Code, Data };
struct Region {
    uint32_t id=0;
    Kind kind=Kind::Unknown;
    uint64_t offset=0, length=0;
};
struct Site {
    uint32_t id=0, region=0;
    Kind kind=Kind::Unknown;
    uint64_t offset=0;
    unsigned alignment=0;
    std::vector<uint8_t> before, after;
};
struct Recipe {
    std::string id, transform;
    Identity identity;
    bool independentlyVerified=false;
    std::vector<Region> regions;
    std::vector<Site> sites;
};

// Caller owns a stable, opened read-only source at byte zero. Short positive
// reads permitted. Zero means actual EOF, negative means failure. Caller
// ensures stable recipe/evidence and handles open/close, source replacement
// and future revalidation; a parsed subrange cannot stand for a whole file.
class Source {
public:
    virtual std::ptrdiff_t read(uint8_t* out,size_t count)=0;
    virtual ~Source()=default;
};
enum class Status {
    Matched, UnverifiedSource, InvalidIdentity, UnknownRecipe, AmbiguousRecipe,
    UnverifiedRecipe, InvalidRegion, OverlappingRegions, InvalidSite,
    OverlappingSites, OriginalMismatch, ReadError, Truncated, TrailingData,
    CrcMismatch
};

namespace detail {
inline bool tag(const std::string& s) {
    return s.find('\0')==std::string::npos && s.find_first_not_of(" \t\r\n")!=std::string::npos;
}
inline bool equal(const Identity& a,const Identity& b) {
    return a.version==b.version && a.bytes==b.bytes && a.crc==b.crc;
}
inline bool kind(Kind k) { return k==Kind::Code || k==Kind::Data; }
// Bound before addition, including hostile uint64_t offsets/lengths.
inline bool span(uint64_t off,uint64_t n,uint64_t bound) {
    return n && off<=bound && n<=bound-off;
}
template<typename T>
inline bool order(const T* a,const T* b) { return a->offset<b->offset; }

inline Status describe(const Recipe& r,std::vector<const Site*>& sites) {
    const auto bound=r.identity.bytes;
    if(r.regions.empty()) return Status::InvalidRegion;
    std::vector<const Region*> ranges;ranges.reserve(r.regions.size());
    for(const auto& region:r.regions) {
        if(!region.id || !kind(region.kind) || !span(region.offset,region.length,bound))
            return Status::InvalidRegion;
        for(const auto* prev:ranges) if(prev->id==region.id) return Status::InvalidRegion;
        ranges.push_back(&region);
    }
    std::sort(ranges.begin(),ranges.end(),order<Region>);
    uint64_t end=0;
    for(const auto* p:ranges) {
        if(p->offset<end) return Status::OverlappingRegions;
        end=p->offset+p->length; // checked above, <= bound
    }

    if(r.sites.empty()) return Status::InvalidSite;
    sites.reserve(r.sites.size());
    for(const auto& site:r.sites) {
        const auto n=site.before.size();
        if(!site.id || !kind(site.kind) || site.after.size()!=n || site.before==site.after ||
           !span(site.offset,n,bound)) return Status::InvalidSite;
        if(site.alignment!=1 && site.alignment!=2 && site.alignment!=4) return Status::InvalidSite;
        if((site.kind==Kind::Code && site.alignment==1) ||
           site.offset%site.alignment || n%site.alignment) return Status::InvalidSite;
        const Region* allowed=nullptr;
        for(const auto* p:ranges) if(p->id==site.region) allowed=p;
        // Full half-open interval must be inside the explicitly named region.
        if(!allowed || allowed->kind!=site.kind || site.offset<allowed->offset ||
           site.offset+n>allowed->offset+allowed->length) return Status::InvalidSite;
        for(const auto* p:sites) if(p->id==site.id) return Status::InvalidSite;
        sites.push_back(&site);
    }
    std::sort(sites.begin(),sites.end(),order<Site>);
    end=0;
    for(const auto* p:sites) {
        if(p->offset<end) return Status::OverlappingSites;
        end=p->offset+p->before.size(); // previously bounded
    }
    return Status::Matched; // descriptor only, not source match
}
} // namespace detail

// Only Matched means that *all* supplied intervals, expected bytes, exact
// length and CRC matched at the time of this read. No partial plan or
// replacement bytes are produced, no source is modified. Selection counts
// unverified duplicate candidates too: ambiguity cannot be filtered away.
// Memory: one fixed read buffer plus descriptor pointer lists; no ROM copy.
inline Status validate(Source& src,const Evidence& e,const std::vector<Recipe>& candidates,
                       const std::string& transform) {
    if(!e.independentlyVerified || e.state!=SourceState::Original) return Status::UnverifiedSource;
    const auto bound=e.identity.bytes;
    if(!detail::tag(e.identity.version) || !bound || bound>b2se::MaxRom) return Status::InvalidIdentity;
    if(!detail::tag(transform)) return Status::UnknownRecipe;
    const Recipe* chosen=nullptr;
    for(const auto& candidate:candidates) {
        if(!detail::equal(candidate.identity,e.identity) || candidate.transform!=transform) continue;
        if(chosen) return Status::AmbiguousRecipe;
        chosen=&candidate;
    }
    if(!chosen) return Status::UnknownRecipe;
    if(!chosen->independentlyVerified || !detail::tag(chosen->id)) return Status::UnverifiedRecipe;

    std::vector<const Site*> sites;
    const auto descriptor=detail::describe(*chosen,sites);
    if(descriptor!=Status::Matched) return descriptor;

    std::array<uint8_t,ReadChunk> buf{};
    uint64_t off=0;
    size_t index=0;
    uint32_t crc=0xffffffffu;
    while(off<bound) {
        const auto want=size_t(std::min<uint64_t>(buf.size(),bound-off));
        const auto got=src.read(buf.data(),want);
        if(got<0 || size_t(got)>want) return Status::ReadError;
        if(!got) return Status::Truncated;
        const uint64_t end=off+size_t(got);
        // Compare only intersection of each sorted interval and this chunk.
        while(index<sites.size() && sites[index]->offset<end) {
            const auto& site=*sites[index];
            const auto siteEnd=site.offset+site.before.size();
            const auto first=std::max(off,site.offset), last=std::min(end,siteEnd);
            if(first<last && !std::equal(site.before.data()+size_t(first-site.offset),
                                       site.before.data()+size_t(last-site.offset),
                                       buf.data()+size_t(first-off))) return Status::OriginalMismatch;
            if(siteEnd>end) break;
            ++index;
        }
        crc=b2se::crc32Update(crc,buf.data(),size_t(got));
        off=end;
    }
    if(index!=sites.size()) return Status::OriginalMismatch;
    uint8_t extra=0;
    const auto tail=src.read(&extra,1);
    if(tail<0 || tail>1) return Status::ReadError;
    if(tail!=0) return Status::TrailingData;
    return (crc^0xffffffffu)==e.identity.crc?Status::Matched:Status::CrcMismatch;
}
} // namespace b2se::save_patch_match
