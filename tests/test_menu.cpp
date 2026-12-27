#include "menu_model.h"
#include "quick_status.h"
#include "file_browse.h"
#include "text_screen.h"
#include <cassert>
#include <cstdio>
#include <set>
using namespace b2sui;
static unsigned width(const char* s){
    unsigned n=0;for(;*s;++s)if((static_cast<unsigned char>(*s)&0xc0)!=0x80)++n;return n;
}
int main(){
    for(unsigned keys=0;keys<8;++keys)
        assert(b2se::confirmedFile(keys&1,keys&2,keys&4)==(keys==3));
    using namespace b2se;
    assert(!writesCart(SessionMode::Compare)&&!writesCart(SessionMode::SuiteRead));
    assert(writesCart(SessionMode::SuiteWrite)&&writesCart(SessionMode::QuickWrite));
    assert(isSuite(SessionMode::SuiteRead)&&isSuite(SessionMode::SuiteWrite)&&!isSuite(SessionMode::Compare));
    for(auto mode:{SessionMode::Compare,SessionMode::SuiteRead,SessionMode::QuickWrite,SessionMode::SuiteWrite,SessionMode::Review}){
        QuickDashboard dash;dash.prepare(mode);
        for(unsigned i=0;i<QuickCount;++i){
            auto stage=QuickStage(i);
            assert(dash.lines[i].state==(stageRequired(mode,stage)?QuickState::Pending:QuickState::Skipped));
            if(stageRequired(mode,stage)&&stage!=QuickStage::Report){
                dash.mark(stage,QuickState::Running);
                dash.update(stage,1,1);assert(dash.lines[i].percent==99);
                dash.mark(stage,QuickState::Passed);
            }
        }
        assert(!dash.completed(requiredStages(mode)));
        dash.mark(QuickStage::Report,QuickState::Running);assert(!dash.completed(requiredStages(mode)));
        dash.mark(QuickStage::Report,QuickState::Passed);assert(dash.completed(requiredStages(mode)));
        dash.prepare(mode);dash.mark(QuickStage::ReadSD,QuickState::Running);dash.abort();
        assert(dash.lines[unsigned(QuickStage::ReadSD)].state==QuickState::Failed&&!dash.completed(requiredStages(mode)));
        assert(dash.lines[unsigned(QuickStage::Readback)].state==QuickState::Skipped);
    }
    std::set<Action> actions;
    assert(menuItem(false,0).action==Action::Analyze);
    assert(menuItem(false,2).action==Action::SaveReport);
    assert(menuItem(false,3).action==Action::Readback);
    for(bool advanced:{false,true}){
        auto count=menuCount(advanced);
        assert(count<=9);
        for(unsigned i=0;i<count;++i){
            const auto& e=menuItem(advanced,i);
            assert(actions.insert(e.action).second);
            assert(width(e.ru)+2<=Cols && width(e.en)+2<=Cols);
            assert(width(e.hintRu)<=Cols && width(e.hintEn)<=Cols);
            assert(moveCursor(advanced,i,true)==(i+count-1)%count);
            assert(moveCursor(advanced,i,false)==(i+1)%count);
            assert(allowedDuringFault(e.action)==(e.action==Action::Results||e.action==Action::SaveReport));
        }
    }
    assert(actions.size()==17);
    puts("PASS menu: 17 unique actions, bounds, navigation, fault whitelist");
}
