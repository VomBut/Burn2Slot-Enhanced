# Burn2Slot Enhanced — checkpoint-026 · 2026-12-28
Active branch [b2s/SD-02](https://github.com/VomBut/Burn2Slot-Enhanced/tree/b2s/SD-02), based on v0.3.19 abea08543333d51d28b4795f5ef662bf6d62f11a. Experimental v0.3.20. Verify branch and ZIP before edits.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.20.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-9e63196fe0708191abd5ac7b4eab8ae4_c6ca065296f08191a50f722514dafeec&account_id=personal) · 421888 B · SHA256 83324080005b48c208d37e9bdbad7a46df5077b5003bff706a123bf99603509b
- [Burn2Slot_Enhanced_v0.3.20_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-806f5e20bfc08191b2470761c4308bb9_c6ca065296f08191a50f722514dafeec&account_id=personal) · 482375 B · SHA256 ef583f1dc4fc461f04ffeae0e904a2fdd5db10aecc928e14997b3d6554bd622a. 204 files, 9 changed vs v0.3.19 (dac535d07a86d6784cd28fcad92c1c664c350ad7c4afb712ae8a01b96e80463d). No vendor, DB, write-gate or automation changes.

## SD-02 complete
Stale R TMP reproduced orphan B on 019. Now check both recovery names before B. Exclusive creates remain. Late R collision preserves B and reports failure. New prefix B/R/S/T320. Targeted host and full sh tests/run.sh with synthetic 8 MiB CRC A0BB36AB passed, 198137 core checks, 193 simulated erases, late collisions, unchanged old bytes, retry limits and S9999. Two clean builds from ZIP matched NDS and GBA. ARM bounds, logo/header CRC, banner, DLDI, GBA header/save marker passed. Use docs/BUILD_REPRO.md with version 0.3.20 and hashes above. devkitARM r68, libnds 2.0.2.

## Next
REV-01 per WORK_PLAN.md. DS-01 BLOCKED until console available. One cartridge read-only session per README.md, new A, START, cold restart, Y same ROM, START, power off, compare last B320/R320. Keep S320 and ten T320. Last-file corruption after power-off remains unexplained. Host cannot validate FAT/DLDI persistence, real sound, cancel latency, ROM writes or in-game saves. No X or destructive tests without separate approval, known test cart and backups.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
 
