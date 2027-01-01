// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "save_backup.h"
#include "diagnostics.h"
#include <array>

// M06-06 / #251. A pure, conservative classification over independently
// established evidence. No ROM reads, library recognition, actual patches,
// SAVE conversion, hardware commands, backup or write permission. No real
// library registry: #108's illustrative identifiers belong to tests only.
// The caller must obtain evidence independently and re-evaluate on change.
// A positive result is for review, not a physical qualification or receipt.
namespace b2se::sram_adaptation_check {
using save_backup::Payload;
using Digest=std::array<uint8_t,32>;
constexpr uint32_t KiB=1024;
struct Scope {
    uint64_t session=0, generation=0, operation=0;
};
struct Live {
    Scope scope{};
    bool current=false; // independently confirmed current source and target
};
enum class EvidenceState { Unknown, Independent, Conflict };
enum class SourceState { Unknown, Original, AlreadyAdapted, Ambiguous };
enum class Rtc { Unknown, Absent, Present };
struct SourceKey {
    Digest sha256{}; // entire exact ROM, not the library marker or CRC alone
    uint32_t romBytes=0, romCrc=0;
    std::string revision, library, layout;
    Payload kind=Payload::Unknown;
    uint32_t size=0; // full logical SAVE
};
struct Game {
    Scope scope{};
    EvidenceState state=EvidenceState::Unknown;
    SourceState original=SourceState::Unknown;
    Rtc rtc=Rtc::Unknown;
    SourceKey key{};
};
struct TargetKey {
    Payload kind=Payload::Unknown;
    uint32_t capacity=0, addressed=0;
    std::string profile, layout;
    bool independentBanks=false, bankAccessVerified=false;
};
struct Target {
    Scope scope{};
    EvidenceState state=EvidenceState::Unknown;
    TargetKey key{};
};
enum Procedure : uint32_t { Read=1u, Write=2u, Erase=4u, Bank=8u };
struct RoundTrip {
    // Independent semantic review of the complete synthetic logical SAVE
    // (not evidence from a hash self-reported by an untrusted recipe).
    bool byteExact=false;
    uint32_t savedBytes=0, restoredBytes=0;
    Digest savedSha256{}, restoredSha256{};
};
struct RecipeEvidence {
    Scope scope{};
    EvidenceState state=EvidenceState::Unknown;
    SourceKey source{};
    TargetKey target{};
    std::string recipeId, transformVersion;
    uint32_t matches=0; // ALL matching cards, including unreviewed ones
    bool libraryVerified=false, provenanceVerified=false;
    uint32_t procedures=0; // independently verified procedure coverage
    bool addressingVerified=false; // exact source order and target mapping
    Digest sourceBefore{}, sourceAfter{}; // independent unchanged source check
    RoundTrip roundTrip{};
};
enum class Status {
    Unproven, Stale, ConflictingEvidence, GameRefused, TargetRefused,
    CapacityRefused, RouteRefused, LibraryRefused, RecipeRefused,
    RecipeBindingMismatch, ProceduresRefused, AddressingRefused,
    SourceRefused, DataRefused, RomOnlyForReview, NativeForReview,
    AdaptationForReview, NativeHypotheticalBankedForReview,
    AdaptationHypotheticalBankedForReview
};

namespace detail {
inline bool valid(const Scope& s) { return s.session && s.generation && s.operation; }
inline bool same(const Scope& a,const Scope& b) {
    return a.session==b.session && a.generation==b.generation && a.operation==b.operation;
}
inline bool digest(const Digest& d) {
    for(auto b:d) if(b) return true;
    return false;
}
inline bool tag(const std::string& s) {
    if(s.empty() || s.size()>64) return false;
    bool nonSpace=false;
    for(char c:s) {
        if(!c) return false;
        if(c!=' ' && c!='\t' && c!='\r' && c!='\n') nonSpace=true;
    }
    return nonSpace;
}
inline bool flatSram(uint32_t n) {
    return n>=256 && n<=64*KiB && !(n&(n-1));
}
inline bool knownSize(Payload k,uint32_t n) {
    switch(k) {
    case Payload::Sram:return flatSram(n);
    case Payload::Eeprom:return n==512 || n==8*KiB;
    case Payload::Flash:return n==64*KiB || n==128*KiB;
    default:return false;
    }
}
inline bool sourceValid(const SourceKey& k) {
    return k.romBytes>=0xc0 && k.romBytes<=b2se::MaxRom &&
           digest(k.sha256) && tag(k.revision) &&
           ((k.kind==Payload::None && k.size==0) ||
            (knownSize(k.kind,k.size) && tag(k.layout)));
}
inline bool targetValid(const TargetKey& t) {
    if(!t.addressed || t.addressed!=t.capacity || !tag(t.profile) ||
       !tag(t.layout)) return false;
    const bool banked=t.capacity==128*KiB &&
        (t.kind==Payload::Sram || t.kind==Payload::Flash);
    if(banked) return t.independentBanks && t.bankAccessVerified;
    return knownSize(t.kind,t.capacity);
}
inline bool same(const SourceKey& a,const SourceKey& b) {
    return a.sha256==b.sha256 && a.romBytes==b.romBytes && a.romCrc==b.romCrc &&
        a.revision==b.revision && a.library==b.library && a.layout==b.layout &&
        a.kind==b.kind && a.size==b.size;
}
inline bool same(const TargetKey& a,const TargetKey& b) {
    return a.kind==b.kind && a.capacity==b.capacity && a.addressed==b.addressed &&
        a.profile==b.profile && a.layout==b.layout &&
        a.independentBanks==b.independentBanks && a.bankAccessVerified==b.bankAccessVerified;
}
} // namespace detail

inline Status decide(const Live& l,const Game& g,const Target& t,
                     const RecipeEvidence* e=nullptr) {
    using namespace detail;
    if(!l.current || !valid(l.scope) || !same(l.scope,g.scope)) return Status::Stale;
    if(g.state==EvidenceState::Conflict) return Status::ConflictingEvidence;
    if(g.state!=EvidenceState::Independent) return Status::Unproven;
    if(g.original!=SourceState::Original || g.rtc!=Rtc::Absent ||
       !sourceValid(g.key)) return Status::GameRefused;
    // Only the new game's SAVE is absent. Old-data protection remains external.
    if(g.key.kind==Payload::None) return Status::RomOnlyForReview;
    if(!same(l.scope,t.scope)) return Status::Stale;
    if(t.state==EvidenceState::Conflict) return Status::ConflictingEvidence;
    if(t.state!=EvidenceState::Independent || !targetValid(t.key))
        return Status::TargetRefused;
    if(g.key.size>t.key.addressed) return Status::CapacityRefused;

    const bool hypothetical=t.key.kind==Payload::Sram && t.key.capacity==128*KiB;
    // Native first; no recipe, library or transformation is consulted.
    if(g.key.kind==t.key.kind &&
       (g.key.kind==Payload::Sram || g.key.size==t.key.addressed))
        return hypothetical?Status::NativeHypotheticalBankedForReview:Status::NativeForReview;
    if(t.key.kind!=Payload::Sram ||
       (g.key.kind!=Payload::Eeprom && g.key.kind!=Payload::Flash))
        return Status::RouteRefused;
    if(!e) return Status::RecipeRefused;
    if(!same(l.scope,e->scope)) return Status::Stale;
    if(e->state==EvidenceState::Conflict) return Status::ConflictingEvidence;
    if(e->state!=EvidenceState::Independent || !e->provenanceVerified ||
       !tag(e->recipeId) || !tag(e->transformVersion)) return Status::RecipeRefused;
    if(e->matches!=1 || !e->libraryVerified || !tag(g.key.library))
        return Status::LibraryRefused;
    if(!same(g.key,e->source) || !same(t.key,e->target))
        return Status::RecipeBindingMismatch;
    uint32_t required=Read|Write;
    if(g.key.kind==Payload::Flash) required|=Erase;
    if(g.key.size==128*KiB) required|=Bank;
    if((e->procedures&required)!=required ||
       (e->procedures&~uint32_t(Read|Write|Erase|Bank))) return Status::ProceduresRefused;
    if(!e->addressingVerified) return Status::AddressingRefused;
    if(e->sourceBefore!=g.key.sha256 || e->sourceAfter!=g.key.sha256)
        return Status::SourceRefused;
    const auto& r=e->roundTrip;
    if(!r.byteExact || r.savedBytes!=g.key.size || r.restoredBytes!=g.key.size ||
       !digest(r.savedSha256) || r.savedSha256!=r.restoredSha256)
        return Status::DataRefused;
    return hypothetical?Status::AdaptationHypotheticalBankedForReview:Status::AdaptationForReview;
}
} // namespace b2se::sram_adaptation_check
