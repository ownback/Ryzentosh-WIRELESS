# ADR-0003: awdl0 datapath calls the Family's per-frame hooks (R-AWDL-DATA)

Status: **proposed** (draft, W6 design). Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24),
W6 [WIRELESS#9](https://github.com/ownback/Ryzentosh-WIRELESS/issues/9), root issue ownback/Ryzentosh#18.
Author: Project Lead, claude-opus-5-5/xhigh, 2026-12-08.
Evidence: [RE-W6](../re/RE-W6-awdl-accounting.md) (hooks and Apple's call sites), [RE-W6b](../re/RE-W6b-packet-layouts.md)
(per-packet layouts), [RCA-24](../re/RCA-24-awdl-data-mode.md). Requirement: ADR-0001 amendment 2026-12-07, R-AWDL-DATA.

Tags: **[V]** verified in a 25G241 binary (cited in the RE notes), **[I]** inferred, **[U]** unknown.

## Context

The Family counts awdl0 frames per frame only through four virtual hooks on the awdl0 interface, and only the driver
calls them [V]. Apple's x86 bus kext calls them from its Skywalk datapath [V]. 1.1.3 doesn't, so the Family counts 0 and
drops Data mode (RCA-24). This ADR fixes how RyzentoshWireless makes those calls. The AWDL schedule engine, channel
moves and the DFS case are out of scope (ADR-0001 component 6, R-AWDL-HOME).

## Decision

### 1. Interface class and registration

- The awdl0 interface is `RyzentoshAWDLInterface : IO80211AWDLProtocol` (ADR-0001 component 3).
  `IO80211AWDLProtocol` derives from `IO80211VirtualInterface` (abi/25G241.json).
- It **doesn't override** slots 359 `logTxPacket`, 360 `logTxCompletionPacket`, 362 `inputPacket` or 364
  `logSkywalkTxReqPacket`, so the calls run the Family's code, as with Apple's `AppleBCMWLANProximityInterface` [V].
- It registers with `IOSkywalkEthernetInterface::registerEthernetInterface` and our own queue classes and pool, as Apple
  does [V]. Nothing in the Family creates queues or registers callbacks for them [V].
- `updateInterfaceDataStats` (slot 453) is not called. Apple's x86 kexts don't use it [V].

### 2. Callable signatures (ABI)

Our generated `Family.hpp` returns `RZWUnverified` for any method without a verified return type, and
`abi/returns.json` has none yet. Before any call is written, the four hooks get entries there, each with the Family
function's return evidence and an Apple call site with its receiver class (RE-W6b §5):

| Slot | Method | Return | Evidence |
|---|---|---|---|
| 362 | `inputPacket(IO80211NetworkPacket*, packet_info_tag*, ether_header*, bool*, bool)` | TODO(RE-W6b) | bus kext 0xb65c tests `%al` |
| 364 | `logSkywalkTxReqPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, uint8_t*, apple80211_wme_ac, bool)` | TODO | bus kext 0x43b7 |
| 359 | `logTxPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, apple80211_wme_ac, bool)` | TODO | bus kext 0x339c |
| 360 | `logTxCompletionPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, uint8_t*, apple80211_wme_ac, int, uint32_t, bool, bool)` | TODO | bus kext 0x5f04 |

`tools/abi/gen_headers.py` regenerates the header; `make layout` and `make symbols` must stay green.

### 3. Packets and per-packet scratch

TODO(RE-W6b): the packet class (`IO80211NetworkPacket`, instance size 0x78 like `IOSkywalkNetworkPacket` [V]) and where the
per-packet `PacketSkywalkScratch` / `packet_info_tag` block lives (Apple keeps a pointer at packet+0x78 [V]). Decision:
the minimum fields we fill, and the block's size, alignment and lifetime.

### 4. RX contract (per received awdl0 data frame)

In our RX completion path (the counterpart of Apple's `rxCompRingDrain`), for each awdl0 data frame:
1. Convert the frame to the Skywalk format the Family expects (TODO(RE-W6b): the header `inputPacket` gets after Apple's
   0x10-byte AWDL LLC/SNAP strip).
2. Fill the frame's `packet_info_tag` (TODO(RE-W6b) fields) and zero an `out` byte.
3. Call `inputPacket(pkt, info, eh, &out, <bool TODO>)` on the frame's awdl0 interface, through the vtable.
4. Result, as Apple does [V]:
   - 0: drop the frame and free it.
   - 1 with `out` bit 0 set: neither deliver nor free it ([I] the Family kept it).
   - 1 with `out` clear: enqueue it on our RX completion queue for that interface. That queue never calls `inputPacket`
     again for awdl0, the same as Apple's role-6 skip.
5. A frame from an unknown peer returns 0 and isn't counted [V]. That's correct behaviour, not something to work around.

### 5. TX contract (per dequeued awdl0 frame)

In our TX submission queue's dequeue for awdl0, for each frame:
1. Fill the frame's `PacketSkywalkScratch` (TODO(RE-W6b) fields the driver owns).
2. Call `logSkywalkTxReqPacket(pkt, scratch, dstMac, ac, isUnicast)` with `isUnicast` = destination not group-addressed
   [V], before the frame goes to the firmware ring.
3. Group-addressed frames follow Apple's path. A first pass is duplicated and handed to
   `IO80211VirtualInterface::stashMulticastPacketPair` without a hook call; a marked frame gets the hook with
   `isUnicast` = 0 [V]. TODO: trace the marking (scratch+0x28 bit 7) before this is coded.

### 6. TX completion

For each completed awdl0 frame, call `logTxCompletionPacket` with the completion status. TODO(RE-W6b): the arguments and
their effect. The requirement stands on Apple's practice [V]; its effect on the Data-mode counters is [I].

### 7. Context and ordering

TODO: which context Apple calls the hooks from (the RX ring drain and TX dequeue run on the bus kext's datapath), and
whether the Family expects its work queue or a gate. Our datapath calls each hook once per frame and in frame order.

## Tests

- **Host, before code** (TESTPLAN row 13): a mock awdl0 interface records each hook call.
  - RX: one `inputPacket` per frame with a zeroed `out`, and the three result cases handled as in §4.
  - TX: one `logSkywalkTxReqPacket` per dequeued frame, with `isUnicast` matching the destination.
  - Completion: one `logTxCompletionPacket` per completed frame.
  - No `updateInterfaceDataStats`.
- **Host, ABI:** the four verified returns pass `make layout`. A test asserts that `RyzentoshAWDLInterface` doesn't
  override slots 359/360/362/364.
- **Device** (TESTPLAN row 12, needs a candidate under the Orchestrator's EFI lock): AirDrop of 10 photos and 1 GB each
  way. The Family's `In AW` counts track our awdl0 counters, and Data holds. The pass bar is a real Mac on the same AP.
- **Device, first:** whether the iPhone resolves as an AWDL peer. Read IO80211 debug flag 0x0800000000000000 ("no peer was
  found") and the AWDL peer dump during an AirDrop attempt.

## Consequences

- The counting path is Apple's own, with no stats report and no workaround.
- We depend on 25G241's slot numbers and the two per-packet layouts. The ABI guard declines Wi-Fi on any other build
  (ADR-0001), and the layouts are recorded with addresses in RE-W6b.
- RX counting needs the Family to know the peer. If the iPhone doesn't resolve, the gap is in peer discovery (AWDL action
  frames, ADR-0001 component 6), not in this datapath.

## Open before code

- Everything marked TODO above, from RE-W6b.
- The multicast marking path (§5.3).
- The calling context (§7).
