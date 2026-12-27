# AGENTS.md — Burn2Slot Enhanced (B2S)

This is B2S, NOT the GBA classifier or AI Game Localization Studio. Source of truth is PROJECT_STATE.md plus SHA-256-verified latest source ZIP. Preserve `master`'s upstream fork history. Do not reset to old builds or modify unrelated repositories.

## Parallel development
After reading the current state, use [WORK_PLAN.md](WORK_PLAN.md) for task IDs, ownership, tests and handoff. Use one branch per task and one integrator for shared files. The latest checkpoint and active assignments determine the next free task. A planned task does not authorize physical writes, CI changes or paid services.

## Work loop
1. Read this AGENTS.md and PROJECT_STATE.md; verify version, SHA-256 and source origin. If artifacts missing: BLOCKED, specify one exact missing item.
2. One measurable safe improvement per cycle. Diff ZIPs by per-file SHA-256; inspect only changed relevant modules. Query specific FlashGBX/game_db records by ID/CRC; do not load whole DBs or repetitive test logs into context.
3. Do not edit vendor, generated DBs, adjacent modules or historical upstream sources unless strictly necessary. Preserve FAT/DLDI, legible Russian UI, GB Macro lower-screen support, and compatibility.
4. Unknown NOR geometry, command profile, SAVE protocol/size, ROM fit or insufficient confidence => NO WRITE. Never bypass existing gates, erase unknown carts, or treat guessed SAVE as supported. Destructive cartridge tests require separate consent on a known test cartridge with backup.
5. Targeted host tests first, then full regression and ARM build; verify NDS format and DLDI. Real DS, microSD, independent ROM readback, cold boot and SAVE persistence are separate user-run tests. Synthetic PASS is not hardware PASS.
6. Prefer batching real-hardware checks into one user session with one dashboard and report, to minimize microSD card swaps.
7. Save compact checkpoint in PROJECT_STATE.md, immutable source ZIP/NDS and hashes in persistent cloud storage. Never amend scheduled automations without user's permission. No paid APIs/additional credits or dependency on a running local PC.

## Reporting
Briefly: version, NDS, fresh test results, outstanding hardware checks, one next step. If SDK or console missing mark BLOCKED with one exact request. Keep licensing: Burn2Slot MIT (vrodin), Enhanced GPL-3.0-or-later and required third-party notices.
