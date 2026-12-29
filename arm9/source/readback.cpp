// SPDX-License-Identifier: GPL-3.0-or-later
#include "readback.h"
#include <algorithm>
namespace b2se {
ReadbackResult compareRom(Bus& bus,const Cart& cart,FILE* source,const RomInfo& rom,Progress cb,WriteStop* stop){
    ReadbackResult out;
    out.attempted=true;out.expectedBytes=rom.bytes;out.expectedCrc=rom.crc;
    if(!cart.restored){out.reason="bus not restored";return out;}
    if(!rom.ok||!rom.headerOk||rom.bytes<0xc0||rom.bytes>MaxRom){out.reason="invalid source";return out;}
    if(cart.romLimit&&!cart.capacityUncertain&&rom.bytes>cart.romLimit){out.reason="source exceeds known ROM limit";return out;}
    if(!source||fseek(source,0,SEEK_END)||ftell(source)!=long(rom.bytes)||fseek(source,0,SEEK_SET)){
        out.reason="source open/size/seek failed";return out;
    }
    // Even-sized chunks; the high byte of the final halfword is ignored for odd files.
    constexpr uint32_t chunk=4096;
    std::vector<uint8_t> file(chunk),actual(chunk);
    uint32_t fileState=0xffffffffu,cartState=0xffffffffu;
    if(cb)cb("READBACK",0,rom.bytes);
    while(out.checkedBytes<rom.bytes){
        if(stopWrite(stop)){out.reason="readback cancelled";return out;}
        uint32_t pos=out.checkedBytes,n=std::min(chunk,rom.bytes-pos);
        if(fread(file.data(),1,n,source)!=n||ferror(source)){out.reason="source read failed";return out;}
        for(uint32_t i=0;i<n;i+=2){
            uint16_t word=bus.readRom((pos+i)/2);
            actual[i]=uint8_t(word);
            if(i+1<n)actual[i+1]=uint8_t(word>>8);
        }
        for(uint32_t i=0;i<n;++i)if(file[i]!=actual[i]){
            if(!out.badBytes)out.firstBad=pos+i;
            ++out.badBytes;
        }
        fileState=crc32Update(fileState,file.data(),n);cartState=crc32Update(cartState,actual.data(),n);
        out.checkedBytes+=n;if(cb)cb("READBACK",out.checkedBytes,rom.bytes);
    }
    if(fgetc(source)!=EOF||ferror(source)){out.reason="source length changed or read error";return out;}
    out.complete=true;out.fileCrc=fileState^0xffffffffu;out.cartCrc=cartState^0xffffffffu;
    if(out.fileCrc!=rom.crc){out.reason="source changed since analysis";return out;}
    if(out.badBytes||out.cartCrc!=out.fileCrc){out.reason="ROM differs";return out;}
    // The final progress callback (or the EOF read) may have latched B.
    // Preserve any observed I/O/CRC/mismatch error above; only a successful
    // comparison can be converted into cancellation at this last checkpoint.
    if(stopWrite(stop)){
        out.complete=false;out.fileCrc=out.cartCrc=0;
        out.reason="readback cancelled";return out;
    }
    out.passed=true;out.reason="all source bytes match";return out;
}
}
