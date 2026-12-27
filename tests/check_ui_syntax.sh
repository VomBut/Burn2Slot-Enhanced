#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
: "${DEVKITPRO:?Set DEVKITPRO to devkitPro SDK}"
: "${DEVKITARM:?Set DEVKITARM to devkitARM SDK}"
make clean
make -j4
