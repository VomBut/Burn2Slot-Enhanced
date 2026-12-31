#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build="$(mktemp -d)"
trap 'rm -rf "$build"' EXIT
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/report.cpp tests/test_save_confidence.cpp -o "$build/save_confidence"
"$build/save_confidence"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/report.cpp tests/test_save_classification.cpp -o "$build/save_classification"
"$build/save_classification"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Iarm9/include -Itests arm9/source/save_test.cpp arm9/source/eeprom.cpp tests/test_flash_banks.cpp -o "$build/flash_banks"
"$build/flash_banks"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Iarm9/include -Itests arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/readback.cpp arm9/source/report.cpp tests/test_sram_recheck.cpp -o "$build/sram_recheck"
"$build/sram_recheck"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Iarm9/include -Itests arm9/source/save_test.cpp arm9/source/eeprom.cpp tests/test_save_clear_gate.cpp -o "$build/save_clear_gate"
"$build/save_clear_gate"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/report.cpp tests/test_eeprom_transport.cpp -o "$build/eeprom_transport"
"$build/eeprom_transport"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Iarm9/include -Itests arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/readback.cpp arm9/source/report.cpp tests/test_none_transition.cpp -o "$build/none_transition"
"$build/none_transition"

g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include tests/test_save_detect.cpp -o "$build/save_detect"
"$build/save_detect"

g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iarm9/include arm9/source/diagnostics.cpp arm9/source/save_backup.cpp tests/test_save_backup.cpp -o "$build/save_backup"
"$build/save_backup"

g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Iarm9/include -Itests arm9/source/diagnostics.cpp tests/test_old_rom_identity.cpp -o "$build/old_rom_identity"
"$build/old_rom_identity"

g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-function -Iarm9/include -Itests arm9/source/diagnostics.cpp arm9/source/flasher.cpp arm9/source/save_test.cpp arm9/source/eeprom.cpp arm9/source/save_backup.cpp tests/test_old_save_source.cpp -o "$build/old_save_source"
"$build/old_save_source"
