# v0.2.1 — UI and report hotfix
Real DS reports B2SE_0007 and 0008 confirm 32 KiB SRAM/FRAM (6 passes, zero errors)
and 16 MiB NOR address markers (2 passes, zero errors) with 16 MiB mirror.
They do not prove full NOR-cell health, successful game programming, or retention.
The older 0000 report is v0.1. File 0001 (864 bytes) equals the first 864 bytes of
the v0.2 NDS binary; cause unknown, likely filesystem/driver/stale file corruption.
Reports 0002/0003/0004/0006/0007/0008 are v0.2 and end with REPORT_END.

Changes:
- English default; Y changes UI language in main menu. Hand-drawn 7-row Cyrillic
  pixel capitals replacing downscaled Cyrillic (all lowercase Cyrillic renders
  as capitals deliberately). Latin font unchanged. Explicit DMA cache flush.
- SELECT toggles top background visibility; main menu also has Toggle screen mode
  (A). Bottom always on. SDK powerOn/Off functions ignore ARM7 backlight flags on
  ARM9 as proven by disassembly of the previous executable, so do not rely on
  physical backlight power. Top is black in single mode; physical backlight may
  remain on. Mode and language reset on app relaunch to avoid extra SD writes.
- Reports use fresh 8.3 name B21_0000.TXT etc. Exclusive file creation,
  fflush + fsync + close + full byte-for-byte readback. Failed files are removed
  when possible. Added ui_single/ui_switches/ui_russian.
- Existing NOR, SAVE and program algorithms unchanged.
- Build and host tests passed; v0.2.1 not yet physically tested.

Test first:
1. BACK UP microSD contents to PC (not GBA cartridge data). Verify SD filesystem
   on PC and if possible try known-good microSD; do not format until backed up.
2. Copy new NDS. Launch. English, bottom only. SELECT twice; top should show
   diagnostics then black. Try menu entry Toggle screen mode as alternative.
   Y changes English/Russian. No need to repeat any destructive tests for UI check.
3. Save report 3 times, check fresh B21_XXXX.TXT files on PC; each ends REPORT_END.
4. Only if SD is healthy, choose test cartridge, Identify JEDEC/CFI, run SRAM/FRAM
   (destructive), NOR address test (destructive), choose B2SE_SaveTest.gba and
   Program game in word mode. See v0.2 guide step 5 for retention check.
