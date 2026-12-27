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
// Four VBlank waits should yield roughly 50-70 ms, even when the first
// wait begins just before VBlank. Reject frozen or wildly incorrect clocks.
inline bool clockSampleOk(uint32_t ms){return ms>=20&&ms<=500;}
struct Metrics {
    uint32_t readMs=0,eraseMs=0,erases=0,eraseBytes=0,runMs=0;
    uint32_t stageMs[10]={};
    bool active=false;
};
}
