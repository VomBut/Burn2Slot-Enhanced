#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Itests/host_shim -Iarm9/include arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/readback.cpp arm9/source/report.cpp tests/test_session.cpp -Wl,--wrap=open,--wrap=close,--wrap=read,--wrap=write,--wrap=fsync,--wrap=fopen,--wrap=fclose,--wrap=stat,--wrap=opendir,--wrap=closedir,--wrap=readdir,--wrap=chdir -o "$build/session"
"$build/session" "$@"
