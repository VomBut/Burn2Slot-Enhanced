#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
# Capture a real formatReport/reviewSuite host run, without modifying the session test.
mkdir "$build/files"
sed '/auto reviewed=readFile(base+"\/"+lastReport);/a\
    for(const auto\& e:fs::directory_iterator(base)){auto n=e.path().filename().string();if(n==lastReport||n=="R"+lastReport.substr(1)||n==suiteName||(n.size()==12\&\&n.substr(0,7)=="T323001"))fs::copy_file(e.path(),fs::path(getenv("SAMPLES"))/n);}
' tests/test_session.cpp >"$build/fixture.cpp"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Itests -Itests/host_shim -Iarm9/include arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/readback.cpp arm9/source/report.cpp "$build/fixture.cpp" -o "$build/session"
SAMPLES="$build/files" "$build/session"
python3 -B tests/test_sd_check.py "$build/files"
