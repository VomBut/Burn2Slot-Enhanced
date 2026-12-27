# Burn2Slot Enhanced — checkpoint-027 · 2026-12-28
Active [b2s/REV-01](https://github.com/VomBut/Burn2Slot-Enhanced/tree/b2s/REV-01) based on v0.3.20 7c248ce91a7d3e1aaaf87083996cefe9d42a133c. Experimental v0.3.21. Verify branch and ZIP before editing.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.21.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-c4371569fc4881919d5fca4fbf167709_c6ca065296f08191a50f722514dafeec&account_id=personal) · 421888 B · SHA256 41bf8be4cc4e17156da4012283a841d8d68df332ed6db6bd7afc509df21007ec
- [Burn2Slot_Enhanced_v0.3.21_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-f524a962585c81918794587472b4724f_c6ca065296f08191a50f722514dafeec&account_id=personal) · 485128 B · SHA256 03627e7d0d557b4c0f853e05f36cac3333478739fed62bb4b6e74529e628cacd. 206 files, 9 changed and 2 new vs v0.3.20 (ef583f1dc4fc461f04ffeae0e904a2fdd5db10aecc928e14997b3d6554bd622a). No vendor, DB, write-gate or automation changes.

## REV-01 complete
020 accepted a PASS with SESSION_SD_error=5 after CRC recomputation. Now require consistent SD and readback flags and publish prior ROM fields only after structure validation. Missing or foreign T data stops review even if the report itself is valid. No fallback. CRC does not authenticate data or identify physically identical files.
Host PASS sh tests/run_review_chain.sh then sh tests/run.sh with synthetic 8 MiB CRC A0BB36AB, 198137 core checks, 193 simulated erases. Two clean builds from ZIP matched NDS and GBA. ARM bounds, logo/header CRC, banner, DLDI, GBA header/save marker passed. Use docs/BUILD_REPRO.md with version 0.3.21 and hashes above. devkitARM r68, libnds 2.0.2.

## Next
SAFE-01 per WORK_PLAN.md. DS-01 BLOCKED until console available. One cartridge read-only session per README.md, fresh A, START, cold restart, Y same ROM, START, power off and compare last B321/R321. Keep S321 and ten T321. Last-file damage after power-off unresolved. No new physical FAT, ROM, sound, cancel or SAVE tests. No X or destructive tests without separate consent, known test cart and backups.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
 
