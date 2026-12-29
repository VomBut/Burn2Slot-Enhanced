# Burn2Slot Enhanced · checkpoint-082 · 2026-12-30

## v0.3.53 QA-21 (PC analyzer)

- QA-20 is integrated in master `3848c528fdcc82628d06be70cbf24020d2410447`. New development begins from current master. See [Issues](https://github.com/VomBut/Burn2Slot-Enhanced/issues), [Contributing](CONTRIBUTING.md), [Plan](WORK_PLAN.md).
- [QA-21 #20](https://github.com/VomBut/Burn2Slot-Enhanced/issues/20): direct report directories or manual ZIP entries that look like a report name but cannot be safely read (directory, link, special file, stat/open instability) no longer silently disappear. They remain unreadable attempts, and comparison fails closed. Existing manual ZIP/intake and valid receipt checks preserved. No cart write logic changed.
- Source ZIP SHA-256 `742b0fcabdd379c00793294161130b666de24c4df46b93fe61820a24f6702905`; exactly two packaged files changed from QA-20. Fresh INT-02 19/19 PASS (including host SD, ARM/GBA, independent builds and artifact checks). NDS SHA-256 `0858532b11b75b9597a615d09815c7c3638b79dc2a773e10d6e3ce97ea82dca3`, identical to QA-20, GBA unchanged. No new hardware result. Current public [DS-01 packet](releases/README.md) remains QA-19; new archives retained privately pending separate publication approval.
- [QA-22 #21](https://github.com/VomBut/Burn2Slot-Enhanced/issues/21) READY: reproduced partial directory listing accepted by picker when readdir reports EIO. Separate files from QA-21; claim before working. CI #14 remains separate. No automation changed.
- DS/microSD, cold boot, ROM readback and in-game SAVE remain BLOCKED. [DS-01 #8](https://github.com/VomBut/Burn2Slot-Enhanced/issues/8): single read-only A/Y normal and bypass session. Stop on first warning. No destructive check without separate consent on known backed-up cart.
- Every integration: check current PR heads, announce scope to owner, verify combined tree and report actual master SHA. Owner controls acceptance. Preserve GPL-3.0-or-later, vendor notices and write gates.
