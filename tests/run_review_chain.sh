#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include \
  arm9/source/diagnostics.cpp arm9/source/report.cpp tests/test_review_chain.cpp -o "$d/review"
"$d/review" "$d/"
