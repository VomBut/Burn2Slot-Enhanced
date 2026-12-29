# Burn2Slot Enhanced — PROJECT_STATE

Updated: 2026-12-30 · checkpoint-080 · GPL-3.0-or-later

## Current candidate

- v0.3.53 QA-19, experimental, HOST_ARM_PASS_DS_BLOCKED. Exact source commit [ca547d1](https://github.com/VomBut/Burn2Slot-Enhanced/commit/ca547d1fcaff2a61f97d1fa5599361c90941d49f) in [PR #12](https://github.com/VomBut/Burn2Slot-Enhanced/pull/12), 236/236 source files matched the verified ZIP. Source, NDS, read-only DS packet, public evidence and hashes: [releases](releases/README.md).
- Fresh INT-02 full release check: 19/19 PASS (host regression, ARM/GBA, artifact/static/SDK and independent build checks); QA-19 only modifies PC analyzer/tests; NDS/GBA identical to BUILD-03. Actual DS/microSD, ROM readback, cold boot and in-game SAVE remain BLOCKED. Latest historical physical write baseline v0.3.15 on one known cartridge; not transferable to this version.
- QA-19 corrects omitted/unreadable latest report tracking in collector manifests; PARTIAL/mismatching evidence cannot pass two-mode comparison. Does not establish physical loss cause. QA-17 first TXT failure remains visible; explicit Y after failure exports independently verified B/R without repeating cartridge commands. Existing write gates remain unchanged.

## Integration and parallel work

- Canonical [Issues queue #3](https://github.com/VomBut/Burn2Slot-Enhanced/issues/3); read latest comments and linked PRs before choosing tasks. Main integration [draft PR #2](https://github.com/VomBut/Burn2Slot-Enhanced/pull/2) has not been merged. Protected master still holds the older published baseline. Do not use it as the latest candidate source while integration is pending.
- [TEAM-01 PR #9](https://github.com/VomBut/Burn2Slot-Enhanced/pull/9): collaboration instructions in review. [SAVE-02 PR #10](https://github.com/VomBut/Burn2Slot-Enhanced/pull/10): contributor work in review, not integrated. [QA-19 PR #12](https://github.com/VomBut/Burn2Slot-Enhanced/pull/12): review. BUILD-03 and QA-18 reports in Issues #4 and #7.
- DOC-01 [PR #15](https://github.com/VomBut/Burn2Slot-Enhanced/pull/15), CI-01 [PR #14](https://github.com/VomBut/Burn2Slot-Enhanced/pull/14) and QA-20 [PR #18](https://github.com/VomBut/Burn2Slot-Enhanced/pull/18) are separate unmerged contributions; do not duplicate their issues. BUILD-04 [#16](https://github.com/VomBut/Burn2Slot-Enhanced/issues/16) is the next independent audit if still free: CI-01 produced a different NDS SHA on another build environment, so cross-environment reproducibility is unresolved. QA-20 is a separate code change; neither CI/QA-20 artifact replaces the DS-01 packet. [DS-01 #8](https://github.com/VomBut/Burn2Slot-Enhanced/issues/8) awaits real hardware; use QA-19 packet in releases. One SD session for normal/bypass read-only A/Y, photos and one archive. Stop at first warning. DS-02/destructive checks require separate consent for known backed-up cartridge.
- Team onboarding: [CHATGPT_PROJECT_INSTRUCTIONS_RU.md](CHATGPT_PROJECT_INSTRUCTIONS_RU.md). Read AGENTS.md, WORK_PLAN.md and CONTRIBUTING.md from the applicable branch or TEAM-01 PR while pending. Separate work branch/issue/PR; owner alone accepts integration. No direct push to master, history rewriting, paid services, or fabricated test results.

Prior checkpoints retained in Git history.
