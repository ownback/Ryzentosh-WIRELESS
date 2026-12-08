# RE-W6: how IO80211Family counts AWDL data frames (25G241)

Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24) (W6), root issue ownback/Ryzentosh#18. Follows [RCA-24](RCA-24-awdl-data-mode.md) §4.
Authors: W6 RE Worker (claude-opus-5-5/high), 2026-12-07; §6 and the review by the Project Lead (claude-opus-5-5/xhigh).
Binaries (local, gitignored `temp/apple-25G241/`, copied from the bench's KDK_26.7.1_25G241): IO80211Family (x86_64 and
arm64e; the loaded kext, UUID 4184F404…), IOSkywalkFamily (x86_64), AppleBCMWLANCoreMac (x86_64),
AppleBCMWLANBusInterfacePCIeMac (x86_64). Tools: llvm-objdump/llvm-nm 21, `ipsw macho info --fixups` for arm64e PAC
discriminators. Disassembly stays local. Only symbol names, offsets and addresses are recorded here, as interoperability facts.

Tags: **[V]** read in the binary at the given symbol and address, **[I]** inferred, **[U]** unknown. Addresses are x86_64
unless marked arm64e.

## 1. Answer

The Family counts nothing on its own side of a Skywalk queue. Per frame, the only route is virtual hooks on the awdl0
interface object that the driver's datapath calls, once per frame. It is also the route Apple's x86 kexts use. A bulk
route exists, `updateInterfaceDataStats` (slot 453) → `updateLocalCounters`, which stores to the same counters
(0xdcb2e, 0xdca41); Apple's x86 kexts don't use it (no +0xe28 call or relocation in the bus kext).

| Direction | Hook (IO80211VirtualInterface) | Slot | Counter it reaches |
|---|---|---|---|
| RX | `inputPacket(pkt, packet_info_tag*, ether_header*, bool* out, bool)` | 362, +0xb50 | peer manager +0x79c |
| TX | `logSkywalkTxReqPacket(pkt, PacketSkywalkScratch*, dstMac, ac, bool isUnicast)` | 364, +0xb60 | +0x7b0 if `isUnicast` |
| TX | `logTxPacket(pkt, PacketSkywalkScratch*, ac, bool isUnicast)` (shorter variant) | 359, +0xb38 | +0x7b0 if `isUnicast` |
| TX done | `logTxCompletionPacket` | 360, +0xb40 | not the Data-mode counters [I] |

- [V] Nothing in IO80211Family or IOSkywalkFamily calls these hooks, on x86_64 or arm64e (§2).
- [V] Apple's x86 bus kext AppleBCMWLANBusInterfacePCIeMac calls all four from its Skywalk datapath: its queue classes
  on TX and TX completion, its RX ring drain on RX (§6).
- [V] On awdl0 the calls land in the Family code §4 describes. `AppleBCMWLANProximityInterface`'s vtable binds slots
  359/360/362/364 to the `IO80211VirtualInterface` implementations (CoreMac relocations 0x23d6b0, 0x23d6b8, 0x23d6c8,
  0x23d6d8).
- [V] 1.1.3 never calls them (RCA-24 §2.3), so the counters stay at 0.
- `updateInterfaceDataStats` (+0xe28) isn't needed for the counts, and no Apple code we read calls it.

## 2. No other route in

- [V] An address-of scan of IO80211Family x86_64 covers every qword in `__DATA`/`__DATA_CONST` and every `leaq`. The
  hooks, the peer-manager writers (`skywalkInputPacket`, `skywalkLogTxPacket`, `getUnicastPackets`, `inputPacket`,
  `preQueuePacket`, `updateLocalCounters`), `IO80211AWDLPeerManager::{getUnicastPackets, dequeueTxPacket}` and
  `updateInterfaceDataStats` appear only as vtable entries. None is in a callback table, a block, a `leaq` or a
  member-function pointer.
- [V] No virtual call site in the Family's `__text` uses +0xb50, +0xb60 or +0xb38, in either the `callq *off(%r)` form
  or the load-then-jump form.
- [V] arm64e: the PAC discriminators come from the chained fixups. No `movk xN,#disc,lsl #48` site uses those of
  `inputPacket` (0x165a), `logSkywalkTxReqPacket` (0x55df), `logTxPacket` (0x7200), `logTxCompletionPacket` (0xbe51) or
  `updateInterfaceDataStats` (0xf921).
- [V] IOSkywalkFamily x86_64 has no IO80211 symbol (it only carries the class-name string "IO80211Controller").
  IO80211Family imports no IOSkywalk queue class and no queue `withPool`/`initWithPool` (it imports only the packet's
  `IOSkywalkPacket::initWithPool`). It neither creates queues nor registers callbacks for them.
- [V] Registration isn't the gap. `AppleBCMWLANProximityInterface::start` (awdl0) calls the generic
  `IOSkywalkEthernetInterface::registerEthernetInterface` directly (0x17073d), with queues from the bus layer. NAN, NAN
  data and AP-STA do the same.

Corrections to RCA-24 §2.2:
- [V] `IO80211VirtualInterface::inputPacket` does reach the peer manager's +0x230. It loads the slot and tail-jumps
  (a load of the +0x230 slot followed by an indirect jump, 0x1b0d06; arm64e 0x29eb48), which a search for calls through
  +0x230 misses. That path runs only
  for role 7 (generic peer manager). awdl0 is role 6: `createPeerManager` (0x1ad905) maps 6 → AWDL, 7 → generic,
  8/9 → NAN, 10 → NAN data.
- [V] A TX caller was missing: `IO80211VirtualInterface::logTxPacket` (+0xb38) tail-jumps to `skywalkLogTxPacket`
  (0x1b1033).
- [V] The `getUnicastPackets` chain starts at `IO80211VirtualInterface::dequeueTxPackets`, a non-virtual exported
  function with no caller in the Family. Neither Apple x86 kext we read imports it. [I] It is a "pull" API for the
  Family's own per-peer TX flow queues.

## 3. Apple's queue classes

- [V] The four `AppleBCMWLANSkywalk{Tx,Rx}{Submission,Completion}Queue` classes in AppleBCMWLANCoreMac derive directly
  from the generic `IOSkywalk*Queue` classes. They add `get/setInterface(IO80211SkywalkInterface*)`. RX completion adds
  `stagePacket`, `flushPackets` and `enqueuePackets`; TX submission adds `dequeuePackets` and AWDL multicast helpers.
- [V] In CoreMac these are stubs ("Base Implementation", "Unsupported Function", or `return 0`). The concrete classes are
  `AppleBCMWLANPCIeSkywalk*Queue` in the bus kext (§6).
- [V] Their `initWithPool` action is the queue's own virtual (+0x318 RX, +0x310 TX), with the queue itself as the
  target. No Family function is registered as an action.

## 4. What the hooks need before they count

RX (`inputPacket`, awdl0 = role 6):
- [V] It first calls `IO80211InterfaceMonitor::logRxCompletionPacket(pkt, info)`, which reads `info+0x14` (u32) and
  `info+0x18` (u8).
- [V] It looks up the source MAC (`eh+6`) with `findCachedPeer` (+0x120), then `IO80211PeerManager::findPeer`. With no
  peer it logs "Dropping … because no peer was found" (debug flag 0x0800000000000000), bumps
  `incrementNumInputPacketsDropped` and **returns 0 without counting**. A multicast destination uses the multicast peer.
- [V] A second uncounted exit returns 0 at 0x1b0f5d, for some group destinations (33:33:00/80…, 01:00:5e:00…) when
  the peer isn't an `IO80211AWDLPeer` or other state checks fail (0x1b0e54–0x1b0e9a, 0x1b0f88–0x1b0fab). With no peer
  manager it returns 1 without counting (0x1b0cfe → 0x1b0d2c).
- [V] `skywalkInputPacket` (0xda5bd–0xda5eb) drops a frame with a group-bit source. For a unicast destination it
  increments +0x79c (plus per-class counters, bytes and a timestamp) **before** the per-peer reorder step.
- Return value and `out` (from Apple's caller, §6) [V]: on 0 Apple drops the frame. On 1 it tests bit 0 of the `out`
  byte it zeroed before the call: clear means deliver; set means neither deliver nor free. [I] When set, the Family kept
  the packet.
- [U] Full `packet_info_tag` layout. At least +0x14, +0x18 and +0x22 are read. The pointer must not be null.

TX (`logSkywalkTxReqPacket`):
- [V] The peer lookup by `dstMac` is optional and only sets a timestamp.
- [V] `skywalkLogTxPacket` always writes `scratch+0x14` (a ns timestamp) and `scratch+0x26`, and increments +0x7b0 (plus
  `0x7b4[ac]`) **only if `isUnicast`** (0xd8dde–0xd8ded). For role 6 it then runs
  `IO80211AWDLPeerManager::preQueuePacketCheckQuietMode`.
- [U] `PacketSkywalkScratch` layout. It is at least 0x28 bytes, writable, and owned by the driver per packet.

Packet type:
- [V] `IO80211NetworkPacket` has instance size 0x78, the same as `IOSkywalkNetworkPacket`.
- [I] So a packet from a generic pool is layout-compatible. Check the packet vtable slots the hooks call (+0x140, +0x1f0)
  before relying on it.

## 5. arm64e

[V] The writers and offsets are the same, and so are the direct callers (`skywalkInputPacket` stores +0x79c at 0x19afd8;
`skywalkLogTxPacket` stores +0x7b0 at 0x199764; `monitorAWDLDataMode` reads both at 0x11bf2c/0x11bf30). No caller of
the hooks exists in the Family (§2).

## 6. Apple's bus kext makes the calls (AppleBCMWLANBusInterfacePCIeMac x86_64; Lead, corrected after the Fable review)

All eleven calls through these slots in the kext are listed. The TX receivers are the result of
`AppleBCMWLANSkywalk{Tx,Rx}{Submission,Completion}Queue::getInterface()` (external relocations at 0x3360, 0x3386, 0x3f26,
0x5eb1, 0x79ea). The RX ring-drain receivers come from a core virtual (+0x13c0) with an interface id. [V]

TX, `AppleBCMWLANPCIeSkywalkTxSubmissionQueue::dequeuePackets`. It dispatches on `getInterfaceRole()` (0x344e–0x346c).
Roles 6, 9 and 10 (mask 0x640 at 0x33d3) use +0xb60; the other branches use +0xb38. [V]

| Call site | Hook | Role / path | `isUnicast` and other arguments |
|---|---|---|---|
| 0x43b7 | +0xb60 | **6 (awdl0)**: unicast via 0x3472 → 0x34b3 → 0x4228; a group frame already marked (scratch+0x28 bit 7) via 0x4025 → 0x420b | **computed**: 1 when the destination's group bit is clear, else 0 (0x34a7–0x34aa, 0x4250–0x4259). A group frame on its first pass is duplicated and handed to `IO80211VirtualInterface::stashMulticastPacketPair` (0x45be) with no hook call |
| 0x3f4e | +0xb60 | 9 | literal 1, also for link-multicast frames (0x3db9–0x3e0e joins this call) |
| 0x413c | +0xb60 | 10 | literal 1 |
| 0x339c, 0x3a51 | +0xb38 | after `isLinkMulticast()` | ac 0, `isUnicast` 0 |
| 0x3b72 | +0xb38 | infra (`getCurrentApAddress`, 0x3add), after `AppleBCMWLANPCIeFlowQueue::enqueuePacket` | the queue's ac, `isUnicast` 1 |
| 0x447d | +0xb38 | a low-latency branch that compares against `getProximityInterfaceId()` (0x3ccf) | the queue's ac, `isUnicast` 1; not traced further |

All TX calls pass the packet and the pointer loaded from pkt+0x78.

TX completion: `AppleBCMWLANPCIeSkywalkTxCompletionQueue::enqueuePackets` 0x5f04 calls +0xb40. Arguments not traced.

RX:

| Call site | Hook | Path | Return handling |
|---|---|---|---|
| `AppleBCMWLANPCIeSkywalk::rxCompRingDrain` 0xb65c | +0xb50 | **awdl0**: the frame's own interface (core +0x13c0 with the frame's interface id, 0xb00a–0xb017) has role 6 (0xb03f, 0xb18e). The LLC/SNAP header 00:17:f2 type 08 00 is checked (0xb20f–0xb238) and 16 bytes are stripped. The same interface is reloaded (0xb288) and the code jumps to 0xb5f1. A role-6 frame without that header (0xb5a4) uses a fallback receiver instead, core +0x13c0 with argument 9 (0xb5c1, also reached from 0xba40; "LLW interface does not exist" when null). Not traced: a low-latency pre-branch at 0xb0ab–0xb137 (`getProximityInterfaceId`, 0xb0d6) that exits to 0xb8d3 | `out` byte zeroed (0xb5f1, 0xb655). 0: dropped. 1 with bit 0 of `out` set: neither staged nor freed (0xb666–0xb66e → 0xb45e). Otherwise staged on the interface's RX completion queue (0xb34a–0xb44c) |
| `rxCompRingDrain` 0xb31f | +0xb50 | role 10 (NAN data), after `handleRxNanDataInterfacePacket`; receiver core +0x13c0 with argument 4 | 0: dropped |
| `AppleBCMWLANPCIeSkywalkRxCompletionQueue::enqueuePackets` 0x7a03 | +0xb50 | roles other than 6 and 10. **Skipped for role 6** (0x79bc–0x79c4). Role 10 calls +0xb58 (slot 363, `forwardInfraRelayPackets`) at 0x79b1 instead | ignored; the packet is staged anyway |

Reading:
- [V] awdl0 TX: one `logSkywalkTxReqPacket` per dequeued frame, with `isUnicast` = "destination not group-addressed".
- [V] awdl0 RX: one `inputPacket` per frame in the RX ring drain, on the frame's own role-6 interface. The frame goes to
  the RX completion queue only on a deliverable return, and that queue doesn't call `inputPacket` again for role 6.
  [I] The skip avoids counting the frame twice.
- [V] Apple's packet subclass keeps a pointer at +0x78 (just past the base packet). It passes that pointer as both
  `packet_info_tag` and `PacketSkywalkScratch`.
- [I] `logTxCompletionPacket` for awdl0: the call exists (0x5f04), but its arguments and its effect weren't traced.

## 7. Consequence for RyzentoshWireless (R-AWDL-DATA)

For each awdl0 frame, our datapath does what Apple's bus kext does:
1. RX: call `awdlIf->inputPacket(...)` through the vtable, with a filled `packet_info_tag` and a zeroed `out` byte.
   - On 0, drop the frame.
   - On 1 with the `out` flag clear, hand the frame to the RX completion queue.
   - On 1 with the flag set, neither deliver nor free it ([I] the Family kept it).
   - The sender must be a known AWDL peer, or the frame is dropped and not counted.
2. TX: call `logSkywalkTxReqPacket(..., isUnicast)` once per dequeued frame, with `isUnicast` = destination not
   group-addressed.
3. TX completion: call `logTxCompletionPacket`, as Apple does [V]. Its effect for awdl0 is [I].
4. Keep `registerEthernetInterface` and our own queue classes. Apple owns its queues too.

Still open:
- The `bool` argument of `inputPacket` and the arguments of `logTxCompletionPacket`.
- The `packet_info_tag` and `PacketSkywalkScratch` layouts (`IO80211PeerMonitor::incrementRxExtStats`,
  `incrementTxExtStats` and `formatOutputPacket` read them).
- At runtime, with a candidate: whether the iPhone resolves as an AWDL peer (IO80211 debug flag 0x0800000000000000 shows
  "no peer was found").
- arm64e bus kext: not read. The Family side is the same (§5).
