// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// M06-05c / #250. Pure observer of ONE synthetic restore transcript.
// No file or bus I/O, device discovery, codec, backup or write permission.
// An independently identified and mapped immutable payload, current target
// and verified old-data backup are prerequisites from OTHER components.
// Never construct evidence from the imported SAVE or historical DS tokens.
// Counts are confirmed observations, not proof that a failed device left the
// remaining bytes untouched. No rollback or hardware durability is implied.
namespace b2se::save_restore_progress {
constexpr size_t MaxPayloadBytes=128u*1024u;
struct Scope {
    uint64_t session=0, generation=0, operation=0;
};
struct Live {
    Scope scope{};
    bool current=false; // independently observed at this boundary
};
struct Evidence {
    Scope backupScope{}; // current target's protected old SAVE, NOT import tokens
    bool mappedPayload=false, oldCopyVerified=false;
    size_t windowBytes=0;
};
enum class Kind {
    WriteChunk, ReadChunk, Finish, Cancel, Error, Stale,
    SaveInit, Clear, ReplaceBackup
};
struct Event {
    Kind kind=Kind::Error;
    size_t offset=0;
    std::vector<uint8_t> data; // confirmed write bytes or actual observed readback
};
enum class Status {
    Blocked, Writing, Reading, AwaitFinish, Provisional,
    VerifiedForReview, Cancelled, Error, Stale, Unexpected,
    Incomplete, Mismatch, Forbidden
};
struct Result {
    Scope scope{};
    Status status=Status::Blocked;
    size_t written=0, verified=0, expected=0;
};

namespace detail {
inline bool valid(const Scope& s) { return s.session && s.generation && s.operation; }
inline bool same(const Scope& a,const Scope& b) {
    return a.session==b.session && a.generation==b.generation && a.operation==b.operation;
}
inline bool active(Status s) {
    return s==Status::Writing || s==Status::Reading || s==Status::AwaitFinish ||
        s==Status::Provisional || s==Status::VerifiedForReview;
}
} // namespace detail

class Progress {
    Result result_{};
    std::vector<uint8_t> expected_; // own bounded immutable snapshot; no mutable path
    Status stop(Status s) { result_.status=s;return s; }
    bool live(const Live& l) const {
        return l.current && detail::same(l.scope,result_.scope);
    }
public:
    Progress(const Live& l,const Evidence& e,const std::vector<uint8_t>& payload) {
        result_.scope=l.scope;
        if(!l.current || !detail::valid(l.scope) || !e.mappedPayload ||
           !e.oldCopyVerified || !detail::same(e.backupScope,l.scope) ||
           payload.empty() || payload.size()>MaxPayloadBytes ||
           e.windowBytes!=payload.size()) return;
        expected_=payload;
        result_.expected=expected_.size();
        result_.status=Status::Writing;
    }
    Progress(const Progress&)=delete;
    Progress& operator=(const Progress&)=delete;
    // Diagnostic snapshot only; re-query after every event. A previously
    // returned Result is not a current receipt or permission for any action.
    Result result() const { return result_; }

    Status observe(const Live& l,const Event& e) {
        const auto s=result_.status;
        if(!detail::active(s)) return s; // first terminal failure is sticky
        if(!live(l) || e.kind==Kind::Stale) return stop(Status::Stale);
        // Late errors/cancel revoke even a previously closed positive trace.
        if(e.kind==Kind::Cancel) return stop(Status::Cancelled);
        if(e.kind==Kind::Error) return stop(Status::Error);
        if(e.kind==Kind::SaveInit || e.kind==Kind::Clear || e.kind==Kind::ReplaceBackup)
            return stop(Status::Forbidden);
        // No further chunks or duplicated FINISH after provisional completion.
        if(s==Status::Provisional || s==Status::VerifiedForReview)
            return stop(Status::Unexpected);
        if(e.kind==Kind::Finish) {
            if(s!=Status::AwaitFinish || e.offset || !e.data.empty())
                return stop(Status::Incomplete);
            return stop(Status::Provisional);
        }
        const bool writing=s==Status::Writing;
        if((writing && e.kind!=Kind::WriteChunk) || (!writing &&
           (s!=Status::Reading || e.kind!=Kind::ReadChunk)))
            return stop(Status::Unexpected);
        size_t& count=writing?result_.written:result_.verified;
        // Subtraction after known bounded count avoids offset+length overflow.
        if(e.offset!=count || e.data.empty() || e.data.size()>expected_.size()-count)
            return stop(Status::Unexpected);
        if(!std::equal(e.data.begin(),e.data.end(),expected_.begin()+count))
            return stop(Status::Mismatch);
        count+=e.data.size();
        if(count==expected_.size())
            return stop(writing?Status::Reading:Status::AwaitFinish);
        return s;
    }

    // Caller must supply explicit end of the complete trace, after checking
    // all pending events/errors. FINISH on its own is never a positive result.
    // Any later observation still revokes that result; no reset/reuse API.
    Status closeTrace(const Live& l) {
        const auto s=result_.status;
        if(!detail::active(s)) return s;
        if(!live(l)) return stop(Status::Stale);
        if(s==Status::Provisional) return stop(Status::VerifiedForReview);
        return stop(s==Status::VerifiedForReview?Status::Unexpected:Status::Incomplete);
    }
};
} // namespace b2se::save_restore_progress
