# STATE: Ryzentosh-WIRELESS

Updated: 2026-12-01 (path to "everything works", RB-W2 §15) by the Project Lead for WIRELESS#16 (claude-opus-5-5/high).

## In progress (WIRELESS#16, ownback/Ryzentosh#2)
- **Owner decision 2026-12-01: own driver (ADR-0001 C).** RB-W2 §16: cause of slow/decaying AirDrop on C′ (macOS stays in Low Power, sees no AWDL packets; ROC grant 139 ms; peer loss), no small patch reaches a real Mac, requirements R1–R8. Next: W2 (#5), own branch and PR.
- **RB-W2 §15: feature table and top 3 steps.** C′ is the best complete set today (only 1.1.3 leaves a DFS AP; `2a9f051` does not). AirPods calls: stay on chip class 0 (CVSD). iPhone is seen by the Mac but flagged Hidden. Rates of the two drivers are not comparable (RX vs TX). Waiting for the owner's C′ boot; nothing running here.
- RB-W2 written: `docs/LLMs/re/RB-W2-airportmtk-reevaluation.md`. Candidate B = AirportMtkWlan PR #44 head a6e9098 (no #42), built and hashed; kext set in the gitignored `temp/kextset/B`. Verdict sent to the Orchestrator. ADR-0002 (proposed, recommends option 3: keep ADR-0001, interim kexts) waits for the owner.
- Fable-5-2 review of #44 (RB-W2 §11): GO with conditions. bluetoothd read on the live system carries in-memory patches; compare pages with the CodeDirectory before citing bytes (RB-W2 §4). The two bluetoothd boot-args are needed under B and D for extended advertising (inferred).
- Open 1.1.3 defect (two events on one boot, 08:19 and 13:14:54, different pictures, cause unknown): connectivity stalls, association stays up, Wi-Fi off/on ends them, RB-W2 §10; add "speed after 30+ min" to every test (en1 Ierrs only recorded: ~4 % in the good state too).
- Nothing measured. Test plan: T1 (AP on ch 44, 1.1.3, no reboot), then B; C′ reviewed: GO with conditions, AP on ch 52, own boot (RB-W2 §12). D: NO-GO for now. **v2.3.7 replaces B (RB-W2 §13):** kext code = B plus PR #42; official zips byte-identical to our rebuild; B7 (full) and W7 (v2.3.7 Wi-Fi + today's BT) reviewed GO with conditions, no lasting harm found (not covered: silent memory corruption, so back up first). The panic in MtkWireless#11 was patcher 2.2.1, fixed since. **B7 booted 16:55 (RB-W2 §14):** Wi-Fi within limits; AirDrop on ch 36 works but very slowly (driver stays on the AP's primary, no off-channel), not on ch 52; a Phone call through AirPods restarts bluetoothd (BD_VSC_ENA_WBS timeout, 2 of 2). Lead: don't adopt; next C′ (T1 with the arg kept may say nothing on primary 36). W2–W11 on hold.


## Phase
Research. ADR-0001 accepted, ADR-0002 proposed. No kext code yet; W2–W11 on hold.

## Done
- RB-W1 findings: `docs/LLMs/re/RB-W1-wireless-architecture.md` (Apple's AppleBCMWLANCoreMac model from the 25G241 KDK, candidate comparison, root causes of the gaps, license facts).
- ADR-0001 **accepted** (PR #4, squash d386004; issue #3 closed): `docs/LLMs/decisions/ADR-0001-ryzentoshwireless-architecture.md` (option C: own driver from ISC/BSD primaries; MtkWireless 1.1.3 = reference baseline, study-only; one binary; components; license plan; test plan; issues W2-W11).
- MtkWireless cloned study-only into the control plane's `repositories/MtkWireless` (commit 424f976, marker `.RYZENTOSH-STUDY-ONLY`).

## Key findings
- AirDrop "discovery, no transfer": AP on DFS ch 52 + MtkWireless never uses DFS for AWDL + `amtk_awdl_offchan=0` → AWDL has no channel. Owner test T1 (AP on ch 36-48, no reboot) confirms.
- bluetoothd on this boot: `Unknown chipset 0` fault + relaunch at 21:42 during a Bluetooth Settings session; 245 failed Apple scan-filter VSCs and 11 advertising failures in 50 min. iPhone BT not root-caused (owner test T2: HCI trace).
- Continuity Camera wired: not WIRELESS (VideoToolbox reports HEVC HW decode true, H.264 false) → GPU.
- AirportMtkWlan's GPL-3.0 grant covers GPLv2-inherited code; copy only per-file-traced files. mt76 mt7921/mt792x and btmtk.c are ISC (v6.18). BrcmPatchRAM (BlueToolFixup) is GPL-2.0 per GitHub → study-only until audited.

- Bluetooth: bluetoothd drives the controller from user space (USB user clients); a kext can see HCI *commands* only by hooking IOUSBHostDevice::deviceRequest (RB-W2 §9 corrects "can't sit in the HCI path"); Apple-VSC emulation would need more bluetoothd patches or a proxy device (outside the owner's exception → W8 ends in an owner decision).
- owl (seemoo-lab): the Orchestrator lifted it on 2026-11-27. Its 34 GPL-3.0-or-later project files can be copied per file (marker `.RYZENTOSH-COPY-PER-FILE`); the vendored files keep their own terms.

## Issues
- Filed: W2 #5, W3 #6, W4 #7, W5 #8, W6 #9, W7 #10, W8 #11, W9 #12, W10 #13, W11 #14.

## Next step
W2 (#5, ABI headers + guard) starts only when the Orchestrator launches it. Owner tests T1–T3 are optional; the Orchestrator offers them and relays results.

## Blockers
None. ADR-0001 was accepted on 2026-11-27 (option C confirmed by the owner via the Orchestrator).
