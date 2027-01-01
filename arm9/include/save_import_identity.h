// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "save_backup.h"
#include "diagnostics.h"
#include <array>
#include <optional>

// M06-05c / #249. Pure identity/provenance comparison, not a restore gate.
// Inputs describe ONE immutable, already read/decoded, closed file snapshot.
// No I/O, hashing, decoding, conversion, slot access or write authorization.
// Evidence must come from a trusted independent export record, not from the
// candidate file, a companion hash on the same SD, a filename or a size guess.
// Target must be independently established for the exact current ROM/board.
// The caller is responsible for those facts and for retaining the same bytes.
namespace b2se::save_import_identity {
using save_backup::Identity;
using save_backup::Medium;
using save_backup::Payload;
using Digest = std::array<uint8_t,32>; // SHA-256; zero-filled means unavailable
enum class Encoding { Unknown, RawGame, RawPhysical, B2sv1 };
enum class EvidenceState { Unknown, Independent, Conflict };
struct Capture {
    uint64_t session = 0, generation = 0, operation = 0;
};
struct Metadata {
    Identity identity{};
    Capture capture{};
};
struct Provenance {
    EvidenceState state = EvidenceState::Unknown;
    Encoding encoding = Encoding::Unknown;
    Identity identity{};
    Digest romSha256{}, fileSha256{}; // exact ROM, entire CLOSED export file
    uint64_t fileBytes = 0;
    uint32_t payloadCrc = 0;
    std::optional<Capture> capture; // historical, B2SV only
};
struct Target {
    EvidenceState state = EvidenceState::Unknown;
    Identity identity{};
    Digest romSha256{};
};
struct Snapshot {
    Encoding encoding = Encoding::Unknown;
    // True only after structural validation where applicable, complete read,
    // EOF, successful close and binding metadata/digests to retained bytes.
    bool complete = false;
    uint64_t fileBytes = 0;
    uint32_t payloadBytes = 0, payloadCrc = 0;
    Digest fileSha256{}; // includes header/trailer for B2SV
    std::optional<Metadata> recorded; // populated only for decoded B2SV v1
};
enum class Status {
    IdentifiedForReview, UnknownFormat, FormatMismatch, IncompleteSnapshot,
    Unproven, ConflictingEvidence, InvalidIdentity, RomMismatch,
    MediumMismatch, ProtocolMismatch, SizeMismatch, ProfileMismatch,
    LayoutMismatch, UnsupportedRepresentation, HeaderMismatch,
    LengthMismatch, CrcMismatch, FileMismatch
};

namespace detail {
inline bool known(Encoding e) {
    return e==Encoding::RawGame || e==Encoding::RawPhysical || e==Encoding::B2sv1;
}
inline bool digestPresent(const Digest& d) {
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
inline bool valid(const Identity& i) {
    // #130 model requires at least a complete GBA header, unlike the
    // structural container reader. This is an import evidence constraint.
    if(i.romBytes<0xc0 || i.romBytes>b2se::MaxRom ||
       !tag(i.profile) || !tag(i.layout)) return false;
    if(i.medium!=Medium::Separate && i.medium!=Medium::BatterylessNor) return false;
    if(i.medium==Medium::BatterylessNor && i.payload!=Payload::Sram) return false;
    switch(i.payload) {
    case Payload::Sram: return i.bytes>=256 && i.bytes<=65536 && !(i.bytes&(i.bytes-1));
    case Payload::Flash: return i.bytes==65536 || i.bytes==131072;
    case Payload::Eeprom: return i.bytes==512 || i.bytes==8192;
    default: return false;
    }
}
inline bool valid(const Capture& c) { return c.session && c.generation && c.operation; }
inline bool same(const Capture& a,const Capture& b) {
    return a.session==b.session && a.generation==b.generation && a.operation==b.operation;
}
inline Status compare(const Identity& a,const Identity& b) {
    if(a.romCrc!=b.romCrc || a.romBytes!=b.romBytes) return Status::RomMismatch;
    if(a.medium!=b.medium) return Status::MediumMismatch;
    if(a.payload!=b.payload) return Status::ProtocolMismatch;
    if(a.bytes!=b.bytes) return Status::SizeMismatch;
    if(a.profile!=b.profile) return Status::ProfileMismatch;
    if(a.layout!=b.layout) return Status::LayoutMismatch;
    return Status::IdentifiedForReview;
}
} // namespace detail

// Historical capture tokens are checked against the independent SOURCE
// record only. There is deliberately no target Attempt or Receipt input.
// Even IdentifiedForReview says nothing about current insertion, backup,
// safe programming protocol or any prerequisite for a destructive action.
inline Status match(const Snapshot& s,const Provenance& p,const Target& t) {
    using namespace detail;
    if(!known(s.encoding) || !known(p.encoding)) return Status::UnknownFormat;
    if(s.encoding!=p.encoding) return Status::FormatMismatch;
    if(!s.complete) return Status::IncompleteSnapshot;
    if(p.state==EvidenceState::Conflict || t.state==EvidenceState::Conflict)
        return Status::ConflictingEvidence;
    if(p.state!=EvidenceState::Independent || t.state!=EvidenceState::Independent ||
       !digestPresent(p.romSha256) || !digestPresent(t.romSha256) ||
       !digestPresent(p.fileSha256) || !digestPresent(s.fileSha256))
        return Status::Unproven;
    if(!valid(p.identity) || !valid(t.identity)) return Status::InvalidIdentity;
    if(p.romSha256!=t.romSha256) return Status::RomMismatch;
    const auto identity=compare(p.identity,t.identity);
    if(identity!=Status::IdentifiedForReview) return identity;
    if(s.encoding==Encoding::RawGame && p.identity.medium!=Medium::Separate)
        return Status::UnsupportedRepresentation; // no inferred NOR slot mapping

    const bool container=s.encoding==Encoding::B2sv1;
    if(container) {
        if(!p.capture || !valid(*p.capture) || !s.recorded ||
           !valid(s.recorded->capture) ||
           compare(s.recorded->identity,p.identity)!=Status::IdentifiedForReview ||
           !same(s.recorded->capture,*p.capture)) return Status::HeaderMismatch;
    } else if(p.capture || s.recorded) {
        return Status::HeaderMismatch; // raw has no recorded header/tokens
    }
    const uint64_t expected=uint64_t(p.identity.bytes)+(container?192u:0u);
    if(s.fileBytes!=expected || p.fileBytes!=expected || s.payloadBytes!=p.identity.bytes)
        return Status::LengthMismatch;
    if(s.payloadCrc!=p.payloadCrc) return Status::CrcMismatch;
    if(s.fileSha256!=p.fileSha256) return Status::FileMismatch;
    return Status::IdentifiedForReview;
}
} // namespace b2se::save_import_identity
