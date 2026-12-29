# Burn2Slot Enhanced · checkpoint-081 · 2026-12-30

## v0.3.53 QA-20 integration

[Integration PR #2](https://github.com/VomBut/Burn2Slot-Enhanced/pull/2) tracks acceptance into master. Check its live status before branching. After merge start from the current master SHA. [Queue](https://github.com/VomBut/Burn2Slot-Enhanced/issues) · [Contributing](CONTRIBUTING.md) · [Plan](WORK_PLAN.md) · [AI instructions](CHATGPT_PROJECT_INSTRUCTIONS_RU.md).

- Source snapshot [addd688](https://github.com/VomBut/Burn2Slot-Enhanced/commit/addd688f3c84afeaa80163cfc92cd4a6f1b58cb0) includes #12/#19 (QA-19), #10 and #15 (SAVE and TXT guides), and #18 (picker cancels on failed chdir). #9 provides team guidance. All 236 packaged source blobs matched. Remaining paths are repository documentation, templates and earlier artifacts.
- QA-17 retains initial TXT failure on Y retry. QA-19 accounts for missing reports in intake manifests. Neither proves what caused physical last-file loss.
- Fresh QA-20 integration run passed 72 failure and 42 existing picker cases, full INT-02 19/19 including host, ARM/GBA, artifact checks, SD-10 and two identical NDS builds. Experimental only. SHA-256 of the tested private source ZIP is 30cce7b92a75ac24424c5ae795c219545347464274fd5b6e7f0e4275287247f2. Test NDS SHA-256 is 0858532b11b75b9597a615d09815c7c3638b79dc2a773e10d6e3ce97ea82dca3.
- [Published DS-01 packet](releases/README.md) remains QA-19. Physical DS, microSD, independent readback, cold start and in-game SAVE are BLOCKED. Use #8 for one read-only normal/bypass A/Y session. Stop at first warning. Any destructive test requires separate consent on a known backed-up cart.
- BUILD-04 #16 reproduced CI-01 NDS from the QA-19 source by mapping the SDK macro path to /opt/devkitpro. Build recipes unchanged. CI #14 is separate and requires review.
- Before each integration inspect current PR heads, announce scope to owner, verify the combined tree and report the actual master SHA afterward. Owner controls acceptance. Preserve GPL-3.0-or-later, upstream notices and write gates.
