# Experimental build artifacts

The QA-20 picker fix is in the source tree. The QA-19 NDS below predates that fix. Keep the existing read-only DS-01 test protocol for this packet.

## v0.3.53 QA-19 — published DS-01 packet (HOST_ARM_PASS_DS_BLOCKED)
Source correspondence: [QA-19 PR #12](https://github.com/VomBut/Burn2Slot-Enhanced/pull/12), exact source commit `ca547d1fcaff2a61f97d1fa5599361c90941d49f`. All 236 source files were verified against the source ZIP. Coordination files and release assets are additional to the source.

| File | Bytes | SHA-256 |
| --- | ---: | --- |
| [Burn2Slot_Enhanced_v0.3.53.nds](Burn2Slot_Enhanced_v0.3.53.nds) | 445440 | `846173e6bd34f5847d7f18b5dfdb543e53a95a496aef04208a95e0f7c9ba36bb` |
| [Burn2Slot_Enhanced_v0.3.53_QA19_candidate_source.zip](Burn2Slot_Enhanced_v0.3.53_QA19_candidate_source.zip) | 645152 | `ed05609f8c83b99fc6d04d8ba3bb4c643449d126f3164e6bfef29495b7f0b5ca` |
| [B2S_DS_Test_353_QA19.zip](B2S_DS_Test_353_QA19.zip) | 277401 | `c101c5aef8f968e90c7e9c36988cd04e20cb1ad91a603ecee01f172b7186bd54` |
| [B2S_Release_Evidence_353_QA19_public.zip](B2S_Release_Evidence_353_QA19_public.zip) | 25094 | `2841402dc59e199f35dc07ba265d623c7cb60fa2c9cb02e64764c5f4a13c87dd` |

Fresh INT-02: 19/19 host/ARM/static/reproducibility stages passed. QA-19 changes only the PC analyzer and its tests; NDS/GBA binary hashes match BUILD-03. Public evidence copy redacts only the local build workspace path and regenerates its archive SHA256SUMS; original evidence is retained privately. Real DS/microSD, ROM readback, cold boot and in-game SAVE remain BLOCKED. Not a stable hardware-verified release. Cross-environment NDS reproducibility remains under [BUILD-04 #16](https://github.com/VomBut/Burn2Slot-Enhanced/issues/16): a distinct CI-01 build hash was reported; this packet uses the exact verified BUILD-03/QA-19 NDS, not the unmerged CI-01 or QA-20 build. See [PROJECT_STATE](../PROJECT_STATE.md), [DS-01 #8](https://github.com/VomBut/Burn2Slot-Enhanced/issues/8), and [team instructions](../CHATGPT_PROJECT_INSTRUCTIONS_RU.md).

## v0.3.52 — prior built NDS
- [Burn2Slot_Enhanced_v0.3.52.nds](Burn2Slot_Enhanced_v0.3.52.nds) — 444416 bytes, SHA-256 `123f1b5ff1f25e0e5eb6f0bbc1594a1d2965a13694a07abeb46018ad7a8ef75f`.
- [Burn2Slot_Enhanced_v0.3.52_source.zip](Burn2Slot_Enhanced_v0.3.52_source.zip) — complete corresponding source with build instructions, 630571 bytes, SHA-256 `199059f6ea491a2f17512c8c877fac4e0ad8a8758a4f2296124c1b662f663ce5`.

v352 release record: 19/19 host/ARM/static verification stages passed; independent builds matched. Real DS/microSD/cold boot/in-game SAVE validation is still BLOCKED. This is experimental; unknown cartridges must never be written to.



Prior v0.3.18 binary is preserved for history. All original third-party licenses and notices are retained. Enhanced distribution is GPL-3.0-or-later.
