# STATE: Ryzentosh-WIRELESS

Updated: 2026-12-06 (W2 #5, W3 #6, private MAC #4) by the Project Lead (claude-opus-5-5/high). The research state is on PR #17.

## Now (read this first)
- **Merged:** #18 W2 (squash ec3dd95), #19 W3 chip layer (dc5289c), #21 W3 bring-up (29df08f), #22 CI build and host tests through `tools/ci.sh` (a082b32). All feature branches are deleted. Nothing has been loaded or booted.
- **In flight:** Root issue ownback/Ryzentosh#4 [V]: MtkWireless 1.1.3 breaks with "Private Wi-Fi address" on (13-47 KB/s, 10-40% loss, no inbound ARP; hardware MAC: 11.1 MB/s, 0% loss). Likely cause, from ISC mt76: the own address is the `omac_addr` of UNI DEV_INFO (mt76_connac_mcu.c:1222) and BSS_INFO, and 1.1.3 probably never sends it again. The plan was sent to the Orchestrator: baseline on the dev bench, a capture with private MAC on (the Orchestrator flips it, root), a study-only static check of 1.1.3 and the AirportMtkWlan 2.3.5 line, and requirement R-PMAC in ADR-0001 and TESTPLAN as a small docs PR on branch `docs/private-mac` (waits for the OK).
- **Next, in this order:** (1) After the Orchestrator's answer: the read-only bench baseline, then the capture with private MAC on. (2) The R-PMAC docs PR (one Fable pass). (3) Private MAC becomes a gating base-choice criterion on #17. A live test of 2.3.5 on the bench needs an EFI candidate through the EFI lock and the Orchestrator's OK; don't build or stage it unasked. (4) TX ring and DMA memory on a simulated device stays paused until the owner answers through the Orchestrator.
- **Open, low:** the kext's minimum macOS version isn't pinned in the Makefile. Don't move CI to a self-hosted runner for the KDK (public repo).
- **Blockers:** Hardware steps wait for the Orchestrator and the owner. Dev bench: `ssh -o HostKeyAlias=<bench> ryzentosh-dev` (25G241, MtkWireless 1.1.3); read-only probes are ours, root changes go through the Orchestrator, GitHub writes stay on the Dell. The bench has no /Library/Developer/KDKs (asked the Orchestrator for the path). Bench logs and addresses stay local. #5 stays open for kmutil validation; #20 is the first-boot checklist; #17 (research) is still a draft; the iPhone pairing attempt is with the Orchestrator.
- **How to check:** `make all` (needs SDK and KDK), `make abi-fresh`. Local scripts and sources are in gitignored `temp/` (`mut.py`, `mutb.py` mutations, `mt76-v6.18/` ISC sources) and may be missing in a fresh checkout.
- **Models:** Lead claude-opus-5-5 (effort high by brief); reviews claude-fable-5-2. Nine Fable passes since the last compaction used about 630k tokens, so keep reviews to deltas.

## W2 (#5), merged; what stays open
- ABI table, generated headers, layout check (20 classes, 4,891 slots, 0 mismatches), guard with host tests, skeleton kext. Reviews: 7398506 CHANGES REQUESTED, af2499e APPROVE WITH CONDITIONS, 162ef07 APPROVE.
- Link, OpenCore path: **passes** offline (TestKextInject from OpenCorePkg ebea824 on a copy of the boot KC, copies and output deleted; the recorded slot output is in PR #18). It matches the log's symbol addresses in all 441 externally bound slots of `RyzentoshWLANController`; the four reserved slots hold the addresses of IONetworkController's outputStart, setInputPacketPollingEnable, pollInputPackets, networkInterfaceNotification. Nothing was booted.
- The negative control proves little: OpenCore resolves an unknown symbol to 0 and failed only because the bogus import was a call target (RIP overflow). A missing data-only import would inject with a null slot, so **`make symbols` is the only guard for that**. The tool's exit code is 255 in both runs (unrelated quirk patches), so the kext line is the result.
- Link, kmutil path: **not proven.** `kmutil create` on the copies stops before linking ("No binaries or codeless kexts were provided", or an unrelated Apple dependency with a repository search); cause not established. The kext ships by OpenCore injection, so this only matters for an aux-KC install.
- Open: `kmod_info.reference_list` as the source of the Family UUIDs is unverified for an injected kext on 25G241. It fails closed: first boot would log "missing facts (com.apple.iokit.IO80211Family)".
- Open: `kern.uuid` before our probe is inferred (ADR-0001 amendment, proposed until the first boot).
- Plan additions: `docs/LLMs/PLAN-W3-W6.md`.

## In progress: W3 (#6), host parts only
- Nothing here touches hardware or is called by the controller yet.
- #19, host tests under ASan/UBSan: `src/chip/firmware` (patch and RAM image parser; the local MT7922 images parse: 1 and 6 chunks), `src/chip/mcu` (command headers, event routing, results), `src/chip/dma` (RX ring: a slot is never posted empty, so failing allocation can't stall it, R7), `src/wlan/mac` (RX descriptor, one counter per refusal reason, R7).
- #21: register map, bring-up sequence (ownership, Wi-Fi reset, patch and RAM download, ready) and reset coordinator, run against a simulated chip with a fault, removal or cancel at every step, from a fresh and from a running chip, and at each time limit. Only the Wi-Fi subsystem is reset: the chip-wide reset that Bluetooth would feel doesn't exist; after 3 failed attempts or 5 resets in 60 s Wi-Fi stays down.
- The `ChipAccess` implementation (BAR 0, windows, rings, interrupts, stopping DMA) **needs hardware**.
- Kernel-side pieces still missing: PCIe mapping and interrupts, DMA memory, WFDMA register setup, TX ring. TX buffers need the same 4 GB limit.
- **Needs hardware:** how long a direct channel switch takes on our chip (R2). The ROC grant takes a median 139 ms; "about 9 ms" for a direct switch is a third party's claim. The W6 design stays open until it is measured.
- **Needs hardware:** whether the `toUs` bit counts frames to the AWDL address (a second address); until then refusedToUs may miss AWDL frames.
- **Needs hardware:** every register, command and ring constant is ported from mt76 and unproven on this chip under macOS.

## First-boot checklist
Issue #20: `make symbols` on the exact binary (the only guard against a missing data-only import), OpenCore log, guard line, `kmod_info.reference_list` as the Family UUID source (fails closed), `kern.uuid` set before the probe.

## Phase
W2 and the first two W3 host parts are merged. No kext has been loaded.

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

## Issues
W2 #5, W3 #6, W4 #7, W5 #8, W6 #9, W7 #10, W8 #11, W9 #12, W10 #13, W11 #14, first boot #20.
