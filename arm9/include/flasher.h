// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diagnostics.h"
#include "quick_status.h"
namespace b2se {
// Per-pass completed sectors. Independent of the aggregate dashboard percentage.
enum class NorStep { EraseMark, MarkFirst, MarkSecond, EraseSecond, Mapping, Verify };
using NorProgress=void(*)(NorStep,uint32_t,uint32_t);
bool canProgram(const Cart& c,const RomInfo& r);
bool canTestNor(const Cart& c);
// Separate from NOR geometry: Quick may still need to obtain its SAVE result.
bool norWindowSafe(const Cart& c);
bool testNor(Bus& b,Cart& c,bool full,Progress cb,Metrics* metrics=nullptr,bool lean=false,WriteStop* stop=nullptr,NorProgress detail=nullptr);
// Auto-only fast address test: one full verified erase per logical sector,
// two disjoint complementary walking-marker sets and joint verification.
bool testNorAuto(Bus& b,Cart& c,Progress cb,Metrics* metrics=nullptr,WriteStop* stop=nullptr,NorProgress detail=nullptr);
bool canBuffer(const Cart& c);
bool quickProgramSram(Bus& b,Cart& c,FILE* fp,const RomInfo& r,Progress cb,QuickObserver observer=nullptr);
// Owns the first analysis, so it cannot trust an unverified cached RomInfo.
using QuickDetect=bool(*)();
bool quickProgramSramFromFile(Bus& b,Cart& c,FILE* fp,RomInfo& result,Progress cb,QuickObserver observer=nullptr,QuickDetect detect=nullptr,WriteStop* stop=nullptr,NorProgress detail=nullptr);
// buffered=true requests a proved buffer path, never an unchecked buffer command.
// A non-null adaptive trace also requests automatic selection; false/null is word-only.
bool programRom(Bus& b,const Cart& c,FILE* fp,const RomInfo& r,Progress cb,const char*& reason,bool buffered=false,QuickObserver observer=nullptr,WriteTrace* adaptive=nullptr,Metrics* metrics=nullptr,WriteStop* stop=nullptr);
}
