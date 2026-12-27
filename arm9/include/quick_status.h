// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
namespace b2se {
enum class QuickStage : uint8_t { ReadSD, Detect, File, Save, Nor, Write, Verify, Init, Readback, Report, Count };
enum class QuickState : uint8_t { Pending, Running, Passed, Failed, Skipped };
using QuickObserver=void(*)(QuickStage,QuickState);
constexpr unsigned QuickCount=unsigned(QuickStage::Count);
enum class SessionMode : uint8_t { Compare, QuickWrite, SuiteRead, SuiteWrite, Review };
constexpr bool isSuite(SessionMode m){return m==SessionMode::SuiteRead||m==SessionMode::SuiteWrite||m==SessionMode::Review;}
constexpr bool writesCart(SessionMode m){return m==SessionMode::QuickWrite||m==SessionMode::SuiteWrite;}
constexpr uint32_t stageBit(QuickStage s){return 1u<<unsigned(s);}
constexpr uint32_t requiredStages(SessionMode m){
    return writesCart(m)?(1u<<QuickCount)-1:stageBit(QuickStage::ReadSD)|stageBit(QuickStage::Readback)|stageBit(QuickStage::Report);
}
constexpr bool stageRequired(SessionMode m,QuickStage s){return (requiredStages(m)&stageBit(s))!=0;}
constexpr const char* sessionName(SessionMode m){
    return m==SessionMode::Review?"review":m==SessionMode::Compare?"compare":m==SessionMode::QuickWrite?"quick_write":m==SessionMode::SuiteRead?"suite_read":"suite_write";
}
struct QuickLine { QuickState state=QuickState::Pending; unsigned percent=0; };
struct QuickDashboard {
    QuickLine lines[QuickCount];
    bool mark(QuickStage stage,QuickState state){
        auto& l=lines[unsigned(stage)];
        if(l.state==state)return false;
        l.state=state;
        if(state==QuickState::Passed)l.percent=100;
        else if(state==QuickState::Running||state==QuickState::Skipped)l.percent=0;
        return true;
    }
    bool update(QuickStage stage,uint32_t done,uint32_t total){
        auto& l=lines[unsigned(stage)];
        if(l.state!=QuickState::Running)return false;
        unsigned p=total?(done>=total?99:unsigned(uint64_t(done)*100/total)):0;
        if(p>99)p=99; // only an explicit successful return may mark 100%
        if(l.percent==p)return false;
        l.percent=p;return true;
    }
    void abort(){
        for(unsigned i=0;i<unsigned(QuickStage::Report);++i){
            if(lines[i].state==QuickState::Running)mark(QuickStage(i),QuickState::Failed);
            else if(lines[i].state==QuickState::Pending)mark(QuickStage(i),QuickState::Skipped);
        }
    }
    void prepare(SessionMode mode){
        for(unsigned i=0;i<QuickCount;++i){
            lines[i]={};
            if(!stageRequired(mode,QuickStage(i)))mark(QuickStage(i),QuickState::Skipped);
        }
    }
    bool completed(uint32_t mask=(1u<<QuickCount)-1)const{
        for(unsigned i=0;i<QuickCount;++i)if((mask&stageBit(QuickStage(i)))&&lines[i].state!=QuickState::Passed)return false;
        return true;
    }
};
}
