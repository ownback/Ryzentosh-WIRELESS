# RE-W6b: packet scratch / packet_info_tag layouts and the four awdl0 hooks (25G241)

Issue: [WIRELESS#24](https://github.com/ownback/Ryzentosh-WIRELESS/issues/24) (W6), root issue ownback/Ryzentosh#18. Used by
[ADR-0003](../decisions/ADR-0003-awdl-datapath-hooks.md).
Follows [RE-W6](RE-W6-awdl-accounting.md) (§4 and §6). Worker: RE (claude-opus-5-5/high), 2026-12-08, read-only, host-side.
Lead checks: `AppleBCMWLANProximityInterface` binds slots 486/487 to its own code (CoreMac relocations 0x23daa8, 0x23dab0,
local targets); `IO80211NetworkPacket::getVirtualAddress` is defined in the Family (0x1cdf30); the `IOSkywalkNetworkPacket`
vtable has 61 slots (last at +0x1e0), from abi/25G241.json.
Binaries: `temp/apple-25G241/` IO80211Family (x86_64 slice), IOSkywalkFamily (x86_64), AppleBCMWLANCoreMac,
AppleBCMWLANBusInterfacePCIeMac ("bus kext"). The arm64e kexts weren't read (see §8).
Tools: llvm-objdump/llvm-nm 21, external relocations (`--macho -r`) for call targets, and vtable slots read from `__DATA`
(local targets) or from relocations (external targets).
Tags: **[V]** read at the cited symbol/address, **[I]** inferred, **[U]** unknown. Addresses are x86_64. All offsets in hex.
No Apple code is reproduced here. Only symbol names, addresses, offsets and prose descriptions.

## 0. Short answer

- `PacketSkywalkScratch*`, `packet_info_tag*` and `packet_info_tx*` are **one pointer to one 0x30-byte area**. The
  bus kext passes the same pointer for all three: TX hooks, RX hook, and the Family's own `skywalkReportTransmitStatus`.
  The area is a union: the same offset means different things on TX and on RX. [V]
- Apple keeps it in a separate 0x98-byte allocation, made once per packet object and pointed to from packet+0x78.
  Bytes 0x00–0x2f are the Family-visible part and are zeroed on every TX and RX use. Bytes 0x30–0x97 are private to
  Apple's driver. [V]
- Our driver needs: a zeroed area of at least 0x30 bytes per in-flight frame, non-null, written as in §1/§2, plus a packet
  class derived from **IO80211NetworkPacket** that overrides **`getVirtualAddress()` (vtable +0x1f0)**. The base
  version returns 0, and the Family adds an offset to the result and dereferences it without a null check (§6). [V]
- Return types: `inputPacket` returns `bool` (in %al). `logTxPacket`, `logSkywalkTxReqPacket` and
  `logTxCompletionPacket` return no value the caller can use (void). [V]
- `logTxCompletionPacket` doesn't touch the Data-mode counters (+0x79c/+0x7b0) or the AWDL Data-mode state. [V]
- New requirement found: awdl0's interface must override slots **486 `sendPendingPacketsToStack` (+0xf30)** and **487
  `freePendingPackets` (+0xf38)**. The Family holds RX frames from an AWDL peer it hasn't fully discovered yet
  (`out`=1) and later hands them back through these slots. The `IO80211VirtualInterface` defaults only IOLog. [V] (§4.3)

## 1. TX layout (PacketSkywalkScratch), Family-visible part

Writers: **D** = driver (Apple: bus kext), **F** = Family. "Read by" lists Family readers. The awdl0 column says whether
the read happens on the path Apple's awdl0 calls actually take.

| Off | Width | Meaning | Written by | Read by (Family) | Reached on awdl0? | Tag |
|---|---|---|---|---|---|---|
| 0x00 | u32 | firmware-internal delay, µs (from the completion message's timestamp fields × the core's tick unit) | D: `txCompRingDrain` 0xc548, infra-style completions only | `PeerMonitor::incrementTxExtStats` 0x1fa91c | no (see note A) | [V] |
| 0x02 | u16 | cleared before the awdl0 hook | D: `dequeuePackets` 0x42bb (role-6 path) | none found | – | [V] write, [U] meaning |
| 0x04 | u64 | ns, "handed to firmware" = +0x14 + fw field × unit × 1000 | D: `txCompRingDrain` 0xc521 | `incrementTxExtStats` 0x1fa8e2 | no (A) | [V] |
| 0x0c | u64 | ns, "completed" = +0x14 + fw field × unit × 1000 | D: `txCompRingDrain` 0xc55e | `incrementTxExtStats` 0x1fa920 | no (A) | [V] |
| **0x14** | **u64 (unaligned)** | **Family enqueue time, ns (absolutetime_to_nanoseconds(mach_absolute_time))** | **F: `PeerManager::skywalkLogTxPacket` 0xd8b70**, on every logTxPacket/logSkywalkTxReqPacket | `skywalkLogTxCompletionPacket` 0xd9715 (TX latency), `AWDLPeerManager::skywalkLogTxCompletionPacket` 0x94bf8 (real-time stats), `PeerMonitor::logTxPacket` 0x1f9741/0x1f982a, `incrementTxExtStats` 0x1fa8ea | **yes** | [V] |
| 0x1c | u32 | trace id (24 bits used) in kdebug records | not written by the x86 bus kext (full sweep, §7) | `PeerMonitor::logTxPacket` 0x1f98a2 (kdebug only), `incrementTxExtStats` 0x1fac28 (kdebug) | kdebug only | [V] read, [U] writer |
| 0x20 | u16 | firmware completion byte (zero-extended) | D: `txCompRingDrain` 0xc585 | `incrementTxExtStats` 0x1fa7fb (kdebug) | no (A) | [V] write, [U] meaning |
| 0x22 | u16 | TX rate, `ratespec2rate(ratespec)` | D: `txCompRingDrain` 0xc57c, role 2 only; **Apple leaves 0 on role 6** unless +0x28 bit 5 (0xc376 → 0xc605; Fable review of PR #27) | `AWDLPeerManager::skywalkLogTxCompletionPacket` 0x94d05 (rate average, one real-time peer only), `incrementTxExtStats` 0x1fa7e1 | only the AWDL real-time-peer average | [V] |
| 0x24 | u16 | packet lifetime (copied from the private +0x88) | D: `txCompRingDrain` 0xc595 | `incrementTxExtStats` 0x1fab2c/0x1fab55 | no (A) | [V] |
| **0x26** | **u16** | **per-AC TX sequence: low 16 bits of an atomic increment of a global per-AC counter** | **F: `skywalkLogTxPacket` 0xd8b95** | `skywalkLogTxPacket` dump 0xd8d82. `AWDLPeerManager::formatOutputPacket` 0xab23a uses the low 12 bits as the AWDL seq | yes (write) | [V] |
| 0x28 | u8 flags | bit3: "start of a measurement burst" (PeerMonitor resets its byte accumulator); bit5: completion takes the infra-style stats path; bit6: multicast dup in flight; bit7: multicast frame already stashed/duplicated | D: bit7 `dequeuePackets` 0x4066/0x4094/0x4225; bit6 `dupAndTransmitMcastPacket` 0x2b56, cleared 0x40ab; bit5 0x4488, cleared by `txCompRingDrain` 0xc330; byte cleared by `freeMulticastPacket` 0x2c1c | bit3: `PeerMonitor::logTxPacket` 0x1f9736 | bit3 read on awdl0; Apple never sets it | [V] (bit3 writer: none in the x86 bus kext) |
| 0x29 | u8 | high nibble of the AWDL seq field (the AC; corrected after the Fable review of PR #27) | not written on TX by the x86 bus kext (it builds the seq from the queue's ivars +0xb8 directly, the same value it passes as the AC argument at 0x439c/0x4468, 0x4340–0x4358) | `AWDLPeerManager::formatOutputPacket` 0xab243 | no (formatOutputPacket isn't on the hook path) | [V] read, [I] meaning |
| 0x2a | u8 | firmware completion byte | D: `txCompRingDrain` 0xc565 | `incrementTxExtStats` 0x1fa7ee (kdebug) | no (A) | [V] write, [U] meaning |
| 0x2b | u8 | split TX status class (0, 1/3 from bit tests, 4 = status 0xa) | D: `txCompRingDrain` 0xc5e6/0xc5f3/0xc815 | `incrementTxExtStats` 0x1fab1c, `skywalkLogTxCompletionPacket` 0xd9817 (passed to `incrementTxStatus`) | no (A, B) | [V] |
| 0x2c | u8 | split TX status sub-class (0/1/2) | D: `txCompRingDrain` 0xc819/0xc82a/0xc834 | `incrementTxExtStats` 0x1fab24, `PeerMonitor::incrementTxStatus` 0x1f9244 | no (A, B) | [V] |
| 0x2d | u8 | "was requeued" (private +0x90 bit4) | D: `txCompRingDrain` 0xc46f | `incrementTxExtStats` 0x1fac1c | no (A) | [V] |
| 0x2e | u8 | requeue count (private +0x8e) | D: `txCompRingDrain` 0xc47c | `incrementTxExtStats` 0x1fa805 | no (A) | [V] |
| 0x2f | u8 | failed-attempt counter (incremented on non-zero status) | D: `txCompRingDrain` 0xc485 | none found | – | [V] write |

Notes:
- **A.** On Apple's awdl0 path these fields stay zero: [V]
  - `txCompRingDrain` fills them only for role 2 (0xc370 → 0xc3f5 → 0xc45a), or when +0x28 bit5 turns the packet
    into the infra path (0xc321–0xc333).
  - Role 6 only sets the completion status (0xc376–0xc3b7).
  - The Family reads them only in `incrementTxExtStats`. `PeerManager::skywalkLogTxCompletionPacket` calls that only
    when one of its last two bools is set (0xd99cb–0xd99e4). `VirtualInterface::logTxCompletionPacket` passes a literal 0
    and the hook's last bool there (0x1b10a9–0x1b10ad), and Apple passes 0 for that last bool (0x5eff).
  - Leaving them 0 is safe: every delay computation compares before subtracting (0x1fa8ef, 0x1fa928, 0x1fa961).
- **B.** `incrementTxStatus` gets the scratch only when that same bool is set (0xd9803–0xd98ba). Otherwise it gets NULL
  and tests for it (0x1f9231).
- Size: the Family reads up to +0x2e on TX. Apple zeroes 0x00–0x2f per use (§3). **Minimum 0x30 bytes, any 8-byte
  alignment** (Apple's is a kalloc-type allocation; x86 tolerates the unaligned u64 at +0x14). [V] size, [I] alignment
  requirement.
- **Must be non-null** for `logTxPacket`/`logSkywalkTxReqPacket`: `skywalkLogTxPacket` stores +0x14/+0x26 without a
  check (0xd8b70). `skywalkLogTxCompletionPacket` logs and returns early on a null scratch (0xd96db → 0xd9862). [V]

## 2. RX layout (packet_info_tag): same pointer, same area

Apple's writer for an awdl0 frame is `AppleBCMWLANPCIeSkywalk::rxCompRingDrain` (0xb04b–0xb0a8) and `getRxTimeStamp`
(0xeaf4), both before the `inputPacket` call at 0xb65c. The area was zeroed when the buffer was posted (§3), so every
field Apple doesn't write is 0.

| Off | Width | Meaning | Written by (Apple, awdl0) | Read by (Family) | Reached on awdl0? | Tag |
|---|---|---|---|---|---|---|
| 0x00 | s16 | RSSI, dBm (sign-extended s8 from the RX completion message) | D: 0xb095 | `PeerMonitor::incrementRxExtStats` 0x1fafcd | no (C) | [V] |
| 0x03 | u8, bit0 | flag picking a letter in the `Rx(%s%s%s)` debug line | not written (0) | `skywalkInputPacket` 0xda94a (log only) | log only | [V] read, [U] meaning |
| 0x04 | u64 | host receive time, µs (continuous time) | D: `getRxTimeStamp` 0xeb54 | `incrementRxExtStats` 0x1faf91 (low 32 bits used) | no (C) | [V] |
| 0x0c | u32 | RX rate, `ratespec2rate(ratespec)` | D: 0xb08d | `incrementRxExtStats` 0x1fafc1 (kdebug) | no (C) | [V] |
| 0x10 | u32 | firmware "pushed to host" time, µs = +0x14 + ticks × unit | D: `getRxTimeStamp` 0xebc1 | `incrementRxExtStats` 0x1faf9f | no (C) | [V] |
| **0x14** | **u32** | **firmware RX time, µs, in the host's continuous-time base** (latency = now_µs − this) | **D: `getRxTimeStamp` 0xeba7/0xebb0** | **`InterfaceMonitor::logRxCompletionPacket` 0x1f48d2/0x1f4931** (skipped if 0; tallied only if the latency is < 4 s), `incrementRxExtStats` 0x1faf80 | **yes** (when the interface monitor's flag is set) | [V] |
| **0x18** | **u8** | **TID 0–7** (bits 7:5 of a message byte); mapped TID→AC with `kTid2Ac` | **D: 0xb079** | **`logRxCompletionPacket` 0x1f4888**: a value ≥ 8 prints an IOLog line **per frame** and skips the histogram | **yes, unconditionally** | [V] |
| 0x22 | u16 | rate in the dump/kdebug record (the TX meaning) | not written on RX by the x86 bus kext (stays 0) | `skywalkInputPacket` 0xda831 (dump), `incrementRxExtStats` 0x1fb14f (kdebug) | log only | [V] read, [I] Apple leaves 0 |
| 0x24 | u32 | cleared by the Family on one debug-log path | F: `skywalkInputPacket` 0xdafe5 | – | debug only | [V] |
| 0x28 | u8 | band: 1 = 2.4 GHz, 2 = 5 GHz (1 + a message bit) | D: 0xb0a8 | `incrementRxExtStats` 0x1fb1e5 | no (C) | [V] |
| 0x29 | u8 | AC from TID (4 if TID > 7) | D: only for roles other than 6/10, `RxCompletionQueue::enqueuePackets` 0x79e2 | `skywalkInputPacket` 0xdac9d (infra-relay path, role-1 interface) | no | [V] |
| 0x2a | u8 | relay byte | not written on RX | `skywalkInputPacket` 0xdaca1 (infra relay) | no | [V] read, [U] meaning |
| 0x00–0x2a | 0x2b bytes | copied whole into the debug/pcap record | – | `skywalkInputPacket` 0xdaaec–0xdab17 and the phdr length 0x2b at 0xda841 | log only | [V] |

- **C.** `incrementRxExtStats` runs only if `(role == 2 || inputPacket's 5th bool) && peer has a monitor`
  (`skywalkInputPacket` 0xda6a9–0xda6cc). awdl0 is role 6 and Apple passes 0 as the 5th bool (0xb659), so it isn't
  reached on Apple's awdl0 path. [V]
- **Must be non-null**: `logRxCompletionPacket` dereferences +0x18 before any check (0x1f4888). It runs whenever the
  interface has an InterfaceMonitor (`VirtualInterface::inputPacket` 0x1b0cdc–0x1b0ceb). [V]
- **What the driver must fill for awdl0** to match Apple: +0x18 = TID (0–7, never ≥ 8) and +0x14 = RX time in µs
  (`mach_continuous_time` → ns / 1000, truncated to 32 bits; 0 just disables the latency histogram). Filling +0x00 RSSI,
  +0x04, +0x0c rate, +0x10 and +0x28 band is optional for awdl0 but cheap and matches Apple. [V] reads, [I] "optional".

## 3. Where the +0x78 pointer comes from (Apple), and what we need

- [V] `AppleBCMWLANPCIeSkywalkPacket` instance size is **0x80** (`MetaClass::alloc` 0x924a passes 0x80). That is
  `IO80211NetworkPacket` (0x78) plus one pointer at +0x78. `getScratch()` (0x950c) returns that pointer.
- [V] `initWithPool` (0x92f8) allocates the scratch with `IOMallocType` (0x9316) **before** chaining to the superclass
  `initWithPool` (0x9337), and stores it at +0x78. `free()` (0x944e) bzeroes **0x98** bytes and calls `IOFreeTypeImpl`.
  So it is separate memory, one block per packet object, living as long as the object. Pool packets are long-lived and
  reused.
- [V] The first 0x30 bytes are zeroed per use:
  - TX: in `TxSubmissionQueue::dequeuePackets` (0x3238–0x324e), for every packet dequeued from Skywalk, except
    multicast duplicates already marked (private +0x90 bit7).
  - RX: in `RxSubmissionQueue::dequeuePackets` (0x6607–0x661f), for every buffer posted to the firmware.
  - `duplicatePacket` (0x8a84) does the same for duplicates.
  - The exported `prepare()` (0x8bf2) does the same but has no caller in this kext.
- [V] Private part (bus kext only; the Family never sees it): +0x30 queue linkage (`getChain`), +0x40 back-pointer to the
  packet, +0x48 bus address, +0x50 VA (`getVirtualAddress` returns this), +0x58 enqueue time, +0x60 remaining lifetime,
  +0x68 ingress/egress timestamp, +0x70 packet id, +0x74 signature, +0x78 buffer size, +0x80 completion status,
  +0x84 firmware TX status, +0x88 lifetime, +0x8a flow-queue index, +0x8c TX headroom, +0x8e requeue count,
  +0x90 flags (low nibble AC; bit4 requeued; bit5 PTM; bit6 local; bit7 dup).
- [I] The Family can't depend on packet+0x78: `IO80211NetworkPacket` ends at 0x78, and every Family function takes the
  pointer as an argument. **What we need**: any stable, writable, zero-initialised block of at least 0x30 bytes per
  in-flight frame, passed as the hook argument and kept alive until `logTxCompletionPacket` returns (TX) or until the
  frame is delivered or freed (RX, including frames the Family holds, §4.3). An embedded member of our packet subclass
  works as well as Apple's separate allocation. Zero it at the start of each TX submission and each RX buffer post,
  as Apple does.

## 4. The remaining hook arguments

### 4.1 `inputPacket(pkt, info, ether_header* eh, bool* out, bool b5)`, Apple call 0xb65c

- [V] The firmware hands an AWDL data frame as 802.3 + LLC/SNAP: dst(6), src(6), len(2), `AA AA 03 00 17 F2 08 00`,
  then 2 bytes (Apple's encapsulation writes `03 04` there), a seq u16, a zero u16 and the original EtherType. The
  frame must be at least 0x1c bytes (0xb1a8).
- [V] Apple checks seven SNAP bytes (0xb20f–0xb238; the trailing `00` at +0x15 isn't compared there), copies dst+src forward by 16 bytes (0xb243–0xb251) and adds 16 to
  headroom and data offset, subtracting 16 from the length (0xb256–0xb276). It then sets data offset, data length and
  link-header offset (0xb603, 0xb613, 0xb61f).
- [V] Result: **at the Skywalk boundary an awdl0 RX frame is plain Ethernet II** (dst, src, EtherType). `eh` =
  `getVirtualAddress() + getDataOffset()` (0xb62a–0xb642), the start of that header. The Family reads `eh[0]` (group
  bit), `eh+6` (source → peer lookup) and the group-address bytes.
- [V] `out`: a pointer to a stack byte that Apple zeroes first (0xb5f1). The Family sets it to 1 in
  `IO80211AWDLPeer::skywalkInputPacket` (0x3c9e5) when the peer isn't discovered on both sides yet and the frame went
  onto the peer's PPP-wait queue (`enqueuePPPWaitPacketAtTail`). That function then returns 1, and the Family now owns
  the packet (§4.3).
- [V] `b5` (5th bool): Apple passes **0** at every call site (0xb659, 0xb31c, 0x7a00). Inside the Family it only gates
  `PeerMonitor::incrementRxExtStats` for non-infra roles (0xda6a9). [I] It means "collect low-latency/extended RX
  stats". Pass 0.

### 4.2 `logTxCompletionPacket(pkt, scratch, uint8_t* hdr, ac, int status, uint, bool, bool)`, Apple call 0x5f04

| Arg | Apple passes (0x5e07–0x5f03) | Family use | Tag |
|---|---|---|---|
| pkt | the completed packet. Skipped entirely if private +0x90 bit4 (requeued) is set, 0x5e4b | `getDataLength`, `getVirtualAddress`, `getHeadroom`, `getDataOffset`, multicast/broadcast tests | [V] |
| scratch | pkt+0x78 | +0x14 (latency); +0x22 for the AWDL real-time peer; the rest only via `incrementTxExtStats` (not reached) | [V] |
| `uint8_t* hdr` | `getVirtualAddress() + getHeadroom()`: start of the frame as sent. For awdl0 that is the 802.3+SNAP header Apple built at TX (§4.4), so bytes 0–5 = dst MAC | `findCachedPeer(hdr)` (peer manager +0x120) on the dst MAC, 0x1b1072 | [V] |
| ac | private +0x90 low nibble (the packet's AC) | per-AC queue fill, latency | [V] |
| int status | private +0x80 = the completion status Apple set in `txCompRingDrain` (0 = success; otherwise from `kWlToHostTxStatusMap`) | `updateTxPacketStats` on the peer (peer +0x188), `skywalkReportTransmitStatus` | [V] |
| uint | `getCapacity()` of the TX completion queue (0x5ed7) | only stored into the debug-dump record (0xd9c31) | [V] |
| bool 7 | `isLinkMulticast()` (0x5e25) | passed to `skywalkReportTransmitStatus` as its last bool | [V] |
| bool 8 | literal 0 (0x5eff) | together with the Family's own literal 0, gates `incrementTxExtStats` and the scratch-reading `incrementTxStatus` | [V] |

Family effect for awdl0 (`IO80211AWDLPeerManager` slot +0x138 = `AWDLPeerManager::skywalkLogTxCompletionPacket`):
- [V] With no peer found, the per-peer step is skipped. `skywalkReportTransmitStatus` still runs and only increments a
  "no peer" counter at peer-manager +0x81c (0xda479).
- [V] With a peer, the AWDL override updates real-time stats (+0x14, +0x22, only for the real-time peer at +0x3f60/+0x40c8),
  then the base `skywalkLogTxCompletionPacket` runs: peer `updateTxPacketStats`, `PeerMonitor::txLatency`, queue fill,
  link-quality monitor, the infra/time-sync peer databases for other roles, and the debug dump. Then
  `updateSkywalkReportTransmitStatus` runs on the peer.
- [V] **No store to +0x79c, +0x7b0 or +0x7b4** in `VirtualInterface::logTxCompletionPacket`, either
  `skywalkLogTxCompletionPacket`, `skywalkReportTransmitStatus` or `updateSkywalkReportTransmitStatus` (grep of each
  body). So TX completion doesn't feed the Data-mode check.
- [V] `skywalkReportTransmitStatus` ignores its `packet_info_tx*` argument, which is the scratch (passed at 0x1b10d5).

### 4.3 Held RX frames: two more slots awdl0 must implement

- [V] When `out` = 1, the Family later returns held frames through `sendPendingPacketsToStack(IO80211NetworkPacket**,
  uint)` and `freePendingPackets(...)` on the interface. `IO80211AWDLPeerManager::sendPendingPacketsToStack` (0xb59e6)
  and `freePendingPackets` (0xb5c40) tail-call interface vtable **+0xf30 / +0xf38** (abi slots 486/487).
- [V] `IO80211VirtualInterface`'s own implementations (0x1b1e68, 0x1b1e88) only IOLog.
- [V] Apple's `AppleBCMWLANProximityInterface` overrides both (CoreMac 0x171716, 0x171812). The send override stages
  each packet on its RX completion queue (queue vtable +0x340, `stagePacket(pkt, false, false)`) and then flushes it.
  The free override tail-calls the queue's `freePendingPackets` (+0x348).
- [I] Without these overrides, frames from a peer in PPP wait leak, or never reach the stack.

### 4.4 TX header at the hook (for completeness)

- [V] On awdl0, `dequeuePackets` rewrites the Ethernet II frame into the same 802.3+SNAP AWDL form **before** calling
  `logSkywalkTxReqPacket`. It lowers headroom by 16 (0x4271), rebuilds the header (0x42dd–0x4358: dst, src, BE length,
  SNAP `AA AA 03 00 17 F2 08 00`, `03 04`, seq = (AC << 12) | per-flow-queue seq, the AC from queue ivars +0xb8, 0, EtherType), and sets data
  offset, length and link-header offset (0x4368–0x4384).
- [V] The `dstMac` argument is `getVirtualAddress() + new headroom` (0x428a–0x428d, 0x43ac): the start of that header.
  The Family treats it as an `ether_header*` (`preQueuePacketCheckQuietMode`, 0x1af27b), so bytes 0–11 must be dst/src.
  `getDataLength()` at the hook includes the 16 extra bytes; the Family adds it to its byte counter +0x7c4.
- [V] `AWDLPeerManager::formatOutputPacket` (0xab190, slot +0x140) and `formatInputPacket` (0xab28c, slot +0x148) are the
  Family's own copies of this encap/decap. No Apple x86 kext references them.

## 5. Return types (for the verified-returns table)

| Hook | Return | Family body evidence | Apple call site |
|---|---|---|---|
| `inputPacket` (362, +0xb50) | **bool** (%al) | `VirtualInterface::inputPacket`: returns the %al of `skywalkInputPacket` (0x1b0de7 → 0x1b0dfa); that is the peer's `skywalkInputPacket` result (`movl %r12d,%eax` at 0xdad74, from 0xda677). 0 on the drop paths (0x1b0f5d → 0x1b0d2f); 1 with no peer manager (0x1b0d2c). Role 7 tail-jumps to `PeerManager::inputPacket` (0x1b0d2a) | 0xb65c, `testb %al,%al` at 0xb662 |
| `logTxPacket` (359, +0xb38) | **void** | tail-jumps to `skywalkLogTxPacket` (0x1b1033). Its epilogue leaves the stack-guard value in %rax (0xd8f57–0xd8f78): no result. With no peer manager it returns at once (0x1b1038) | 0x447d; the next instruction overwrites %rax (0x4484) |
| `logSkywalkTxReqPacket` (364, +0xb60) | **void** | plain `retq` without setting %rax (0x1af28e), or a tail-jump to `preQueuePacketCheckQuietMode` for role 6 (0x1af27b) | 0x43b7; the next instruction loads %rdi, and %rax is unused (0x43be) |
| `logTxCompletionPacket` (360, +0xb40) | **void** | returns after `skywalkReportTransmitStatus` without setting %rax (0x1b10dd–0x1b10f6) | 0x5f04; %rax is overwritten at 0x5f0f |

## 6. Packet virtuals and helpers on the four hook paths

Slot names come from the `IO80211NetworkPacket` vtable (Family 0x2f5038) and Apple's subclass vtable (bus 0x6f548).
`IOSkywalkNetworkPacket`'s vtable ends at +0x1e0. **+0x1e8 to +0x238 exist only from `IO80211NetworkPacket` on**, so a
plain `IOSkywalkNetworkPacket` would crash at +0x1f0. [V]

| Slot / function | Name | Who calls it on the hook paths | IO80211NetworkPacket default | Need |
|---|---|---|---|---|
| +0x140 | `IOSkywalkPacket::getDataLength` | all four paths (byte counters, LQM, PeerMonitor) | generic, correct | none |
| +0x150 | `IOSkywalkPacket::getDataOffset` | TX completion (0xda132), Apple's own RX `eh` computation | generic | keep it equal to headroom/link-header offset as Apple does |
| **+0x1f0** | **`IO80211NetworkPacket::getVirtualAddress`** | `VirtualInterface::logTxPacket` (0x1b0fea, **no null check**, pointer + headroom → `findCachedPeer`), `skywalkLogTxPacket` (0xd8cf0, null-checked, debug only), `skywalkLogTxCompletionPacket` (0xd9c00, 0xd9f93, 0xda122), `skywalkInputPacket` (log path), Apple's TX completion `hdr` | **returns 0** (0x1cdf30) | **override: return the buffer base VA** (the address that `getHeadroom()` and `getDataOffset()` are relative to). Apple returns segment VA + buffer offset in the segment (0x93f9–0x9408, 0x9498) |
| +0x1f8 | `IO80211NetworkPacket::getBufferSize` | not on the hook paths; Apple's RX bounds check (0xaffb) | returns 0 | optional |
| +0x228 / +0x238 / +0x208 | `isPTMMode` / `getIngressEgressTimestamp` / `getPktEnqueueTime` | `incrementTxExtStats` (not reached on awdl0), `skywalkLogTxCompletionPacket` 0xda2a6 (`isPTMMode`, debug record) | false / 0 / 0 | defaults are fine |
| +0x210 / +0x218 | `set/getFirmwareTxStatus` | Apple's driver only | no-op / 7 | optional |
| non-virtual | `IOSkywalkNetworkPacket::getHeadroom` (`kern_packet_get_headroom`) | all TX paths (frame start = VA + headroom) | generic | set headroom = offset of the link header from the buffer base |
| non-virtual | `getServiceClass` | RX per-class counter `0x7a0[svc]` (0xda5f4), LQM | generic | set the service class on RX packets as Skywalk expects |
| non-virtual | `isLinkMulticast` / `isLinkBroadcast` / `isTimestampRequested` / `getTimestamp` | TX completion | generic | none |

## 7. Method notes

- [V] Scratch writers in the bus kext come from a sweep of the whole x86 disassembly: every store with an offset below
  0x30 through a register loaded from `0x78(%reg)` (that excludes `pcapFillBusState`), plus a read of
  `txCompRingDrain`, `rxCompRingDrain`, `getRxTimeStamp`, `dequeuePackets` and `TxCompletionQueue::enqueuePackets`.
  `setRXTimestamp`/`setTXTimestamp` don't load +0x78.
- [V] The Family readers are the functions listed in the brief plus `skywalkReportTransmitStatus`,
  `updateSkywalkReportTransmitStatus`, `PeerMonitor::incrementTxStatus`, `LinkQualityMonitor::record*` (these take the
  pointer but never dereference it), and `AWDLPeerManager::format{Output,Input}Packet`.
  `PeerMonitor::updateTxCompletionStatus(…, PacketSkywalkScratch*, …)` has no caller reachable from the hooks.

## 8. Still [U], and what would settle it

| Item | What would settle it |
|---|---|
| Meaning of TX +0x20, +0x2a and of +0x02; meaning of RX +0x03 bit0 and +0x2a | Broadcom `BCOMIPCTxCompleteMessage`/`RxCompleteMessage` field names (not needed: none is read on the awdl0 path except in logs) |
| Writer of TX +0x1c (trace id) and +0x28 bit3 | Read the arm64e bus kext `AppleBCMWLANBusInterfacePCIe` and the flow-queue `fwRingFill` paths (only kdebug and a byte-rate burst use them) |
| Whether the arm64e bus kext fills the same fields | Same sweep on `temp/apple-25G241/AppleBCMWLANBusInterfacePCIe` (arm64e). The Family side is common code, so its offsets are already fixed |
| Units of `ratespec2rate` (+0x22 TX, +0x0c RX) | Read `ratespec2rate` in the bus kext; matters only for the real-time-peer rate average |
| Runtime: is +0x14 (RX µs) close enough to the host clock that the < 4 s latency window is met? | Bench: with the InterfaceMonitor flag on, check the RX-latency histogram is populated (functionally irrelevant to Data mode) |

## 9. Checklist for our driver (derived)

1. Packet class: derive from `IO80211NetworkPacket`, override `getVirtualAddress()` to return the buffer base, and keep
   headroom = data offset = link-header offset. [V] requirement
2. Per-frame scratch: at least 0x30 bytes, zeroed at each TX dequeue and each RX post, alive until completion, delivery
   or free. [V]
3. awdl0 RX:
   - Strip the 16-byte SNAP part into Ethernet II, as Apple does, before the hook.
   - Fill info+0x18 = TID (< 8) and +0x14 = µs RX time.
   - Call `inputPacket(pkt, info, eh = VA + dataOffset, &out(=0; the Family also zeroes `*out` itself at 0xda5ba, and Apple passes a null `out` on the role-10 path, 0xb319), false)`.
   - On a true return with `out` clear, deliver the frame. With `out` set, the Family holds it. On false, drop it. [V]
4. awdl0 TX:
   - Encapsulate to 802.3+SNAP first.
   - Then call `logSkywalkTxReqPacket(pkt, scratch, VA + headroom, ac, isUnicast)`.
   - The Family writes +0x14/+0x26, which the completion path later reads. [V]
5. awdl0 TX completion: `logTxCompletionPacket(pkt, scratch, VA + headroom, ac, status (0 = ok), anyUint,
   isLinkMulticast, false)`. Not needed for Data mode; it feeds latency and peer TX stats. [V]
6. awdl0 interface: override slots 486/487 (`sendPendingPacketsToStack`, `freePendingPackets`) to deliver or free held
   frames through our RX completion queue. [V] requirement
