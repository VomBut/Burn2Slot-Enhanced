# Burn2Slot Enhanced — checkpoint-036 · 2026-12-28
Experimental v0.3.27. Active b2s/PERF-05 based on 30093f282d8148451047e0f4014fad6860fa57b4. Verify branch and ZIP before edits.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.27.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-1285abaa899c8191a90b1cb7353ad52c_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 ff285d61aa5253882bbef2f743e43d715d763e945a6fffa44300d5e046ceaf6b
- [Burn2Slot_Enhanced_v0.3.27_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-f12893d23ac881918f270abb77dfd0c9_c6ca065296f08191a50f722514dafeec&account_id=personal) · 508259 B · SHA256 cc23699cab584850d129c82bb1a8bf98481c953c192d2478d155477fca38df0d. 216 files, 15 changed vs 146750bf0581b6973d90b19778cfa7b4abfd6e6ffbd23095480cd5755f9b8a31. No vendor, DB, whitelist, automation or license changes.
- [B2S_SD_Check_327.py](https://chatgpt.com/library?file_id=libfile_fde3_f-0444789c29b4819189397a29d44a41d7_c6ca065296f08191a50f722514dafeec&account_id=personal) · SHA256 d30910710c29226e41f5dc0f154fdbead928297afbb77ad86977aa61f17eb3ce. 327 only. CLI tested, GUI unverified.

## PERF-05
Sample B before each buffer probe, after validated probe and around WORD FALLBACK. Existing retry erase gate retained. Errors take priority. No rollback. 32 new FakeBus cases on both paths, including no repeat erase at fallback. Core 722925 assertions, NOR strategy, full regression including 8 MiB and 42 denied cases, SAVE-01, SD-03 passed. Two clean identical ARM builds, CRC/banner/DLDI verified. Physical button latency untested.

## Next
DS-01 BLOCKED until console available. Read-only A + START, cold restart Y same ROM, record S and B names, lengths and CRC, START, power off then one ZIP B327/R327/S327 and ten T327 including empty files. Does not validate write or cancellation. No physical writes or X without separate consent, known test cart and backups. Last-file damage unresolved. Next host task: exercise B at fallback via full UI session, verify persisted report, sound and clean next operation.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
