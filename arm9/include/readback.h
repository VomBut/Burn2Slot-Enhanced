// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diagnostics.h"
namespace b2se {
// No commands, writes, SAVE access, or changes to program eligibility.
ReadbackResult compareRom(Bus& bus,const Cart& cart,FILE* source,const RomInfo& rom,Progress cb=nullptr,WriteStop* stop=nullptr);
}
