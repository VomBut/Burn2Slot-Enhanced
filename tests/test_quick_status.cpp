// SPDX-License-Identifier: GPL-3.0-or-later
// M07-01a: isolated QuickDashboard model tests, no UI or cartridge.
#include "quick_status.h"
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace b2se;

namespace {
constexpr unsigned Report = unsigned(QuickStage::Report);
constexpr uint32_t ReadMask = stageBit(QuickStage::ReadSD) |
    stageBit(QuickStage::Readback) | stageBit(QuickStage::Report);
constexpr uint32_t AllMask = (1u << QuickCount) - 1;

struct Mode {
    SessionMode mode;
    const char* name;
    uint32_t required;
};
constexpr Mode modes[] = {
    {SessionMode::Compare, "Compare", ReadMask},
    {SessionMode::QuickWrite, "QuickWrite", AllMask},
    {SessionMode::SuiteRead, "SuiteRead", ReadMask},
    {SessionMode::SuiteWrite, "SuiteWrite", AllMask},
    {SessionMode::Review, "Review", ReadMask},
};

struct Context {
    const char* scenario;
    const Mode* from;
    const Mode* to;
    unsigned stage;
};
Context ctx{"initial", nullptr, nullptr, QuickCount};
unsigned checks = 0;

[[noreturn]] void fail(const char* check, unsigned line) {
    std::fprintf(stderr,
        "FAIL M07-01a %s from=%s to=%s stage=%u line=%u: %s\n",
        ctx.scenario, ctx.from ? ctx.from->name : "-",
        ctx.to ? ctx.to->name : "-", ctx.stage, line, check);
    std::exit(1);
}
#define CHECK(x) do { ++checks; if (!(x)) fail(#x, __LINE__); } while (false)

constexpr bool required(const Mode& mode, unsigned i) {
    return (mode.required & (1u << i)) != 0;
}
void line(const QuickDashboard& dash, unsigned i, QuickState state, unsigned percent) {
    const auto& l = dash.lines[i];
    if (l.state != state || l.percent != percent) {
        std::fprintf(stderr,
            "line=%u observed state=%u percent=%u expected state=%u percent=%u\n",
            i, unsigned(l.state), l.percent, unsigned(state), percent);
        fail("line state/percent", __LINE__);
    }
    ++checks;
}
void prepared(const QuickDashboard& dash, const Mode& mode) {
    CHECK(requiredStages(mode.mode) == mode.required);
    for (unsigned i=0; i<QuickCount; ++i)
        line(dash, i, required(mode,i) ? QuickState::Pending : QuickState::Skipped, 0);
    CHECK(!dash.completed(mode.required));
}

// A completed transfer alone never gives 100%; Passed is explicit.
void passStage(QuickDashboard& dash, unsigned i) {
    const auto s = QuickStage(i);
    CHECK(dash.mark(s,QuickState::Running));
    CHECK(!dash.mark(s,QuickState::Running));
    line(dash,i,QuickState::Running,0);
    CHECK(dash.update(s,1,3));
    line(dash,i,QuickState::Running,33);
    CHECK(!dash.update(s,1,3));
    CHECK(dash.update(s,1,1));
    line(dash,i,QuickState::Running,99);
    CHECK(!dash.update(s,2,1));
    line(dash,i,QuickState::Running,99);
    CHECK(dash.mark(s,QuickState::Passed));
    line(dash,i,QuickState::Passed,100);
    CHECK(!dash.mark(s,QuickState::Passed));
    CHECK(!dash.update(s,0,1));
    line(dash,i,QuickState::Passed,100);
}
void completed(const QuickDashboard& dash, const Mode& mode) {
    CHECK(dash.completed(mode.required));
    CHECK(dash.completed() == (mode.required == AllMask));
    for (unsigned i=0; i<QuickCount; ++i)
        line(dash,i,required(mode,i)?QuickState::Passed:QuickState::Skipped,
             required(mode,i)?100:0);
}
void passSession(QuickDashboard& dash, const Mode& mode) {
    for (unsigned i=0; i<Report; ++i)
        if (required(mode,i)) passStage(dash,i);
    CHECK(!dash.completed(mode.required));
    passStage(dash,Report);
    completed(dash,mode);
}

unsigned activeProgress = 0, skippedProgress = 0;
// Include zero denominator, truncation, maximum u32 inputs and overshoot.
void progressMatrix() {
    struct Point { uint32_t done,total; unsigned percent; };
    constexpr auto max = std::numeric_limits<uint32_t>::max();
    constexpr Point points[] = {
        {0,0,0}, {1,0,0}, {0,max,0}, {1,3,33}, {2,3,66},
        {max/2,max,49}, {max-1,max,99}, {max,max,99}, {max,1,99},
        {1,0,0}, {1,2,50}, {0,10,0}
    };
    for (const auto& mode:modes) {
        for (unsigned i=0; i<QuickCount; ++i) {
            ctx = {"progress", &mode,nullptr,i};
            QuickDashboard dash;
            dash.prepare(mode.mode);
            prepared(dash,mode);
            const auto stage = QuickStage(i);
            if (!required(mode,i)) {
                CHECK(!dash.update(stage,max,max));
                line(dash,i,QuickState::Skipped,0);
                ++skippedProgress;
                continue;
            }
            CHECK(!dash.update(stage,max,max));
            line(dash,i,QuickState::Pending,0);
            CHECK(dash.mark(stage,QuickState::Running));
            unsigned previous = 0;
            for (const auto& p:points) {
                CHECK(dash.update(stage,p.done,p.total) == (previous!=p.percent));
                line(dash,i,QuickState::Running,p.percent);
                CHECK(!dash.update(stage,p.done,p.total));
                previous=p.percent;
            }
            CHECK(dash.update(stage,1,1));
            line(dash,i,QuickState::Running,99);
            CHECK(dash.mark(stage,QuickState::Passed));
            line(dash,i,QuickState::Passed,100);
            CHECK(!dash.update(stage,0,1));
            line(dash,i,QuickState::Passed,100);
            CHECK(dash.mark(stage,QuickState::Running));
            line(dash,i,QuickState::Running,0);
            CHECK(dash.update(stage,1,2));
            CHECK(dash.mark(stage,QuickState::Failed));
            line(dash,i,QuickState::Failed,50);
            CHECK(!dash.update(stage,1,1));
            line(dash,i,QuickState::Failed,50);
            CHECK(dash.mark(stage,QuickState::Skipped));
            line(dash,i,QuickState::Skipped,0);
            ++activeProgress;
        }
    }
}

enum class End { Success, Abort, AbortReportSaved, ReportFailed };
const char* name(End end) {
    switch(end) {
    case End::Success: return "success";
    case End::Abort: return "abort, report pending";
    case End::AbortReportSaved: return "abort, report saved";
    case End::ReportFailed: return "report failed after readback";
    }
    return "?";
}
void stopSession(QuickDashboard& dash, const Mode& mode, End end, unsigned cut) {
    CHECK(cut < Report && required(mode,cut));
    for (unsigned i=0; i<cut; ++i)
        if (required(mode,i)) passStage(dash,i);
    const auto stage = QuickStage(cut);
    CHECK(dash.mark(stage,QuickState::Running));
    CHECK(dash.update(stage,1,2));
    dash.abort();
    dash.abort(); // repeated stop must preserve the already recorded result
    for (unsigned i=0;i<Report;++i) {
        if (!required(mode,i)||i>cut) line(dash,i,QuickState::Skipped,0);
        else if (i<cut) line(dash,i,QuickState::Passed,100);
        else line(dash,i,QuickState::Failed,50);
    }
    line(dash,Report,QuickState::Pending,0);
    CHECK(!dash.completed(mode.required));
    CHECK(!dash.update(stage,1,1));
    line(dash,cut,QuickState::Failed,50);
    if (end == End::AbortReportSaved) {
        passStage(dash,Report);
        // Report export succeeded, but the operation still failed.
        line(dash,cut,QuickState::Failed,50);
        CHECK(!dash.completed(mode.required));
    }
}
void reportFailure(QuickDashboard& dash, const Mode& mode) {
    for (unsigned i=0;i<Report;++i)
        if (required(mode,i)) passStage(dash,i);
    CHECK(dash.completed(mode.required & ~stageBit(QuickStage::Report)));
    line(dash,unsigned(QuickStage::Readback),QuickState::Passed,100);
    CHECK(dash.mark(QuickStage::Report,QuickState::Running));
    CHECK(dash.update(QuickStage::Report,1,2));
    CHECK(dash.mark(QuickStage::Report,QuickState::Failed));
    line(dash,Report,QuickState::Failed,50);
    CHECK(!dash.completed(mode.required));
    CHECK(!dash.update(QuickStage::Report,1,1));
    for(unsigned i=0;i<Report;++i)
        line(dash,i,required(mode,i)?QuickState::Passed:QuickState::Skipped,
             required(mode,i)?100:0);
}

unsigned transitions = 0, sameMode = 0, cancellations = 0, writeCancellations = 0;
unsigned successes = 0, reportFailures = 0;
void transition(const Mode& from, const Mode& to, End end, unsigned cut = QuickCount) {
    ctx = {name(end), &from, &to, cut};
    QuickDashboard dash;
    dash.prepare(from.mode);
    prepared(dash,from);
    switch (end) {
    case End::Success:
        passSession(dash,from);
        ++successes;
        break;
    case End::Abort:
    case End::AbortReportSaved:
        stopSession(dash,from,end,cut);
        ++cancellations;
        if(cut==unsigned(QuickStage::Write)) ++writeCancellations;
        break;
    case End::ReportFailed:
        reportFailure(dash,from);
        ++reportFailures;
        break;
    }
    // Reuse the same object; no fresh construction between two sessions.
    dash.prepare(to.mode);
    prepared(dash,to);
    passSession(dash,to);
    ++transitions;
    if (from.mode==to.mode) ++sameMode;
}
} // namespace

int main() {
    progressMatrix();
    for (const auto& from:modes)
        for (const auto& to:modes) {
            transition(from,to,End::Success);
            transition(from,to,End::ReportFailed);
            for (unsigned cut=0;cut<Report;++cut) {
                if(!required(from,cut)) continue;
                transition(from,to,End::Abort,cut);
                transition(from,to,End::AbortReportSaved,cut);
            }
        }
    ctx = {"totals",nullptr,nullptr,QuickCount};
    CHECK(activeProgress==29 && skippedProgress==21);
    CHECK(transitions==290 && sameMode==58 && cancellations==240 && writeCancellations==20);
    CHECK(successes==25 && reportFailures==25);
    std::printf("PASS M07-01a: %u transitions (%u same mode, %u successful, %u aborted, "
        "%u report failed; %u aborted during Write), %u running progress cases, "
        "%u skipped cases, %u checks\n", transitions,sameMode,successes,cancellations,
        reportFailures,writeCancellations,activeProgress,skippedProgress,checks);
}
