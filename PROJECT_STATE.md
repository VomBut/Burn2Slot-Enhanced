# Burn2Slot Enhanced — checkpoint-030 · 2026-12-28
Active v0.3.23, PERF-01 host tests added. Firmware unchanged from checkpoint-029. Authoritative source archive below. Verify hashes before edits. Source branch b2s/PERF-01 is based on b2s/UI-01 head 24875622f5fe3dc9c73f24f34b0919a86c95110d (v0.3.22); includes saved UI-01 source and PERF-01 tests. NDS is in Library (previous GitHub binary upload rejected).

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.23.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-44aee007e3888191a8c3b2c0252c893a_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 a59a136d80dbc07d95d2995156e8f39ddac25fd336f7d558f4367e5b9cb9dfb9
- [Burn2Slot_Enhanced_v0.3.23_perf01_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-0acee15e6c4481918f53c9bc7296d651_c6ca065296f08191a50f722514dafeec&account_id=personal) · 491715 B · SHA256 79d1a20897a05f9808993f35e1663dbba9757fc312376161fa1ec3014c2c4bd3. 210 files. Only tests/run.sh, tests/run_nor_strategy.sh and tests/test_nor_strategy.cpp differ vs checkpoint-029 ZIP 41c6e68b07cd7676c6501bd222c83ac069e300edc750d09147ddb937d9f38e66. No production changes, no new version.

## PERF-01 complete
Host PASS 10 deterministic FakeBus cases over three sectors with odd ROM length: direct word, valid buffer, ignored/mismatching/partial probe, late ignored/mismatch/partial, damaged independent guard in both timeout and mismatch cases. Word 540701 ROM bus writes, 3 erases; buffer 177520 writes, 4 erases (includes probe). These are synthetic command counts, not real speed/retention. Successful cases compared all 393216 bytes including padded tail and independent ROM CRC. Ambiguous cases stopped without another erase or word retry. No SAVE changes during programming. Existing algorithm retained.
Fresh sh tests/run_nor_strategy.sh and sh tests/run.sh with synthetic 8 MiB CRC A0BB36AB PASS (198137 core checks, 193 simulated erases in session, 42 denial cases). Two clean ARM builds and GBA save test matched each other; NDS byte-identical to published 0.3.23. NDS header/logo CRC, ARM bounds, DLDI, banner and GBA checksum/save marker verified.

## Next
SAVE-01 host tests per WORK_PLAN.md. DS-01 BLOCKED until console available. One read-only session per README. Fresh successful A, START, cold restart, Y same ROM, START, power off then compare last B323/R323. Keep S323 and ten T323. Last-file damage after power-off unresolved. No new physical FAT, ROM, sound, cancellation or SAVE tests. No X or destructive tests without separate consent, known test cart and backups.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
