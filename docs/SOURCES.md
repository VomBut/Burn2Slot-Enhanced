# Sources / licensing

- Burn2Slot, vrodin, user-supplied Burn2Slot-master.zip: https://github.com/vrodin/Burn2Slot. Copyright 2025 vrodin, MIT license preserved in upstream/Burn2Slot-MIT.txt. Original unsafe app implementation retained as non-compiled reference files in upstream/. File browser has its original GPL-2.0-or-later notices, preserved in source.
- Fexean GBABF, user-supplied gbabf-master.zip: https://gitlab.com/Fexean/gbabf. Studied for protocol/feature comparison only. No license was included in supplied archive; no GBABF source code carried into this project.
- FlashGBX, user-supplied FlashGBX-master.zip: https://github.com/lesserkuma/FlashGBX. Project specifies GPL-3.0-or-later in pyproject.toml. Source cartridge configurations and CRC metadata used as input to tools/generate_db.py are included in vendor/FlashGBX-config/. LICENSE contains the GPL-3.0 text; upstream/FlashGBX-Third-Party-Notices.md preserves the notices supplied with the project. Generated profile_db.inc and game_db.inc are derived from these input files. No game ROM contents or FlashGBX Python implementation are included.
- New Enhanced source: GPL-3.0-or-later; combined fork distributed on these terms. The MIT notice and the original browser source notices remain intact. The diagnostic and experimental writing code is independently implemented using standard JEDEC/CFI command facts and the inherited Burn2Slot structure.

v0.2 additional study: Burn2Slot app.cpp (AMD/Intel detection, use of sector
erase); GBABF flashing.cpp (legacy Intel device codes, command timing and data
wiring; facts only); FlashGBX cartridge configurations and CartridgeTypes.py
(standard buffer commands, save JEDEC IDs and sizes). EEPROM bitstream protocol
reference: GBATEK, GBA Cart Backup EEPROM, https://problemkaputt.de/gbatek.htm .
The font tiles are derived from DejaVu Sans Mono; the license is preserved in
upstream/DejaVu-license.txt. The original GBA diagnostic ROM uses libgba;
its license is in upstream/sdk-notices/libgba_license.txt; source:
https://github.com/devkitPro/libgba . GBA build Makefile adapted from the SDK
template. No commercial game ROMs are included.
