// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual alert producer. The host sound callback retains the
// original PCM pointer, like a consumer that may finish reading later.
// No audio device is used. Alarm selection and physical audibility are separate.
#define B2SE_TEST_HOST
// Keep the common shim untouched while observing cache flush arguments.
#define DC_FlushRange unusedHostFlush
#include <nds.h>
#undef DC_FlushRange
void DC_FlushRange(const void* data, unsigned bytes);
#include "write_alert.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>

namespace {
using b2se::Alert;
constexpr unsigned pcmBytes=5120, sampleRate=8192;
constexpr std::array<Alert,3> kinds{Alert::Done,Alert::Error,Alert::Cancelled};
using Pcm=std::array<int8_t,pcmBytes>;
struct Retained {
    const int8_t* data=nullptr;
    Pcm snapshot{};
};
std::array<Retained,3> retained{};
Pcm flushedSnapshot{};
const void* flushed=nullptr;
unsigned flushes=0, plays=0, comparisons=0, groups=0;
unsigned expectedKind=0;

// Every previously handed-off buffer is still an outstanding read. Checking
// only the most recent buffer would miss a two-buffer rotating implementation.
void checkRetained(){
    for(const auto& sample:retained){
        if(sample.data){
            assert(std::equal(sample.snapshot.begin(),sample.snapshot.end(),sample.data));
            ++comparisons;
        }
    }
}

void silence(const Pcm& pcm,unsigned begin,unsigned end){
    assert(begin<end&&end<=pcm.size());
    assert(std::all_of(pcm.begin()+begin,pcm.begin()+end,[](int8_t v){return v==0;}));
}
void tone(const Pcm& pcm,unsigned begin,unsigned end){
    assert(begin<end&&end<=pcm.size());
    const auto first=pcm.begin()+begin,last=pcm.begin()+end;
    // The producer uses signed triangle-wave PCM with a short envelope.
    // Both polarities must exist and starts must be silent; do not duplicate
    // its oscillator implementation or test_session's pulse-count heuristic.
    const auto extrema=std::minmax_element(first,last);
    assert(*first==0&&*extrema.first<0&&*extrema.second>0);
    assert(*extrema.first>=-64&&*extrema.second<=64);
    assert(*(last-1)>=-1&&*(last-1)<=1);
}
void checkShape(const Pcm& pcm,Alert kind){
    switch(kind){
    case Alert::Done:
        tone(pcm,0,1200);silence(pcm,1200,1600);
        tone(pcm,1600,3800);silence(pcm,3800,pcmBytes);
        break;
    case Alert::Error:
        tone(pcm,0,1250);silence(pcm,1250,1700);
        tone(pcm,1700,2950);silence(pcm,2950,3400);
        tone(pcm,3400,4650);silence(pcm,4650,pcmBytes);
        break;
    case Alert::Cancelled:
        tone(pcm,0,900);silence(pcm,900,pcmBytes);
        break;
    }
}

void dispatch(unsigned index){
    expectedKind=index;
    const auto before=plays;
    b2se::playAlert(kinds[index]);
    assert(plays==before+1&&flushes==plays&&flushed==nullptr);
    // Model the asynchronous reader running after the new request returns.
    checkRetained();
}
}

void DC_FlushRange(const void* data,unsigned bytes){
    assert(data&&bytes==pcmBytes);
    assert(reinterpret_cast<std::uintptr_t>(data)%32==0);
    assert(flushed==nullptr&&flushes==plays);
    checkRetained();
    flushed=data;
    std::copy_n(static_cast<const int8_t*>(data),pcmBytes,flushedSnapshot.begin());
    ++flushes;
}

int soundPlaySample(const void* data,int format,unsigned bytes,unsigned rate,
                    unsigned volume,unsigned pan,bool loop,unsigned offset){
    assert(format==SoundFormat_8Bit&&bytes==pcmBytes&&rate==sampleRate);
    assert(volume>0&&volume<=127&&pan==64&&!loop&&offset==0);
    assert(data==flushed&&flushes==plays+1);
    const auto* pcm=static_cast<const int8_t*>(data);
    assert(std::equal(flushedSnapshot.begin(),flushedSnapshot.end(),pcm));
    checkRetained();

    auto& current=retained[expectedKind];
    if(current.data){
        assert(current.data==pcm);
    }else{
        const auto address=reinterpret_cast<std::uintptr_t>(pcm);
        for(const auto& old:retained){
            if(old.data){
                const auto other=reinterpret_cast<std::uintptr_t>(old.data);
                // Independent ranges while any other alert may be playing.
                assert((address<other?other-address:address-other)>=pcmBytes);
                assert(old.snapshot!=flushedSnapshot);
            }
        }
        current.data=pcm;
        current.snapshot=flushedSnapshot;
        checkShape(current.snapshot,kinds[expectedKind]);
    }
    flushed=nullptr;
    ++plays;
    return 0;
}

int main(){
    static_assert(alignof(b2se::AlertSample)>=32,"DMA/cache alignment");
    static_assert(sizeof(b2se::AlertSample::pcm)==pcmBytes,"PCM byte length");
    static_assert(b2se::AlertSample::rate==sampleRate,"sample rate");
    for(unsigned i=0;i<kinds.size();++i){dispatch(i);++groups;}

    // All ordered pairs and triples, including repeats of the same alert.
    for(unsigned a=0;a<3;++a)for(unsigned b=0;b<3;++b){
        dispatch(a);dispatch(b);++groups;
        for(unsigned c=0;c<3;++c){
            dispatch(a);dispatch(b);dispatch(c);++groups;
        }
    }
    // More rapid replacements with the three earlier pointers still live.
    for(unsigned i=0;i<256;++i)dispatch((i^(i>>2))%3);
    ++groups;

    assert(plays==358&&flushes==plays);
    checkRetained();
    std::printf("PASS alert samples: %u groups, %u starts/flushes, %u retained-buffer comparisons\n",
                groups,plays,comparisons);
}
