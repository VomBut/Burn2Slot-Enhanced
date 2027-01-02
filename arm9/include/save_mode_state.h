// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <optional>

// M06-09 / #254: pure mode-choice dialog, following #146. The caller owns
// evidence acquisition, fresh non-reused identities, sampling of held keys,
// physical revalidation, old-SAVE protection and all existing write gates.
// A Result is a UI observation, NEVER authorization to access a cartridge.
namespace b2se::save_mode_state {
constexpr uint32_t KiB = 1024;
enum class Kind { None, Sram, Flash, Eeprom, Unknown, Conflict };
enum class Verdict { Candidate, Unknown, Conflict, NoSpace, Unsupported };
enum class Role { Common, Native, BatteryRoute, Layout };
enum class Phase { Wait, NativeSelected, BatterylessSelected, SkipNone,
                   Blocked, Cancelled, Revoked };
enum class Reason { None, Malformed, Requirement, Missing, WrongRole, Stale,
                    Unknown, Conflict, NoSpace, Unsupported, ExactNone,
                    ContextChanged, Failed, InvalidInput, Ambiguous, Back };
enum class Choice { Native, Batteryless };
enum Key : unsigned { Idle = 0, A = 1, X = 2, B = 4 };

struct Binding {
    std::array<uint8_t, 32> romDigest{};
    uint64_t romSelection = 0; // identity of current source selection
    uint64_t board = 0;        // independently observed insertion/board, not NOR ID
    uint64_t attempt = 0;      // current operation/session
    uint64_t revision = 0;     // change when any evidence is refreshed
};
inline bool operator==(const Binding& a, const Binding& b) {
    return a.romDigest == b.romDigest && a.romSelection == b.romSelection &&
           a.board == b.board && a.attempt == b.attempt && a.revision == b.revision;
}
struct Requirement {
    Binding binding{};
    Kind kind = Kind::Unknown;
    uint32_t bytes = 0;
    bool certain = false, exact = false, rtc = false;
};
inline bool operator==(const Requirement& a, const Requirement& b) {
    return a.binding == b.binding && a.kind == b.kind && a.bytes == b.bytes &&
           a.certain == b.certain && a.exact == b.exact && a.rtc == b.rtc;
}
struct Proof {
    Binding binding{};
    Verdict verdict = Verdict::Unknown;
    Role role = Role::Common;
};
inline bool operator==(const Proof& a, const Proof& b) {
    return a.binding == b.binding && a.verdict == b.verdict && a.role == b.role;
}
struct Context {
    Binding binding{};
    Requirement requirement{};
    std::optional<Proof> common{}, native{}, batteryRoute{}, layout{};
};
inline bool operator==(const Context& a, const Context& b) {
    return a.binding == b.binding && a.requirement == b.requirement &&
           a.common == b.common && a.native == b.native &&
           a.batteryRoute == b.batteryRoute && a.layout == b.layout;
}
struct Result {
    Phase phase = Phase::Blocked;
    Reason reason = Reason::Missing;
    std::optional<Role> refusedRole{};
    std::optional<Choice> choice() const {
        if (phase == Phase::NativeSelected) return Choice::Native;
        if (phase == Phase::BatterylessSelected) return Choice::Batteryless;
        return {};
    }
    std::optional<Choice> highlighted() const {
        if (phase == Phase::Wait) return Choice::Native;
        return {};
    }
};

namespace detail {
inline bool valid(const Binding& b) {
    return b.romSelection && b.board && b.attempt && b.revision;
}
inline bool valid(Kind k) {
    switch (k) {
    case Kind::None: case Kind::Sram: case Kind::Flash: case Kind::Eeprom:
    case Kind::Unknown: case Kind::Conflict: return true;
    }
    return false;
}
inline bool valid(Role r) {
    switch (r) {
    case Role::Common: case Role::Native: case Role::BatteryRoute: case Role::Layout:
        return true;
    }
    return false;
}
inline bool valid(Verdict v) {
    switch (v) {
    case Verdict::Candidate: case Verdict::Unknown: case Verdict::Conflict:
    case Verdict::NoSpace: case Verdict::Unsupported: return true;
    }
    return false;
}
inline bool valid(const std::optional<Proof>& p) {
    return !p || (valid(p->binding) && valid(p->role) && valid(p->verdict));
}
inline bool valid(const Context& c) {
    return valid(c.binding) && valid(c.requirement.binding) &&
           valid(c.requirement.kind) && valid(c.common) && valid(c.native) &&
           valid(c.batteryRoute) && valid(c.layout);
}
inline bool requirementValid(const Requirement& r) {
    if (!r.certain || r.rtc) return false;
    switch (r.kind) {
    case Kind::None: return r.exact && r.bytes == 0;
    case Kind::Sram:
        return r.bytes >= 256 && r.bytes <= 64*KiB && !(r.bytes & (r.bytes-1));
    case Kind::Flash: return r.bytes == 64*KiB || r.bytes == 128*KiB;
    case Kind::Eeprom: return r.bytes == 512 || r.bytes == 8*KiB;
    default: return false;
    }
}
inline Reason refusal(const std::optional<Proof>& p, const Binding& b, Role role) {
    if (!p) return Reason::Missing;
    if (p->role != role) return Reason::WrongRole;
    if (!(p->binding == b)) return Reason::Stale;
    switch (p->verdict) {
    case Verdict::Candidate: return Reason::None;
    case Verdict::Unknown: return Reason::Unknown;
    case Verdict::Conflict: return Reason::Conflict;
    case Verdict::NoSpace: return Reason::NoSpace;
    case Verdict::Unsupported: return Reason::Unsupported;
    }
    return Reason::Malformed;
}
} // namespace detail

class State {
    Context snapshot_{};
    Result result_{};
    bool opened_ = false, armed_ = false;
    Result set(Phase phase, Reason reason = Reason::None,
               std::optional<Role> role = {}) {
        result_ = {phase, reason, role};
        return result_;
    }
public:
    // Deliberate entry/re-entry only; do not call this every frame. Fresh
    // evidence and a neutral A/X/B sample must precede a new explicit choice.
    Result begin(const Context& c) {
        snapshot_ = c;
        opened_ = true;
        armed_ = false;
        if (!detail::valid(c)) return set(Phase::Blocked, Reason::Malformed);
        if (!(c.requirement.binding == c.binding) ||
            !detail::requirementValid(c.requirement))
            return set(Phase::Blocked, Reason::Requirement);
        const auto why = detail::refusal(c.common, c.binding, Role::Common);
        if (why != Reason::None) return set(Phase::Blocked, why, Role::Common);
        if (c.requirement.kind == Kind::None)
            return set(Phase::SkipNone, Reason::ExactNone);
        return set(Phase::Wait);
    }

    // Call on every sample/observation, including after choice or None skip.
    // Any observed change or failure is terminal until deliberate begin().
    // Pass held A/X/B bits, not keysDown edges; the caller masks unrelated
    // keys. B cancels independent of arming; A+X has no implicit preference.
    Result update(const Context& current, unsigned keys, bool failed = false) {
        if (!opened_) return set(Phase::Blocked, Reason::Missing);
        if (!detail::valid(current) || !(current == snapshot_))
            return set(Phase::Revoked, Reason::ContextChanged);
        if (failed) return set(Phase::Revoked, Reason::Failed);
        if (keys & ~(A | X | B)) return set(Phase::Blocked, Reason::InvalidInput);
        if (keys & B) return set(Phase::Cancelled, Reason::Back);
        if (result_.phase != Phase::Wait) return result_;
        if (keys == Idle) { armed_ = true; return result_; }
        if (!armed_) return result_;
        if (keys == (A | X)) return set(Phase::Blocked, Reason::Ambiguous);
        if (keys == A) {
            const auto why = detail::refusal(current.native, current.binding, Role::Native);
            if (why != Reason::None) return set(Phase::Blocked, why, Role::Native);
            return set(Phase::NativeSelected);
        }
        if (keys == X) {
            auto why = detail::refusal(current.batteryRoute, current.binding, Role::BatteryRoute);
            if (why != Reason::None) return set(Phase::Blocked, why, Role::BatteryRoute);
            why = detail::refusal(current.layout, current.binding, Role::Layout);
            if (why != Reason::None) return set(Phase::Blocked, why, Role::Layout);
            return set(Phase::BatterylessSelected);
        }
        return set(Phase::Blocked, Reason::InvalidInput);
    }
};
} // namespace b2se::save_mode_state
