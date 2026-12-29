# Burn2Slot Enhanced — PROJECT_STATE

Updated: 2026-12-29 · checkpoint-077 · GPL-3.0-or-later

## Current status

- **Source candidate: v0.3.53 (QA-17 merged).** Exact cloud source ZIP SHA-256: `c93d9e4deb80218b6f3025253cd7447255484de9c2148521d74971fc5019c3ea`. The candidate source files in this branch correspond to this ZIP; repository coordination files and release assets are additional.
- **Latest built NDS: v0.3.52**, with corresponding exact source ZIP in [releases](releases/README.md). v0.3.53 is NOT a rebuilt NDS.
- v353 exact-source host validation: 6 mandatory host stages PASS (source and clean copies, runner tests, regression, SD, SAVE, source immutability). QA-17: 38/38 host scenarios, including final directory open/read/close faults and protected previous S report.
- ARM/GBA builds, static NDS checks and SDK audit for v353: **BLOCKED**, pinned SDK was removed during cloud environment cleanup. No physical DS claim.
- Latest historical physical write baseline: v0.3.15, on one known backed-up test cartridge. Later hardware diagnostic observations do not validate v353.

## QA-17

After an automatic TXT failure, Y exports a separate B/R copy without repeating cartridge commands, picker, NOR/SAVE, ROM write/readback or SD series. The first result remains FAIL in the report and UI; the new receipt is verified independently. B returns, START exits. A second failure can be retried unless previous S integrity has failed. A successful copy blocks a redundant repeat. Existing diagnostic and write gates are unchanged.

## Coordination

[Task queue](https://github.com/VomBut/Burn2Slot-Enhanced/issues) · [Start here](CONTRIBUTING.md) · [Roadmap](WORK_PLAN.md). Candidate baseline [PR #2](https://github.com/VomBut/Burn2Slot-Enhanced/pull/2), commit `0c94c57258a8f9da7cf028d0481db0483b156a8b`. The old master snapshot predates this candidate. Default branch updates require an owner merge through a PR. No second reviewer required. Keep release checks separate from collaboration edits.

## Next

1. **BUILD-03:** restore pinned SDK (see [BUILD_REPRO](docs/BUILD_REPRO.md)), run the full INT-02 release check using clean copies, and publish v353 NDS only after fresh ARM/GBA/artifact/audit/reproducibility checks pass. No paid API/credits.
2. **DS-01:** in one operator session with the latest verified packet, read-only A/Y in normal SD cache mode and then bypass, photos and one archive. Stop on first warning. No destructive hardware check without separate consent for a known backed-up test cartridge.
3. **QA-18:** audit next issues only after BUILD-03. Preserve original repo history, write gates, vendor/DB and license; keep autonomous work on feature branches with PR review.

Prior checkpoints and plan are retained in Git history. See [AGENTS](AGENTS.md), [WORK_PLAN](WORK_PLAN.md), and [README](README.md).
