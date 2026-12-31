// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>

// M06-05a-10: pure reconciliation of normalized evidence. This module does
// not acquire evidence, issue bus commands, export data or authorize writes.
// The caller must supply a nonzero, non-reused token for the *current*
// insertion/ROM/operation and independently validate each supplied report.
// #98 supplies the verified backup receipt; #88 connects real producers.
namespace b2se::save_detect {
constexpr uint32_t KiB = 1024u, MaxRom = 32u * 1024u * KiB;
using Session = uint64_t;
enum class Kind { Unknown, Absent, SramFram, Flash, Eeprom };
enum class State { Missing, Verified, Rejected };
enum class Family { Unknown, Parallel8, SramFram, Flash, Eeprom };
enum class Source { None, BoardRevision, SramWindow, Flash64Id, Flash64Window,
                    Flash128Windows, EepromWindow };
enum class Confidence { Unknown, ProfileConfirmed, IdConfirmed, TestConfirmed };
enum class Reason { Missing, Stale, Unstable, Conflict, Invalid, FamilyUnconfirmed,
                    BackupUnconfirmed, GeometryUnconfirmed, SelectionUnconfirmed,
                    Profile, Id, Test };
struct Profile {
    State state = State::Missing;
    Session session = 0;
    bool independent = false;
    unsigned matches = 0; // count by board/revision BEFORE filtering by NOR
    bool norMatches = false;
    Kind kind = Kind::Unknown;
    uint32_t bytes = 0;
};
struct FamilyEvidence {
    State state = State::Missing;
    Session session = 0;
    Family family = Family::Unknown;
};
struct Geometry {
    Session session = 0;
    bool verified = false; // known NOR geometry and command profile for this session
    uint32_t physicalBytes = 0, windowBytes = 0;
};
struct Selection { Session session = 0; uint32_t bytes = 0; };
struct Backup { Session session = 0; bool verified = false; };
// Verified means the appropriate #89/#90-93 transcript contract has already
// been checked, not merely that the command returned success. FLASH64 ID
// is nominal; Flash64Window requires independent full-window verification
// in addition to the same stable ID/read-mode-return evidence.
struct ProtocolReport {
    State state = State::Missing;
    Session session = 0;
    Source source = Source::None;
    uint32_t bytes = 0;
    uint16_t flashId = 0;
};
struct Evidence {
    Session session = 0;
    bool stable = false, conflict = false, cancelled = false;
    Profile profile{};
    FamilyEvidence family{};
    Geometry nor{};
    Selection eepromSelection{};
    Backup backup{};
    std::array<ProtocolReport, 5> reports{};
};
struct Detection {
    Kind kind = Kind::Unknown;
    std::optional<uint32_t> bytes{}; // unknown !== explicit absent/0
    Source source = Source::None;
    Confidence confidence = Confidence::Unknown;
    Reason reason = Reason::Missing;
    uint16_t flashId = 0;
};
inline Detection unknown(Reason reason) {
    Detection d; d.reason = reason; return d;
}
inline bool valid(Kind k, uint32_t n) {
    switch (k) {
    case Kind::Absent: return n == 0;
    case Kind::SramFram: return n >= 256 && n <= 64*KiB && !(n & (n-1));
    case Kind::Flash: return n == 64*KiB || n == 128*KiB;
    case Kind::Eeprom: return n == 512 || n == 8192;
    default: return false;
    }
}
inline uint32_t flashSize(uint16_t id) {
    switch (id) {
    case 0xbfd4: case 0xc21c: case 0x321b: return 64*KiB;
    case 0xc209: case 0x6213: return 128*KiB;
    default: return 0;
    }
}
inline bool geometryValid(const Evidence& e) {
    return e.session && e.nor.session == e.session && e.nor.verified &&
           e.nor.windowBytes && e.nor.windowBytes <= e.nor.physicalBytes &&
           e.nor.physicalBytes <= MaxRom;
}
inline bool familyMatches(Family f, Kind k) {
    switch (f) {
    case Family::Parallel8: return k == Kind::SramFram || k == Kind::Flash;
    case Family::SramFram: return k == Kind::SramFram;
    case Family::Flash: return k == Kind::Flash;
    case Family::Eeprom: return k == Kind::Eeprom;
    default: return false;
    }
}
inline Detection detect(const Evidence& e) {
    if (!e.session) return unknown(Reason::Stale);
    if (!e.stable || e.cancelled) return unknown(Reason::Unstable);
    if (e.conflict) return unknown(Reason::Conflict);
    Detection d;
    const Profile& p = e.profile;
    const FamilyEvidence& f = e.family;
    if (p.state != State::Missing) {
        if (p.session != e.session) return unknown(Reason::Stale);
        if (p.state != State::Verified || p.matches != 1 || !p.norMatches)
            return unknown(Reason::Conflict);
        if (!p.independent || !valid(p.kind, p.bytes)) return unknown(Reason::Invalid);
        d = {p.kind, p.bytes, Source::BoardRevision, Confidence::ProfileConfirmed,
             Reason::Profile, 0};
    }
    if (f.state != State::Missing) {
        if (f.session != e.session) return unknown(Reason::Stale);
        if (f.state != State::Verified || f.family == Family::Unknown)
            return unknown(Reason::FamilyUnconfirmed);
        if (d.bytes && !familyMatches(f.family, d.kind))
            return unknown(Reason::Conflict);
    }
    for (const ProtocolReport& r : e.reports) {
        if (r.state == State::Missing) continue;
        if (r.session != e.session) return unknown(Reason::Stale);
        if (r.state != State::Verified) return unknown(Reason::Conflict);
        if (!e.backup.verified || e.backup.session != e.session)
            return unknown(Reason::BackupUnconfirmed);
        Kind k = Kind::Unknown;
        Confidence confidence = Confidence::TestConfirmed;
        switch (r.source) {
        case Source::SramWindow: k = Kind::SramFram; break;
        case Source::Flash64Id:
            confidence = Confidence::IdConfirmed;
            [[fallthrough]];
        case Source::Flash64Window:
            k = Kind::Flash;
            if (r.bytes != 64*KiB) return unknown(Reason::Invalid);
            break;
        case Source::Flash128Windows:
            k = Kind::Flash;
            if (r.bytes != 128*KiB) return unknown(Reason::Invalid);
            break;
        case Source::EepromWindow: k = Kind::Eeprom; break;
        default: return unknown(Reason::Invalid);
        }
        if (!valid(k, r.bytes) ||
            (k == Kind::Flash ? flashSize(r.flashId) != r.bytes : r.flashId != 0))
            return unknown(Reason::Invalid);
        // No active result may override a contradictory exact profile or an
        // earlier result (including a conflicting raw Flash ID of equal size).
        if (d.bytes && (d.kind != k || *d.bytes != r.bytes ||
                        (d.flashId && d.flashId != r.flashId)))
            return unknown(Reason::Conflict);
        const bool exactProfile = p.state == State::Verified && p.kind == k;
        if (!exactProfile && f.state != State::Verified)
            return unknown(Reason::FamilyUnconfirmed);
        if (f.state == State::Verified &&
            (!familyMatches(f.family, k) ||
             (k == Kind::SramFram && f.family != Family::SramFram && !exactProfile)))
            return unknown(Reason::FamilyUnconfirmed);
        if (k == Kind::Eeprom) {
            if (!exactProfile) return unknown(Reason::FamilyUnconfirmed);
            if (!geometryValid(e) || e.nor.physicalBytes >= MaxRom)
                return unknown(Reason::GeometryUnconfirmed);
            if (e.eepromSelection.session != e.session || e.eepromSelection.bytes != r.bytes)
                return unknown(Reason::SelectionUnconfirmed);
        }
        if (confidence > d.confidence)
            d = {k, r.bytes, r.source, confidence,
                 confidence == Confidence::IdConfirmed ? Reason::Id : Reason::Test, r.flashId};
    }
    return d;
}

// The game requirement and board observation are independent. ROM-only is
// a review route, never proof of physical absence or permission to erase
// the previous game's SAVE (including Batteryless in NOR).
enum class GameKind { Unknown, None, Sram, Flash, Eeprom };
enum class GameSource { Unknown, DatabaseCrcLength, Marker };
enum class Mode { Ordinary, Batteryless, Back };
struct Game {
    Session session = 0;
    GameKind kind = GameKind::Unknown;
    uint32_t bytes = 0;
    uint64_t romBytes = 0;
    GameSource source = GameSource::Unknown;
    bool certain = false, rtc = false;
};
struct Layout { Session session = 0; bool verified = false; };
enum class Route { Cancelled, ModeInvalid, NorBlocked, GameUnknown, RomOnlyReview,
                   WindowBlocked, BoardUnknown, NeedProtocolEvidence, CapacityBlocked,
                   Incompatible, NativeReview, BatterylessBlocked, BatterylessReview };
struct Plan { Route route; Detection board; };
inline Plan choose(const Game& g, const Evidence& e, Mode mode = Mode::Ordinary,
                   Layout layout = {}) {
    const Detection d = detect(e);
    auto result = [&](Route r) { return Plan{r, d}; };
    if (mode == Mode::Back || e.cancelled) return result(Route::Cancelled);
    if (mode != Mode::Ordinary && mode != Mode::Batteryless) return result(Route::ModeInvalid);
    if (!e.stable || e.conflict || !geometryValid(e) || !g.romBytes ||
        g.romBytes > e.nor.windowBytes) return result(Route::NorBlocked);
    if (g.session != e.session || g.rtc || !g.certain) return result(Route::GameUnknown);
    const bool exact = g.source == GameSource::DatabaseCrcLength;
    if (g.kind == GameKind::None) {
        if (!exact || g.bytes) return result(Route::GameUnknown);
        return result(e.nor.physicalBytes == MaxRom ? Route::WindowBlocked : Route::RomOnlyReview);
    }
    Kind k = Kind::Unknown;
    switch (g.kind) {
    case GameKind::Sram: k = Kind::SramFram; break;
    case GameKind::Flash: k = Kind::Flash; break;
    case GameKind::Eeprom: k = Kind::Eeprom; break;
    default: break;
    }
    const bool marker = g.source == GameSource::Marker &&
                        (k == Kind::Flash || (k == Kind::SramFram && g.bytes == 32*KiB));
    if ((!exact && !marker) || !valid(k, g.bytes)) return result(Route::GameUnknown);
    if (d.kind == Kind::Unknown || d.kind == Kind::Absent) return result(Route::BoardUnknown);
    // Keep the physical-32MiB veto even when a smaller mapped limit is reported.
    if (d.kind == Kind::Eeprom && e.nor.physicalBytes == MaxRom)
        return result(Route::WindowBlocked);
    if (d.confidence != Confidence::TestConfirmed) return result(Route::NeedProtocolEvidence);
    if (g.bytes > *d.bytes) return result(Route::CapacityBlocked);
    if (mode == Mode::Batteryless) {
        return result(d.kind == Kind::SramFram && k == Kind::SramFram &&
                      layout.verified && layout.session == e.session ?
                      Route::BatterylessReview : Route::BatterylessBlocked);
    }
    if (d.kind != k || (k != Kind::SramFram && g.bytes != *d.bytes))
        return result(Route::Incompatible);
    return result(Route::NativeReview);
}
} // namespace b2se::save_detect
