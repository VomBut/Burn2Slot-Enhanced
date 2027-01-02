// SPDX-License-Identifier: GPL-3.0-or-later
// Original miniature SRAM persistence test. No game content.
#include <gba_console.h>
#include <gba_interrupt.h>
#include <gba_systemcalls.h>
#include <gba_input.h>
#include <stdio.h>
#include <stdint.h>
#define SAVE_MEM ((volatile uint8_t*)0x0e000000)
static const uint8_t magic[8]={'B','2','S','E','T','E','S','T'};
static uint32_t get32(unsigned a){uint32_t v=0;for(unsigned i=0;i<4;++i)v|=(uint32_t)SAVE_MEM[a+i]<<(8*i);return v;}
static void put32(unsigned a,uint32_t x){for(unsigned i=0;i<4;++i)SAVE_MEM[a+i]=(uint8_t)(x>>(8*i));}
static int load(uint32_t* n){
    for(unsigned i=0;i<8;++i)if(SAVE_MEM[i]!=magic[i])return 0;
    *n=get32(8);return get32(12)==~*n;
}
static void show(const char* msg){
    uint32_t n=0;int valid=load(&n);
    iprintf("\x1b[2JB2SE SAVE TEST\nSRAM_V113 / 32 KiB\n\n");
    if(valid)iprintf("Stored counter: %lu\n",(unsigned long)n);
    else iprintf("No valid saved counter.\n");
    iprintf("\n%s\n\nA: write counter + 1\nB: read counter again\n\n1. Press A once.\n2. Power OFF then ON.\n3. Check same counter.\n",msg);
}
int main(void){
    irqInit();irqEnable(IRQ_VBLANK);consoleDemoInit();show("Ready");
    for(;;){
        VBlankIntrWait();scanKeys();unsigned k=keysDown();
        if(k&KEY_A){uint32_t n=0,v=0;if(!load(&n))n=0;++n;
            for(unsigned i=0;i<8;++i)SAVE_MEM[i]=magic[i];
            put32(8,n);put32(12,~n);
            show(load(&v)&&v==n?"Write + readback: PASS":"WRITE FAILED");
        }
        // A+B is one write request; keep its result visible until a new key press.
        else if(k&KEY_B)show("Readback");
    }
}
