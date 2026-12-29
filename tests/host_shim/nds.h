#pragma once
#include <cstdio>
#include <cstdint>
using u32=uint32_t;
#ifdef B2SE_TEST_HOST
extern unsigned fakeKey;
unsigned nextFakeKey();
inline void swiWaitForVBlank(){fakeKey=nextFakeKey();}
inline unsigned keysDown(){auto k=fakeKey;fakeKey=0;return k;}
inline uint64_t& hostTicks(){static uint64_t n=0;return n;}
inline uint64_t tickGetCount(){return ++hostTicks();}
constexpr uint32_t TICK_FREQ=1000;
constexpr unsigned KEY_SELECT=4;
#else
inline void swiWaitForVBlank(){}
inline unsigned keysDown(){return 0;}
#endif
inline void scanKeys(){}
inline unsigned keysDownRepeat(){return 0;}
inline void keysSetRepeat(int,int){}
inline bool pmMainLoop(){return true;}
inline bool gbacartOpen(){return true;}
inline unsigned cartCloseCalls=0;
inline void gbacartClose(){++cartCloseCalls;}
enum {KEY_A=1,KEY_B=2,KEY_START=8,KEY_UP=16,KEY_DOWN=32,KEY_LEFT=64,KEY_RIGHT=128,KEY_L=256,KEY_R=512,KEY_X=1024,KEY_Y=2048};
#ifndef B2SE_TEST_HOST
#define iprintf printf
#endif
#ifdef B2SE_TEST_HOST
constexpr int SoundFormat_8Bit=1;
inline void DC_FlushRange(const void*,unsigned){}
int soundPlaySample(const void*,int,unsigned,unsigned,unsigned,unsigned,bool,unsigned);
#endif
