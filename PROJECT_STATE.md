# Burn2Slot Enhanced — PROJECT_STATE
Updated: 2026-12-28
Project: B2S (independent from GBA localization/classifier)
Latest cloud candidate: v0.3.18; real Nintendo DS validation: BLOCKED until owner can test.
Last real-hardware validated build: v0.3.15, on the owner's single known test cartridge.

## Coordination · checkpoint-022 (2026-12-28)
[WORK_PLAN.md](WORK_PLAN.md) defines 12 handoff-ready tasks. Start with SD-01 (report recovery), independent SD-02, REV-01, SAFE-01 and BUILD-01 can run alongside it. No assignments made by this document. Code baseline 36f687d8534dddc333893b2d5852c9eddfe7d7b9, use the r2 archive below. Documentation only. No new firmware or hardware results.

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

## Host-only checkpoint r1 (2026-12-27)
Master import PR #1 merged at e36bc9c77134102199368ae294db9a85b1f6fa14. Fresh master tree checked against original v0.3.18 ZIP: 199/199 source blobs plus exact NDS matched.
- Previous source snapshot (v0.3.18 host-tests-r1, 201 files, 476375 B, SHA-256 `1192e8d887eaf1a2be5b649fd80d816f23e922b9ad8affd7c1f5d79b77a8f15e`): [Library ZIP](https://chatgpt.com/library?file_id=libfile_fde3_f-2410fb5231d481918ca813e558ae113f_c6ca065296f08191a50f722514dafeec&account_id=personal).
- Only tests/run.sh changed and tests/test_picker.cpp + tests/picker_shim/nds.h added. No production source, vendor, license or generated database changes. Firmware remains v0.3.18; existing NDS hash unchanged. 
- New test links actual file_browse.cpp; 42 RU/EN scripted cases including filtering, navigation, paging, cancel, SELECT, shutdown, fresh L+A, reject repeat and simultaneous navigation. Temporary bypass mutation rejected. 
- Fresh full host tests/run.sh PASS in 27.117 s: core 198119, text/menu/picker, readback, SD, production sessions with generated 8 MiB fixture and 193 simulated erases, TXT faults. No claim of physical test.
- Existing v0.3.18 NDS: SHA-256 + Git blob hash, ARM7/ARM9 bounds, header/logo CRC16 and DLDI signature checked fresh. ARM rebuild BLOCKED: devkitARM/libnds SDK not installed. No new binary or version bump. Real DS/microSD/cold/save test BLOCKED until user is home; no new authorization for cartridge writes.
- Next: when SDK available, rebuild and compare NDS; continue host coverage for session dispatch and report error cases. No automatic workflows changed. GPL-3.0-or-later retained.

## Host-only checkpoint r2 (2026-12-28)
- Current authoritative source v0.3.18 host-tests-r2, 201 files, 477099 B, SHA256 `eaa0822eb77081fd73c947f7090091d86f18b9f85d199832ad03b4cc4a5327a5`: [Library ZIP](https://chatgpt.com/library?file_id=libfile_fde3_f-3b12c9578cb88191ab96afcfb97f603b_c6ca065296f08191a50f722514dafeec&account_id=personal). r1 master bf95b7a31b8be0f942354721060ae6f0696e596f.
- Changed only tests/test_session.cpp and tests/host_shim/nds.h. 128 combinations of A/B/X/Y, RU/EN, clock availability and bus fault assert picker routing, write consent, no writes on cancel, no state change. Selected-file suite read/write/review integration now enters actual suiteMenu; runMode checked. Bound simulated key loops; mutation removing B cancel rejected. Fresh full host regression PASS 28.359 s, including r1 picker cases and TXT fault checks. No production changes, no new NDS. ARM SDK and physical DS remain BLOCKED; no workflows changed.
- Next: test precise report/error handling and SD failure recovery. When SDK restored, rebuild v0.3.18; physical combined session after owner returns.
