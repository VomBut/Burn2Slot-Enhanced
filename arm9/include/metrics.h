#pragma once
#include <stdint.h>
namespace b2se {
inline uint32_t rateKiB(uint32_t bytes,uint32_t ms){
    return ms?uint32_t(uint64_t(bytes)*1000/(1024ull*ms)):0;
}
inline uint32_t etaSec(uint32_t done,uint32_t total,uint32_t ms){
    if(!done||done>=total||ms<500)return 0;
    uint64_t d=uint64_t(done)*1000;
    auto s=(uint64_t(total-done)*ms+d-1)/d;
    return s>99999?99999:uint32_t(s);
}
// At most 1024 sectors per NOR pass. Reset on every new pass, even
// when the next one has the same length. elapsedMs is relative to NOR.
struct NorPassEta {
    uint32_t start=0,count=0,previous=0;
    uint32_t sample(uint32_t done,uint32_t total,uint32_t elapsedMs){
        if(!done){
            start=elapsedMs;count=total;previous=0;
            return 0;
        }
        if(total!=count||done<=previous||done>total||elapsedMs<start){
            count=0;return 0;
        }
        previous=done;
        if(done<4)return 0;
        return etaSec(done,total,elapsedMs-start);
    }
};
// Four VBlank waits should yield roughly 50-70 ms, even when the first
// wait begins just before VBlank. Reject frozen or wildly incorrect clocks.
inline bool clockSampleOk(uint32_t ms){return ms>=20&&ms<=500;}
struct NorPrep {
    uint32_t eraseMs=0,blankMs=0,markMs=0,verifyMs=0,otherMs=0,verifiedErases=0;
    const char* status="not started";
    uint32_t total()const{return eraseMs+blankMs+markMs+verifyMs+otherMs;}
};
struct Metrics {
    NorPrep prep;
    uint32_t readMs=0,eraseMs=0,erases=0,eraseBytes=0,runMs=0;
    uint32_t stageMs[10]={};
    bool active=false;
};
}
