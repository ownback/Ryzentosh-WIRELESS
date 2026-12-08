# RCA #24: AirDrop is slow because the Family never sees AWDL traffic

Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24), root issue ownback/Ryzentosh#18.
Author: Project Lead, claude-opus-5-5/xhigh, 2026-12-07; revised after the Fable review of PR #25.
Status: **cause found** [V]: 1.1.3 never calls the awdl0 interface's per-frame hooks, which Apple's bus kext calls
([RE-W6](RE-W6-awdl-accounting.md)). That calling them makes Data hold on our chip is [I] until a W6 candidate.

Tags: **[V]** verified here (log, binary or disassembly on this machine), **[I]** inferred, **[U]** unknown.

## 1. Answer in short

1. **[V] The Family counted zero AWDL frames, and dropped Data mode each time.**
   - For AirDrop it entered Data twice: `PeerDataPathRequest` at 08:06:07 (a send) and 08:10:21 (during a receive).
   - Each time, its first `IO80211AWDLPeerManager::monitorAWDLDataMode` check, 1.0 s and 1.6 s later, printed
     `In AW: Tx:0 Rx:0 Prev Tx:0 Rx:0` and set `RptDataPathThres → Idle`, then `IdleTimeout → Low Power`.
   - The receive ran in Low Power.
   - All 355 checks in the 45-minute window read zero. 351 of them fall in an Infra Priority period at 08:36–08:39 (the
     AirPlay test), where the Family keeps the state for infra traffic anyway (`Ignore changing the state as infraPriority 1`).
     The other four: the two AirDrop entries, and two Data entries after a `ScanDone` (08:03:00, 08:39:13), also dropped
     by `RptDataPathThres`.
2. **[I] Zero counts are why Data drops.** The disassembly shows the check reads the two counters it prints [V], and the
   log shows the drop right after each zero line [V]. The decision logic itself wasn't traced, so the link is inferred.
3. **[V] 1.1.3 calls none of the interface entries that feed those counters.** It doesn't call
   `updateInterfaceDataStats`, `inputPacket`, `logSkywalkTxReqPacket` or `logTxPacket` (§2.3). It moves awdl0 traffic through generic
   Skywalk queues with its own callbacks and its own `output()`.
   - [V] What a counting driver does differently: Apple's x86 bus kext (AppleBCMWLANBusInterfacePCIeMac) calls the
     hooks once per frame from its Skywalk datapath. For awdl0 that is `inputPacket` in its RX ring drain and
     `logSkywalkTxReqPacket` in its TX submission queue (RE-W6 §6). The Family and IOSkywalk never call them for the driver.
4. **The refusal of sequences with the DFS home channel is a second defect.**
   - [V] The two Data sequences, with only 44 and 6, were never refused, and Data dropped on zero counts, not on a refusal.
   - [I] The refusal costs the home-channel slot (the Low Power sequence programs four slots, 100/44/6/44, so one of
     four; not measured) and forces a reprogram about once a second (#1, §4).

[V] On this machine the Family itself generated `[100 0 44 …]` with the DFS home channel in slot 0. [I] A Mac's driver
accepts that sequence (MobiCom'18 measurements, as cited in ownback/Ryzentosh#18). DFS is not why Data mode doesn't hold.

## 2. Evidence

### 2.1 What the Family logged

Bench, owner test 2026-12-07 07:00–07:45 UTC (08:00–08:45 local); logs local. Driver: MtkWirelessWifi 1.1.3, kext UUID
`DD49238F-34B6-3A0E-8DEA-CE3C1ABE6402`, binary sha256 `e7ec7308…a397d`. Family: IO80211Family 1200.13.1, UUID
`4184F404-9547-3499-A311-C1920829EA25`, the same binary as the 25G241 KDK (sha256 `df32ae4a…cbc9`).

Source: `log show --predicate 'process == "kernel" AND senderImagePath CONTAINS "IO80211"'`, 84,625 lines. Every count below is a
`grep -c` of the quoted text in that file, except the sharingd row (`log show --predicate 'process == "sharingd"'`, same window).

| Signal | Count or value | Reading |
|---|---|---|
| `monitorAWDLDataMode … In AW: Tx:0 Rx:0 Prev Tx:0 Rx:0` | 355 of 355; all `indatamode 1`, 351 with `infraPriority 1` (08:36–08:39) | The check runs only in a data state, and it never saw a frame |
| Data entries (`sc:Data and force:YES`) for AirDrop | `PeerDataPathRequest` 08:06:07 and 08:10:21; first check 1,006 ms and 1,556 ms later; then `RptDataPathThres sc:Idle` | Data dropped at the first check both times |
| sharingd | `airdrop.send-start` 08:05:52, `send-finish` 08:06:10; receives monitored 08:08:04–08:12:05 | When the transfers ran |
| Schedule programming (`AWDL ON: … <state>` lines) | Low Power 362, Idle 35, Infra Priority 31, Discovery 19, **Data + Infra Idle 6**, Scan + Data 4 | Data never holds |
| `AWDL on for more than 30 seconds with no TX (…) or RX (…)` | climbs from 35 s to 2,236 s through both transfers (08:41:22); resets once (35 s at 08:42:15), ends at 178 s | [I] a second view of the same missing counts |
| Peer cache | `Add cache indication … CPC 1 peer VALID` at 08:06:07 and 08:10:20, deleted 3–4 s later; `cpc 1` in both Data checks. State dumps: 417, 354 with a peer, `cached:1` in 1 | The Family did cache the peer. [I] It removed it because Data dropped (the deletes come ~2 s after the drop; the first also ~1 s after `send-finish`) |
| `Couldn't set channel sequence! … (Low Power)` / `(Infra Priority)` | 1,807 / 186 (1,993 in all); 1,955 `mismatch of channel sequence with Firmware, force to program …` lines | 1.1.3 refuses sequences that contain channel 100 |
| `Couldn't set channel sequence` for Data, Discovery or Idle | 0 | Those sequences hold only 44 and 6 |

The refusal comes from 1.1.3 `v1.1.3`/`424f976`. `MtkMwx.cpp:11252-11260` (`awdlChannelAllowed`) excludes DFS and passive
channels, and `AirportMtkAwdlInterface.cpp:3586` refuses the whole sequence if any channel isn't allowed. [V]

### 2.2 Who writes the counters (25G241 IO80211Family, x86_64; disassembly local)

- **Reader [V]:** `monitorAWDLDataMode` reads two `uint32` fields of the peer-manager state (through `this+0x18`): rx at +0x79c
  and tx at +0x7b0. These are the `In AW: Tx:%u Rx:%u` values.
- **Writers.** The only counting stores (`inc`/`add`, or a copy of a count, to +0x79c or +0x7b0) found in the Family's
  x86_64 `__text` with `otool -tV` [V]. Three other `mov` stores hit those displacements: `IO80211PeerManager::initWithInterface`
  (+0x79c) and `clearTxStatusForDps` in `IO80211PeerManager` and `IO80211PeerMonitor` (+0x7b0), [I] init, clear or another object.
  - tx: `IO80211PeerManager::skywalkLogTxPacket`, `::preQueuePacket`, `::getUnicastPackets`, and `::updateLocalCounters`
    (copies `stats+0x08`);
  - rx: `IO80211PeerManager::skywalkInputPacket`, `::inputPacket`, and `::updateLocalCounters` (copies `stats+0x18`).

  Stores through a computed base wouldn't be found by this search.
- **Direct callers [V]:**
  - `skywalkInputPacket` ← `IO80211VirtualInterface::inputPacket` (slot 362, +0xb50) and the infra interface's `inputPacket`;
  - `skywalkLogTxPacket` ← `IO80211VirtualInterface::logSkywalkTxReqPacket` (slot 364, +0xb60),
    `IO80211VirtualInterface::logTxPacket` (slot 359, +0xb38) and `IO80211InfraInterface::logTxPacket`;
  - `IO80211PeerManager::getUnicastPackets` ← `IO80211AWDLPeerManager::getUnicastPackets`;
  - `updateLocalCounters` ← only `IO80211SkywalkInterface::updateInterfaceDataStats` (slot 453, +0xe28). That function also
    feeds the interface monitor (`recordInterfaceTxRxCounts`, four TX-latency bin blocks of 0x140 bytes from +0x180) and
    copies `stats+0x30` → +0x790 and `stats+0xd8` → +0x794. The layout matches ax210's 25G332 notes (§2.4).
- **Indirect callers [V]** (RE-W6 §2):
  - In the Family, no function calls the interfaces' +0xb50, +0xb60, +0xb38 or +0xe28, and no table other than the
    vtables, and no `leaq`, takes their address (x86_64 and arm64e).
  - Correction: `IO80211VirtualInterface::inputPacket` does reach the peer manager's `inputPacket` (+0x230) by a
    load-then-jump, but only for role 7 (generic peer manager). awdl0 is role 6.
  - The `getUnicastPackets` chain starts at the exported `dequeueTxPackets`, which nothing in the Family or Apple's x86
    kexts calls.
- **Apple's x86 driver** (AppleBCMWLANCoreMac, 25G241 KDK):
  - [V] `updateInterfaceDataStats` appears only as an inherited vtable entry in seven interface classes. There is no
    relocation in `__text` or `__got`, no `+0xe28` displacement, and no call at +0xb50 or +0xb60 on an interface.
  - Its two calls through +0xb38 (`watchdog`, debug `cmdStopDataPath`) and its calls through +0xb50 and +0xb60
    (`fetchAndUpdateRingParameters`, 0x57c0b, 0x57c45) each pass one integer to the object at core+0x128→+0x1530 [V], so
    [I] another class (the bus layer), not the interface hooks.
  - [V] Its awdl0 frames move through its own Skywalk queue subclasses (`AppleBCMWLANSkywalkTx/RxSubmission/CompletionQueue`),
    so owning the queues is Apple's model too.
  - [V] Its frames get counted by its bus kext AppleBCMWLANBusInterfacePCIeMac, which calls +0xb50, +0xb60, +0xb38
    and +0xb40 from its Skywalk datapath. For awdl0, RX goes through `rxCompRingDrain` on the frame's role-6 interface,
    and TX through the TX submission queue with `isUnicast` from the destination (RE-W6 §6).
  - arm64e: the Family's side is the same (RE-W6 §5); the arm64e bus kext wasn't read.

### 2.3 What 1.1.3 does (binary, and study-only source)

- [V] In the 1.1.3 binary, `updateInterfaceDataStats`, both `inputPacket`s, `logSkywalkTxReqPacket`, both `logTxPacket`s
  and `logTxCompletionPacket` occur only as vtable entries (relocations in `__DATA,__const`). The slot-453 entry sits at
  +0xe28 in both `AirportMtkSkywalkInterface` and `AirportMtkAwdlInterface`. None of the binary's indirect calls uses
  +0xe28, +0xb50 or +0xb60 (Fable re-checked all 1,898), and no instruction uses +0xb38 or +0xb40 at all.
- [V] `AirportMtkAwdlInterface::createDataPath` (`:188-236`) creates generic `IOSkywalkPacketBufferPool`s and queues
  (`::withPool` with its own callbacks, `:216-218`). Its submit callback copies each packet into an mbuf and sends it with
  the driver's own `output()` (`:425`).

### 2.4 The ax210 project measured the same symptom

[kevineduardo/ax210-airdrop-awdl-hackintosh](https://github.com/kevineduardo/ax210-airdrop-awdl-hackintosh) @35299f9,
`docs/reference/io80211-driver-contract.md` §2 (MIT; its driver code is GPL-2.0 and study-only, so only facts are used).
- Same symptom on an Intel AX210 (AirportItlwm fork, 25G332): Low Power 3/16, `In AW: Tx:0 Rx:0`, ~0.35–0.45 MB/s.
- Calling `updateInterfaceDataStats` once per slot with the real frame counts gave `RptDataPathThres sc:Data`, 11–12 of 16
  slots, and ≥1 MB/s.

## 3. Fix options

| Option | What | Parity | Status |
|---|---|---|---|
| A. Our driver (W6) | Our datapath calls the awdl0 hooks once per frame, as Apple's bus kext does (R-AWDL-DATA), so Data holds for a transfer | Apple's model | Hooks known (RE-W6); argument layouts open |
| B. Data-stats report | The driver keeps its own awdl0 path and calls `updateInterfaceDataStats` with real counts once per slot (ax210's fix) | A bridge: Apple's x86 driver doesn't use +0xe28 (arm64e [U]) | **Rejected for the interim** (Orchestrator, 2026-12-07): a 1.1.3 patch would be a GPL-2.0-only fork we'd have to ship, and ~1 MB/s is far from a Mac |
| C. AirportMtkWlan v2.4.x | Upstream claims two-way AirDrop on RZ616 | — | **Decided: no** (RB-W2 §17). The same own-queue data path, and no AWDL at all on a DFS AP |

Decision (Orchestrator, 2026-12-07): no interim driver patch, and 1.1.3 stays. The fix is A in RyzentoshWireless.kext.
Release-note line until then: "AirDrop works but is slow (~0.3 MB/s) until RyzentoshWireless's native AWDL data path (W6)".

## 4. Still open

- **The hand-off: answered** in [RE-W6](RE-W6-awdl-accounting.md), including Apple's awdl0 RX and TX paths. Left for
  the W6 design: the `packet_info_tag` and `PacketSkywalkScratch` layouts, and (at runtime) whether the iPhone
  resolves as an AWDL peer, since RX without a peer is dropped uncounted.
- How much the refused home-channel slot costs once Data holds: measure on ch 100 before and after the fix (#1 slot-split
  test).
- The Infra Priority sequence (78 % infra) is also refused. A fix has to make it stick too.
- Throughput ceiling: ax210 reached ≥1 MB/s with B, and a Mac does far more. The pass bar stays a real Mac on the same AP
  (ADR-0001 §Consequences).
