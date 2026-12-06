# STATE: Ryzentosh-WIRELESS

Updated: 2026-12-06 (W2 #5, W3 #6, private MAC #4) by the Project Lead (claude-opus-5-5/high). The research state is on PR #17.

## Now (read this first)
- **Merged:** #18 W2 (squash ec3dd95), #19 W3 chip layer (dc5289c), #21 W3 bring-up (29df08f), #22 CI build and host tests through `tools/ci.sh` (a082b32). All feature branches are deleted. Nothing has been loaded or booted.
- **In flight:** Root issue ownback/Ryzentosh#4 [V]: MtkWireless 1.1.3 breaks with "Private Wi-Fi address" on (13-47 KB/s, 10-40% loss, LAN hosts can't reach the Mac; hardware MAC: 11.1 MB/s, 0% loss). Branch `docs/private-mac`: requirement R-PMAC in ADR-0001, PLAN-W3-W6 and TESTPLAN, plus `tools/bench/privmac-capture.sh` (no root, prints comparisons, never addresses). Study-only reading of 1.1.3: `setHardwareAddress` drops a change with kIOReturnBusy while the interface is up but not running and restarts the radio for a change while running; `setPRIVATE_MAC` is unsupported; the 2.3.x line has the same code. The restart path does send the new address to the firmware (`MtkMwx.cpp:1364`, `:7644-7645`), so "never sends the address" is **[U]**; the Busy path (and whether the Family retries) or something else is open until the capture with private MAC on. Fable: e1c8763 CHANGES REQUESTED, 15ec505 and c6ca470 APPROVE; CI green; #23 is ready, squash message sent. Bench baseline on the hardware MAC (local only, ~/rz-privmac on the bench): the Wi-Fi port is en1; 0 % loss, ARP entries present, Tailscale direct. 1.1.3's printf lines are not in the unified log; they need dmesg (root).
- **Step 2 run, 2026-12-06 21:30-21:35Z (bench, detached; files local in ~/rz-privmac/run-20261206T213040Z):** `ryzentosh-priv wifi-privmac default` did **not** give a private address: macOS picked the hardware address for this network, so it was a second hardware-address baseline (peer ping 20/20, LAN ssh ok, Tailscale direct, networkQuality about 105/50 Mbps at the WAN cap). [V] from dmesg: after each power cycle 1.1.3 comes up on a locally administered address, then WCL calls setHardwareAddress with the network's address (plan=3, state=1), the join is deferred, the driver re-inits with the new address in about 55 ms and joins. So a change right before or during a join must be applied (R-PMAC). Static check (a): AirportMtkWlan 2.3.5 returns kIOReturnUnsupported from set/getPRIVATE_MAC (0x5a380, 0x59f70) and keeps the Busy path in setHardwareAddress (0x5eed0); same design as 1.1.3, no advantage for base choice.
- **Next, in this order:** (1) #23 (R-PMAC) is merged (0402a60). The Orchestrator adds an explicit private mode to the helper (Ryzentosh PR #7) and needs the exact plist key and value strings first: airportd (25G241, study-only) has a private-MAC failure fallback (`__privateMACFailureFallbackWithNetwork:...`, `isPrivateMACFailureFallbackActive`, `temporaryPrivateMACSetting`) and a per-network evaluation (`privateMACAddressEvaluationState`, `setPrivateMACAddressEvaluatedAt:`), which fits "unset gives the hardware address"; the key strings live in the shared cache. The bench outage at 21:38Z was the Orchestrator's announced-later reboot for a GPU test, not our grep; they now announce every bench reboot first. Still, for the key strings use `strings -a` piped to grep, one subcache at a time, under `nice` (a newline-free 5.8 GB grep can eat memory). The Orchestrator reads the network's known-networks entry as root (key names only) and sends the key list; bench actions wait until they say it is free. (2) Rerun step 2 with an explicit private mode (asked for `wifi-privmac fixed` or the owner's System Settings toggle); scratchpad scripts pmac-run.sh (bench, detached, restores "off") and pmac-peer.sh (Dell side) are to be recreated from this description if lost. (3) Private MAC as a gating base-choice criterion on #17. Live 2.3.5 test only with the Orchestrator's OK through the EFI lock. (4) TX ring and DMA memory stays paused until the owner answers.
- **Open, low:** the kext's minimum macOS version isn't pinned in the Makefile. Don't move CI to a self-hosted runner for the KDK (public repo).
- **Blockers:** Hardware steps wait for the Orchestrator and the owner. Dev bench: `ssh -o HostKeyAlias=<bench> ryzentosh-dev` (25G241, MtkWireless 1.1.3); read-only probes are ours, root changes go through the Orchestrator (helper v2: `ryzentosh-priv dmesg` read-only, `wifi-privmac default|off`), GitHub writes stay on the Dell. The bench's KDK is ~/Developer/KDKs/KDK_26.7.1_25G241.kdk; `~/.zshenv` exports KDK and DEVELOPER_DIR. Bench logs and addresses stay local. #5 stays open for kmutil validation; #20 is the first-boot checklist; #17 (research) is still a draft; the iPhone pairing attempt is with the Orchestrator.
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
