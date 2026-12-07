# RB-W2: AirportMtkWlan re-evaluated (2026-12-01): v2.3.5-awdl-beta1, PRs #42/#44, against our gaps

Issue: [WIRELESS#16](https://github.com/ownback/Ryzentosh-WIRELESS/issues/16) (part of ownback/Ryzentosh#2). Builds on
[RB-W1](RB-W1-wireless-architecture.md) and [ADR-0001](../decisions/ADR-0001-ryzentoshwireless-architecture.md).
Author: Project Lead, claude-opus-5-5/high. Code read and built, **nothing measured on hardware yet**. Third-party
reports are cited as reports, not as facts.

## 1. Answers in short

1. **Candidate B** for the test = AirportMtkWlan PR #44 head `a6e9098` (base v2.3.5 `34762cc`), built by us. Full set:
   `AirportMtkBtPatcher` + `AirportMtkBtFw` + `AirportMtkWlan`. The official v2.3.5 zip is a verified fallback (section 5).
2. **On an AP on DFS channel 52, no AirportMtkWlan version transmits AWDL at all** (code: section 3). AirDrop needs the AP
   on 36–48 (44 recommended). That also explains the 2.3.3 AirDrop result that RB-W1 left open.
3. PR #42 isn't in B. It conflicts with `main`, and v2.3.5 already bounds the subframe length (section 4).
4. The gaps most likely to move are the **Bluetooth** ones (iPhone connection, BLE advertising, Handoff reliability):
   B's BT pair replaces the whole BT stack. The Wi-Fi change is the part we already know can be worse (2.3.3).
5. **Candidate D** = MtkWirelessWifi 1.1.3 without `amtk_awdl_offchan=0` + the AirportMtk BT pair. **C′** = 1.1.3 with
   only that boot-arg removed. By code reading (not measured) these are the only prepared options where AWDL can run while
   the AP stays on ch 52. Their own review is in section 12 (C′ GO with conditions, D NO-GO for now).

## 2. Map of our gaps to upstream

Confidence is about the code reading. Commit `a6e9098` unless noted. "Measured" rows need the owner's test.

| Gap (baseline 1.1.3) | Upstream fix or issue | Code | Status in B | Confidence |
|---|---|---|---|---|
| AirDrop, AP on DFS 52 | none (off-channel branch `2a9f051`, unmerged, see §6) | `MtkMwx.cpp:12181,12207`, channel list `AWDLChannels.hpp:9` | **open** | high |
| AirDrop Mac→iPhone, AP on 44 | v2.3.5 + #44 (AWDL Phase 2, BA startup, HE80) | `MtkAwdlInterface.cpp` (`serviceData`, `onTxCompleted`), `MtkMwxAwdlPeer.hpp` | partly: upstream reports it works on the same Wi-Fi (#43: one MT7921 and one MT7922 reporter), fails for others (#39, #41, #32) | medium |
| AirDrop iPhone→Mac | BT SRS_7922 identity + ext-adv, #44 BT fix | `AirportMtkBtPatcher.cpp` (remap `:111`, patches `:168,:202`), bluetoothd BAM list (file offset 0xb1ad60 lists 13d3:3568) | partly: #36's author reports both directions on ch 149; #39/#43 still can't discover the Mac | low–medium |
| Handoff | BLE advertising path as above; not addressed as such | same | might help | low |
| Universal Clipboard (2.3.3 regression Mac→iPhone) | no direct fix; BLE side and AWDL side changed | same | **might**; measure | low |
| BT pairing, iPhone | #44: Enhanced Connections off next to legacy scan; SRS identity instead of THIRD_PARTY_DONGLE | `AirportMtkBtPatcher.cpp:186-202`; bluetoothd sites all match once (§4) | partly: plausible for the STATUS 712 loop; our `Unknown chipset 0` fault (RB-W1 §4.3) is **not** mapped to a fix | low–medium |
| BT stability (10 s crash loop on Wi-Fi switch) | #44, commit `a6e9098` (standalone `f518f7f`, same patcher source) | `AirportMtkBtPatcher.cpp:185-212` | fixed per the author; untested here | medium |
| Wi-Fi uplink / RPM (2.3.3) | TX BA_DISABLE removed; RX WTBL BA (#30); cacheable rings (#31) | `MtkMwx.cpp:8824,10437` | likely uplink; RPM plausible | medium |
| Wi-Fi stability (2.3.3) | unsolicited WCL_REASSOC removed (reassoc tore down keys and AWDL) | `WCL.cpp:250` | likely fixed | medium |
| Wi-Fi Tx rate 432 (2.3.3) | **none found** in `9bc7ad0..34762cc` for the infra rate control | — | open; may recur | medium |
| Download ceiling (#33) | #37 (TX A-MPDU on open networks) and #30 (RX WTBL BA) | `MtkMwx.cpp:10437` | one tester, open network: ~82 → ~394 Mbps with #37, → ~430 with #30; our WAN caps near 98 | low for us |
| Continuity Camera, wired, no image | not Wi-Fi (RB-W1 §4.4, GPU) | — | open (GPU) | high |
| Continuity Camera, wireless | needs AWDL | same as AirDrop rows | depends | low |
| Sidecar / Universal Control | LLW interface missing: wifip2pd logs "Failed to create low latency interface … unsupported" (#39) | `MtkAwdlInterface.hpp:91,93` are diagnostic stubs | **open** | high |
| iPhone hotspot | Instant Hotspot IEs since v2.2.0; `#43` reports joining **broken** since v2.3.5 | `ieee80211_output.c:1690-1715` | unclear, possible regression | low |
| Same-channel Mac↔Mac AirDrop, RZ616 on ch 44/160 | issue #41 | — | **open** upstream | high |
| Warm reboot wedges the chip | not merged: branch `fix/mt7922-warm-reboot` `3d5c304` | — | open: **full power-off between drivers** | medium |

## 3. DFS, confirmed

`getAwdlChannel` (`MtkMwx.cpp:12181`) sets `allowed` only if `fixedScheduleChannel` and the channel has neither
`PASSIVE` nor `DFS` (`:12207`). 5 GHz channels 52–144 get both flags (34762cc `:3511`); `fixedScheduleChannel` lists 1–13,
36–48 and 149–165. `transmitAwdlAnnouncement` refuses when `allowed` is false. 2.3.3 (`9bc7ad0:10270`) is the same.
Not associated: a standalone channel-6 mode only. 9 vtable slots are ABI-checked (`mtkAwdlTahoeAbiMatches`); the EFI Lead
reports that all match 25G241.

## 4. What was checked for B

- **#44 read in full by the Lead**; independent fable-5-2 review: section 11. `#42` dropped: base
  `9bc7ad0`, GitHub reported `mergeable: CONFLICTING` (queried 2026-12-01 by the Lead) and our cherry-pick conflicted; `mwx_split_msdu_offset` (`MtkMwx.cpp:8242`) now requires `size >= offset+14` and
  length ≤ available, so a read past the subframe isn't reachable there. #42's SNAP check and its 8–2304 length
  check are missing; a mis-detected offset would pass a corrupt frame up (section 11).
- **bluetoothd 25G241** (x86_64, CDHash `4aa1a45599a13a69490d4021ddeea12088ba749e`): the 3 patterns of v2.3.5 and the 2 of #44 each occur exactly once,
  none crosses a page, and each sits in the function its name says (log/pref strings next to the site: "extended scans"
  0x10040c4c6, "Scan With New Vsc" 0x10040f5d7, "Enhanced Connections" 0x10040ff5e and "V2" 0x1004101d5). The
  MtkLoadRomPatch pattern occurs once. `BlueTool` has the skip-firmware path string.
- **The bluetoothd we read is not pristine.** Reading `/usr/sbin/bluetoothd` on the running system returns pages that the
  loaded kexts patched in memory (so the sha256 of the file as read here is **not** Apple's; the one RB-W1 quoted has been removed. The CDHash above is
  computed from the embedded signature and matches `codesign`). Checked against
  the embedded CodeDirectory: 7 of 2885 x86_64 pages mismatch (0x1000e9000, 0x1001e3000, 0x1001fa000, 0x10033a000, 0x10033b000,
  0x100379000, 0x100510000), 1 of 76 in BlueTool (0x100034000). The arm64e slice is clean. All 5 pattern sites, the boot-arg
  parsers and the BAM table are on clean pages. The BAM *lookup* code (0x1000e9926) is on a patched page.
  RB-W1's other bluetoothd statements come from strings, which lie outside the patched pages, so they stand.
- **Boot-args** (`bt_pcie_srs=1 bt-transport-override=0`, read by Apple's bluetoothd, 0x10014c3bc; `BlueTool` reads only the second).
  Both write one global (0x100b1b1d0), so the order matters: srs first, override last, ends with transport 0 (USB). Every
  token needs its `=`: a bare name crashes bluetoothd (`strchr` returns NULL). `bt_pcie_srs=1` builds the BTChip object as id 0x1388
  (SRS_7923 in the id→name function 0x100376f50; 0xfa0 is SRS_7922, and 0x100171a7f maps chip 0x7923/0x7922 the same way); without it the fallback id is 1. **Effect:** the "extended advertisingsets" capability (vtable slot 0x918 →
  0x10033a6ec) is patched today to return 1 for every chip. What is left of the original code returns true for ids 19–25,
  2001–3999, 5000–5999 and 6000, and false for 1 and for 4000 (SRS_7922). The overwritten bytes fit `mov 0x334(%rdi),%ecx`.
  B has no such patch, so by code the arg is needed under B and D for extended advertising sets. Two caveats from the review: the object may be replaced
  later (transport 9, or a second singleton's predicate that wasn't resolved), and tokens match by substring. **Inferred, not measured**;
  one MT7922 reporter saw no improvement (#43), the PR author reports success (#36, #43). `-mtkawdl` isn't needed.
- **Host tests**: 41/41 Python tests + `tests/scan` pass on this Mac (the log-grabber test was not run on purpose).
- **Risk to accept for a supervised boot (the owner's call):** the patcher hooks `IOUSBHostDevice::deviceRequest` for class-OUT requests of
  **all** USB devices and `_cs_validate_page`; it rewrites IORegistry VID:PID of `0489:e0e2` to `13d3:3568`.

## 5. Builds and provenance

| Item | Commit | Result |
|---|---|---|
| Official v2.3.5 zips | tag `34762cc` | zip sha256 d4123c50… (Wi-Fi) / 919d21c9… (BT) match GitHub's digests |
| Our rebuild of `34762cc` | `34762cc` | BtFw and BtPatcher **byte-identical** to the release; AirportMtkWlan differs in 23 bytes (UUID, commit string) |
| **B** | `a6e9098` tree `28640bac` | AirportMtkWlan `58e7ab88…`, BtFw `abece3aa…`, BtPatcher `2c4486b6…`; undefined symbols identical to v2.3.5 |

Toolchain: Xcode 26.5 (17F42), clang 2100.1.1.101, ld-1267, MacKernelSDK `3f750085`. Command: `MODULE_VERSION=2.3.5 AWDL=1
AIRPORT_OS=tahoe ./build-macos.sh Release AirportMtkWlan` and `./build-macos.sh Release bluetooth`. The kext set and manifest
are in the Lead's gitignored `temp/kextset/B` (not committed). License: upstream's top-level GPL-3.0 (-or-later in CREDITS);
**about 8 of 271 source files carry an SPDX line**, so nothing here is copied into our tree. Local test use only.

Kexts in EFI: disable MtkWirelessWifi, MtkWirelessBT, BlueToolFixup (never run both stacks). Order: Lilu → AirportMtkBtPatcher
→ AirportMtkBtFw → AirportMtkWlan. MinKernel 25.0.0 / MaxKernel 25.99.99. Boot-args: remove `amtk_awdl_offchan=0`, add the two
bluetoothd args in that order.

## 6. Later, not now

| Item | Commit | License | Note |
|---|---|---|---|
| Off-channel AWDL (`yuanshuai2017` fix/awdl-offchan-airdrop, on XiaoweiTSN track-b `24ede6f`) | `2a9f051` | GPL-3.0 (repo) | The only upstream work aimed at leaving the home channel; not a PR, 2707 lines, unreviewed |
| MT7922 warm-reboot fix | `3d5c304` | GPL-3.0 (repo) | not a PR |

## 7. D and C′: code reading, not measurement

Tag `v1.1.3` of MtkWireless = `424f976` (GitHub ref API, 2026-12-01; the release assets carry 14:35:41Z, right after that
commit). Upstream announced a 1.1.3 about 2 h 50 min **before** that commit and then moved the tag and replaced the assets, so two
different 1.1.3 builds existed. Ours is the later one: the zip digest in Ryzentosh-EFI's KEXTS.md (`1e6a2403…`) equals the current asset's,
and the live driver publishes counters that `424f976` introduced. Source identity isn't byte-proven (no rebuild). The MtkWireless issues #10 and #11 were read on GitHub that day. `amtk_awdl_offchan`
defaults to on (`MtkMwx.cpp:11006`); with it off, off-channel reservations fail (`:11620`). When on: Null frame with PM=1 to the AP
(`:11172`, `:11196`), a ≥2 ms guard, a 300 ms cap (`:11626`), wake on idle (`:11225`). DFS and passive channels stay refused
(`:11252`), so AWDL visits non-DFS channels while the AP is on 52. **Known costs:** MtkWireless#11 (Wi-Fi speed roughly halved
in 1.1.2; 1.1.3 added a 700 ms idle cap) and WIRELESS#1 (the earlier disassociation worry that put the boot-arg there). The
BT pair of D has no link or load dependency on either Wi-Fi kext. MtkWireless#10 reports AirDrop both ways on the **same
hardware** as ours (14c3:0616, 105b:e0cd, 0489:e0e2, B650E board), AP on ch 44, no boot-arg.

## 8. Decision table for today's test

T1 is step 0: live 1.1.3, AP → ch 44/80 MHz, networkQuality baseline, AirDrop both ways, no reboot. B is then compared
on the same channel. Always power the machine fully off between drivers.

| T1 AirDrop on ch 44 (1.1.3) | B on ch 44 | Lead's suggestion (the owner decides) | Because |
|---|---|---|---|
| works both ways | Wi-Fi ≥ 1.1.3, BT better (iPhone connects), AirDrop works | consider B; soak before promoting | BT gain without losing Wi-Fi |
| works both ways | Wi-Fi worse or any regression | 1.1.3 + AP on 44; then D for the BT pair | B's Wi-Fi loses, its BT may still help |
| works both ways | B fails (panic, no Wi-Fi, no BT) | 1.1.3 (rollback); D after review | nothing lost; AirDrop is already solved by the channel |
| Mac→iPhone only, or iPhone never sees the Mac | B adds iPhone→Mac | B's BT pair (D if its Wi-Fi is worse) | the BLE side is the gap |
| fails | B works | B or D, whichever Wi-Fi is not worse | 1.1.3's AWDL path has another problem |
| fails | B fails too | 1.1.3; collect the logs; C′/D next | the gap isn't in these kexts' reach; W6 stands |
| partial | B adds nothing over T1 | 1.1.3; collect the logs; D, then W6 | the BT swap alone doesn't close the gap |
| any | Wi-Fi equal to 1.1.3, no BT gain | 1.1.3 | no reason to change a measured-good Wi-Fi driver |

**C′ and D after their own review (section 12):**

| Candidate | Review | When | Keep / stop |
|---|---|---|---|
| C′ (1.1.3, `amtk_awdl_offchan` removed), AP **stays on ch 52** | GO with conditions | second test, own boot; own baseline on ch 52 first | keep only if AirDrop works and speed, RPM and ping are not worse than 1.1.3 on ch 52; stop at once on association loss, a stuck power-save flag, a full reset, or AWDL on channel 149 |
| D (1.1.3 Wi-Fi + AirportMtk BT pair) | **NO-GO for now** | not staged | revisit after the panic reports are traced and the USB hook is scoped or the risk is explicitly accepted by the owner |

**v2.3.7 / v2.3.6 (section 13) replace candidate B; read "B" in the rows above as B7:**

| Candidate | Review 3 | When | Note |
|---|---|---|---|
| **B7** (official v2.3.7 Wi-Fi + BT pair, the two bluetoothd args) | GO with conditions | after T1, AP on ch 44 | the owner accepts the panic risk (Orchestrator, 2026-12-01) |
| **W7** (official v2.3.7 Wi-Fi + today's MtkWirelessBT and BlueToolFixup) | GO with conditions, lower risk | if B7's BT fails or the owner wants less risk | tests Wi-Fi and AWDL, not the BLE side |
| **W6o** (official v2.3.6 Wi-Fi-only + today's BT) | GO with conditions, lowest risk of the three | only as a Wi-Fi comparison | AWDL is compiled out: no AirDrop |

**After B7's boot on 2026-12-01 (section 14):** AirDrop works on ch 36 but very slowly, not on ch 52; Wi-Fi within limits; a call through AirPods
restarts bluetoothd (2 of 2 attempts). Lead's suggestion: **don't adopt B7**; T1 was never run, and on primary 36 it may say nothing; C′ is the useful next test (section 14).

Where the rows above suggest D, read "D once its blockers are cleared".

If the owner must keep ch 52: skip AirDrop in B, and test **C′** (off-channel) instead.

## 9. Correction to RB-W1 and ADR-0001 (component 8, W8)

RB-W1 §2.4 and ADR-0001 say a kext can't sit in the HCI path because bluetoothd drives the controller through USB user
clients. That is too strong: AirportMtkBtPatcher routes `IOUSBHostDevice::deviceRequest` in the kernel (through Lilu) and reads and
rewrites the **HCI commands** (control transfers) on the way (`AirportMtkBtPatcher.cpp`, `newHostDeviceRequest`). It doesn't see
events or data (interrupt and bulk pipes). So command-side translation is possible from a kext, at the price of a global
USB hook. W8 should count this as an option; it still needs the owner's decision.

## 10. Open 1.1.3 defect: download collapse (two events on one boot, 2026-12-01)

Reported by the Orchestrator (control plane, local logs), boot 07:51, ch 52/80 MHz, Tx 867: at about 08:19 downloads fell to
11–55 KB/s with normal pings (0–2 % loss); en1 showed 7,040 input errors of about 162k packets (4 %). Cycling Wi-Fi power
restored 12.7 MB/s at once.
**The Ierrs rate doesn't distinguish the stall:** in the good state afterwards (08:22:25–08:27:25, 6.3–6.7 MB/s) en1 showed 1,050 new
input errors in 26,866 packets (3.9 %), so about 4 % is there either way. The 4 % is a recorded value, not evidence of a cause. Two events; **cause not shown to be the driver**, nothing captured.
Counters read from ioreg afterwards (08:3x, same boot): `RxFillFail` 297, `RxWrongBSS` about 9,170, `RxIRQRescues` 35, no
MCU timeouts, DMA stalls, resets, deaf-RX or SER events.

**Second event, 13:14:54–13:16:27, same boot: a real loss of connectivity, not a test-server problem** (read from the local system log; the
earlier "possible" and "the kext logged nothing" were withdrawn by the Orchestrator: zsh's `log` builtin had run instead of `/usr/bin/log`).

| Time | Event 1 (observed) | Time | Event 2 (observed) |
|---|---|---|---|
| 07:51–07:55 | 52 DNS-failure symptoms in the first five minutes of the boot, then 9 until 08:10 | 08:22–13:14 | none |
| 07:55:51 | macOS sets "tcp friction (early)"; it stays until the Wi-Fi cycle | 13:14:47 | last successful TCP connects (all before it fine) |
| 08:14–08:20 | **every** TCP connect succeeds (5–31 a minute) | 13:14:54 → | **no** TCP connect succeeds until the cycle (first failing one 13:14:54; 13:15: 0 of 10) |
| 08:16:32 | auto-join: "Already associated" | 13:14:56 | "Broken backhaul (tcp friction strong)", auto-join trigger `broken_backhaul` |
| 08:20:02, 08:20:35 | DNS-failure symptoms (2); data-path symptom: DNS only, ARP 0, RSSI 0 | 13:14:57, 13:15:15, :45, 13:16:05 | DNS-failure symptoms (4); ARP 0, RSSI 0, AWDL 0 |
| 08:21:04 | 10.7 KB/s; local ping 20/20, 1.0–2.0 ms | 13:14:59, 13:15:25 | macOS's own "LOCAL probe" ping: 3 of 3 lost, twice |
| 08:21:19 | Wi-Fi off/on by hand | 13:16:27 → 13:16:39 | the watch switches Wi-Fi off/on |
| 08:21:52 | 12.7 MB/s | 13:16:44 | first successful TCP connects, 17 s after the off |

- **They are not the same picture** (observed). Event 1: link, ping and connects fine, throughput gone. Event 2: nothing passes, including the local
  probe. The probe's address is redacted; that it is the gateway is inferred from its name. If so, event 2 is below the AP's uplink, not an Internet outage.
- **The metric of 61 doesn't belong to event 1** (observed). `FaultReasonL2DatapathStallCount` and `FaultReasonSlowWiFiDnsFailure` in the record are the
  count since boot: 61 = the DNS-failure symptoms from 07:51 to 08:10, 63 = plus the two at 08:20, 67 = plus the four of event 2. The two counters
  move together, so each "L2 stall" seems to be a DNS symptom relabelled (inferred). `RxDataStallEvent` = 0 means nothing here: the driver reports
  zero for every LQM field except `beaconRecv=8` (constant), and IO80211 says "LinkQualityMonitor not supported".
- **Onset of event 1 is unknown.** "About 28 min after boot" was the first measurement; friction was flagged at 07:55:51. DNS symptoms in the first
  minutes of a boot may be ordinary.
- **Before both events the log shows nothing from the driver**: no line from the MtkWireless kext or mentioning its names between 08:10 and 08:21:30 or between
  13:12 and 13:17 other than the AWDL enable/disable of the two cycles, and no deauth, disassociation, channel change or reset before the cycles; at 13:15:06 macOS still says "Already associated". The published counters
  (14:28) show 0 deauth, disassociation, SER, full resets, DMA stalls, MCU timeouts and deaf resets. `RxIRQRescues` went 35 (08:3x) → 124, `RxFillFail` 297 → 358;
  when they rose is unknown. **1.1.3's own recovery saw neither stall.**
- **Ierrs:** steady at about 3.5 per second (1,034–1,086 in all 43 ordinary five-minute windows, whatever the traffic; the same rate over the 10:12–12:30 gap; the window with event 2 has about 210 more than expected for its length, the one after the reconnect also more: 1,137), so the "4 %" is an artefact of dividing by the
  traffic. `RxWrongBSS` is about as large (80,461 against 83,673 at 14:28), but its usual path (`ieee80211_input.c:429`, `goto out`) doesn't count as an input
  error, so the link isn't shown.
- **Upstream:** no matching report in the texts read (MtkWireless#3, #10, #11; Arxusion#33 and the issues and PR texts saved here). Not an exhaustive search. AirportMtkWlan #30/#35
  changed the receive block-ack and A-MSDU state later, which would fit H1, but nobody has reported this symptom there.
- **For the hypotheses:** pings, SYN-ACKs and DNS normally all travel on TID 0, so a stuck TID 0 receive window (H1) could explain event 2; event 1, with pings fine and
  only bulk data starved, fits its A-MSDU variant better. H2 (missed RX interrupts) fits "nothing passes" better, but the 2 s drain should end it. New **H4** (key or sequence state, for example after a group or
  pairwise rekey; WPA3-transition): fits a total loss with the association up; no evidence. H3 (AP side) stays open. One more capture during a stall would separate TX from RX: `netstat -I en1 -b` twice, `ioreg` counters
  twice and a ping to the gateway **before** cycling Wi-Fi (a gap in today's watch).

Hypotheses (from the source at the v1.1.3 tag, `424f976`, none tested):
- H1: a stale receive-side state per peer or TID (BA reorder window, A-MSDU identity, keys). It fits "TCP is starved, pings are
  fine, a link cycle fixes it". No code proof here; upstream AirportMtkWlan changed exactly these parts later (#30 RX WTBL BA,
  #35 per-TID A-MSDU), so B carries the later code and 1.1.3 may not.
- H2: missed RX interrupts. `mwx_dma_timeo` drains pending rings only every 2 s (`MtkMwx.cpp:6860-6876`) and counts them as
  `RxIRQRescues` (35 on this boot). Weak: pings stayed normal.
- H3: RF or AP side (DFS channel): not excluded; no packet capture.
Only 297 of the 7,040 errors can be the driver's `if_ierrors++` at `MtkMwx.cpp:2514`; the rest most likely come from net80211's
`inputErrors++` on the `err` paths (`ieee80211_input.c:847` and others). Which path is not traced.

**Added test criteria for B, C′ and D:** download speed after ≥30 min of uptime with the link busy; en1 `Ierrs`/`Ipkts` at the start
and end as a **recorded value** (a fail criterion only if it differs between candidates on the same channel); `MTKWiFiRx*` counters (or B's equivalents), and no Wi-Fi power cycle during the run. The same for 1.1.3 as baseline.

## 11. Independent review (claude-fable-5-2)

**GO with conditions** for one supervised boot with the USB fallback (source and disassembly reading only, nothing run on
hardware, code of #44 plus the BT patcher). No proven panic in the #44 diff, nothing malicious found. The Lead's claims on DFS, the
A-MSDU bounds and the REASSOC removal were confirmed. Findings:

1. Medium, already in v2.3.5: the USB class-OUT hook covers every USB device; `prepare()`/`complete()` around an async request leaves a
   tiny use-after-free window (`AirportMtkBtPatcher.cpp:427-452, 571-573`); a HID/CDC payload starting `0b 20` or `41 20` triggers one bogus request.
2. Medium, unverified: if a batch RX enqueue fails after partly consuming packets, the per-packet fallback enqueues and frees them twice
   (`MtkAwdlInterface.cpp:1898-1923`).
3. Low–medium: synchronous TX pump in RX processing (Wi-Fi latency during AirDrop); reentrancy is guarded.
4. Low: RX batch may wait until the next AWDL RX or teardown. Low, unverified: `getHE_CAPABILITY` → unsupported.

How to recognise findings 1 and 2 in the test (triggers from the code; the panic texts are expectations, not observations):

| Finding | Trigger | What the owner would see | Evidence to collect |
|---|---|---|---|
| RX batch double free | AWDL receive under load (iPhone → Mac AirDrop), `enqueuePackets` returns an error **after** consuming some packets. The header comment in the tree says it consumes nothing on error (`IOSkywalkPacketView.h:36-38`), so this needs that contract to be wrong | partial consumption: panic, likely in IOSkywalkFamily or the kernel's packet memory, possibly a little later than the transfer. No consumption: no panic, the transfer stalls or loses data | ioreg on `MtkAWDLInterface`: `MtkAwdlRxErrorStage = "enq"` and `MtkAwdlIPv6RxError` ≠ 0 (set only when packets were dropped); panic backtrace with AirportMtkWlan |
| USB use-after-free | a class-OUT control request on **any** USB device that completes asynchronously and frees its buffer before the hook's `complete()` (`AirportMtkBtPatcher.cpp:571-573`) | sudden panic (page fault or zone corruption), not tied to Wi-Fi, no log line first | panic backtrace with AirportMtkBtPatcher and IOUSBHostFamily; which USB device was in use |
| Bogus USB request | a class-OUT payload starting `0b 20` or `41 20` before the first BT random address is set | one 9-byte request on that device, which may ignore it or fail; no panic expected | log `[PATCH] Sent 0x2005 before …` (also printed once per HCI reset for the real controller, so not proof) |

Wi-Fi interface name: no code in B depends on "en0"; the four hits in the tree are comments. On this machine Wi-Fi is en1 (en0 is Ethernet).

Correction from the review: PR #42 is **not** an over-read fix on this tree; it adds SNAP and length sanity checks, and without
it a mis-detected offset passes a corrupt frame to net80211 (not reviewed).
Conditions: never co-load BlueToolFixup, MtkWirelessBT or MtkWirelessWifi with B; fallback args ready (`-mtknoawdl`,
`-smbtcompatoff`, `amtk_awdl_amsdu=0`); only keyboard and mouse on USB; confirm Wi-Fi (en1 on this machine) works before AirDrop.
Not verified: IOSkywalk enqueue semantics, IO80211Family's handling of the unsupported returns, installer scripts, firmware blobs,
v2.3.5 outside the diff.

## 12. Independent review of C′ and D (claude-fable-5-2, a second reviewer)

Source and read-only system reading, nothing changed or tested. `M` = MtkWireless `MtkMwx.cpp`, `A` = `AirportMtkAwdlInterface.cpp` at `424f976`.

**C′: GO with conditions.**
1. High (functional): the radio leaves 2 ms after the PM=1 null frame is *queued*; no TX status or ACK is checked (M:11172-11194, 11217-11218,
   11621-11626). Under upload the AP may not have heard it, and some APs disassociate. WIRELESS#1's mechanism is narrowed, not closed.
   `MTKAWDLInfraPSFailed` stays 0 in that case.
2. High (cost): with the arg and the AP on ch 52, AWDL is **entirely off** today (live: 0 ROC submissions, 0 grants), not "kept on the AP
   channel". C′ turns it into off-channel visits from boot on: one per 700 ms when idle (A:3775-3854), uncapped when busy (A:3805-3807),
   at most 300 ms each, with no minimum on-channel dwell found. Third-party: about 200 ms per visit and roughly half throughput on 1.1.2 (#11).
3. Medium (inferred): the PM flag can stay stuck; no watchdog (M:8522-8526 then marks every uplink frame PM=1 and the AP buffers downlink).
   Cleared by toggling Wi-Fi.
4. No panic or deadlock found. Scans and joins refuse off-channel; auto-reset clears the flag.
5. Channel 149 isn't blocked by the driver (static table, A:660 lists 6/44/149); whether macOS schedules it for DE is not established.
6. Third-party (#11): one spontaneous disconnect until reboot on 1.1.3 defaults; AirDrop at 1–2 MB/s.

Conditions: record the 1.1.3 baseline first with the arg set (speed, 2 min gateway ping, ioreg dump); AP stays on 52; test idle, AirDrop open, a
transfer, and an upload during AirDrop; stop and restore the arg on the signs above; no sleep/wake in that boot.
What to look for: wrong = `MTKWiFiRxDeauth`/`RxDisassoc` > 0; `MTKAWDLInfraPowerSave=Yes` with `MTKAWDLROCState` "idle" over several samples
(stuck); `MTKAWDLInfraPSSleeps` − `Wakes` > 1; `MTKAWDLInfraPSFailed`, `ROCPMBlocked`, `ROCResponseTimeouts`, `ROCSendFailed`, `ROCAbortFailed`,
`ROCRejected` climbing; `MTKWiFiFullResets`/`SEREvents` > 0; ping spikes of 150–300 ms every 0.7 s. Working = Sleeps ≈ Wakes,
`MTKAWDLROCGrants` ≈ `ROCSubmitted`, `MTKAWDLROCLastChannel` only 6 or 44, `MTKAWDLHostRole` = 2 near an iPhone, AirDrop both ways, deauth counters flat.
Check `MTKAWDLROCStateObservedAtUS` advances first (stale counters).

**D: NO-GO for now** (two-stack scope only). No static conflict with MtkWirelessWifi (PCI-only, no Lilu or MtkWirelessBT references, per-subsystem
resets). Blockers: (1) third-party, the MtkWireless maintainer attributes two panics to `com.arxusion.AirportMtkBtPatcher` (2026-11-23, version and
backtrace unknown); (2) the USB hook covers every USB device and keeps unsynchronised state. Also: a hard-coded fallback LE random address shared by all installs; `bluetoothExternalDongleFailed`/`bluetoothInternalControllerInfo` favour THIRD_PARTY_DONGLE while the patcher's
remap favours SRS_7922, and which wins isn't established (#43's reporter sees SRS_7922 while resetting both keys each boot); MtkWirelessBT's mSBC bridge and RPA
logic have no visible equivalent in the Airport pair. Disabling MtkWirelessBT and BlueToolFixup is mandatory: the two BT loaders share a class name and
match score, and both patchers route `_cs_validate_page`.

**What this means for B (Lead).** D's blockers 1 and 2, the shared address, the NVRAM question and the lost mSBC/RPA logic are properties of the **BT pair**, so B
has them too. Reviewer 1 rated B GO with conditions knowing finding 2 (medium) but not finding 1, the NVRAM question or the mSBC point. The
panic report predates v2.3.5 (**traced in section 13: one panic, v2.2.1, fixed in v2.2.2**); upstream closed BT panics #14–#16 and #18 (USB descriptor handling) in v2.2.2/v2.2.3, which **may** be the same
ones, not shown. The two verdicts on one BT pair differ, so whether B is still bootable is a decision for the Orchestrator and the owner.

## 13. v2.3.7-awdl-beta1 and v2.3.6 (published 2026-12-01 07:26Z), third review

**Delta.** Both tags are commit `a7c325fc2e77a7d758d414aab2941fc244fec012` (tree `2706895b…`). It is not a descendant of `a6e9098` (upstream rebased
#44; merge base `9bc7ad0`), but the trees differ only in: PR #42's 21 lines in `MtkMwx.cpp` `mt7921_mac_fill_rx` (MSDU length 8–2304 and
LLC/SNAP check, bounds first; non-SNAP subframes are dropped), version numbers, tests, docs and the installer's boot-arg injection.
`bluetooth/` differs only in the default version string, so v2.3.7 **does not change** the USB hook, the id remap, the fallback address
or the missing mSBC/RPA logic. No kext writes NVRAM keys.

**Binaries: all four official Tahoe executables are byte-identical to our rebuild** (so are the BT kexts' and v2.3.6's Info.plists; v2.3.7's Wi-Fi plist differs from v2.3.6's only in the version), so use the official zips.

| File | SHA-256 (executable) |
|---|---|
| AirportMtkWlan 2.3.7 (zip `92af063d…`) | `3fa764376acead433837481ef43a3550760f56cd36309ac97e919af375e63f75` |
| AirportMtkBtFw 2.3.7 (zip `186a44de…`) | `d1d9c290b0e3762d71444f4b9d65fe1d912b5d06154858697b0edf650418a56b` |
| AirportMtkBtPatcher 2.3.7 (same zip) | `0ed7a8c41197d6be78f8a2224e13fe45e02fbe1838c2f5c050fdba815fbb5650` |
| AirportMtkWlan 2.3.6 Wi-Fi-only (zip `3378f6a1…`) | `82a49d8797fe2bee262b2da99c05bacd58651b283ac7692d2e3d72f9c85fcdec` |

The BT executables differ from B's in 17 bytes each (version and UUID by size and source; not mapped byte by byte). Undefined symbols of the Wi-Fi kext are the same
as B's. Host tests: 42 of 42 Python tests pass; `grab-logs-test.sh` and `scan/run.sh` were not run. Kext sets: `temp/kextset/B7`, `temp/kextset/W236` (not in git).

**The panic report is traced.** The public log attachment in MtkWireless#11 holds **one** AirportMtkBtPatcher panic (the second file is a copy of it):
`IOGMD: not wired for the IODMACommand`, task usbaudiod, **AirportMtkBtPatcher 2.2.1** on IOUSBHostFamily. It's the signature of Arxusion#16, fixed by
`f8de2e3` (in v2.2.2); `complete()` was moved after the request in `b06e039` (v2.2.3, for the hang in #14). Both are in B and v2.3.7. Another panic in
that bundle is Lilu's "short jump type on a multiroute function", no plugin named; loading two BT patchers fits it (inferred).
So this report no longer speaks against v2.3.7. The fix isn't tested here; the code path that panicked (usbaudiod) also exists on this machine.

**Third review (claude-fable-5-2, reading only): is there lasting harm that a panic, the USB rollback and a full power-off don't cover?**
No evidence of any. B7 **GO with conditions**, W7 **GO with conditions** (lower risk); v2.3.6 the same with less risk.

| Area | Result |
|---|---|
| Chip | no eFuse, EEPROM or flash write in the kexts (only "EEPROM from eFuse" mode, `MtkMwx.cpp:7077`; no sender of eFuse access). Firmware goes to RAM. ASPM writes skip the AMD root port; FLR only on the Wi-Fi function, after two failed recoveries. Wedge (third-party #11): full AC removal |
| Apple's BlueTool/bluetoothd on the SRS path | `MtkLoadRomPatch` finds no `/etc/bluetool`. BlueTool's DFU update is skipped by the replaced path, the same string as today. bluetoothd's one "SFLASH" call site (`0x10060a650`, "Adding USB paired device") is for a device paired by cable; its effect on this class isn't resolved, so **connect no Magic device by cable** |
| USB storage | the hook acts only on class-out requests with data; bulk isn't hooked. Audio payloads are too short to look like an HCI command |
| Sealed system | page patches can't be written back (read-only sealed volume; inferred) |
| **Not covered** | silent kernel memory corruption before a panic (the hook's use-after-free, reviewer 1's double free). No evidence it happens; only a backup covers it |
| **Not settled** | whether bluetoothd rewrites pairing or controller preferences when the class changes |

**NVRAM and other state that could outlive a rollback**

| Key / file | Who writes it | Restore |
|---|---|---|
| `bluetoothExternalDongleFailed` | bluetoothd (`0x1001d1068`): 1 if the dongle class fails to start, else 0 | OpenCore deletes and re-adds it at each boot; or `sudo nvram bluetoothExternalDongleFailed=%00` |
| `bluetoothInternalControllerInfo` | same function, only if absent (it is present) | as above, by OpenCore |
| `24A6EDCB-EBB6-490B-A455-FC9E8FAB5366:BluetoothUHEDevices` and `:BluetoothInfo` | bluetoothd's setter `0x100266f51`; absent now, trigger unknown, **not** in OpenCore's Delete list | `sudo nvram -d <GUID>:<name>` |
| `boot-args` | config.plist | comes back with the rollback config |
| macOS files: `/Library/Preferences/com.apple.Bluetooth.plist`, `/Library/Bluetooth/`, `/Library/Preferences/SystemConfiguration/` | macOS | copy before the test |

`DisableVariableWrite` is on in our config, and per the OpenCore source it rejects non-volatile writes after boot, so macOS-side writes
should not reach flash (inferred; whether the live OpenCore behaves so wasn't measured).

**Contested points.** Unsynchronised hook state: bounded (handles < 8), worst case one wrong request. Async `complete()`: still open, frequency
unknown. THIRD_PARTY_DONGLE vs SRS_7922, mSBC/RPA, fixed fallback address: functional or privacy only; not settled by reading. Third-party:
on v2.3.5 two MT7921 reporters (#39, #43) and an MT7922 reporter (#43) used the pair; the first two called Bluetooth working or stable, and all still
lacked iPhone → Mac discovery (one had BlueToolFixup loaded as well, others no boot-args). No v2.3.7 report in the issues read (08:40).
MtkWirelessBT 1.1.3 hooks the same function but scoped to its device and with the balance done before forwarding, so it doesn't show the Airport hook is safe.

**Conditions (B7).** MtkWirelessWifi, MtkWirelessBT and BlueToolFixup disabled; both args with `=`; backup first; backup disks and the USB stick unplugged while B7
runs; rehearse F8 → stick once; no sleep, no warm restart, full power-off (PSU off ~30 s) between drivers; no vendor HID/RGB/firmware tools, no Magic device by
cable; short session, no important work open. "Unplug the USB audio device" can go (it may be on-board; the panicking path is the fixed one).
**Conditions (W7).** MtkWirelessWifi disabled (it shares class names `MtkMwx`, `MtkHalService`, `CTimeout` with AirportMtkWlan), no AirportMtk BT kexts, same power and backup rules.
Lilu routes are then the same as today. Whether a Wi-Fi FLR disturbs the BT core isn't known.

**Record before the boot (read-only, keep private, not in git):** `nvram -xp`; `kmutil showloaded --list-only | grep -Ei 'mtk|bluetool|lilu'`; `networksetup -listallhardwareports`;
`networksetup -listnetworkserviceorder`; `system_profiler SPBluetoothDataType SPAirPortDataType`; the count of DiagnosticReports; `tmutil listlocalsnapshots /`; copies of the files above.

**Open, only the hardware can tell:** how often HCI requests are async; which controller class wins; whether the args help; whether en1 and the Bluetooth address stay
the same; whether the pairings survive; whether F8 → stick works (its contents are only reported); v2.3.5 Wi-Fi code outside #44's diff and the firmware blobs (not read).

**Lead's verdict:** B7 (official v2.3.7) is bootable as today's supervised test, after T1; W7 is the lower-risk alternative. ADR-0002 stays proposed.

## 14. B7 on the hardware, 2026-12-01 (boot 16:55:26)

Owner's results as reported by the Orchestrator; log and ioreg facts read by the Lead (read-only). The PSU-off condition was probably not met and the stick was in for part of the boot. No panic,
no crash report and no stall in about an hour; that isn't proof of stability (section 10).

| Item | B7 | 1.1.3 |
|---|---|---|
| ch 52, `networkQuality` median of 3 (30 min uptime) | 95.0 / 42.4 Mbps, 360 RPM (runs: up 38.3–43.9, RPM 228–402) | 98.8 / 45.5, 377 |
| Tx rate, ping loss | 576 (MCS 5), 0 | 867 |
| Clipboard, Handoff, AirPlay | 10/10 both ways, OK, OK | OK |
| AirDrop, ch 52 | devices see each other, nothing arrives (expected, DFS) | same |
| AirDrop, ch 36 (80 MHz) | works both ways, "extremely slow": 155 B/s Mac → iPhone (1M bucket), 363 kB/s iPhone → Mac (20M bucket) | **T1 not run** |
| iPhone Bluetooth | iPhone sees the Mac, not the other way round, no connection | same class of failure |

**Channel question (read in the v2.3.7 source and the log).**
- The driver never leaves the infrastructure channel. `getAwdlChannel` (`MtkMwx.cpp:12202`) returns the AP's primary (36 is in `fixedScheduleChannel`), its announcements name that
  channel in **all 16 slots** (`AWDLLocalSchedule.hpp`, `buildFixedScheduleAt`), and each availability-window event reports it. There is no off-channel code. macOS's own sequence is stored
  (`setSequence`) but not followed.
- "Channel mismatch … got 36" is macOS comparing that report with its schedule. Since 17:50: expected **0** 3,664 times (72 %), **44** 1,077 (21 %), **6** 331 (7 %). Zero-slots are
  not a rendezvous, so most of these lines don't mean a missed meeting; only about 28 % are windows where a real Mac would be on 44 or 6. Besides, macOS logs "mismatch of channel sequence with
  firmware, force to program …" on every state change (about 350 times).
- "The peers rarely meet" is only partly right: the iPhone's last schedule was `36,36,149,0,0,0,0,36,6,36,44,36,0,0,0,36`, so it spent **6 of 16 slots (38 %) on our 36**. The
  radio link in those slots is good: 41 of 1,940 unicast frames failed (2 %), HE 80 MHz active. The loss is airtime and latency (data held outside the peer's
  slots, 32 pauses, 3 link-downs "sync disabled"); which part dominates isn't shown. The TX held back count was 5,184.
- **Can it follow the sequence inside the 80 MHz block? Not as it is** (inferred from 802.11, not tested): on an 80 MHz channel with primary 36, a 20 MHz frame on primary 44 is neither
  sent nor decoded; that needs a channel change, so an off-channel visit with the AP told to buffer, like for channel 6 or 149. Wide frames on the whole block could overlap, but
  discovery is 20 MHz.
- **A primary of 44 isn't a requirement** (36 works, as seen). It would line up with macOS's 44-slots and probably with more of the iPhone's, a modest gain, and the router can't set it.
  Off-channel is the real fix.

**The two bluetoothd exits (17:34:43 and 17:35:13): explained by the log.** Both are bluetoothd restarting itself, so there's no crash report:
`BD_VSC_ENA_WBS timedout waiting for controller`, then `Bluetooth error - restarting {reason=3602, context="BD_VSC_ENA_WBS"}`.
1. 17:34:23 AirPods connect; HFP chooses **mSBC** ("Local and remote supports WBS").
2. 17:34:26 the Phone app starts; 17:34:28 "outgoing alert": **an outgoing call**, audio through the AirPods (SCO, AudioIO 16 kHz). The vendor command is sent; the answer is logged as too short (`SubOpcodeChecker[0xFDD0]`, link to the WBS command inferred).
3. 15 s later the timeout and the restart. At 17:34:58 the same again (Phone app again, call still "outgoing alert"), at 17:35:13 the second restart. **2 of 2 attempts failed**; no SCO route was started before 17:34 or after 17:35 in this boot (17:21–17:22: AirPods connected, mSBC chosen, no stream).
- The STATUS 712 lines just before are a `ModeChange` (sniff), not the cause.
- **On 1.1.3 this doesn't occur:** with chip class 0 HFP chose CVSD (one entry at 08:29), and the WBS gate isn't passed. B7's SRS_7922 identity passes it (chip id 4000 is inside the accepted range), while neither the MT7922 firmware nor the AirportMtk pair
  answers the WBS command. This is the missing mSBC logic from reviewer 2, with a concrete effect. MtkWirelessBT handles that gate itself and opens it only when its own bridge is ready.
- So the remap also answers "which class wins": **SRS_7922**. No `BluetoothUHEDevices`/`BluetoothInfo` NVRAM keys have appeared, and the two other keys are unchanged in presence.
- **Conflict with "AirPods + mic OK":** the log has no successful AirPods SCO session in this boot. The microphone check may have used another input, or another path than SCO; not settled. Re-test deliberately (below).

**Verdict on B7 (Lead):** Wi-Fi is usable and within the limits, AirDrop on ch 36 works but is too slow for use, and Bluetooth has a reproducible fault: a call through the AirPods (probably any HFP microphone use)
kills Bluetooth for every device, about 15 s later, again at each try. This meets the abort criterion (bluetoothd pid changes). Recommendation: don't adopt; keep it only as long as the owner
doesn't need the AirPods microphone.

**What to test next (one variable each, no new build):**
1. While B7 still runs (2 min): AirPods connected, use their microphone for 30 s (Voice Memos, input = AirPods). Expected: bluetoothd's pid changes after 15 s. That confirms or kills the finding.
2. 1.1.3 on ch 36. **T1 as planned (arg kept) may say nothing on primary 36** (code reading, MtkWireless `424f976`): with `amtk_awdl_offchan=0` a visit to any channel but the AP's is refused
   (`MtkMwx.cpp:11620`) and windows on other channels are treated as idle (`AirportMtkAwdlInterface.cpp:2533`); its own schedule is 6/44/149 (`:660`), so 36 is used only if the
   macOS or peer schedule contains it. T1 was designed for an AP on 44, which this router can't set. A failure of T1 on 36 would therefore not show that 1.1.3's AWDL is broken.
   A success would be informative, and the rollback boot needs no extra boot.
3. **C′** (arg removed), the better comparison with B7: first as reviewed (AP on ch 52, own baseline). C′ with the AP on 36 is the direct comparison with B7's AirDrop numbers, but the review covers
   ch 52 only; the code path is the same (off-channel visits from the AP's channel), so a short re-check is enough.
4. W7 (v2.3.7 Wi-Fi + today's BT) isn't worth a boot for AirDrop: same Wi-Fi code, so the same speed.
5. `2a9f051` (off-channel branch on the older base `9bc7ad0`, +14,171/−900 lines in 91 files against it, not merged with v2.3.7, unreviewed): needs a review and a build. Not now.

## 15. Path to "everything works" (2026-12-01, 18:30; nothing built or tested)

[o] = observed on this machine, [r] = read in source or the 25G241 x86_64 `bluetoothd`, [i] = inferred. 1.1.3 = MtkWireless `424f976` (Wi-Fi GPL-2.0-only: study-only; BT part declared GPL-3.0-only, no SPDX lines). 2.3.7 = AirportMtkWlan `a7c325f` (GPL-3.0 declared, per-file trace open). Efforts are rough guesses in Lead + Worker sessions.

| Feature | Code that already does it | What is missing | Small patch possible? | Own driver, effort | Evidence from the next boot (C′) |
|---|---|---|---|---|---|
| **AirDrop speed, incl. DFS AP** | **1.1.3** does off-channel visits from any AP channel, DFS included (arg removed = C′) [r]. `2a9f051` visits only 149 and 44 (6 is off by default), and **not from a DFS AP**: on one `sc_awdl_tx_channel` is 0, so its visit scheduler has no home channel [r]. 2.3.7: never [r] | 1.1.3: ACK check of the sleep frame, airtime cap (§12). `2a9f051`: DFS home, merge with 7 newer commits, review. 2.3.7: everything | 1.1.3: **no patch, only the boot-arg**; an ACK check would be a small private patch (study-only Wi-Fi code, can't enter our repo). `2a9f051`: DFS home is perhaps 10 lines in `getAwdlChannel`, but on top of a 14k-line unreviewed branch [i] | **W4–W6**: the real fix, 8–15 sessions [i] | §12 counters; MB/s of one 100 MB file each way; `MTKAWDLROCGrants`/`Submitted`, `LastChannel`; ping to the AP during the transfer; 30 min uptime speed |
| **AirDrop discovery and receive** | Both. B7: devices saw each other on 52 and 36 [o]; 1.1.3: discovery [o], receive untested off-channel | Receive needs a data channel, so it follows the row above [i]. Own-address BLE advertising depends on the BT stack | No separate patch known | W4–W6, W7 | Receive from iPhone three times, "Everyone" and "Contacts only"; `MTKAWDLHostRole` |
| **iPhone Bluetooth pairing** | None found | **The Mac does see the iPhone** [o, B7]: inquiry at 17:22:55 found it as `MobilePhone`, `Connectable`, EIR with Apple's vendor id. bluetoothd flags it `SameAccount Hidden BLEPaired CloudPaired` and logs "Unable to fetch cloud device". Settings hides `Hidden` devices, so it isn't listed [i]. So not a radio or scan problem. Whether a real Mac lists its own-account iPhone here isn't checked; it may be normal. Not settled: why the iPhone → Mac connection fails | Not yet: no defect located | W7/W8, unknown | With iPhone's Bluetooth page open: tap the Mac **on the iPhone**, note the time; keep `log` of bluetoothd for ±30 s (pairing, SSP, connection complete, disconnect reason). With T2 (HCI trace) if it fails. Also on 1.1.3 |
| **AirPods calls** | 1.1.3 has an mSBC bridge (GPL-3.0-only declared, Google libsbc inside), but only for USB 0489:e0cd and 13d3:3610 (`UsbMsbcScope.hpp`) [r]; ours (0489:e0e2) is not listed, so calls use 8 kHz CVSD. 2.3.7: no WBS/mSBC code at all [r] | **EFI's hypothesis is right in kind**: SRS_7922 (chip id 4000 [o]) passes the WBS gate (`0x100374238`), so bluetoothd sends ENA_WBS, which MT7922 doesn't answer properly. Chip 0 (1.1.3 class) fails the gate → CVSD. `bt_pcie_srs=1` as the cause: likely, not isolated | 1.1.3: **stay on CVSD (works)**. Later, for wideband: add our id to the one allowlist (`UsbMsbcScope.hpp`), a few-line private patch, MT7922 mSBC untested [i]; don't redistribute before the audit. 2.3.7: gate edit in the patcher (force false), small but still no wideband; the BT pair has no SPDX line on its patcher | W7 (gate) 1–2; mSBC via libsbc + transparent SCO 4–6 | First confirm `bt_pcie_srs` is absent from the C′ boot-args (it was in B7's). One 60 s call with AirPods; expect CVSD, pid of bluetoothd unchanged; log lines with "codec" and "ENA_WBS" (none expected) |
| **Continuity Camera** | n/a | VideoToolbox: HEVC decode yes, H.264 no [o] | Not Wi-Fi | GPU (M4) | none here |
| **Wi-Fi stalls** | none | Cause unknown (§10); two events on 1.1.3 [o], none in about 1 h on B7 (no proof) | No: no root cause | W4–W5 bring recovery and counters | If it stalls: **before** toggling, gateway ping, `netstat -I en1 -b` twice, `MTKWiFi*` ioreg twice; then toggle. C′ may add stalls of its own, so compare time and `MTKAWDLROC*` |
| **Rate 432/576 vs 867** | both link at 80 MHz | **The numbers measure different things** [r]: 2.3.7's `getRATE` returns the **last RX rate** ("firmware reports none"), else a fixed 1200; 1.1.3 returns the **TX** rate from the firmware's TX status (`ni_txmcs`). So "576 vs 867" isn't a regression by itself. Throughput is within the limits (95.0/42.4/360 vs 98.8/45.5/377 [o], WAN-limited) | Not needed. To settle it: LAN `iperf3` both ways | — | LAN iperf3 up and down, 1.1.3 vs B7; don't compare the Settings rate |

**Corrections to §14.** (a) The log line "WBS / mSBC for HFP disabled by defaults write" isn't a default, ours or anyone's: it is printed whenever the HFP-WBS feature is off, here by the chip gate (`0x10054f9b2` tests feature 6 and logs on any false result [r]; that the feature ends in the chip gate is [i]). (b) `DisableWBS` (domain `com.apple.MobileBluetooth.debug`, dictionary `HFP`) isn't usable as a mitigation by itself: the gate function reads it only if `os_variant_has_internal_diagnostics("com.apple.bluetooth")` is true [r, `0x100412880`, `0x365c44`]. A second site (`0x100555473`) reads `DisableWBS` and `DisableUWBS` without that check and skips a WBS-enable call only if both are set [r], but leaves the codec choice; untested, not recommended. (c) The gate is at `0x100374238`; `0x100374738`, named in MtkWireless's comment, is another function here.

**What "everything" realistically needs.** No published kext set has it all: the AirportMtk line has better iPhone-class BLE but no DFS/off-channel AWDL and breaks AirPods calls; MtkWireless has off-channel AWDL from DFS and safe calls but weaker BLE. Combining MtkWireless Wi-Fi with the AirportMtk BT pair (set D) is NO-GO (§12) and still breaks calls. **C′ is the best complete set today**; the rest is own driver (W4–W8).

**Top 3 steps**
1. **Run C′ on ch 52** (§12 conditions) and collect the column above: AirDrop both ways with MB/s, one 60 s AirPods call, iPhone-side pairing attempt with the time noted, LAN iperf3, 30 min uptime. No new build. The result decides whether "daily set" = C′.
2. **Find the pairing failure before any BT patch**: the iPhone → Mac attempt on C′ (and T2 HCI trace only if the log doesn't say). If wideband calls matter, ask for a license audit of MtkWirelessBT, then a one-change private build with our USB id, on its own boot and review.
3. **Give ADR-0002 an answer and start W4–W6 (own off-channel AWDL, DFS home, ACK-checked visits)**; don't invest in `2a9f051` unless the AP can stay on a non-DFS channel, since it can't leave a DFS AP. Read its scheduler and C′'s counters as input only.

## 16. Why AirDrop on C′ is slow and decays (2026-12-01, boot 18:24:54, AP on ch 100)

Read-only: source `424f976`, system log 18:30–18:38, the live ROC trace (32 entries, 30.6 s) and the counter files. M = `MtkMwx.cpp`, A = `AirportMtkAwdlInterface.cpp`. [o]/[r]/[i] as in §15. Owner decision of today: own driver (ADR-0001 C); these are requirements for it.

1. **`RxFillFail` is not a refill failure.** It counts frames the RX-descriptor parser refuses (M:2506-2513 → `rxd.rs` `parse`: ICV, FCS, A-MSDU, length …) plus DMA drops (M:4566, 4624, 4647). Real refill errors (`mwx_queue_fill`, M:3965) are only printed, not counted. [r]
   It is mostly other networks' traffic [i]: AWDL opens the RX filter for other BSSs and other unicast (M:11534-11545, mask M:10777). The counter of refused frames *addressed to us* is 1 (`JoinRxHalDropAmsdu`), ICV and other 0, against about 9,000 [o]; whether frames to the AWDL address count as "to us" in that field isn't shown. `RxWrongBSS` grew alike (276 → 7,975) [o]. System mbufs: 526 of 4,940 2 KB clusters in use [o]. The drop reason itself isn't in the log (only the first 64 are printed, none kept). So starvation of RX isn't supported, and a patch for it wouldn't help.
2. **macOS never leaves "Low Power" during the transfer** [o]: duty cycle 22 %, sequence `[100 0 44 0 0 0 0 0 6 0 44 0 0 0 0 0]` in every second of 18:31 and 18:33 at 0.5–0.7 MB/s. `monitorAWDLDataMode … Tx:0 Rx:0 … indatamode 0`, `packet counts: I0 Q0 O0` and `HasActAirDrop 0` at the sampled times, while the driver delivered 100,000+ data frames. So IO80211Family doesn't see the traffic; that this is why it never enters a data mode is [i]. Which call feeds those counters is W2/W5 reverse engineering.
   Slot 0 = 100 is refused (DFS), so data has about two 66 ms windows on 44 per second, **about 13 % of airtime**. The driver's own remedy (dense presence) is refused when the AP is on another channel (`awdlDensePresenceAllowed`: `!infra || infra == channel`) [r]. Windows are 20 MHz, at most 156 Mbps PHY (`mwx_awdl_phy`, 80 MHz receives nothing with this ROC request) [r]. 13 % of 156 Mbps ≈ 2.5 MB/s gross, so 0.5–0.7 MB/s is the expected order [i].
3. **Each visit costs the AP about 200–240 ms for a 66 ms window** [o, trace]: firmware grants the ROC a **median 139 ms** after the request (29 grants, 134–159 ms), the null frame with PM=1 goes out 3 ms earlier. PM=1 → window end: 202–236 ms. Channel 6 (one 66 ms window, no peer data expected there) costs as much as 44. That matches the ping (avg 49, max 414 ms) [i]. So the dwell is bounded by the window (ROC aborted after it), not by the 300 ms cap; the waste is the grant latency. The grant value is a property of the firmware's ROC path as this driver requests it; whether other requests are faster isn't shown.
4. **Decay** [o for the correlation, i for the cause]: while 0.5 MB/s flowed the Mac followed the iPhone as master. At 18:34:17, 18:37:05 and 18:37:17 IO80211 removed the iPhone (no action frames for 6.2–6.7 s). In 18:34:40–18:35:20 and from 18:36:50 the Mac was its own master (38–55 of 62–65 windows per 20 s), and sockets went inactive; data dropped to 0–30 kB/s. Peer lost → cache and block-ack state torn down (`UnknownPeer` 7 → 260, `TxBALost` 6 → 20, `ClockReacquires`), AirDrop restarts from a low point. Why the action frames stop being heard isn't settled: candidates are the RSSI gate at −70 dBm (A:650, 3162; 231 refused, the iPhone reported −45 … −55 so probably other devices), missed windows (19 of 95 AW starts skipped per 20 s), and the iPhone moving its schedule. 18:36:01–18:36:40 slowed already before the loss (314 → 102 kB/s), unexplained.

**Does a small patch reach a real Mac's level? No** [i, from 2 and 3]. Needed together: traffic accounting towards IO80211 so macOS picks a data schedule; a fast channel move instead of a 139 ms ROC grant (a third-party branch switches channel directly and calls it about 9 ms per move, `MtkMwxOffchannel.hpp`, not measured by us); 80 MHz windows; ACK-checked power save; DFS home. Each touches the radio scheduler. A one-line idea (`amtk_awdl_dense` while the AP is elsewhere) would raise AirDrop by taking far more airtime from Wi-Fi, i.e. the opposite of the goal. **No interim patch is proposed**, also not for `RxFillFail` (nothing to fix). On DFS/Auto the choice until our driver exists is: C′ (AirDrop about 0.5 MB/s, pings up to 400 ms while AWDL is active) or 1.1.3 with the arg (no AirDrop, clean Wi-Fi).

**Requirements for our driver:** (R1) report AWDL RX/TX to IO80211 per availability window; (R2) channel move ≤ 10 ms, measured, with a firmware path that isn't ROC; (R3) leave only after the AP's ACK of PM=1 and return at window end; skip windows without a peer (ch 6 with none heard); (R4) all widths the window allows; (R5) home on any channel incl. DFS, never transmit AWDL on it unless allowed; (R6) keep the master clock through a missed window; (R7) separate counters for refill failure and refused frames, with reason; (R8) AWDL filter without other networks' data.

## 17. v2.4.0–v2.4.3 verdict (2026-12-07, root ownback/Ryzentosh#18)

Judged against v2.4.3 (`da2d60b`, released 2026-12-06), by code reading only: nothing built, downloaded or booted. Worker
claude-opus-5-5/high, spot-checked by the Lead (claude-opus-5-5/xhigh). [V] read in code, [I] inferred, [U] unknown.

**v2.4.0 relabels the v2.3.x driver [V].** From `v2.3.9-awdl-beta1` to v2.4.3 the driver source changes in four files (80 lines added,
31 removed):
- an MT7921-only AWDL VHT80 default (RZ616 is unchanged);
- a Sequoia-only role guard;
- a cold-boot retry on the patch semaphore that the Wi-Fi and BT cores share (it also handles the "patch already
  downloaded" reply);
- the BT patcher's short-jump guard.

Nothing touches the AWDL data path, the channel policy or the MAC path. Upstream moved the tag `v2.3.7-awdl-beta1` from
`a7c325f` (the code we booted as B7) to `55c1294`.

| Question | v2.4.3 | Against 1.1.3 on our AP (ch 100, DFS) |
|---|---|---|
| **Family AWDL data path (R-AWDL-DATA, #24)** | Its own Skywalk pools and queues, registered by the driver (`MtkAwdlInterface.cpp:2237-2288`). TX: `acceptTransmit` copies into its own buffer (`:1623`). RX goes into its own RX completion queue (`:1893-1903`). No `updateInterfaceDataStats` (by name, `_abi_0e28` or `0xe28`), no `inputPacket` call, no `cachePeer`; `setPEER_CACHE_CONTROL` only stores the request (`:207-210`) [V]. Whether the Family counts frames on that RX queue is the same open question as Apple's hand-off (RCA-24 §4) [U]. B7, which has the same data path, gave 155 B/s and 363 kB/s on ch 36 (§14) | **worse**: no AWDL at all on a DFS AP (next row) |
| **Channel sequence, DFS (R-AWDL-HOME, #1)** | Accepts any sequence (it checks the length only) and then ignores it. AWDL runs only on the AP's own channel, and only if that is 1–13, 36–48 or 149–165 and not DFS or passive (`MtkMwx.cpp:12255-12261`). TX refuses any other channel (`:12310-12315`). No off-channel visits (README:28) [V] | **worse** |
| **Private MAC (R-PMAC, #4)** | The same `planMacUpdate` as 1.1.3: kIOReturnBusy while up but not running, a radio restart while running (`WCL.hpp:19-28`, `AirportItlwmV2.cpp:1415-1449`); `setPRIVATE_MAC` unsupported; no mt76 four-command sequence [V] | same |
| **iPhone BT (#12)** | B7's code plus the crash guard. 0489:e0e2 is listed (AirportMtkBtFw Info.plist `:333`), reported to the system as SRS_7922 (13d3:3568). Patches BlueTool and bluetoothd in memory (ext scans, scan enhancements and Enhanced Connections 0x2043/0x2085 off; `MtkLoadRomPatch` 0x72 → 0). Sends a fixed LE random address if the host set none. Nothing about LE PHY updates or resolvable private addresses. Needs `bt_pcie_srs=1 bt-transport-override=0` (the WBS risk for AirPods calls, §15) [V] | unknown (B7 failed the same way) |
| **Parity** | `DisableIoMapper=true` and Lilu; BlueToolFixup and MtkWirelessBT must be removed; about 40 optional boot-args, two NVRAM keys, in-memory patches of bluetoothd and BlueTool, busy-wait retries up to 10 × 200 ms and 3 × 250 ms during attach [V] | — |
| **Licence** | The files that matter have no header, "All rights reserved", or "adapted from ForbiddenItlwm (GPL-2.0)" (`MtkAwdlInterface.cpp:2-3`). Only three trivial BT headers say GPL-3.0-only (`Hci.h`, `FwData.h`, `AirportMtkBtFw.hpp`) [V] | nothing copyable |

**Verdict.**
- Our driver: **no rebase, no cherry-pick of code.** Ideas to re-derive from primary sources:
  - the patch-semaphore and "already downloaded" retry, from mt76 (ISC), for W3;
  - two MT7922 HCI facts for W7/W8, read in upstream's code and unverified until our own trace [U]: 0x2035 is refused (0x42) before 0x2036, and 0x2043 is refused with 0x0C;
  - the e0e2 → SRS_7922 remap, only together with an answer on WBS.
- Interim EFI set: **keep 1.1.3.** On the owner's DFS AP, v2.4.3 can't run AWDL at all. Its "500 MB in under a minute"
  claim [U] would fit same-channel AWDL on a non-DFS AP, which ignores the Family's schedule; that isn't the parity
  target.
- #24 interim: the only measured lever stays option B of RCA-24 (`updateInterfaceDataStats` with real counts), on a base
  we can build.
