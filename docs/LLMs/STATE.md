# STATE: Ryzentosh-WIRELESS

Updated: 2026-12-01 (W2, issue #5) by the Project Lead (claude-opus-5-5/high). The research state is on PR #17.

## In progress: W2 (#5)
- Branch `feat/w2-io80211-abi`: ABI table, generated headers, layout check (20 classes, 4,891 slots, 0 mismatches), guard with host tests, skeleton kext that builds. Nothing loaded.
- Fable review of 7398506: CHANGES REQUESTED; its findings are fixed (isCommandProhibited is a 32-bit status, evidence names function/address/receiver, kernel UUID instead of kern.osversion, pure slots compared by name, symbol check, RZWUnverified closed). **Not re-reviewed yet.**
- Link, OpenCore path: **passes** offline (TestKextInject from OpenCorePkg ebea824 on a copy of the boot KC, copies deleted). All 441 externally bound slots of `RyzentoshWLANController` hold the linker's addresses; the four reserved ones point at IONetworkController's outputStart, setInputPacketPollingEnable, pollInputPackets, networkInterfaceNotification. Negative control (one bogus import) fails. The tool's exit code is 255 in both runs because unrelated quirk patches don't apply, so the kext line is the result. Nothing was booted.
- Link, kmutil path: **not proven.** `kmutil create` on the copies stops before linking ("No binaries or codeless kexts were provided", or an unrelated Apple dependency with a repository search); cause not established. The kext ships by OpenCore injection, so this only matters for an aux-KC install.
- Open: `kern.uuid` before our probe is inferred (ADR-0001 amendment, proposed until the first boot).
- Plan additions: `docs/LLMs/PLAN-W3-W6.md`. Next: re-review, then W3.

## Phase
Research → ADR (RB-W1, WIRELESS#3). No kext code yet.

## Done
- RB-W1 findings: `docs/LLMs/re/RB-W1-wireless-architecture.md` (Apple's AppleBCMWLANCoreMac model from the 25G241 KDK, candidate comparison, root causes of the gaps, license facts).
- ADR-0001 **accepted** (PR #4, squash d386004; issue #3 closed): `docs/LLMs/decisions/ADR-0001-ryzentoshwireless-architecture.md` (option C: own driver from ISC/BSD primaries; MtkWireless 1.1.3 = reference baseline, study-only; one binary; components; license plan; test plan; issues W2-W11).
- MtkWireless cloned study-only into the control plane's `repositories/MtkWireless` (commit 424f976, marker `.RYZENTOSH-STUDY-ONLY`).

## Key findings
- AirDrop "discovery, no transfer": AP on DFS ch 52 + MtkWireless never uses DFS for AWDL + `amtk_awdl_offchan=0` → AWDL has no channel. Owner test T1 (AP on ch 36-48, no reboot) confirms.
- bluetoothd on this boot: `Unknown chipset 0` fault + relaunch at 21:42 during a Bluetooth Settings session; 245 failed Apple scan-filter VSCs and 11 advertising failures in 50 min. iPhone BT not root-caused (owner test T2: HCI trace).
- Continuity Camera wired: not WIRELESS (VideoToolbox reports HEVC HW decode true, H.264 false) → GPU.
- AirportMtkWlan's GPL-3.0 grant covers GPLv2-inherited code; copy only per-file-traced files. mt76 mt7921/mt792x and btmtk.c are ISC (v6.18). BrcmPatchRAM (BlueToolFixup) is GPL-2.0 per GitHub → study-only until audited.

- Bluetooth: bluetoothd drives the controller from user space (USB user clients), so a kext can't sit in the HCI path; Apple-VSC emulation would need more bluetoothd patches or a proxy device (outside the owner's exception → W8 ends in an owner decision).
- owl (seemoo-lab): the Orchestrator lifted it on 2026-11-27. Its 34 GPL-3.0-or-later project files can be copied per file (marker `.RYZENTOSH-COPY-PER-FILE`); the vendored files keep their own terms.

## In flight
- Docs alignment with the owner's layout decisions (one repo = one kext; AIR merged; GPU/CPU/PLATFORM/ACPI split): README, CLAUDE.md, BRIEF, the repo description.
- Issues filed: W2 #5, W3 #6, W4 #7, W5 #8, W6 #9, W7 #10, W8 #11, W9 #12, W10 #13, W11 #14.

## Next step
W2 (#5, ABI headers + guard) starts only when the Orchestrator launches it. Owner tests T1–T3 are optional; the Orchestrator offers them and relays results.

## Blockers
None. ADR-0001 was accepted on 2026-11-27 (option C confirmed by the owner via the Orchestrator).
