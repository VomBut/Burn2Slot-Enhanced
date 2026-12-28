# Burn2Slot Enhanced — checkpoint-031 · 2026-12-28
Active experimental v0.3.23, branch b2s/SAVE-01 based on 3f4777df31270949629639f1b9706c3008216814. Firmware unchanged. Verify source ZIP and branch before editing.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.23.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-44aee007e3888191a8c3b2c0252c893a_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 a59a136d80dbc07d95d2995156e8f39ddac25fd336f7d558f4367e5b9cb9dfb9
- [Burn2Slot_Enhanced_v0.3.23_save01_standalone_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-4bce485586a8819189c5f93f558ce167_c6ca065296f08191a50f722514dafeec&account_id=personal) · 494221 B · SHA256 f532700f8aef24c69fce836f43153353e97869571e7e17c149a0e9ff5b370e3b. 212 files. Only tests/run_save_confidence.sh and tests/test_save_confidence.cpp differ vs PERF-01 ZIP 79d1a20897a05f9808993f35e1663dbba9757fc312376161fa1ec3014c2c4bd3.

Standalone archive supersedes the earlier save01_source.zip draft. tests/run.sh remains unchanged. Run SAVE-01 separately.

## SAVE-01 complete
Host PASS sh tests/run_save_confidence.sh then sh tests/run.sh with synthetic 8 MiB CRC A0BB36AB. 12 ROM samples with split markers, conflicting/absent markers, RTC veto, unknown EEPROM size, board protocol versus size, and 7 stale results. Explicit None uses synthetic metadata, no real DB row claimed. Zero post-calibration writes. 198137 core checks, 193 simulated erases in session, 42 SAFE-01 cases and 10 PERF-01 scenarios passed. Two clean ARM builds from ZIP matched each other and published NDS, GBA test builds identical. Header/logo CRC, ARM bounds, DLDI, banner and GBA marker/checksum passed. No production, database, vendor, license, write-gate or automation changes.

## Next
Suggested host-only follow-up: verify last B/R pair, S and ten T files together from one copied SD folder, flag missing/empty latest files without silently choosing an older pair. DS-01 BLOCKED until console available. Fresh successful A with matching ROM, START, cold restart, Y same ROM, START, power off then compare last B323/R323. Keep S323 and ten T323. Last-file damage after power-off unresolved. No new physical FAT, ROM, sound, cancellation or SAVE tests. No X or destructive tests without separate consent, known test cart and backups.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
