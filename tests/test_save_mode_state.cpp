// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone: g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_save_mode_state.cpp -o /tmp/b2s-mode && /tmp/b2s-mode
#include "save_mode_state.h"
#include <cstdlib>
#include <iostream>

using namespace b2se::save_mode_state;
static unsigned checks = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { \
    std::cerr << "FAIL line " << __LINE__ << ": " << #expr << '\n'; \
    std::exit(1); } } while (false)

static Context fixture(Kind kind = Kind::Sram, uint32_t bytes = 32*KiB) {
    Context c;
    c.binding.romDigest[0] = 42;
    c.binding.romSelection = 11;
    c.binding.board = 12;
    c.binding.attempt = 13;
    c.binding.revision = 14;
    c.requirement = {c.binding, kind, bytes, true, true, false};
    c.common = Proof{c.binding, Verdict::Candidate, Role::Common};
    c.native = Proof{c.binding, Verdict::Candidate, Role::Native};
    c.batteryRoute = Proof{c.binding, Verdict::Candidate, Role::BatteryRoute};
    c.layout = Proof{c.binding, Verdict::Candidate, Role::Layout};
    return c;
}
static void expect(Result r, Phase phase, Reason reason = Reason::None,
                   std::optional<Role> role = {}) {
    CHECK(r.phase == phase);
    CHECK(r.reason == reason);
    CHECK(r.refusedRole == role);
    CHECK(r.choice() == (phase == Phase::NativeSelected ? std::optional<Choice>{Choice::Native} :
                         phase == Phase::BatterylessSelected ? std::optional<Choice>{Choice::Batteryless} :
                         std::optional<Choice>{}));
    CHECK(r.highlighted() == (phase == Phase::Wait ? std::optional<Choice>{Choice::Native} :
                              std::optional<Choice>{}));
}
static void open(State& s, const Context& c) {
    expect(s.begin(c), Phase::Wait);
    expect(s.update(c, Idle), Phase::Wait);
}
static void explicitInput() {
    const auto c = fixture();
    State s;
    expect(s.update(c, A), Phase::Blocked, Reason::Missing);
    for (unsigned key = 0; key <= 7; ++key) {
        expect(s.begin(c), Phase::Wait);
        expect(s.update(c, key), key & B ? Phase::Cancelled : Phase::Wait,
               key & B ? Reason::Back : Reason::None);
        if (key & B) continue;
        expect(s.update(c, Idle), Phase::Wait);
        const auto phase = key == A ? Phase::NativeSelected :
            key == X ? Phase::BatterylessSelected :
            key == (A|X) ? Phase::Blocked : Phase::Wait;
        expect(s.update(c, key), phase, key == (A|X) ? Reason::Ambiguous : Reason::None);
    }
    open(s, c);
    expect(s.update(c, A), Phase::NativeSelected);
    expect(s.update(c, X), Phase::NativeSelected);
    expect(s.update(c, A|X|B), Phase::Cancelled, Reason::Back);
    expect(s.update(c, A), Phase::Cancelled, Reason::Back);
    expect(s.begin(c), Phase::Wait);
    expect(s.update(c, X), Phase::Wait);
    expect(s.update(c, X), Phase::Wait);
    expect(s.update(c, Idle), Phase::Wait);
    expect(s.update(c, X), Phase::BatterylessSelected);
    expect(s.update(c, A), Phase::BatterylessSelected);
    open(s, c);
    expect(s.update(c, 8), Phase::Blocked, Reason::InvalidInput);
    expect(s.update(c, X), Phase::Blocked, Reason::InvalidInput);
}
static void requirements() {
    State s;
    for (auto k : {Kind::None, Kind::Sram, Kind::Flash, Kind::Eeprom, Kind::Unknown, Kind::Conflict}) {
        for (auto n : {0u, 1u, 255u, 256u, 512u, 513u, 8192u, 32768u, 65536u, 131072u, 0xffffffffu}) {
            for (bool certainty : {false,true}) for (bool exact : {false,true}) for (bool rtc : {false,true}) {
                auto c = fixture(k,n);
                c.requirement.certain = certainty; c.requirement.exact = exact; c.requirement.rtc = rtc;
                const bool skip = k == Kind::None && n == 0 && exact;
                const bool normal = (k == Kind::Sram && (n == 256 || n == 512 || n == 8192 || n == 32768 || n == 65536)) ||
                    (k == Kind::Flash && (n == 65536 || n == 131072)) ||
                    (k == Kind::Eeprom && (n == 512 || n == 8192));
                if (certainty && !rtc && skip) expect(s.begin(c), Phase::SkipNone, Reason::ExactNone);
                else if (certainty && !rtc && normal) expect(s.begin(c), Phase::Wait);
                else expect(s.begin(c), Phase::Blocked, Reason::Requirement);
            }
        }
    }
    auto c = fixture(Kind::None,0);
    c.native.reset(); c.batteryRoute.reset(); c.layout.reset();
    expect(s.begin(c), Phase::SkipNone, Reason::ExactNone);
    expect(s.update(c,X), Phase::SkipNone, Reason::ExactNone);
    expect(s.update(c,B), Phase::Cancelled, Reason::Back);
    expect(s.begin(c), Phase::SkipNone, Reason::ExactNone);
    expect(s.update(c,Idle,true), Phase::Revoked, Reason::Failed);
    c.common.reset();
    expect(s.begin(c), Phase::Blocked, Reason::Missing, Role::Common);
}
static constexpr Verdict verdicts[] = {Verdict::Candidate,Verdict::Unknown,Verdict::Conflict,Verdict::NoSpace,Verdict::Unsupported};
static constexpr Reason reasons[] = {Reason::None,Reason::Unknown,Reason::Conflict,Reason::NoSpace,Reason::Unsupported,Reason::Missing};
static void assign(std::optional<Proof>& p, unsigned i) {
    if (i == 5) p.reset(); else p->verdict = verdicts[i];
}
static void matrix() {
    State s;
    for (unsigned common=0;common<6;++common)
    for (unsigned native=0;native<6;++native)
    for (unsigned battery=0;battery<6;++battery)
    for (unsigned layout=0;layout<6;++layout) {
        auto c = fixture();
        assign(c.common,common); assign(c.native,native);
        assign(c.batteryRoute,battery); assign(c.layout,layout);
        for (unsigned key : {A,X}) {
            if (common != 0) {
                expect(s.begin(c),Phase::Blocked,reasons[common],Role::Common);
                expect(s.update(c,key),Phase::Blocked,reasons[common],Role::Common);
                continue;
            }
            open(s,c);
            if (key == A && native != 0) {
                expect(s.update(c,key),Phase::Blocked,reasons[native],Role::Native);
                expect(s.update(c,X),Phase::Blocked,reasons[native],Role::Native);
            } else if (key == X && battery != 0) {
                expect(s.update(c,key),Phase::Blocked,reasons[battery],Role::BatteryRoute);
                expect(s.update(c,A),Phase::Blocked,reasons[battery],Role::BatteryRoute);
            } else if (key == X && layout != 0) {
                expect(s.update(c,key),Phase::Blocked,reasons[layout],Role::Layout);
                expect(s.update(c,A),Phase::Blocked,reasons[layout],Role::Layout);
            } else expect(s.update(c,key),key == A ? Phase::NativeSelected : Phase::BatterylessSelected);
        }
    }
}
static void rolesAndFreshness() {
    State s;
    const Role roles[] = {Role::Common,Role::Native,Role::BatteryRoute,Role::Layout};
    std::optional<Proof> Context::* fields[] = {&Context::common,&Context::native,&Context::batteryRoute,&Context::layout};
    for (unsigned i=0;i<4;++i) {
        for (unsigned j=0;j<4;++j) {
            if (i==j) continue;
            auto c=fixture(); (c.*fields[i])->role=roles[j];
            if (i==0) expect(s.begin(c),Phase::Blocked,Reason::WrongRole,roles[i]);
            else { open(s,c); expect(s.update(c,i==1?A:X),Phase::Blocked,Reason::WrongRole,roles[i]); }
        }
        for (unsigned j=0;j<5;++j) {
            auto c=fixture(); auto& b=(c.*fields[i])->binding;
            switch(j) {case 0: ++b.romDigest[31]; break; case 1: ++b.romSelection; break;
                case 2: ++b.board; break; case 3: ++b.attempt; break; case 4: ++b.revision; break;}
            if (i==0) expect(s.begin(c),Phase::Blocked,Reason::Stale,roles[i]);
            else {open(s,c);expect(s.update(c,i==1?A:X),Phase::Blocked,Reason::Stale,roles[i]);}
        }
    }
    auto c=fixture(); ++c.requirement.binding.attempt;
    expect(s.begin(c),Phase::Blocked,Reason::Requirement);
    for (unsigned i=0;i<4;++i) {
        c=fixture(); (c.*fields[i])->verdict=static_cast<Verdict>(99);
        expect(s.begin(c),Phase::Blocked,Reason::Malformed);
    }
    c=fixture(); c.requirement.kind=static_cast<Kind>(99);
    expect(s.begin(c),Phase::Blocked,Reason::Malformed);
    for (auto field : {&Binding::romSelection,&Binding::board,&Binding::attempt,&Binding::revision}) {
        c=fixture(); c.binding.*field=0;
        expect(s.begin(c),Phase::Blocked,Reason::Malformed);
    }
}
static void revokeAndReenter() {
    State s;
    for (unsigned mode : {Idle,A,X}) {
        const auto c=mode==Idle?fixture(Kind::None,0):fixture();
        for (unsigned change=0;change<13;++change) {
            if (mode==Idle) expect(s.begin(c),Phase::SkipNone,Reason::ExactNone);
            else {open(s,c);expect(s.update(c,mode),mode==A?Phase::NativeSelected:Phase::BatterylessSelected);}
            auto d=c;
            switch(change) {
            case 0: ++d.binding.romDigest[31]; break;
            case 1: ++d.binding.romSelection; break;
            case 2: ++d.binding.board; break;
            case 3: ++d.binding.attempt; break;
            case 4: ++d.binding.revision; break;
            case 5: ++d.requirement.bytes; break;
            case 6: d.requirement.exact=false; break;
            case 7: d.requirement.rtc=true; break;
            case 8: d.common->verdict=Verdict::Conflict; break;
            case 9: d.native.reset(); break;
            case 10: d.batteryRoute.reset(); break;
            case 11: d.layout->verdict=Verdict::NoSpace; break;
            case 12: ++d.layout->binding.revision; break;
            }
            expect(s.update(d,A),Phase::Revoked,Reason::ContextChanged);
            expect(s.update(c,Idle),Phase::Revoked,Reason::ContextChanged);
            expect(s.update(c,X),Phase::Revoked,Reason::ContextChanged);
        }
    }
    auto c=fixture(); open(s,c);
    expect(s.update(c,X),Phase::BatterylessSelected);
    expect(s.update(c,A,true),Phase::Revoked,Reason::Failed);
    expect(s.update(c,A),Phase::Revoked,Reason::Failed);
    c.layout->verdict=Verdict::NoSpace; open(s,c);
    expect(s.update(c,X),Phase::Blocked,Reason::NoSpace,Role::Layout);
    expect(s.update(c,A),Phase::Blocked,Reason::NoSpace,Role::Layout);
    expect(s.begin(c),Phase::Wait); expect(s.update(c,A),Phase::Wait);
    expect(s.update(c,Idle),Phase::Wait); expect(s.update(c,A),Phase::NativeSelected);
    // Evidence change during waiting also requires a new dialog, not just an edge.
    open(s,c); auto d=c; ++d.binding.revision;
    expect(s.update(d,A),Phase::Revoked,Reason::ContextChanged);
    expect(s.update(c,A),Phase::Revoked,Reason::ContextChanged);
}
int main() {
    explicitInput(); requirements(); matrix(); rolesAndFreshness(); revokeAndReenter();
    std::cout << "save_mode_state: 5 groups, " << checks << " checks PASS\n";
}
