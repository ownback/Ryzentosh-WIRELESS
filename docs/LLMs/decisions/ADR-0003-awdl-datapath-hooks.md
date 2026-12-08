# ADR-0003: awdl0 datapath calls the Family's per-frame hooks (R-AWDL-DATA)

Status: **proposed** (draft, W6 design). Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24),
W6 [WIRELESS#9](https://github.com/ownback/Ryzentosh-WIRELESS/issues/9), root issue ownback/Ryzentosh#18.
Author: Project Lead, claude-opus-5-5/xhigh, 2026-12-08.
Evidence: [RE-W6](../re/RE-W6-awdl-accounting.md) (hooks and Apple's call sites), [RE-W6b](../re/RE-W6b-packet-layouts.md)
(per-packet layouts, hook arguments, return types), [RCA-24](../re/RCA-24-awdl-data-mode.md). Requirement: ADR-0001 amendment 2026-12-07, R-AWDL-DATA.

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
- It **does override** slots 486 `sendPendingPacketsToStack` and 487 `freePendingPackets`. When `inputPacket` sets `out`,
  the Family holds the frame and later hands it back through one of these two. The `IO80211VirtualInterface` defaults
  only log a line, and Apple's ProximityInterface overrides both [V] (RE-W6b §4.3). Our 486 delivers the frames to our
  RX completion queue; our 487 frees them.
- It registers with `IOSkywalkEthernetInterface::registerEthernetInterface` and our own queue classes and pool, as Apple
  does [V]. Nothing in the Family creates queues or registers callbacks for them [V].
- `updateInterfaceDataStats` (slot 453) is not called. Apple's x86 kexts don't use it [V].

### 2. Callable signatures (ABI)

Our generated `Family.hpp` returns `RZWUnverified` for any method without a verified return type, and
`abi/returns.json` has none yet. Before any call is written, the four hooks get entries there, each with the Family
function's return evidence and an Apple call site with its receiver class (RE-W6b §5):

| Slot | Method | Return | Family body; Apple call site |
|---|---|---|---|
| 362 | `inputPacket(IO80211NetworkPacket*, packet_info_tag*, ether_header*, bool*, bool)` | `bool` (%al) | returns `skywalkInputPacket`'s result; bus kext 0xb65c tests %al at 0xb662 |
| 364 | `logSkywalkTxReqPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, uint8_t*, apple80211_wme_ac, bool)` | `void` | plain return or tail jump; bus kext 0x43b7, %rax unused |
| 359 | `logTxPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, apple80211_wme_ac, bool)` | `void` | tail jump to `skywalkLogTxPacket`; bus kext 0x447d |
| 360 | `logTxCompletionPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, uint8_t*, apple80211_wme_ac, int, uint32_t, bool, bool)` | `void` | returns without setting %rax; bus kext 0x5f04, %rax overwritten at 0x5f0f |
| 486 / 487 | `sendPendingPacketsToStack` / `freePendingPackets(IO80211NetworkPacket**, uint32_t)` | to verify | we implement them; the Family's caller decides the return type |

All rows are [V] in RE-W6b §5 except 486/487. `IO80211NetworkPacket` isn't in `abi/25G241.json` yet. It gets added
(class, size 0x78, slots, including `getVirtualAddress` at +0x1f0) so our packet class's layout is checked like the
others.
`tools/abi/gen_headers.py` regenerates the header; `make layout` and `make symbols` must stay green.

### 3. Packets and per-packet scratch

- **Packet class:** `RyzentoshAWDLPacket : IO80211NetworkPacket`.
  - It overrides `getVirtualAddress()` (+0x1f0) to return the buffer base. The `IO80211NetworkPacket` base returns 0,
    and `logTxPacket` adds headroom to the result and dereferences it without a null check. A plain
    `IOSkywalkNetworkPacket` has no such slot (its vtable ends at +0x1e0) [V].
  - Headroom, data offset and link-header offset stay equal, as Apple keeps them. The service class is set on RX
    packets [V].
- **Scratch:** one area serves as `PacketSkywalkScratch` (TX), `packet_info_tag` (RX) and the Family's
  `packet_info_tx` [V].
  - The packet class owns a block of at least 0x30 bytes (we use 0x30, 8-byte aligned) and passes its address.
  - It is zeroed at every TX dequeue and every RX post, as Apple does at 0x3238 and 0x6607.
  - It stays alive until TX completion, delivery, or the free through slot 487.
  - Apple puts its block in separate memory behind a pointer at packet+0x78. The Family only uses the pointer it's
    passed, so a member of our packet class is enough [I].
- **Fields we write** (RE-W6b §1, §2):
  - RX: +0x18 TID (0–7; 8 or more logs a line per frame) and +0x14 firmware RX time in µs on the host's continuous-time
    base (0 turns the latency histogram off).
  - TX: +0x22 TX rate at completion (used only for the real-time-peer rate average).
  - Everything else stays 0 on awdl0. The Family writes +0x14 and +0x26 on TX itself. The infra-only completion stats
    aren't read for awdl0 [V].

### 4. RX contract (per received awdl0 data frame)

In our RX completion path (the counterpart of Apple's `rxCompRingDrain`), for each awdl0 data frame:
1. Turn the AWDL data frame (802.3 + LLC/SNAP 00:17:f2, type 08 00) into Ethernet II by moving destination and source
   forward over the 16-byte SNAP part, as Apple does [V].
2. Fill the scratch (§3) and zero an `out` byte.
3. Call `inputPacket(pkt, info, eh = virtual address + data offset, &out, false)` on the frame's awdl0 interface,
   through the vtable. Apple always passes false as the last argument; true would only enable infra-style extended
   stats [V].
4. Result, as Apple does [V]:
   - 0: drop the frame and free it.
   - 1 with `out` bit 0 set: neither deliver nor free it. The Family holds it until the peer is discovered on both sides,
     then returns it through slot 486 or frees it through slot 487 [V].
   - 1 with `out` clear: enqueue it on our RX completion queue for that interface. That queue never calls `inputPacket`
     again for awdl0, the same as Apple's role-6 skip.
5. A frame from an unknown peer returns 0 and isn't counted [V]. That's correct behaviour, not something to work around.

### 5. TX contract (per dequeued awdl0 frame)

In our TX submission queue's dequeue for awdl0, for each frame:
1. Zero the scratch (§3) and turn the frame into 802.3 + SNAP, as Apple does before the hook [V].
2. Call `logSkywalkTxReqPacket(pkt, scratch, dstMac = start of the new header (virtual address + headroom), ac,
   isUnicast)`, with `isUnicast` = destination not group-addressed [V]. Then hand the frame to the firmware ring.
3. Group-addressed frames follow Apple's path. A first pass is duplicated and handed to
   `IO80211VirtualInterface::stashMulticastPacketPair` without a hook call; a marked frame gets the hook with
   `isUnicast` = 0 [V]. TODO: trace the marking (scratch+0x28 bit 7) before this is coded.

### 6. TX completion

For each completed awdl0 frame, call `logTxCompletionPacket(pkt, scratch, frame start (virtual address + headroom), ac,
status (0 = success), queue capacity, isLinkMulticast, false)`, as Apple does at 0x5f04 [V]. It updates per-peer TX
stats, latency and real-time stats. It never touches the Data-mode counters; with no peer found it bumps a "no peer"
counter [V].

### 7. Context and ordering

TODO: which context Apple calls the hooks from (the RX ring drain and TX dequeue run on the bus kext's datapath), and
whether the Family expects its work queue or a gate. Our datapath calls each hook once per frame and in frame order.

## Tests

- **Host, before code** (TESTPLAN row 13): a mock awdl0 interface records each hook call.
  - RX: one `inputPacket` per frame with a zeroed `out`, and the three result cases handled as in §4.
  - TX: one `logSkywalkTxReqPacket` per dequeued frame, with `isUnicast` matching the destination.
  - Completion: one `logTxCompletionPacket` per completed frame.
  - No `updateInterfaceDataStats`.
- **Host, ABI:** the four verified returns and `IO80211NetworkPacket` pass `make layout`. A test asserts that
  `RyzentoshAWDLInterface` doesn't override slots 359/360/362/364 and does override 486/487, and that
  `RyzentoshAWDLPacket` overrides `getVirtualAddress`.
- **Host, held frames:** a frame held with `out` set is delivered once through 486 or freed once through 487, never both
  and never leaked.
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

- The multicast marking path (§5.3).
- The calling context (§7). Apple's RX drain is a ring callback registered in
  `AppleBCMWLANPCIeSkywalk::attachDefaultRxCompRing` [V]. Whether the Family expects its work queue or a gate is [U].
- The return types of slots 486/487 (§2).
- Units of `ratespec2rate` for TX +0x22, and whether our µs RX time lands in the latency histogram's 4 s window. Neither
  affects Data mode (RE-W6b §8).
- The arm64e bus kext isn't read; the Family side is common code (RE-W6b §8).
