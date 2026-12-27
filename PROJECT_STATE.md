# Burn2Slot Enhanced — checkpoint-024 · 2026-12-28
Active source v0.3.19 candidate on branch b2s/write-controls-019, code [ed34397d4877a7fe10e6c5abdcbd22cdfd3e4dec](https://github.com/VomBut/Burn2Slot-Enhanced/commit/ed34397d4877a7fe10e6c5abdcbd22cdfd3e4dec). Parent master e4c936cc45a41a2ba89f857d43c1c2ce4916f7b7, v0.3.18 host-tests-r3. Keep candidate separate until SDK build and checks. No changes to automation, licensing, vendor, generated databases or hardware authorization.
- [Current source ZIP](https://chatgpt.com/library?file_id=libfile_fde3_f-0ef261307c3481918551c26992b846a9_c6ca065296f08191a50f722514dafeec&account_id=personal) Burn2Slot_Enhanced_v0.3.19_candidate_source.zip · 477702 B · SHA256 `458ce04cdf968a3065637de71a9770f9d42ff1c0b5b473fe03f89cc577085990`. 203/203 Git source blobs verified, 16 modified, 2 added. Base ZIP SHA256 512e28ea723aa786c452e1d59c2d335f12c59f7a0c5f11282aa5dafce2b1a4c2.
- User reports only the most recent B file is bad. Cause unconfirmed. B319 reports get a separately written and verified R319 twin, followed by a B recheck. They share a volume, so durability after removal/power loss remains unverified. Y uses only S319 + T319. B/R is not a replacement for a suite. Keep v318 data separate.
- B stops manual/quick/suite writing at safe checkpoints without rollback. Hold through a long operation. Once cancelled, invalidate programming eligibility and do not launch the game. PCM 2 rising pulses = ready, 3 low = error (including report error), 1 short = cancel. See docs/V0319.md.
- Fresh HOST PASS targeted core, SD, sessions and sh tests/run.sh 31.704 s. 198137 core assertions, 42 picker, 128 suite dispatch, synthetic 8 MiB, cancellation during word/buffer programming, NOR and SRAM passes, B/R simulated tail loss and collisions, PCM pulse checks on host shim. No real sound or card persistence claim.
- BLOCKED ARM (DEVKITPRO missing) and DS. **No v0.3.19 NDS**. Next BUILD-01: use a cloud SDK with devkitARM, libnds, libfat, Calico and ndstool, run sh tests/check_ui_syntax.sh, build gba_test and check headers/DLDI. Then one A/START/cold/Y session to compare B/R. Physical write/cancel testing requires separate consent on known test cart with backups. Last real hardware baseline v0.3.15.

## Previous immutable artifacts (ChatGPT Library /B2S)
- Original v0.3.18 source ZIP SHA-256: `cae29cfc3d01cac1e9888311941c64b1ce35d672da49c6ebc2eddc914af9da6e`, 467693 B. [Library source](https://chatgpt.com/library?file_id=libfile_fde3_f-0629654d9b948191b7e59063f5d594d0_c6ca065296f08191a50f722514dafeec&account_id=personal).
- v0.3.18 NDS SHA-256: `34b835cb6c717f70bfd8ef4afce5ed250dc9b6ed1f006748c82c839827f352de`, 416768 B. [Library NDS](https://chatgpt.com/library?file_id=libfile_fde3_f-0ac366406a0c81919b90fbed7808f302_c6ca065296f08191a50f722514dafeec&account_id=personal).
- v0.3.15 source ZIP SHA-256: `78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5`.
- v0.3.15 NDS SHA-256: `eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1`.

## Hardware evidence (v0.3.15)
User test B3150005.TXT SHA-256 `15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f`.
JEDEC 0001:227E:2221:2201; 16 MiB validated accessible NOR; 32 B buffer, 128x128 KiB; SRAM/FRAM 32 KiB two passes PASS. 193 verified erase cycles, buffered ROM programming with no fallback, 8 MiB readback byte-for-byte and CRC32 A0BB36AB, no mismatches, complete TXT. Total 212008 ms pre-report; v0.3.14 244850 ms. User reports in-game SAVE works. Do not generalize to unknown carts, long retention, or full-cell NOR test.

## Candidate v0.3.18
v0.3.16 unified comparison/suite screens. v0.3.17 fresh isolated read-only evidence / reboot recheck. v0.3.18 ROM analysis on one screen, invalid SD input cannot show misleading success. Host checks claimed 198119 core assertions and auxiliary tests; ARM NDS/DLDI structural checks PASS in previous cloud environment. No new DS validation of v0.3.16–0.3.18. Do not re-report historical PASS as new.

