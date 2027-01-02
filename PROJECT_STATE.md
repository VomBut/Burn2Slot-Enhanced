# Burn2Slot Enhanced · M06-05a · v0.6.9 candidate / 609

#88 partial on 64f978a7. QuickWrite only accepts an explicit fresh L+A on the file after release. The picker warns before selection. A stays blocked until verified backup exists. A path alone cannot start QuickWrite. QUICK_choice and QUICK_backup record the decision separately from results. No new hardware authorization. Shared SAVE evidence and revalidation in #88 still pending. No physical writes authorized.

Use [609 instructions](docs/DS_TEST_609_RU.txt), [receipts](docs/DS_RECEIPTS_609.txt) and matching tools. Keep 608 reports with 608 tools. See [#27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27). Hardware BLOCKED.

## Historical 608

#261 / #274 on 85cbac4f. Revalidate manual NOR evidence after the last callback before the first erase, including BUFFER PROBE. Match diagnostic patterns, JEDEC and CFI. No unique board identity, continuous monitoring, SAVE revalidation or permission to hot-swap. Quick unchanged. Next #88. No A backup mode yet. Manual Auto and FLASH SAVE blocked. Hardware BLOCKED.

Use [608 instructions](docs/DS_TEST_608_RU.txt), [receipts](docs/DS_RECEIPTS_608.txt) and matching tools. Keep 607 reports with 607 tools. See [#27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27).

## Historical 607

#271 on f10083dd. A must be released after entering the picker. Only a new press selects a file or folder. Direction repeat and fresh L+A for Auto remain in place. Plan r12 backup modes are not enabled. Manual SAVE Auto and FLASH remain blocked. #261 / #274 next. Hardware BLOCKED. No destructive test authorized.

Use [607 instructions](docs/DS_TEST_607_RU.txt), [receipts](docs/DS_RECEIPTS_607.txt) and matching tools. Keep 606 reports with 606 tools. See [#27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27) for CI.

## Historical 606

#242 / #88 on 42957a3f4ede54222bc91813fd2308e683d521a2. Manual Auto and FLASH SAVE tests are blocked before ID commands. The DS lacks a verified backup and independent protocol evidence. Explicit SRAM/FRAM and EEPROM tests remain destructive. Quick and automatic backup wiring unchanged. The low-level #241 reproducer still exposes the risk when invoked directly.

Use [606 instructions](docs/DS_TEST_606_RU.txt), matching PC tools and [receipts](docs/DS_RECEIPTS_606.txt). Keep 605 reports with 605 tools. Verify CI and hashes in [#27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27). Hardware BLOCKED. Manual diagnostics remain subject to #88.

Integration base 19166e2e includes #244 and #268/#270. Validate the merged candidate with the current ARM emulator checks, including the read-only FAT browser. These checks do not verify physical media. #261 (stale manual admission) and #271 (held A in file analysis) remain open. Do not use saved NOR evidence after a cartridge change.

## Plan r12 · #272 · no firmware change

QuickWrite on a selected ROM: A requests a verified backup of the old ROM and SAVE, L+A explicitly permits data loss. Both require fresh identification and the full hardware and file checks. No silent fallback. Current 606 does not implement backup on A. First address #271 and #261, integrate direct L+A in #88, then verified backup on A and both routes in #97. See WORK_PLAN.md and tests/test_write_intent_spec.py. No physical testing authorized.

## Historical baseline 605

# Burn2Slot Enhanced · M06-05a · v0.6.5 candidate / 605

#235 integrates Maxim’s #207 and #208 on 50b64d021d2d14d1934e540fbe94cb35e0103666. Stress generator requires a new path, including with Python -O. Reject embedded NUL in B2SCART.TXT before parsing. Both regressions run in tests/run.sh. Use only matching [605 instructions](docs/DS_TEST_605_RU.txt), PC tools and [receipts](docs/DS_RECEIPTS_605.txt). Keep prior artifacts separate. Verify current CI and exact hashes in [#27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27) before distribution.

#88 remains active. Check NOR test → programming before manual integration and #97. Automatic backup is not wired into the DS build. #193, #196 and #233 remain open report risks. DS / microSD / independent readback / cold boot / SAVE persistence BLOCKED. No physical writes authorized.

## Historical baseline 604

# Burn2Slot Enhanced · M06-05a · v0.6.4 candidate / 604

2027-01-01 · #199 audit / collaboration only. Read [audit](docs/AUDIT_604_QUEUE_RU.md), [roadmap r11](WORK_PLAN.md), [live #27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27). Source baseline before this documentation change is master 3648f76ea84feeea58215f756a8c3f5f87c1749f. Firmware and SaveTest unchanged. READY target 20, refill below 15; count unclaimed independent issues only, separate REVIEW. Current integration #88, next gate between NOR test and programming, then manual entry points and #97. #207/#208 proposed fixes in review; do not assume merged. DS, DLDI, actual board identity, readback, cold boot and SAVE persistence remain BLOCKED; no destructive action authorized.

## Previous narrow fix #160
P0 from Maxim (#88, #65). Previous manual canProgram accepted 32 MiB with Unknown SAVE and exact None. Check physical CFI even with reduced window before manual programming and both NOR test strategies. Require matching successful parallel SAVE evidence. Quick None stays blocked at physical 32 MiB. Do not infer board absence from a game's None. This does not establish insertion freshness or protect old data on its own. #98 / #141 are source-only pending #88. Follow #27 for CI, version hashes and active stage. DS, DLDI durability, readback, cold boot and SAVE persistence remain BLOCKED. No physical writes authorized.

## Previous checkpoint
# Burn2Slot Enhanced · checkpoint M06-05a-07 HOST · 2026-12-30

Firmware **v0.6.3**, package revision r5, report code 603, [roadmap](WORK_PLAN.md), [tracker #27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27).
M04/M05 software DONE; M06-01 #41/#53/#71 matrix integrated (13 ROM, 78 decisions, 64 refusals, 13 Quick gates). M06-02b #57: RED on 504 diagnostic returned PASS in bank 1; clear returned PASS despite 65536 non-FF bytes in bank 1 under simultaneous partial erase and skipped selection. GREEN: after final distinct patterns verify real bank-0 data before PASS. Clear 128 KiB uses a temporary byte witness after ordinary erase, proves the other window blank and reselects witness, erases witness with supported chip erase without another bank selection, verifies full selected window. Assumes normal NOR erase never programs zero and command mapping; not arbitrary fault protection. Additional one byte program and one chip erase in successful 128 KiB clear, 64 KiB unchanged; failure may leave witness, no rollback. Timing/endurance and real devices unverified. 12/12 HOST, ASan/UBSan PASS (leaks disabled), fresh INT-02 19/19 HOST/ARM, clean NDS reproducible and static DLDI.
M06-02a #60: RED on 600, cancelled final QUICK/RECHECK incorrectly retained tested/PASS (no NOR write); RECHECK hid exact cause, final FULL cancellation entered RECHECK. GREEN: acknowledge stop at each completed pass, mismatch remains primary in TXT, retain actual RECHECK reason and stage. 16/16 target including transient, stuck bit, 32→16 KiB, cancellation boundaries, zero NOR commands on 7 failed Quick paths and clean retry. No added memory write pass; no rollback. ASan/UBSan passed with leaks disabled, fresh INT-02 19/19. UI/sound error-vs-cancel precedence not changed.
M06-02c #72 / PR #77: RED 28/38 (10 unintended SAVE accesses, some false PASS), GREEN 38/38: reject untested/unsupported or inconsistent type/size/ID before touching SAVE, shared gate in manual EEPROM and clearSave. Valid SRAM 256/32768/65536, EEPROM 512/8192 and five recognized FLASH IDs pass in model; no added write pass, physical identity not established. ASan/UBSan PASS (leaks disabled). Fresh INT-02 19/19; two byte-identical NDS, 447488 B, static DLDI. No changes to vendor/DB.
M06-03a #58 / PR #79: RED 31/39, 8 mixed read transport faults overwrote earliest mismatch, GREEN 39/39. Preserve first address (min), reason remains transport failure; report exact firstBad, no extra EEPROM commands or new NOR/SAVE access. Both sizes, first/middle/last block, write request/ready/read request/response, unsupported size, controls. ASan/UBSan PASS (leaks disabled), INT-02 19/19; identical clean NDS 447488 B, static DLDI. No physical EEPROM claims.
M06-04a #62 / PR #86: 36/36 sequential checks (both Quick entries, one Cart per sequence). Exact None/0 clears stale SRAM certification, skips SAVE/EEPROM on present or absent chip. Unknown/conflict rejected before active commands including after old SRAM PASS; manual SRAM return requires new proof, cancellation/absent chip stop before NOR, deliberate successful retry tests memory again. Existing 32 MiB Quick None and manual EEPROM guards preserved. ASan/UBSan PASS (leaks disabled), fresh INT-02 19/19 with byte-identical prior NDS. Only test and HOST runner changed; production firmware unchanged.
M06-05 #82 / PR #87: python3 tests/test_save_route_spec.py passed 6 groups, 40 native pairs, nine separate mutations rejected. Standalone model only, outside the common runner. No write authorization, backup, patch or Batteryless runtime. Fresh INT-02 19/19, unchanged NDS. Integration #88 remains open.
M06-05a-02 #89 / PR #100: python3 tests/test_detect_sram.py, six groups, 11/11 injected mistakes rejected. 256 B–64 KiB synthetic active transcript, passive mirrors/identical independent halves, uniform/unstable samples; freshness, backup confirmation, complete test and coverage. Pure model over supplied evidence, outside shared runner. No actual family detector or SRAM/FRAM distinction, no write permission. Fresh INT-02 19/19, unchanged NDS.
M06-05a-07 #94 / PR #101: python3 tests/test_detect_absent.py, seven groups, 15/15 injected mistakes rejected. Independent current exact board revision with explicit absence required, constant reads/NOR ID do not prove absence; conflict and unstable bus Unknown. Exact ROM None/0 is independent of physical SAVE; old parallel/EEPROM/NOR Batteryless storage must be identified and protected before further review, even for None/0. Model inputs require verified current receipt for old data; no export, firmware detector or write authorization. Fresh INT-02 19/19, unchanged NDS. #84 colleague PR #102 REVIEW pending independent acceptance.
Source ZIP r5 SHA256 `69f61b110d1a8577d587d800818546285e2781db755e67665ec4a8ce4a8ac6c8` (258 files); NDS SHA256 `4a73564c6f81e59aa877cffc9b96187156da86500afd3a20e1939cf98a3ae6b4`; GBA unchanged SHA256 `11717e2c049d1b7a88c01bfd28001952c9cc6be770d717eeef657536b02f91e4`. Prior 602 and earlier tools separate. Real DS, microSD, independent ROM readback, cold boot and SAVE persistence BLOCKED. #8 read-only when ready; destructive tests only separate consent and backup.
M06-01–04 HOST/ARM DONE; M06-05 ACTIVE, 05a-01 audit done. 05a-02 #89 and 05a-07 #94 HOST DONE. Review #84/PR #102 next, #90–93/95 parallel. 17 READY #59,61,63–66,74,76,78,80,81,83,90–93,95, #54–56 later, #36 M09, #14 CI separate. GPL-3.0-or-later; no public binaries/CI/rights changes.

Roadmap r10, audit, SRAM/FRAM and absence models complete. #96 combines evidence, #98 implements backup after #84 and #96, #88 integrates both paths, #97 checks the result. Auto SAVE is destructive and restricted to known board families. EEPROM size remains manual. Before M07 complete M06-05–11 including protected backup/restore, supported SAVE adaptation and user-selected Batteryless. No automatic battery detection. HOST preparation #84, #81, #80, #83. See WORK_PLAN.md and #27. No new DS evidence.
