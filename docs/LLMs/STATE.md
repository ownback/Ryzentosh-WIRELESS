# STATE: Ryzentosh-WIRELESS

Updated: 2026-12-07 (root #18: #24 RCA, #1, v2.4.x verdict, #12) by the Project Lead (claude-opus-5-5/xhigh, profile air-continuity).

## Now (read this first)
- **Merged:** #18 W2 (ec3dd95), #19 W3 chip layer (dc5289c), #21 W3 bring-up (29df08f), #22 CI (a082b32), #23 R-PMAC (0402a60). Nothing has been loaded or booted.
- **In flight: root issue ownback/Ryzentosh#18** (Lead thread `mcp:launch:c3ee72db…`, branch `fix/24-awdl-data-mode`, draft PR #25). Order from the Orchestrator: (1) #24 RCA, (2) #1, (3) v2.4.x verdict, (4) #12. Send it a one-line status at each milestone.
  - **(1) #24 RCA: done**, `docs/LLMs/re/RCA-24-awdl-data-mode.md` (revised after the Fable review). [V] The Family counted 0 AWDL frames in the owner's 45-min AirDrop window (355/355 `In AW: Tx:0 Rx:0`); Data was entered at 08:06:07 and 08:10:21 and dropped at the first check 1.0 and 1.6 s later. [V] The only counting stores to those counters are in the Family's peer-manager paths, reached from the interface entries `inputPacket` (slot 362), `logSkywalkTxReqPacket` (364), `logTxPacket` (359) and `getUnicastPackets`, and in `updateLocalCounters` from `updateInterfaceDataStats` (slot 453, +0xe28). [V] 1.1.3 calls none of the four interface entries. [V] Apple's x86 core kext doesn't call +0xb50, +0xb60 or +0xe28 on an interface either; [U] the hand-off a counting driver uses (W6 RE). R-AWDL-DATA is now an outcome requirement (ADR-0001 amendment 2026-12-07, replaces RB-W2 R1); R-AWDL-HOME defaults to listen-only on a DFS home channel.
  - **(2) #1:** `amtk_awdl_offchan=0` left the dev and release EFI in EFI#37 (cacd04d); only the USB daily (b2b2252) still has it (Orchestrator's promotion). On the RC without it, 45 min of AirDrop showed no deauth, disassociation or beacon loss [V]. Not Mac-like yet: 1.1.3 refuses every sequence with a DFS channel (`awdlChannelAllowed` excludes DFS|PASSIVE), so the Low Power and Infra Priority sequences with the home channel 100 are refused (1,807 + 186; 1,955 `mismatch … force to program` lines) [V]. #1 stays open on R-AWDL-HOME; the slot split needs a candidate.
  - **(3) v2.4.x verdict: done**, RB-W2 §17. v2.4.0 relabels v2.3.x (4 files changed since `v2.3.9-awdl-beta1`; nothing in AWDL data, channels or MAC). v2.4.3: its own awdl0 Skywalk queues, no +0xe28, no cachePeer; AWDL only on a non-DFS AP channel, no off-channel, so on our ch-100 AP no AWDL at all; MAC path = 1.1.3; licence: nothing copyable. **No rebase, no code copy; keep 1.1.3 as interim.** Ideas to re-derive: mt76 patch-semaphore retry (W3), two MT7922 HCI facts (W7/W8). Also: in the x86 Family no data-path function calls the peer manager's `inputPacket` (+0x230) or `preQueuePacket` (+0x130), so where Apple gets the counts on x86 is open RE (RCA-24 §4); RCA and R-AWDL-DATA wording corrected (Apple's driver owns its Skywalk queues too).
  - **(4) #12: plan posted** (WIRELESS#12 comment, 2026-12-07): T2a PAN test (owner, no reboot) decides parity vs bug; T2b HCI trace only if PAN also gets 108; E-BT1 = an EFI candidate that drops the two NVRAM keys from Add (keeps Delete for one boot); BtRpaFix not proposed (Apple Watch BLE, beyond the named exception); v2.4.3 BT pair not adopted; watch the BlueToolFixup 2.7.2 SIGBUS (25G342) at any update. No bluetoothd crash on the bench in the last day.
  - **WIRELESS#17 folded** into this branch: RB-W2 and ADR-0002 (now accepted, option 3, by the owner's 2026-12-01 decision), the RB-W1 CDHash fix, the download row. #17 closed as folded (branch kept).
- **Orchestrator decisions 2026-12-07:** v2.4.x verdict accepted (keep 1.1.3). **No 1.1.3 `updateInterfaceDataStats` patch and no rustup on the bench** (workaround, GPL-2.0 fork, ~1 MB/s). Order now: (1) #12 as planned (T2a needs the owner; E-BT1 later), (2) W6 RE: where and how the Family counts AWDL traffic on its side of a driver-owned Skywalk queue on 25G241 (ipsw on the Dell + REA). Release-note line: "AirDrop works but is slow (~0.3 MB/s) until RyzentoshWireless's native AWDL data path (W6)". Merge #25 when ready (squash, never --delete-branch) and tell the Orchestrator.
- **#24 candidate:** none until W6 (decision above). PR #25: Fable at f464b70 CHANGES REQUESTED (23 items), fixed in 7e68edd; delta re-check APPROVE WITH CONDITIONS (N1 `logTxPacket` caller, N2 STATE tags, nits), fixed in the next commit; correction comments posted on #24 and #1. In flight: **W6 RE Worker** (Opus, high) on where the Family counts awdl0 frames on its side of driver-owned Skywalk queues. Its inputs are local KDK copies in gitignored `temp/apple-25G241/` (IO80211Family = loaded kext, IOSkywalkFamily, AppleBCMWLANCoreMac); its note goes to the session scratchpad, and its result goes into RCA-24 §4 and R-AWDL-DATA.
- **W5 note (from #17's Reddit pass):** the Family has a valid country on 1.1.3 (`country:DE`, host-determined) and plans AWDL on 6/44/44, the EU plan; no ch-6 fallback here (WIRELESS#8 comment).
- **T2a ready:** `ssh -o HostKeyAlias=<bench> ryzentosh-dev 'sh -s t2a "START" "END"' < tools/bench/bt-t2a-capture.sh` (local times of the owner's window ±1 min). Raw logs stay in the bench's ~/rz-bt-t2a/; only the summary is shared. Dry run on the RC window reproduced the RC facts (pairing 1, result 108×12, 119×2, 0 Unknown chipset, 1 PID). The Orchestrator forwards the T2a timestamp; E-BT1 is queued in the EFI line after CPU B1.
- **#12 desk note:** bluetoothd logs `Connection Result 108` for six services, then "Overriding Connection Result … for serial port profile" → 119, then `### Activate failed`. The code names aren't decodable from strings (the string order isn't the enum); T2a decides.
- **Open, low:** the kext's minimum macOS version isn't pinned in the Makefile. Don't move CI to a self-hosted runner for the KDK (public repo). R-PMAC step 2 (capture with private MAC on) still waits for a root window.
- **Blockers:** Hardware steps wait for the Orchestrator and the owner. Dev bench: `ssh -o HostKeyAlias=<bench> ryzentosh-dev` (25G241, MtkWireless 1.1.3); read-only probes are ours, root changes go through the Orchestrator, GitHub writes stay on the Dell. The bench's KDK is ~/Developer/KDKs/KDK_26.7.1_25G241.kdk (IO80211Family there = the loaded one, UUID 4184F404…); disassembly and logs stay local (Dell scratchpad). #5 stays open for kmutil validation; #20 is the first-boot checklist.
- **How to check:** `make all` (needs SDK and KDK), `make abi-fresh`. Local scripts and sources are in gitignored `temp/` (`mut.py`, `mutb.py` mutations, `mt76-v6.18/` ISC sources) and may be missing in a fresh checkout.
- **Models:** Lead claude-opus-5-5 (effort xhigh for #18, high before); reviews claude-fable-5-2. Nine Fable passes since the last compaction used about 630k tokens, so keep reviews to deltas.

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
