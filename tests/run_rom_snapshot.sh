#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/report.cpp tests/test_rom_snapshot.cpp -o "$build/rom_snapshot"
"$build/rom_snapshot"
