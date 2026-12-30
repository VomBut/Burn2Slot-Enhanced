# AGENTS.md — Burn2Slot Enhanced (B2S)

This is B2S, NOT the GBA classifier or AI Game Localization Studio. Source of truth is PROJECT_STATE.md plus SHA-256-verified latest source ZIP. Preserve `master`'s upstream fork history. Do not reset to old builds or modify unrelated repositories.

## Parallel development
Read [CONTRIBUTING.md](CONTRIBUTING.md) and the full [1.0 roadmap](WORK_PLAN.md), including the current stage, exit criteria and firmware naming. Check the live [Issues](https://github.com/VomBut/Burn2Slot-Enhanced/issues) and open PRs before every update. Claim one free issue with a comment (operator, branch, base SHA, paths). Recheck for collisions. Use current master and the verified source baseline in PROJECT_STATE.md unless an assigned issue explicitly identifies a different integration base. Never push to the shared candidate or default branch. Publish each update on the task branch, link its PR and report fresh checks and blockers on the issue. Only the integrator edits shared state. Only the owner decides merges. A planned task does not authorize physical writes, CI changes or paid services.

### Contributor queue
At every project update, the integrator checks [#27](https://github.com/VomBut/Burn2Slot-Enhanced/issues/27) and live Issues/PRs. Keep 10 unclaimed, independently actionable tasks beyond the main assignment. Whenever fewer than 10 remain, immediately refill to 10 from the roadmap where meaningful. If fewer are genuinely available, explain the dependencies in #27. Exclude claimed, blocked, review, open PR, hardware and approval-dependent work. Avoid duplicate coverage. Give each READY issue distinct paths, an acceptance test, a base SHA and integration phase. Remove READY on claim, maintain the tracker and respect stage order even if work starts early.

## Roadmap and versions
The roadmap fixes stage order M04 (0.4.x) → M05 (0.5.x) → M06 (0.6.x) → M07 (0.7.x) → M08 (0.8.x) → M09 (0.9.x RC) → M10 (1.0.0). Start at current stage/ID from PROJECT_STATE.md and tracker #27. An issue in a later stage may be researched or prepared independently on a task branch; keep integration order and record stage exit evidence. Do not repeat an already established result just to produce another candidate. If a safe improvement is not justified, document the conclusion and advance the next criterion. Critical safety, data-loss, false-success or startup regressions may interrupt the current stage; record why and return to it after the fix. Physical hardware criteria remain BLOCKED until verified, while independent development may continue. Only actual changed firmware receives the next version in its stage; docs/host/package-only changes keep the same NDS and hash, with a package revision when needed. Follow the artifact names and FAT 8.3 report-code migration checks in WORK_PLAN.md. The integrator records stage, version, SHA and one next task after each cycle. Do not change the roadmap silently.

## Work loop
1. Read this AGENTS.md and PROJECT_STATE.md; verify version, SHA-256 and source origin. If artifacts missing: BLOCKED, specify one exact missing item.
2. One measurable safe improvement per cycle. Diff ZIPs by per-file SHA-256; inspect only changed relevant modules. Query specific FlashGBX/game_db records by ID/CRC; do not load whole DBs or repetitive test logs into context.
3. Do not edit vendor, generated DBs, adjacent modules or historical upstream sources unless strictly necessary. Preserve FAT/DLDI, legible Russian UI, GB Macro lower-screen support, and compatibility.
4. Unknown NOR geometry, command profile, SAVE protocol/size, ROM fit or insufficient confidence => NO WRITE. Never bypass existing gates, erase unknown carts, or treat guessed SAVE as supported. Destructive cartridge tests require separate consent on a known test cartridge with backup.
5. Targeted host tests first, then full regression and ARM build; verify NDS format and DLDI. Real DS, microSD, independent ROM readback, cold boot and SAVE persistence are separate user-run tests. Synthetic PASS is not hardware PASS.
6. Prefer batching real-hardware checks into one user session with one dashboard and report, to minimize microSD card swaps.
7. Integrator only: save compact checkpoint in PROJECT_STATE.md, immutable source ZIP/NDS and hashes in persistent cloud storage. Never amend scheduled automations without user's permission. No paid APIs/additional credits or dependency on a running local PC.

## Reporting
Briefly: version, NDS, fresh test results, outstanding hardware checks, one next step. If SDK or console missing mark BLOCKED with one exact request. Keep licensing: Burn2Slot MIT (vrodin), Enhanced GPL-3.0-or-later and required third-party notices.
