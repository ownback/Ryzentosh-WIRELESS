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

The Family counts nothing on its own side of a Skywalk queue. The driver's datapath must call virtual hooks on the
awdl0 interface object, once per frame:

| Direction | Hook (IO80211VirtualInterface) | Slot | Counter it reaches |
|---|---|---|---|
| RX | `inputPacket(pkt, packet_info_tag*, ether_header*, bool* out, bool)` | 362, +0xb50 | peer manager +0x79c |
| TX | `logSkywalkTxReqPacket(pkt, PacketSkywalkScratch*, dstMac, ac, bool isUnicast)` | 364, +0xb60 | +0x7b0 if `isUnicast` |
| TX | `logTxPacket(pkt, PacketSkywalkScratch*, ac, bool isUnicast)` (shorter variant) | 359, +0xb38 | +0x7b0 if `isUnicast` |
| TX done | `logTxCompletionPacket` | +0xb40 | not the Data-mode counters [I] |

- [V] Nothing in IO80211Family or IOSkywalkFamily calls these hooks, on x86_64 or arm64e (§2).
- [V] Apple's x86 bus kext AppleBCMWLANBusInterfacePCIeMac calls all four from its own Skywalk queue classes, on the
  interface its queue returns from `getInterface()` (§6).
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
- [V] IOSkywalkFamily x86_64 has no IO80211 symbol. IO80211Family imports no IOSkywalk queue class and no
  `withPool`/`initWithPool`. It neither creates queues nor registers callbacks for them.
- [V] Registration isn't the gap. `AppleBCMWLANProximityInterface::start` (awdl0) calls the generic
  `IOSkywalkEthernetInterface::registerEthernetInterface` directly (0x17073d), with queues from the bus layer. NAN, NAN
  data and AP-STA do the same.

Corrections to RCA-24 §2.2:
- [V] `IO80211VirtualInterface::inputPacket` does reach the peer manager's +0x230. It loads the slot and tail-jumps
  (`movq 0x230(%rax),%rax; jmpq *%rax`, 0x1b0d06; arm64e 0x29eb48), which a `*0x230(` search misses. That path runs only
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
- [V] `skywalkInputPacket` (0xda5bd–0xda5eb) drops a frame with a group-bit source. For a unicast destination it
  increments +0x79c (plus per-class counters, bytes and a timestamp) **before** the per-peer reorder step.
- [I] Return value: 1 = deliver, 0 = dropped.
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

## 6. Apple's bus kext makes the calls (Lead, AppleBCMWLANBusInterfacePCIeMac x86_64)

The receiver in every call below is the result of `AppleBCMWLANSkywalk{Rx,Tx}{Completion,Submission}Queue::getInterface()`
(external relocations at 0x3360, 0x3386, 0x3f26, 0x5eb1, 0x79ea) or an interface from the core object. [V]

| Call site | Hook | Arguments seen |
|---|---|---|
| `AppleBCMWLANPCIeSkywalkTxSubmissionQueue::dequeuePackets` 0x3f4e, 0x413c, 0x43b7 | +0xb60 `logSkywalkTxReqPacket` | pkt, the pointer at pkt+0x78, a pointer into the frame header, `ac` from the queue, **`isUnicast` = 1** |
| same function, 0x339c, 0x3a51, 0x3b72, 0x447d | +0xb38 `logTxPacket` | at 0x339c: pkt, pkt+0x78, 0, **0** (the multicast-queue path) |
| `AppleBCMWLANPCIeSkywalkTxCompletionQueue::enqueuePackets` 0x5f04 | +0xb40 `logTxCompletionPacket` | (not traced) |
| `AppleBCMWLANPCIeSkywalkRxCompletionQueue::enqueuePackets` 0x7a03 | +0xb50 `inputPacket` | pkt, the pointer at pkt+0x78, header, NULL, 0; **skipped when `getInterfaceRole()` = 6** (0x79bd–0x79c4); the packet is staged whatever it returns |
| `AppleBCMWLANPCIeSkywalk::rxCompRingDrain` 0xb31f | +0xb50 | after `handleRxNanDataInterfacePacket`; the frame is dropped if it returns 0 |
| `AppleBCMWLANPCIeSkywalk::rxCompRingDrain` 0xb65c | +0xb50 | an interface from a core virtual (+0x13c0, argument 9), an `out` byte that is checked; dropped if it returns 0 |

Reading:
- [V] On TX, Apple's driver calls `logSkywalkTxReqPacket` with `isUnicast` = 1 for unicast frames and `logTxPacket` with 0
  on the multicast path, once per dequeued frame.
- [V] Apple's packet subclass keeps a pointer at +0x78 (just past the base packet) that it passes as both
  `packet_info_tag` and `PacketSkywalkScratch`.
- [U] **Which RX path carries awdl0 frames.** The RX completion queue skips role 6, so it isn't that one. [I] It is one of
  the two `rxCompRingDrain` calls, which check the return value, and the completion-queue skip avoids counting twice.
  Settle it before the W6 design: trace `+0x13c0` with argument 9 and `getProximityInterfaceId` (0xb0d7) in
  `rxCompRingDrain`.

## 7. Consequence for RyzentoshWireless (R-AWDL-DATA)

For each awdl0 frame, our datapath does what Apple's bus kext does:
1. RX: call `awdlIf->inputPacket(...)` through the vtable, with a filled `packet_info_tag`. Hand the frame to the RX
   completion queue only if the call returns 1. The sender must be a known AWDL peer, or the frame is dropped and not
   counted.
2. TX: call `logSkywalkTxReqPacket(..., isUnicast)` for each dequeued frame (`isUnicast` = 1 for unicast), and
   `logTxCompletionPacket` on completion.
3. Keep `registerEthernetInterface` and our own queue classes. Apple owns its queues too.

Still open:
- Which RX path Apple uses for awdl0 (§6), and the `bool` arguments.
- The `packet_info_tag` and `PacketSkywalkScratch` layouts (`IO80211PeerMonitor::incrementRxExtStats`,
  `incrementTxExtStats` and `formatOutputPacket` read them).
- At runtime, with a candidate: whether the iPhone resolves as an AWDL peer (IO80211 debug flag 0x0800000000000000 shows
  "no peer was found").
