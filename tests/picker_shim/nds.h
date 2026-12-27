// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
// The real libnds key queries are non-consuming within a scan.
using u32 = uint32_t;
enum : unsigned {
    KEY_A=1, KEY_B=2, KEY_SELECT=4, KEY_START=8, KEY_UP=16, KEY_DOWN=32,
    KEY_LEFT=64, KEY_RIGHT=128, KEY_L=256, KEY_R=512
};
void scanKeys();
unsigned keysDown();
unsigned keysDownRepeat();
unsigned keysHeld();
void swiWaitForVBlank();
bool pmMainLoop();
