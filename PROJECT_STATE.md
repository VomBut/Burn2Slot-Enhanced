# Burn2Slot Enhanced — checkpoint-034 · 2026-12-28
Experimental v0.3.25. Active b2s/PERF-03 based on 5ebc5caf7a67f6117b4001190d59bccf9e48ea5a. Verify branch and ZIP before edits. Binary stored in Library.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.25.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-4d26813fd9b08191a38829686ff771da_c6ca065296f08191a50f722514dafeec&account_id=personal) · 422912 B · SHA256 c42e2470f6f4811136757135654af06a14285ad3d458e64b5ffaee5b6c3aebc4
- [Burn2Slot_Enhanced_v0.3.25_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-02695d933af08191a978150e80ad4776_c6ca065296f08191a50f722514dafeec&account_id=personal) · 506797 B · SHA256 875dea97679b8b85469308df0150b6c59b669c478acd084894087861478d83e5. 216 files, 16 changed vs 7b8aeeab6daf080f5683f998ae67326af6439804e6035a79bac681e345793194. No vendor, DB, whitelist, automation or license changes.
- [B2S_SD_Check_325.py](https://chatgpt.com/library?file_id=libfile_fde3_f-fc67271e4b388191b283b9504a67d1f1_c6ca065296f08191a50f722514dafeec&account_id=personal) · SHA256 fd384a02b551ee3c2bd90c31753dd7f45772a77ee2388bf72a43815c481b0cae. 325 only. Keep previous analyzer for 324. CLI tested, GUI unverified.

## PERF-03
Batch NOR blank, sector and final verification. ARM9 direct volatile halfword reads, no per-word calls confirmed by objdump. Guard checks, write gates and independent readback retained. Host core, NOR (10 scenarios paired), session (8 MiB, 20971520 reads across 320 spans, 192 simulated erases), release regression, SAVE-01 and SD-03 passed. Two clean ARM builds identical NDS/GBA, header, banner, DLDI checks passed. Tighter read spacing and real elapsed time unverified.

## Next
DS-01 BLOCKED until console available. Read-only A + START, cold restart Y same ROM, note B name, length and CRC, START, power off then one ZIP B325/R325/S325 and ten T325 including empty files. Does not validate PERF-02/03. No physical writes or X without separate consent, known test cart and backups. Last-file damage unresolved. Next host work can compare fault behavior of both probes across command boundaries.

## Real hardware baseline
Last DS v0.3.15 NDS SHA256 eb4a22bcc5bef6f87fd5a137f1e6e31c0534eee62b78db9bf5c4a1f73ec953c1
https://chatgpt.com/library?file_id=libfile_fde3_f-5b0361fda8ec8191a393d9e94b37ee93_c6ca065296f08191a50f722514dafeec&account_id=personal
v315 source SHA256 78dc6e4d6d03bbd553d98d165fdf0ebd9cb1cef9b8003ffad5cf656de60ebde5
https://chatgpt.com/library?file_id=libfile_fde3_f-674acc1e0a948191b96bc0680d6496b6_c6ca065296f08191a50f722514dafeec&account_id=personal
B3150005.TXT SHA256 15e65b6a6a5483fe6538de82b05ec7a2a3e1004d7958cba665691872cc0c2d9f
https://chatgpt.com/library?file_id=libfile_fde3_f-356ec1d4f8ac8191ace662935df82e96_c6ca065296f08191a50f722514dafeec&account_id=personal
JEDEC 0001:227E:2221:2201 S29GL256 profile, 16 MiB validated, 128x128 KiB, buffer 32 B. v315 NOR 2 passes, SRAM/FRAM 32 KiB PASS, 193 verified erases vs 257 v314, 8 MiB byte-for-byte and CRC A0BB36AB, pre-TXT 212008 ms vs 244850 ms. User confirmed in-game save; exact v315 cold sequence not specified. No full-cell or long retention validation. Do not generalize.
