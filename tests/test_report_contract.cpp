// SPDX-License-Identifier: GPL-3.0-or-later
// Invoke the production prior-suite parser on a temporary host directory.
#include "report_io.h"
#include <cassert>
#include <cstdio>
#include <string>
using namespace b2se;
static unsigned progressCount=0;
static void progress(const char*,uint32_t,uint32_t){++progressCount;}
int main(int argc,char** argv){
    assert(argc==3);
    SessionTrace t{};
    // A previous successful result must not leak through a failed new review.
    t.sdPassed=t.priorValid=t.priorMatched=true;t.sdVerified=10;
    t.priorName="old";t.priorSummary="old";t.priorBody="old";t.sdFile="old";
    t.priorBytes=8192;t.priorCrc=0x12345678;
    bool ok=reviewSuite(std::string(argv[1])+"/",t,progress);
    if(t.priorName!=argv[2])return 4; // never fall back to older S
    if(ok){
        if(!t.priorValid||t.priorMatched||!t.sdPassed||t.sdVerified!=10||progressCount!=10
           ||t.priorBody.empty()||t.priorSummary.empty()||!t.priorBytes)return 4;
    }else{
        if(t.priorValid||t.priorMatched||t.sdPassed||t.sdVerified||progressCount
           ||!t.priorBody.empty()||!t.priorSummary.empty()||!t.sdFile.empty()||t.priorBytes||t.priorCrc)return 4;
    }
    printf("%s (%s)\n",ok?"accept":"reject",t.sdStage);
    return ok?0:3;
}
