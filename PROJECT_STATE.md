# Burn2Slot Enhanced — checkpoint-025 · 2026-12-28
v0.3.19 experimental NDS built. Active branch b2s/write-controls-019. BUILD-01 complete for this revision. Last physical baseline v0.3.15 on one cartridge. Do not infer hardware PASS from host results.

## Current artifacts
- [Burn2Slot_Enhanced_v0.3.19.nds](https://chatgpt.com/library?file_id=libfile_fde3_f-c7ff85f856d48191b4accaaae356001e_c6ca065296f08191a50f722514dafeec&account_id=personal) · 421888 bytes · SHA256 `46e14ef04355f5c62c24f77e2468f7dda16f870a27a550a026c78822352e2775`
- [Burn2Slot_Enhanced_v0.3.19_source.zip](https://chatgpt.com/library?file_id=libfile_fde3_f-934cf050e6a0819195ed5270bf7badb4_c6ca065296f08191a50f722514dafeec&account_id=personal) · 480926 bytes · SHA256 `dac535d07a86d6784cd28fcad92c1c664c350ad7c4afb712ae8a01b96e80463d`. 204 files. Only README.md and docs/BUILD_REPRO.md differ from candidate ZIP SHA256 458ce04cdf968a3065637de71a9770f9d42ff1c0b5b473fe03f89cc577085990. Firmware code ed34397d4877a7fe10e6c5abdcbd22cdfd3e4dec, prior branch head cd3ab77bde23d023229b40e536fa73d263d3250f.
- [Build recipe](docs/BUILD_REPRO.md) recovers two SHA-verified SDK layers from pinned devkitpro/devkitarm. No Docker daemon, CI changes or paid services required. Use the recipe rather than assuming SDK absence when a fresh runtime starts.

## Fresh checks
HOST PASS targeted sessions, full sh tests/run.sh 33.095 s, 198137 core assertions, 42 picker, 128 suite menu, SD/receipt and PCM tests. Additional synthetic 8 MiB CRC A0BB36AB session with 193 simulated erases passed.
ARM PASS devkitARM r68, libnds 2.0.2, Calico 1.2.0, libfat-nds 2.1.0, ndstool 2.3.1. Two clean builds plus third from packaged source yielded identical NDS. Header/logo CRC, ARM7/9 bounds, banner version and DLDI placeholder checked. GBA save-test binary verified. No real sound, FAT durability or physical writes verified.

## Next
[Plan](WORK_PLAN.md) · SD-02 can proceed on host. DS-01 BLOCKED until owner has DS. [One read-only cartridge session](docs/V0319.md) with matching ROM, A, START/exit, cold restart, Y, same ROM, START/exit. Preserve S319 and ten T319 on card. Check last B319/R319 pair after power off. User observed damage only to last B report. Two copies on the same card do not guarantee persistence. No X or physical write/cancel test without separate consent on known test cart and backups. No change to license, vendor or automation.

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

