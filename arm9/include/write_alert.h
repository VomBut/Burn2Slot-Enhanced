// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nds.h>
#include <cstdint>
#include <cstddef>
namespace b2se {
enum class Alert { Done, Error, Cancelled };
// Immutable after first use: ARM7 reads the samples asynchronously.
struct alignas(32) AlertSample {
    static constexpr unsigned rate=8192;
    int8_t pcm[5120]{};
    void pulse(unsigned start,unsigned length,unsigned hz){
        for(unsigned i=0;i<length;++i){
            int phase=int(((i*hz)%rate)*256/rate);
            int wave=phase<128?phase-64:191-phase;
            unsigned fade=i<64?i:length-i<64?length-i:64;
            pcm[start+i]=int8_t(wave*int(fade)/64);
        }
    }
    explicit AlertSample(Alert kind){
        if(kind==Alert::Done){pulse(0,1200,880);pulse(1600,2200,1320);}
        else if(kind==Alert::Error){for(unsigned i=0;i<3;++i)pulse(1700*i,1250,360);}
        else pulse(0,900,600);
    }
};
inline void playAlert(Alert kind){
    static AlertSample done(Alert::Done),error(Alert::Error),cancel(Alert::Cancelled);
    auto& sample=kind==Alert::Done?done:kind==Alert::Error?error:cancel;
    DC_FlushRange(sample.pcm,sizeof(sample.pcm));
    soundPlaySample(sample.pcm,SoundFormat_8Bit,sizeof(sample.pcm),AlertSample::rate,105,64,false,0);
}
}
