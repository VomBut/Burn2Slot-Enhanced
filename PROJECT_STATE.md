# Burn2Slot Enhanced — checkpoint-028 · 2026-12-28
Active [b2s/SAFE-01](https://github.com/VomBut/Burn2Slot-Enhanced/tree/b2s/SAFE-01) based on v0.3.21 36854e23c3fffd768a9f904bff767b008e6e78b0. Experimental v0.3.22. Verify branch and ZIP before editing.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.22.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-625d57163abc8191ba2cf7943e2cdd69_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 d85aba3f124b413e242642f228849e77f3269358857e9f3e8d5d5e234ee1029b
- [Burn2Slot_Enhanced_v0.3.22_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-620dc89f2b9c819182dc0a50763c53ee_c6ca065296f08191a50f722514dafeec&account_id=personal) · 487981 B · SHA256 389fb526e19d3b33e3cef70e32ee78d5188c40257546f352891f15f6c12e4547. 208 files, 12 changed and 2 new vs v0.3.21 (03627e7d0d557b4c0f853e05f36cac3333478739fed62bb4b6e74529e628cacd). No vendor, DB, automation or whitelist changes.

## SAFE-01 complete
021 canProgram accepted synthetic SRAM size 0. No evidence of a physical write from that state. Shared knownSaveSize now gates compatibility and quick eligibility. None requires 0, SRAM powers of two from 256 B to 64 KiB per probe, EEPROM and Flash require their specified sizes. Manual capacity uncertainty blocks programming. Quick retains independent active testing.
Host PASS sh tests/run_write_gates.sh (42 denials, FakeBus unchanged after diagnostics) then sh tests/run.sh with synthetic 8 MiB CRC A0BB36AB, 198137 core checks, 193 simulated erases. Two clean builds from ZIP matched NDS and GBA. ARM bounds, logo/header CRC, banner, DLDI, GBA header/save marker passed. Use docs/BUILD_REPRO.md with version 0.3.22 and hashes above. devkitARM r68, libnds 2.0.2.

## Next
UI-01 per WORK_PLAN.md. DS-01 BLOCKED until console available. One cartridge read-only session per README.md, fresh A, START, cold restart, Y same ROM, START, power off and compare last B322/R322. Keep S322 and ten T322. Last-file damage after power-off unresolved. No new physical FAT, ROM, sound, cancel or SAVE tests. No X or destructive tests without separate consent, known test cart and backups.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
 
