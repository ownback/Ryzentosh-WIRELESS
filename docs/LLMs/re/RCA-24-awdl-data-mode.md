# RCA #24: AirDrop is slow because the Family never sees AWDL traffic

Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24), root issue ownback/Ryzentosh#18.
Author: Project Lead, claude-opus-5-5/xhigh, 2026-12-07. Status: root cause found, verified on 25G241; fix not tested yet.

Tags: **[V]** verified here (log, binary or disassembly on this machine), **[I]** inferred, **[U]** unverified.

## 1. Answer in short

AWDL needs two things from a driver to leave its Low Power schedule (3 of 16 slots): the Family has to see AWDL data
frames, and it has to be able to program the channel sequence it picks. MtkWireless 1.1.3 fails both on this machine.

1. **The Family counts zero AWDL frames during a 102 MB AirDrop [V].** `IO80211AWDLPeerManager::monitorAWDLDataMode`
   printed `In AW: Tx:0 Rx:0 Prev Tx:0 Rx:0` in all 355 of its lines during the owner's test. So 1 s after the peer asks
   for data (`PeerDataPathRequest → Data`), the data-path threshold check sees nothing and drops the schedule
   (`RptDataPathThres → Idle`, then `IdleTimeout → Low Power`). The transfer then runs at Low Power duty, ~0.3 MB/s.
2. **Why the counts are zero [V]:** on 25G241 those two counters are written only by the peer manager's own per-packet
   functions (its RX and TX paths) and by `updateInterfaceDataStats`. 1.1.3 reaches none of them. It moves awdl0 traffic
   through generic Skywalk queues with its own callbacks and its own `output()`, and it never calls the Family's RX entry,
   its TX-log entry or the stats slot.
3. **The channel-sequence rejection is a second defect, not the cause of the speed [V]/[I].** 1.1.3 refuses every sequence
   that contains the AP's channel (100, DFS): Low Power 1,788 times and Infra Priority 185 times in 45 minutes. The Data
   sequence holds only channel 44 and 6, and is never refused. So the rejection doesn't stop Data mode. It costs the
   home-channel slot and forces a reprogram every second (#1, §4).

DFS is not why Data mode doesn't hold. A real Mac includes the infra channel, DFS too, in its sequences (#18, MobiCom'18).

## 2. Evidence

### 2.1 What the Family logged (bench, owner test 2026-12-07 07:00–07:45 UTC, logs local)

Driver: MtkWirelessWifi 1.1.3, kext UUID `DD49238F-34B6-3A0E-8DEA-CE3C1ABE6402`, binary sha256 `e7ec7308…a397d`. Family:
IO80211Family 1200.13.1, UUID `4184F404-9547-3499-A311-C1920829EA25`, the same binary as the 25G241 KDK
(sha256 `df32ae4a…cbc9`). 84,625 IO80211 kernel lines in 45 minutes.

| Signal | Count or value | Reading |
|---|---|---|
| `monitorAWDLDataMode … In AW: Tx:0 Rx:0 Prev Tx:0 Rx:0` | 355 of 355 lines | The Family never saw an AWDL frame |
| `AWDL on for more than 30 seconds with no TX (…) or RX (…)` | climbs from 35 s to 2,236 s without a reset, through the whole transfer | Same, from a second counter |
| AWDL state dumps | Low Power 2,192, Infra Priority 220, Discovery 67, Idle 56, Scan + Data 10, **Data 6** | Data mode never holds |
| `PeerDataPathRequest sc:Data`, then 1 s later `In AW: Tx:0 Rx:0 … cpc 1` and `RptDataPathThres sc:Idle` | at 08:06:07–08:06:08 local | The threshold check drops Data because the counts are zero |
| `HasActAirDrop` | 0 in 2,472 lines, 1 in 4 | AirDrop activity not recognised |
| AWDL peer cache in state dumps | `peers:1, cached:0(0)` in 352 of 355 | The Family never put the peer in its firmware peer cache (it does that from its own TX path) |
| `Couldn't set channel sequence! … (Low Power)` / `(Infra Priority)` | 1,788 / 185, each followed by `mismatch of channel sequence with Firmware, force to program …` | 1.1.3 refuses sequences that contain channel 100 |
| `Couldn't set channel sequence` for Data, Discovery or Idle | 0 | Those sequences hold only 44 and 6 |

### 2.2 Who writes the counters (25G241 IO80211Family, x86_64, read with otool on the bench; the disassembly stays local)

- `monitorAWDLDataMode` reads two `uint32` fields of the peer-manager state: rx at +0x79c and tx at +0x7b0. These are the
  `In AW: Tx:%u Rx:%u` values. [V]
- In the whole Family, only these functions write the two fields [V]:
  - tx (+0x7b0): `IO80211PeerManager::skywalkLogTxPacket`, `::preQueuePacket`, `::getUnicastPackets`, and
    `::updateLocalCounters` (copies `stats+0x08`);
  - rx (+0x79c): `IO80211PeerManager::skywalkInputPacket`, `::inputPacket`, and `::updateLocalCounters` (copies
    `stats+0x18`).
- Callers [V]:
  - `skywalkInputPacket` is called from `IO80211VirtualInterface::inputPacket(IO80211NetworkPacket*, packet_info_tag*,
    ether_header*, bool*, bool)` (vtable slot 362) and from the infra interface's `inputPacket`.
  - `skywalkLogTxPacket` is called from `IO80211VirtualInterface::logSkywalkTxReqPacket`;
    `IO80211AWDLPeerManager::getUnicastPackets` calls the peer manager's `getUnicastPackets`.
  - These belong to the Family's own Skywalk data path: the driver hands RX frames to the virtual interface, and the
    Family queues TX per peer.
- `updateLocalCounters` is called only from `IO80211SkywalkInterface::updateInterfaceDataStats` (slot 453, vtable
  +0xe28). That function also feeds the interface monitor (`recordInterfaceTxRxCounts`, four TX-latency bin blocks of 0x140
  bytes from +0x180). Nothing in the Family calls slot +0xe28. Apart from tx/rx it copies other stats fields too, among
  them `stats+0x30` → +0x790 and `stats+0xd8` → +0x794. The layout matches the ax210 project's 25G332 notes (MIT,
  `docs/reference/io80211-driver-contract.md` §2). [V]
- Apple's x86 driver (AppleBCMWLANCoreMac, 25G241 KDK) references `updateInterfaceDataStats` only as an inherited vtable
  entry in seven interface classes: no relocation in `__text` or `__got` and no `+0xe28` access at all [V]. It also never
  calls `inputPacket` (+0xb50) or `logSkywalkTxReqPacket` (+0xb60) on an interface, directly or through the vtable [V]. Its
  awdl0 frames move through its own Skywalk queue subclasses (`AppleBCMWLANSkywalkTx/RxSubmission/CompletionQueue`) [V]. So
  owning the queues is Apple's model too. The counting happens on the Family's side of those queues: the peer manager's
  `inputPacket` and `preQueuePacket` have no direct caller, so they are reached through a vtable [I]. Which hand-off reaches
  them is open RE (§4). The arm64e AppleBCMWLANCore wasn't readable with the bench's otool [U].

### 2.3 What 1.1.3 does instead (binary and study-only source)

- In the 1.1.3 binary, `updateInterfaceDataStats`, `IO80211VirtualInterface::inputPacket`, `IO80211InfraInterface::inputPacket`
  and `logSkywalkTxReqPacket` occur only as vtable entries (relocations in `__const`). The relocation for slot 453 sits
  at +0xe28 in both `AirportMtkSkywalkInterface` and `AirportMtkAwdlInterface`. No code calls `+0xe28` or the
  `inputPacket` slot (`+0xb50`). [V]
- The source matches the binary [V]. `AirportMtkAwdlInterface::createDataPath` creates generic `IOSkywalkPacketBufferPool`s
  and TX-submission, TX-completion and RX-completion queues (`::withPool` with its own callbacks). Its submit callback copies
  each packet into an mbuf and sends it through the driver's own `output()`. Whatever path the Family counts on, these
  frames bypass it (the counters stay 0), and the peer cache stays empty too [V for the effect, I for the exact point of
  bypass].

### 2.4 The ax210 project measured the same mechanism

Same symptom on an Intel AX210 (AirportItlwm fork): Low Power 3/16, `In AW: Tx:0 Rx:0`, ~0.35–0.45 MB/s. Calling
`updateInterfaceDataStats` once per slot with the real frame counts gave `RptDataPathThres sc:Data`, 11–12 of 16 slots, and
≥1 MB/s (ax210 `docs/reference/io80211-driver-contract.md` §2, MIT). Its driver code is GPL-2.0 (study only); only the facts
are used here.

## 3. Fix options

| Option | What | Parity | Cost |
|---|---|---|---|
| A. Our driver (W6) | awdl0 queues wired the way AppleBCMWLANCoreMac wires its Skywalk queue subclasses, so the Family's peer manager counts every frame. The counters, the peer cache and `HasActAirDrop` then work as on a Mac | **Apple's model** (AppleBCMWLANCoreMac never touches slot +0xe28) | Part of W6; needs RE of the RX and TX hand-off first (§4) |
| B. Data-stats report | The driver keeps its own awdl0 path and calls `updateInterfaceDataStats` with the real counts once per AWDL slot (ax210's fix) | **Rejected for the interim** (Orchestrator, 2026-12-07): Apple's driver never touches +0xe28, so feeding counts to force Data mode is a workaround; a 1.1.3 patch would be a GPL-2.0-only fork we'd have to ship; ~1 MB/s is far from a Mac | — |
| C. AirportMtkWlan v2.4.x | Upstream claims two-way AirDrop on RZ616 | Depends on what it does: verdict pending (#18 step 3) | Rebase or candidate; see that verdict |

Decision (Orchestrator, 2026-12-07): no interim driver patch. 1.1.3 stays, and v2.4.x is no better (RB-W2 §17). The fix is
A in RyzentoshWireless.kext (R-AWDL-DATA). Release-note line until then: "AirDrop works but is slow (~0.3 MB/s) until
RyzentoshWireless's native AWDL data path (W6)".

## 4. Still open

- How much the refused home-channel sequence costs once Data mode holds. Measure it on the same AP channel 100, before
  and after the fix (the #1 slot-split test).
- The Infra Priority sequence (78 % infra) is also refused. During an AirDrop with infra traffic that is the state a Mac
  uses (ax210 §3), so a fix has to make the Family's Infra Priority sequence stick too.
- The hand-off of Apple's native path (A) is not reverse engineered yet. Find the vtable slots of
  `IO80211PeerManager::inputPacket` and `::preQueuePacket` and their callers, and how AppleBCMWLANCoreMac's queue
  subclasses connect to them (their base classes and the Family's queue callbacks). First result [V]: the slots are +0x230
  (`inputPacket`) and +0x130 (`preQueuePacket`) in both `IO80211PeerManager` and `IO80211AWDLPeerManager`, and no data-path
  function in the x86 Family calls either slot. So on x86 the counts come from elsewhere (another kext, or an event the
  driver posts) [U]. This RE decides R-AWDL-DATA's exact form before W6.
- Throughput ceiling: ax210 reached ≥1 MB/s with B, and a Mac does far more. The pass bar stays a real Mac on the same AP
  (ADR-0001 §Consequences).
