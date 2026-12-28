# Burn2Slot Enhanced — checkpoint-035 · 2026-12-28
Experimental v0.3.26. Active b2s/PERF-04 based on 3c8aaa4a875f5645481fd0a43d92f4fcb811dde5. Verify branch and ZIP before edits.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.26.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-e8ed7b85774c81919c1591e049c9614f_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 f5b31c120d021987dd4d6c0052e02c8e16b78a9736ba068dca7a6dad6e9fe4ce
- [Burn2Slot_Enhanced_v0.3.26_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-23d27de023588191b64cf3453b3adf70_c6ca065296f08191a50f722514dafeec&account_id=personal) · 507511 B · SHA256 146750bf0581b6973d90b19778cfa7b4abfd6e6ffbd23095480cd5755f9b8a31. 216 files, 15 changed vs 875dea97679b8b85469308df0150b6c59b669c478acd084894087861478d83e5. No vendor, DB, whitelist, automation or license changes.
- [B2S_SD_Check_326.py](https://chatgpt.com/library?file_id=libfile_fde3_f-a1db181add5c8191a5b8db88eb66ff41_c6ca065296f08191a50f722514dafeec&account_id=personal) · SHA256 bf582a346c81e89c612a384a9f84ecbe388710348e6476e2b1a66ec9a269ef80. 326 only. CLI tested, GUI unverified.

## PERF-04
Legacy buffer probe now checks the rest of the sector before word fallback on completed mismatch, like fresh-marker probe. FakeBus v325 legacy accepted collateral change and erased sector zero 4 times. v326 stops at 3. 30 new cases across both probes and three positions. Core 722671 assertions, NOR strategy, release regression incl 8 MiB readback and 42 denied cases, SAVE-01, SD-03 passed. Two identical clean ARM builds, CRC/banner/DLDI passed. No hardware claims.

## Next
DS-01 BLOCKED until console available. Read-only A + START, cold restart Y same ROM, record B and S names, lengths and CRC, START, power off then one ZIP B326/R326/S326 and ten T326 including empty files. Does not validate PERF-02/03/04. No physical writes or X without separate consent, known test cart and backups. Last-file damage unresolved. Next host task: test cancellation precisely between failed buffer command and fallback erase.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
