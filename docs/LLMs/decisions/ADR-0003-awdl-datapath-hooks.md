# ADR-0003: awdl0 datapath calls the Family's per-frame hooks (R-AWDL-DATA)

Status: **accepted** (Root Orchestrator, 2026-12-08). Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24),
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
- It **does override** slots 486 `sendPendingPacketsToStack` and 487 `freePendingPackets` (held RX frames, §4 and §7). The
  `IO80211VirtualInterface` defaults only log a line, and Apple's ProximityInterface overrides both [V] (RE-W6b §4.3).
- It registers with `IOSkywalkEthernetInterface::registerEthernetInterface` and our own queue classes and pool, as Apple
  does [V]. Nothing in the Family creates queues or registers callbacks for them [V].
- Preconditions for any counting [V]:
  - The interface has its peer manager. Without one, `inputPacket` returns 1 and counts nothing (0x1b0d2c), and both TX
    hooks return at once (0x1af1ac, 0x1b1038).
  - Its role (interface ivars +0x58) is 6, the AWDL role.
  - The host tests assert both.
- `updateInterfaceDataStats` (slot 453) is not called. Apple's x86 kexts don't use it [V].

### 2. Callable signatures (ABI)

Our generated `Family.hpp` returns `RZWUnverified` for any method without a verified return type. `gen_headers.py` also
refuses an override body for such a method, so this covers both the methods we call and the ones we override.
`abi/returns.json` has no entries for these methods yet. Before any code, each gets an entry with the Family function's
return evidence and an Apple site with its receiver class:

| Slot | Method | Return | Evidence |
|---|---|---|---|
| 362 | `inputPacket(IO80211NetworkPacket*, packet_info_tag*, ether_header*, bool*, bool)` | `bool` (%al) | returns `skywalkInputPacket`'s result; bus kext 0xb65c tests %al at 0xb662 |
| 364 | `logSkywalkTxReqPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, uint8_t*, apple80211_wme_ac, bool)` | `void` | plain return or tail jump; bus kext 0x43b7, %rax unused |
| 359 | `logTxPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, apple80211_wme_ac, bool)` | `void` | tail jump to `skywalkLogTxPacket`; bus kext 0x447d |
| 360 | `logTxCompletionPacket(IO80211NetworkPacket*, PacketSkywalkScratch*, uint8_t*, apple80211_wme_ac, int, uint32_t, bool, bool)` | `void` | returns without setting %rax; bus kext 0x5f04, %rax overwritten at 0x5f0f |
| 486 | `sendPendingPacketsToStack(IO80211NetworkPacket**, uint32_t)` | `void` | Family callers `pppDone` 0x3cc77 discard %rax; default tail-jumps to IOLog (0x1b1e82); Apple's override sets no %eax (CoreMac 0x1717d7) |
| 487 | `freePendingPackets(IO80211NetworkPacket**, uint32_t)` | `void` | callers `flushPacketsWaitingForPPP` 0x3cf87 and `ageoutPacketsWaitingForPPP` 0x27984 discard %rax; default 0x1b1ea2; Apple 0x17186e |
| packet +0x1f0 | `IO80211NetworkPacket::getVirtualAddress()` | pointer | base returns 0 (0x1cdf30); the result is used as a 64-bit address (0x1b0ff3) |

All rows are [V] (RE-W6b §5 and the Fable review of PR #27). Slots 359, 360, 362 and 364 first appear in
`IO80211SkywalkInterface`, so their `returns.json` keys are that class's symbols and the type is inherited down to
`IO80211VirtualInterface`; the entries cite both implementations and the bus kext site (branch `w6/abi-hooks-tests`). `IO80211NetworkPacket` gets added to `abi/25G241.json`
(class, size 0x78, slots) so our packet class's layout is checked like the others. `make symbols` has no symbol list: it checks
the kext's real imports. `IO80211NetworkPacket`'s C2, D2 and `gMetaClass` and
`IO80211VirtualInterface::stashMulticastPacketPair` (all exported by the Family [V]) appear there as imports once
kernel code uses them. `tools/abi/gen_headers.py` regenerates the header, and `make layout` and `make symbols` must
stay green.

### 3. Packets and per-packet scratch

- **Packet class:** `RyzentoshAWDLPacket : IO80211NetworkPacket`.
  - It overrides `getVirtualAddress()` (+0x1f0) to return the buffer base. The `IO80211NetworkPacket` base returns 0
    [V]. Our own `eh`, `dstMac` and completion arguments are built from it. `logTxPacket` (on other interfaces) uses it
    without a null check (0x1b0fea → `findCachedPeer`) [V]. A plain `IOSkywalkNetworkPacket` has no such slot (its
    vtable ends at +0x1e0) [V].
  - Headroom, data offset and link-header offset stay equal, as Apple keeps them. The service class is set on RX
    packets [V].
- **Scratch:** one area serves as `PacketSkywalkScratch` (TX), `packet_info_tag` (RX) and the Family's
  `packet_info_tx` [V].
  - The packet class owns a block of at least 0x30 bytes (we use 0x30, 8-byte aligned) and passes its address.
  - It is zeroed at every TX dequeue and every RX post, as Apple does at 0x3238 and 0x6607 [V].
  - It stays alive until TX completion, delivery, or the free through slot 487.
  - Apple puts its block in separate memory behind a pointer at packet+0x78. The Family only uses the pointer it's
    passed, so a member of our packet class is enough [I].
- **Fields we write** (RE-W6b §1, §2):
  - RX: +0x18 TID (0–7; 8 or more logs a line per frame) and +0x14 firmware RX time in µs on the host's continuous-time
    base (0 turns the latency histogram off) [V].
  - TX: nothing. Apple leaves the completion stats, +0x22 rate included, at 0 for role 6 (`txCompRingDrain` 0xc376 →
    0xc605) [V].
  - The Family writes +0x14 and +0x26 on TX itself [V].

### 4. RX contract (per received awdl0 data frame)

In our RX completion path (the counterpart of Apple's `rxCompRingDrain`), for each awdl0 data frame:
1. At the hook, the frame is Ethernet II: the 16 bytes of LLC/SNAP and AWDL header are gone, and `eh` = virtual address
   + data offset. That is what Apple hands the Family [V].
   - Apple gets there by moving destination and source forward 16 bytes. A native 802.11 header is first converted
     (0xb51d–0xb59f) [V].
   - What the MT7922 hands up for an AWDL data frame is [U] (Open before code).
2. Fill the scratch (§3) and pass a zeroed `out` byte. The Family zeroes `*out` itself too (0xda5ba) [V].
3. Call `inputPacket(pkt, info, eh, &out, false)` on the frame's awdl0 interface, through the vtable. Apple always passes
   false as the last argument; true would only enable infra-style extended stats [V].
4. Result, as Apple does [V]:
   - 0: drop the frame and free it. This also happens when the Family's AWDL descriptor pool is exhausted
     (`allocZeroAwdlPacketDescriptor` 0xb5a14), which caps the number of held frames.
   - 1 with `out` bit 0 set: neither deliver nor free it. The Family holds it (§7).
   - 1 with `out` clear: enqueue it on our RX completion queue for that interface. That queue never calls `inputPacket`
     again for awdl0, the same as Apple's role-6 skip.
5. A frame from an unknown peer returns 0 and isn't counted [V]. That's correct behaviour, not something to work around.
6. Family calls on this path:
   - Per frame, `skywalkInputPacket` calls a virtual at +0xc80 on the object at peer-manager ivars +0x520 (0xda6f2) and
     casts the result to `IO80211InfraInterface`. [I] That object is our controller and the call is slot 400
     `getPrimarySkywalkInterface`, so ours must be cheap and correct.
   - With the interface-monitor flag on, `IO80211Controller::logRxLatency` (0x1f4977).

### 5. TX contract (per dequeued awdl0 frame)

In our TX submission queue's dequeue for awdl0, for each frame:
1. Gates, as Apple's dequeue checks before any role-6 work [V], in this order: `isInterfaceEnabled` (slot 414, 0x340b),
   `IO80211SkywalkInterface::getInterfaceId() != -1` (0x3424–0x342c) and `isChipInterfaceReady` (slot 367, 0x3440).
   A failed gate (0x3413 → 0x3574, 0x342c/0x3448 → 0x3682) joins at 0x36ba → 0x3d19, which clears private +0x90 bit 7,
   returns the packet to the pool (`deallocatePacket`) and bumps a drop counter [V]. Ours checks its own equivalents
   and frees and counts the frame the same way; nothing is requeued.
2. Zero the scratch (§3) unless the packet is a marked multicast duplicate (Apple zeroes at the top of the loop for every
   dequeued packet except one with private +0x90 bit 7, 0x322f/0x3236 skipping 0x3238–0x324e [V]), and build the AWDL data header Apple puts on the air [V] (0x4271–0x4384), in this order:
   - the 802.3 length (frame length + 2, big-endian);
   - `AA AA 03 00 17 F2 08 00`;
   - `03 04`;
   - a sequence word whose high nibble is the frame's AC (queue ivars +0xb8, the same value passed as the AC argument)
     over a 12-bit sequence;
   - 0;
   - the EtherType.
3. Call `logSkywalkTxReqPacket(pkt, scratch, dstMac = start of the new header (virtual address + headroom), ac,
   isUnicast)`, with `isUnicast` = destination not group-addressed [V]. With the BPF tap flag set, the Family taps the
   packet here (`bpfTapOutputPacket(0x93, pkt)`, 0x1af1ee–0x1af204). So it must already be a valid pool packet in its
   on-air form. Then hand the frame to the firmware ring.
4. Group-addressed frames follow Apple's path. A first pass is duplicated and handed to
   `IO80211VirtualInterface::stashMulticastPacketPair` without a hook call; a marked frame gets the hook with
   `isUnicast` = 0 [V]. Scratch +0x28 bit 7 picks stash or send (0x4020–0x4025), and the second pass clears it
   before the hook (0x421f–0x4225) [V]; private +0x90 bit 7 is set only on the duplicate (`duplicatePacket` 0x8b4a)
   and keeps its scratch from being zeroed [V]. Who sets the scratch bit is O2.

### 6. TX completion

For each completed awdl0 frame, call `logTxCompletionPacket(pkt, scratch, frame start (virtual address + headroom), ac,
status, queue capacity, isLinkMulticast, false)`, as Apple does at 0x5f04 [V].
- Requeued packets are skipped, as Apple skips them (0x5e4b) [V].
- `status` 0 is success. Apple maps failures through `kWlToHostTxStatusMap`, and which values the Family tells apart is
  [U] (Open before code).
- Effect: per-peer TX stats, latency and real-time stats. It never touches the Data-mode counters; with no peer found it
  bumps a "no peer" counter [V].

### 7. Held frames, context and ordering

- **Hold:** the Family holds a frame while the peer's PPP-done flag is clear (peer ivars +0x6de bit 0, 0x3c9c5) [V].
  `peerDiscoveredOnBothSide` is called there, but its result isn't used. So "until the peer is discovered on both sides"
  is [I].
- **Release through 486:** comes from `pppDone(true)`. One route is traced: the Family's own ioctl handler
  `setPOST_PRESENCE_DONE` → `setAwdlPostPeerPresenceDone` (0x10a9b9), with no forwarding by the driver. The other two
  `pppDone` call sites (0x91d77, 0x947ee) are untraced.
- **Free through 487:** comes from `flushPacketsWaitingForPPP` and `ageoutPacketsWaitingForPPP` [V].
- **Batches:** up to 0x40 packets per call, in a Family-owned array. We don't keep the array pointer [V].
- **Context:** on the traced routes, 486 and 487 arrive in Family contexts, not in our RX drain. Our 486 is safe against a
  concurrent RX completion enqueue. If our RX completion queue is gone (interface stopping), our 486 frees the frames
  instead of leaking them. Apple's override only logs in that case (CoreMac 0x1717a9).
- **Hooks:** our datapath calls each hook once per frame and in frame order. Apple's RX drain is a ring callback
  registered in `AppleBCMWLANPCIeSkywalk::attachDefaultRxCompRing` [V]. Whether the Family expects its work queue or a
  gate around the hooks is [U].

## Tests

- **Host, before code** (TESTPLAN row 13): a mock awdl0 interface records each hook call.
  - RX: one `inputPacket` per frame with a zeroed `out`, and the three result cases handled as in §4.
  - TX: one `logSkywalkTxReqPacket` per dequeued frame, with `isUnicast` matching the destination.
  - Completion: one `logTxCompletionPacket` per completed frame.
  - No `updateInterfaceDataStats`.
- **Host, ABI:** the new `returns.json` entries and `IO80211NetworkPacket` pass `make layout` and `make symbols`. A test asserts that
  `RyzentoshAWDLInterface` doesn't override slots 359/360/362/364 and does override 486/487, and that
  `RyzentoshAWDLPacket` overrides `getVirtualAddress`.
- **Host, held frames:** a frame held with `out` set is delivered once through 486 or freed once through 487, never both
  and never leaked. 486 after our queue is gone frees. A batch of 0x40 is handled without keeping the array.
- **Host, preconditions:** no hook counts without a peer manager or with a role other than 6 (asserted on the mock).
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

Tracked items. Each one is closed by an RE note or a named host test (in `tests/host/awdl_datapath_test.cpp` unless
said otherwise), and all of them gate the first candidate.

| ID | Item | Closed by | Gate | Status |
|---|---|---|---|---|
| O1 | What the MT7922 hands up for an AWDL data frame (802.11 or 802.3, where the AWDL header sits), so our RX path produces §4.1's form (W3/W6 hardware facts) | RE note from a capture on our chip, then a host test that converts the chip's form into the input `testRxStrip` uses (`Datapath::receive` takes RE-W6b §4.1's form today; TODO(O1) in `AwdlDatapath.hpp`) | before the first candidate | open |
| O2 | The multicast marking path (§5.4): who sets scratch +0x28 bit 7 on the duplicate (Apple's stash-or-send flag; our `transmit()` clears it on the second pass before the hook, as Apple does at 0x421f–0x4225), whether it can differ from private +0x90 bit 7 (set in `duplicatePacket` 0x8b4a; our `isMarked()` stands for both until this closes), and `stashMulticastPacketPair`'s return type | RE note (bus kext `dequeuePackets` 0x4066/0x4094/0x4225, `dupAndTransmitMcastPacket` 0x2b56), then a host test of the marked second pass beyond `testTxGatesAndMulticast` (TODO(O2) behind `MulticastStash`) | before the first candidate | open |
| O3 | The Family's expectations about context around the hooks (§7): its work queue or a gate, and which context 486/487 arrive in | RE note | before the first candidate | open |
| O4 | Which `logTxCompletionPacket` status values the Family tells apart (§6), and whether a frame the ring refuses after `logSkywalkTxReqPacket` (teardown only: ring space is reserved before `transmit()`) also gets a failure completion | RE note (`kWlToHostTxStatusMap`, the Family's `updateTxPacketStats` branches), then a host test of our status mapping (TODO(O4) on `TxCompletion::status`) | before the first candidate | open |
| O5 | RX pool sizing with held frames (bounded by the Family's descriptor pool, but they pin buffers for an unbounded time), and what happens to held frames at interface stop or pool teardown ([I] the Family flushes them through 487) | RE note, then a host test that tears down with frames held and finds every one freed once (`testHeldFrames` covers 486 after our queue is gone and a queue stopping mid-batch) | before the first candidate | open |
| O6 | The two untraced `pppDone` call sites (0x91d77, 0x947ee, §7) | RE note | before the first candidate | open |
| O7 | The arm64e bus kext isn't read; the Family side is common code (RE-W6b §8) | RE note, or a Lead decision that the x86_64 reading is enough for an x86_64-only kext | before the first candidate | **closed** (Lead, 2026-12-08): the kext builds for x86_64 only (`KFLAGS := -arch x86_64`) and runs on x86_64 Family code, so Apple's x86_64 bus kext (AppleBCMWLANBusInterfacePCIeMac, the one Intel Macs load) is the parity reference. The arm64e bus kext is a different driver for Apple silicon and isn't needed. Reopen only if the kext ever targets arm64e |
| O8 | `apple80211_wme_ac` and `IO80211NetworkTXStatus` are only forward-declared in `Family.hpp`; a by-value argument needs a complete type, so kernel code can't call slots 359/360/364 (or `setFirmwareTxStatus`) yet | RE note giving each one's underlying type with evidence, then `_enums` entries in `abi/returns.json` (none unverified) and an SDK compile test of the calls in `tests/abi` | before the first candidate | open |
| O9 | The AWDL sequence counter: ours is per AC, Apple's is per flow queue (flow queue +0x8a, 0x432f) | Lead decision, with an RE note on how Apple's flow queues map to ACs and peers; then `testTxHeader`'s sequence checks follow it | before the first candidate | open |

### Decisions taken in the host component (branch `w6/abi-hooks-tests`)

Each is asserted by `tests/host/awdl_datapath_test.cpp`:
- **Malformed RX** (shorter than 30 bytes, no buffer, outside the buffer, a stripped offset over 0xff that Skywalk's
  8-bit headroom can't hold, or one of the seven SNAP bytes Apple compares is wrong): freed without the hook and
  counted. Apple's minimum is 0x1c; ours keeps the EtherType after the strip. The SNAP byte at +0x15 isn't compared, as
  Apple doesn't.
- **Parity scope of that drop:** a non-AWDL or plain RFC 1042 frame on awdl0 is dropped. That equals Apple's behaviour
  only because we have no LLW interface: Apple hands such frames to llw0 (core +0x13c0 with 9; 0xb713 → 0xba40;
  0xb5a4–0xb5d5). If we ever add llw0, this path changes.
- **TID 8 or more:** written as 0 (best effort) and counted. That avoids the Family's per-frame IOLog, and the frame isn't
  dropped for a metadata fault.
- **Preconditions:** without a peer manager or with a role other than 6, no hook is called. RX and TX frames are freed and
  counted, and a completion skips its hook. The TX gates come first, so a disabled interface is NotReady (freed,
  counted). Held frames still come back through 486/487.
- **TX gates:** a failed gate (disabled, interface id -1, chip not ready) frees and counts the frame, as Apple does; it
  isn't requeued.
- **TX refusals:** no buffer, headroom under 16 or over 0xff, a frame under 14 bytes, an AC of 4 or more, an 802.3
  length over 0xffff, or a frame or offset outside its buffer: freed without the hook, scratch untouched. The ring
  refuses a frame after the hook only at teardown (the kernel side reserves ring space first); it is then freed and
  counted (O4).
- **TX scratch:** zeroed for every dequeued packet except a marked multicast duplicate, which keeps it (Apple
  0x322f/0x3236). Apple zeroes at the top of the loop, before the gates; we zero after the gates and checks, which
  nothing can observe because a packet that fails them is freed. A group first pass is zeroed before it goes to the
  stash. The marked pass clears scratch +0x28 bit 7 before the hook (0x421f–0x4225). `FreePath::free()` clears the
  mark, as Apple clears private +0x90 bit 7 before every `deallocatePacket` (0x3d21).
- **Completion:** skipped without a hook and counted when the packet has no buffer or the AC isn't 0–3.
- **Sequence word:** one 12-bit counter per AC, using the value before the increment. It is stored little-endian on air, as
  Apple stores it (0x4358, no byte swap); the 802.3 length is big-endian (0x42f3). Apple counts per flow queue; per AC
  is [I] the same for one queue per AC (O9).
- **Group TX first pass:** stashed before any header is built, so the marked duplicate is encapsulated once.
- **Held batches:** every non-null entry is staged or freed exactly once, with one flush per batch. A stage our queue
  refuses frees that frame. The array isn't kept and its length isn't capped at 0x40. That each packet comes back
  through only one of 486/487, once, is the Family's side of the contract; `heldOutstanding()` (rxHeld − heldDelivered
  − heldFreed) shows frames still held.
- **Concurrency:** the RX drain, TX dequeue, TX completion and 486/487 may run at once. The Datapath holds no lock. A
  caller's own context (such as the RX workloop's gate) may be held across a hook call only if the 486/487 path,
  `DeliveryQueue` and `FreePath` never take it; one lock around the whole Datapath would invert the lock order with
  the Family's locks around 486. `heldOutstanding()` is clamped at 0 and exact only when no RX drain or 486/487 runs.
  Counters use relaxed atomics; our queue reports "gone" only by `stage()` returning false.
