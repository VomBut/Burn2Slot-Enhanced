# Burn2Slot Enhanced · checkpoint-085 · 2026-12-30

[1.0 tracker #27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27) · First #29 (short ROM cost), parallel #28 (NOR progress), hardware #8 blocked. Planning only. Firmware and source package unchanged.

## v0.3.53 QA-23 (PC collector)

- Start new development from current master. QA-22 merged at `f4056f3a213d774eb66915ada5aa3d83fa462438`. [Issues](https://github.com/VomBut/Burn2Slot-Enhanced/issues) · [Contributing](CONTRIBUTING.md) · [Plan](WORK_PLAN.md).
- [QA-23 #23](https://github.com/VomBut/Burn2Slot-Enhanced/issues/23): bounded per-file snapshots plus initial/final report-name set and metadata checks. Observed new/deleted/replaced/modified report or boundary inspection failure produces PARTIAL; retain already captured bytes, add new names as not_captured while under manifest cap. No source writes. Unrelated files ignored. Best-effort observed boundaries only, not atomic capture.
- Source ZIP SHA-256 `edbe3e713f052b29d1f1592feb0234d24e6149b7b73d47d8f28532f6c7f5653d`; exactly two packaged files changed from QA-22. QA-23 twelve mutation/control categories and previous QA-19/21, REL-02/SD-12/13 checks PASS, fresh INT-02 19/19 PASS. NDS SHA-256 `bda8fb2f69ec741a2e23df6f3b02c2675b5af09894fec25eb52eeae68a0e2cb5`, exactly QA-22, GBA unchanged. Private candidate QA-23 packet has updated collector and same NDS, no recopy NDS required if already using QA-22. New archives retained privately pending separate publication approval.
- [QA-24 #25](https://github.com/VomBut/Burn2Slot-Enhanced/issues/25) P2 backlog: reproduced verify accepting appended trailing byte after size stat on synthetic TXT. Separate report.cpp/host storage tests. CI #14 separate, no automation changes.
- [Public DS-01 packet](releases/README.md) remains QA-19. DS/microSD, independent ROM readback, cold boot, in-game SAVE BLOCKED pending real console. [DS-01 #8](https://github.com/VomBut/Burn2Slot-Enhanced/issues/8): choose one packet and one read-only A/Y normal/bypass session. Stop at warning. No destructive checks without separate consent on known backed-up cart. Root cause of physical report loss unresolved.
- Integration: check current PR heads, announce verified scope to owner, compare final master SHA. Preserve GPL-3.0-or-later, third-party notices, DLDI and write gates.
