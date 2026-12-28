# Burn2Slot Enhanced — checkpoint-033 · 2026-12-28
Experimental v0.3.24. Active b2s/PERF-02 based on 5b2cc8acf9d848d1eeeea72c5a4614d84043528b. Verify branch and ZIP before edits. Binary stored in Library.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.24.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-2e645f34b48c81919129454cb5e0eaec_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 b79dbf48402a21dd5b0e6b4b84739c16b4723420d2e8143441e444c8784e944a
- [Burn2Slot_Enhanced_v0.3.24_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-2615fe51a83c8191af870f011487c910_c6ca065296f08191a50f722514dafeec&account_id=personal) · 505101 B · SHA256 7b8aeeab6daf080f5683f998ae67326af6439804e6035a79bac681e345793194. 216 files, 15 changed vs 8ae8139664ff84facbfbe7ebb51ea0410c99ea26a83bfbc248b5d57ab3d65b42. No vendor, DB, whitelist, automation or license changes.
- [B2S_SD_Check_324.py](https://chatgpt.com/library?file_id=libfile_fde3_f-cc6f2813580881918c258b13df13eb43_c6ca065296f08191a50f722514dafeec&account_id=personal) · 324 only. Keep previous analyzer for 323. CLI tested, GUI unverified.

## PERF-02
Exact existing oneEraseEligible ID 0001:227E:2221:2201 with fresh 16 MiB proof and 128 verified second marker sectors only. Double full-sector comparison before using three blank 32 B chunks in sector zero. Changed markers or uncertain partial commands stop without extra erase. Manual and other profiles retain previous probe. Standard successful 8 MiB simulated session 193 to 192 erases, sector zero 3 to 2. No hardware speed claim. Extra reads may offset timing benefit.
Fresh HOST PASS core test before/after (old 023 failed new count, 024 passed 329263 checks), full sh tests/run.sh synthetic 8 MiB CRC A0BB36AB, sh tests/run_save_confidence.sh and sh tests/run_sd_check.sh. Two clean ZIP builds matched NDS and GBA. Header/logo CRC, ARM bounds, DLDI, banner, GBA marker/checksum verified. Build per docs/BUILD_REPRO.md with 0.3.24.

## Next
DS-01 BLOCKED until console available. Cartridge read-only session per README. Fresh successful A, START, cold restart, Y same ROM, note B filename/length/CRC, START, power off then one ZIP with B324/R324/S324 and T324 including empty files. This does not validate PERF-02. No physical writes or X without separate consent, known test cart and backups. Last-file damage after power-off unresolved. Next host work can compare fault behavior of both probes across command boundaries.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
