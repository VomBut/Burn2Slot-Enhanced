#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
ci="$(cd "$(dirname "$0")" && pwd)"
build="${RUNNER_TEMP:?}/ci-output/b2s"
out="$RUNNER_TEMP/nds-results"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$out"
exec > >(tee "$out/check.log") 2>&1
python3 -B "$ci/check.py" "$build" "${GITHUB_SHA:?}" --preflight "$out"
(
  cd "$work"
  curl -fsSL --retry 2 --max-time 45 https://github.com/JesseTG/melonds-ds/releases/download/v1.4.0/melondsds_libretro-linux-x86_64-Release.zip -o core.zip
  curl -fsSL --retry 2 --max-time 45 https://raw.githubusercontent.com/libretro/libretro-common/0dba3604873f41c37cd166dfb700a335743cc343/include/libretro.h -o libretro.h
  sha256sum -c - <<'SUMS'
ca6b0be914a9d3f822a885547879b279e3fa25326e41d0dc9b8a670fc79df0d0  core.zip
c514c89581056191046860cba32d5a2ec61d694c7d054f08041cf0720a3c55f9  libretro.h
SUMS
  unzip -p core.zip '*/cores/melondsds_libretro.so' > melondsds_libretro.so
  g++ -std=c++17 -I. -Wall -Wextra -Werror "$ci/menu.cpp" ./melondsds_libretro.so -o menu
  python3 -B "$ci/card.py" create "$work"
  timeout -k 5 60 ./menu "$build"/*.nds > "$out/emulator.log" 2>&1
)
python3 -B "$ci/check.py" "$build" "$GITHUB_SHA" "$work" "$out"
python3 -B "$ci/test_check.py" "$build" "$GITHUB_SHA" "$work"
python3 -B "$ci/card.py" verify "$work"
echo 'Emulated menu and FAT reads only. Hardware DLDI, physical SD, Slot-2 writing and SAVE persistence unverified.'
