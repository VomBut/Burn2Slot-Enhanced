# Burn2Slot Enhanced — PROJECT_STATE
Updated: 2026-12-27
Project: B2S (independent from GBA localization/classifier)
Latest cloud candidate: v0.3.18; real Nintendo DS validation: BLOCKED until owner can test.
Last real-hardware validated build: v0.3.15, on the owner's single known test cartridge.

## Authoritative immutable artifacts (ChatGPT Library /B2S)
- v0.3.18 source ZIP SHA-256: `cae29cfc3d01cac1e9888311941c64b1ce35d672da49c6ebc2eddc914af9da6e`, 467693 B. [Library source](https://chatgpt.com/library?file_id=libfile_fde3_f-0629654d9b948191b7e59063f5d594d0_c6ca065296f08191a50f722514dafeec&account_id=personal).
- v0.3.18 NDS SHA-256: `34b835cb6c717f70bfd8ef4afce5ed250dc9b6ed1f006748c82c839827f352de`, 416768 B. [Library NDS](https://chatgpt.com/library?file_id=libfile_fde3_f-0ac366406a0c81919b90fbed7808f302_c6ca065296f08191a50f722514dafeec&account_id=personal).
- v0.3.15 source ZIP SHA-256: `78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5`.
- v0.3.15 NDS SHA-256: `eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1`.

## Hardware evidence (v0.3.15)
User test B3150005.TXT SHA-256 `15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f`.
JEDEC 0001:227E:2221:2201; 16 MiB validated accessible NOR; 32 B buffer, 128x128 KiB; SRAM/FRAM 32 KiB two passes PASS. 193 verified erase cycles, buffered ROM programming with no fallback, 8 MiB readback byte-for-byte and CRC32 A0BB36AB, no mismatches, complete TXT. Total 212008 ms pre-report; v0.3.14 244850 ms. User reports in-game SAVE works. Do not generalize to unknown carts, long retention, or full-cell NOR test.

## Candidate v0.3.18
v0.3.16 unified comparison/suite screens. v0.3.17 fresh isolated read-only evidence / reboot recheck. v0.3.18 ROM analysis on one screen, invalid SD input cannot show misleading success. Host checks claimed 198119 core assertions and auxiliary tests; ARM NDS/DLDI structural checks PASS in previous cloud environment. No new DS validation of v0.3.16–0.3.18. Do not re-report historical PASS as new.

## GitHub migration
Fork of vrodin/Burn2Slot, preserving GitHub fork relationship and upstream MIT attribution. Separate branch `enhanced-v0.3.18` created from `master`; upstream `master` untouched. GitHub source import must match exact ZIP contents and hashes before declaring complete. No direct ZIP/NDS import has yet been verified via GitHub API. This file is a migration state, not proof that Enhanced source is already in git.

## Next action
Import exactly v0.3.18 source tree from verified ZIP to the enhanced branch, without modifying original vendor / generated DB, verify each file SHA-256 and compile host/ARM in GitHub environment if available; only then submit PR for review. Do not touch live cartridge, automatic scheduled workflows, or paid APIs. No new physical tests while user is away.
