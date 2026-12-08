// SPDX-License-Identifier: GPL-3.0-only
// awdl0 datapath: where RX, TX and TX completion call the Family's per-frame hooks (ADR-0003 §3-§7).
//
// Pure logic: no kernel headers, so the host tests build it. The kernel side implements the small
// interfaces below and turns each HookSink call into the matching IO80211VirtualInterface virtual call
// (slots 362, 364, 360). libkern has no multiple inheritance, so RyzentoshAWDLInterface (an OSObject)
// can't derive from these interfaces: the kernel side implements them as plain adapter members that
// point back at the interface, its packets and its queues.
// Nothing here reports interface data stats to the Family (slot 453): Apple's x86 kexts don't, the
// hooks are the counting path (ADR-0003 §1). tests/abi checks that no source under src/ names that method.
//
// Concurrency (ADR-0003 §7):
// - Four entry groups may run at the same time as each other: the RX drain (postRxBuffer, receive,
//   endReceive), TX dequeue (transmit), TX completion (complete) and the Family's held-frame calls
//   (sendPendingPacketsToStack, freePendingPackets, slots 486/487, in Family contexts).
// - Shared state, and who must serialise it: the RX drain calls are serialised by the caller (they share
//   the staged flag); transmit may run concurrently for different ACs but not for the same AC (each AC has
//   its own sequence counter, O9). complete and 486/487 touch only the counters, so the Datapath needs no
//   serialisation for them; what the Family guarantees about 486/487 is O3.
// - The Datapath holds no lock. A caller may hold its own context (for example our RX workloop's gate)
//   across a hook call only if neither the 486/487 path nor DeliveryQueue or FreePath ever takes it: the
//   Family may call 486 holding its own locks while our RX drain is inside inputPacket, so a lock on both
//   paths would invert the lock order. For the same reason one lock around the whole Datapath isn't allowed.
// - The environment is fixed at construction; Counters are updated with relaxed atomics. DeliveryQueue and
//   FreePath must be safe to call from all four groups at once, FirmwareRing and MulticastStash from
//   transmits on different ACs at once.
#ifndef RZW_AWDL_DATAPATH_HPP
#define RZW_AWDL_DATAPATH_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace awdl {

// The kernel side's RyzentoshAWDLPacket. The datapath never dereferences it.
struct Packet;

// One area serves as PacketSkywalkScratch (TX), packet_info_tag (RX) and packet_info_tx (RE-W6b §0).
// The packet owns it and it lives until TX completion, delivery, or the free through slot 487.
struct alignas(8) Scratch {
    uint8_t bytes[0x30];
};
static_assert(sizeof(Scratch) == 0x30, "the Family reads up to +0x2e");
static_assert(alignof(Scratch) == 8, "8-byte aligned, as Apple's allocation");

constexpr size_t kRxTimeOffset = 0x14; // u32, firmware RX time in µs on the host's continuous-time base
constexpr size_t kRxTidOffset = 0x18;  // u8, TID 0-7
constexpr uint8_t kMaxTid = 7;
constexpr uint8_t kAwdlRole = 6;               // interface ivars +0x58 on awdl0
constexpr int32_t kNoInterfaceId = -1;         // IO80211SkywalkInterface::getInterfaceId() without an id
constexpr size_t kEncapsulation = 16;          // LLC/SNAP (8) + AWDL data header (8) after the 802.3 length
constexpr size_t kEthernetHeader = 14;         // dst, src, EtherType
constexpr size_t kMinRxFrame = 30;             // 802.3 header (14) + encapsulation + EtherType
constexpr uint32_t kMaxHeadroom = 0xff;        // IOSkywalkPacket::setHeadroom(unsigned char)
constexpr size_t kTxGroupFlagOffset = 0x28;    // TX scratch: bit 7 picks the multicast stash or send path
constexpr uint8_t kTxGroupFlag = 0x80;         // (bus kext 0x4020-0x4025); cleared before the hook (0x421f-0x4225)
constexpr uint32_t kSequenceMask = 0xfff;      // the AWDL sequence word: AC << 12 | 12-bit sequence
constexpr uint8_t kAcCount = 4;                // apple80211_wme_ac BE, BK, VI, VO
constexpr uint32_t kFamilyPendingBatch = 0x40; // the Family's held-frame array (ADR-0003 §7)

// The three Family hooks on the awdl0 interface. The kernel side calls through the vtable and doesn't
// override them (ADR-0003 §1). logTxPacket (slot 359) isn't on Apple's awdl0 path, so it isn't here.
class HookSink {
public:
    // Slot 362. Returns the Family's bool; *held is the bool* argument.
    virtual bool inputPacket(Packet *packet, Scratch *info, uint8_t *etherHeader, bool *held, bool extendedStats) = 0;
    // Slot 364.
    virtual void logSkywalkTxReqPacket(Packet *packet, Scratch *scratch, uint8_t *frame, uint8_t ac,
                                       bool isUnicast) = 0;
    // Slot 360.
    virtual void logTxCompletionPacket(Packet *packet, Scratch *scratch, uint8_t *frame, uint8_t ac, int status,
                                       uint32_t queueCapacity, bool linkMulticast, bool extendedStats) = 0;

protected:
    ~HookSink() = default;
};

// Our packet object, with Skywalk's widths. Headroom, data offset and link-header offset stay equal
// (ADR-0003 §3), so the narrowest of them, the 8-bit headroom, bounds the offset we set.
class PacketAccess {
public:
    virtual uint8_t *buffer(Packet *packet) = 0;      // RyzentoshAWDLPacket::getVirtualAddress()
    virtual uint16_t dataOffset(Packet *packet) = 0;  // getDataOffset()
    virtual uint32_t dataLength(Packet *packet) = 0;  // getDataLength()
    virtual uint32_t bufferSize(Packet *packet) = 0;
    // setHeadroom(offset), setDataOffset(offset), setLinkHeaderOffset(offset), setDataLength(length).
    virtual void setData(Packet *packet, uint8_t offset, uint32_t length) = 0;
    virtual Scratch *scratch(Packet *packet) = 0;

protected:
    ~PacketAccess() = default;
};

// Our RX completion queue for awdl0. stage() returning false is the only "queue gone" signal: the kernel
// side's queue answers false once the interface is stopping, and the datapath frees the packet.
class DeliveryQueue {
public:
    virtual bool stage(Packet *packet) = 0;
    virtual void flush() = 0;

protected:
    ~DeliveryQueue() = default;
};

// Returns a packet to our pool. free() also clears the packet's mark (MulticastStash::isMarked): Apple clears
// private +0x90 bit 7 at the call site before every deallocatePacket (0x3d21), and the pool doesn't, so a
// recycled packet must never come back marked.
class FreePath {
public:
    virtual void free(Packet *packet) = 0;

protected:
    ~FreePath() = default;
};

// Facts about the awdl0 interface and the chip, read per frame.
class InterfaceFacts {
public:
    virtual bool hasPeerManager() = 0;
    virtual uint8_t role() = 0;
    // The three TX gates, in Apple's order (bus kext 0x340b, 0x3424, 0x3440).
    virtual bool interfaceEnabled() = 0; // our isInterfaceEnabled (slot 414)
    virtual int32_t interfaceId() = 0;   // IO80211SkywalkInterface::getInterfaceId(); kNoInterfaceId fails
    virtual bool chipReady() = 0;        // our isChipInterfaceReady (slot 367)

protected:
    ~InterfaceFacts() = default;
};

// The first pass of a group-addressed TX frame, and the mark on the duplicate that comes back.
// Apple has two flags: private +0x90 bit 7, set only on the duplicate (duplicatePacket 0x8b4a), keeps the
// scratch from being zeroed (0x322f/0x3236); scratch +0x28 bit 7 picks stash or send (0x4020-0x4025), and the
// second pass clears it before the hook (0x421f-0x4225), as transmit() does. isMarked() stands for both
// until O2 (ADR-0003) traces who sets the scratch bit and whether the two can differ. Until then the kernel
// side owns the mark and stashMulticastPacketPair.
class MulticastStash {
public:
    // A marked packet keeps its scratch at dequeue (Apple skips the zeroing, 0x322f/0x3236).
    virtual bool isMarked(Packet *packet) = 0;
    // Takes the packet. The kernel side duplicates it and hands the pair to
    // IO80211VirtualInterface::stashMulticastPacketPair(IO80211NetworkPacket*, IO80211NetworkPacket*), which the
    // Family exports and doesn't declare virtual; its return type is unverified until O2 closes.
    virtual void stash(Packet *packet) = 0;

protected:
    ~MulticastStash() = default;
};

// The firmware TX ring. The kernel side reserves ring space before it calls transmit(), so submit() fails
// only at teardown: the frame is then freed and counted. The Family has already counted its request by
// then; whether it should also get a failure completion is part of O4.
class FirmwareRing {
public:
    virtual bool submit(Packet *packet) = 0;

protected:
    ~FirmwareRing() = default;
};

enum class RxOutcome : uint8_t {
    Delivered,   // inputPacket 1 with the held byte clear: staged on our queue
    Held,        // inputPacket 1 with the held byte set: the Family owns it (slots 486/487)
    Dropped,     // inputPacket 0: freed (unknown peer, or the Family's descriptor pool is full)
    Malformed,   // not 802.3 + LLC/SNAP + AWDL, or offsets Skywalk can't hold: freed without the hook
    NotRoutable, // no peer manager or role isn't 6: freed without the hook
    QueueGone,   // inputPacket 1 but our queue refused it: freed
};

enum class TxOutcome : uint8_t {
    Submitted,   // the hook ran and the ring took it
    NotReady,    // a gate failed (disabled, no interface id, chip not ready): freed and counted, as Apple does
    Stashed,     // group-addressed first pass: handed to MulticastStash without the hook
    Malformed,   // too short, too long, bad headroom, outside the buffer or a bad AC: freed without the hook
    NotRoutable, // no peer manager or role isn't 6: freed without the hook
    RingRefused, // the hook ran but the ring refused it (teardown): freed
};

struct TxCompletion {
    Packet *packet;
    int status;             // 0 = success. TODO(O4): which other values the Family tells apart
    uint32_t queueCapacity; // our TX completion queue's capacity, as Apple passes getCapacity()
    uint8_t ac;
    bool linkMulticast; // IOSkywalkPacket::isLinkMulticast(), as Apple passes it (0x5e25)
    bool requeued;      // skipped without a hook, as Apple skips them (0x5e4b)
};

// The driver's own awdl0 counters (TESTPLAN row 12 compares the Family's counts against these).
// Datapath::counters() reads every field: add new ones there too.
struct Counters {
    uint64_t rxDelivered, rxHeld, rxDropped, rxMalformed, rxNotRoutable, rxQueueGone, rxTidOutOfRange;
    uint64_t txSubmitted, txNotReady, txStashed, txMalformed, txNotRoutable, txRingRefused;
    uint64_t txCompleted, txCompletionRequeued, txCompletionNotRoutable, txCompletionMalformed;
    uint64_t heldDelivered, heldFreed;
};

// Every interface must be non-null.
struct Environment {
    HookSink *hooks;
    PacketAccess *packets;
    DeliveryQueue *queue;
    FreePath *freePath;
    InterfaceFacts *facts;
    MulticastStash *multicast;
    FirmwareRing *ring;
};

class Datapath {
public:
    explicit Datapath(const Environment &environment);

    // RX drain. An RX buffer is posted to the firmware: zero its scratch (Apple 0x6607).
    void postRxBuffer(Packet *packet);
    // One received awdl0 data frame at its data offset, as 802.3 + LLC/SNAP + AWDL header.
    // TODO(O1): what the MT7922 hands up is unknown; the kernel side converts to this form first.
    RxOutcome receive(Packet *packet, uint8_t tid, uint32_t rxTimeMicroseconds);
    // After a drain: flushes our queue if receive() staged anything.
    void endReceive();

    // TX dequeue. One Ethernet II frame dequeued from Skywalk for awdl0 on access category ac.
    TxOutcome transmit(Packet *packet, uint8_t ac);
    // TX completion.
    void complete(const TxCompletion &completion);

    // Family contexts: slot 486 (sendPendingPacketsToStack) and 487 (freePendingPackets). Every non-null packet
    // in the Family's array is staged or freed exactly once per call; the array isn't kept. That a packet comes
    // back through only one of them, once, is the Family's side of the contract.
    void sendPendingPacketsToStack(Packet *const *packets, uint32_t count);
    void freePendingPackets(Packet *const *packets, uint32_t count);

    // A relaxed snapshot: each counter is read atomically, the set isn't one instant.
    Counters counters() const;
    // Frames the Family holds: rxHeld - heldDelivered - heldFreed, clamped at 0. rxHeld is counted after
    // inputPacket returns, so 486/487 can count a frame first; the value is exact only while no RX drain and
    // no 486/487 call runs (for example at teardown, after both have stopped).
    uint64_t heldOutstanding() const;

private:
    bool routable();
    void bump(uint64_t *counter); // relaxed atomic increment
    void drop(Packet *packet, uint64_t *counter);

    const Environment env_;
    Counters counters_;
    uint16_t sequence_[kAcCount]; // per AC; Apple counts per flow queue (O9)
    bool staged_;                 // RX drain only
};

} // namespace awdl
} // namespace rzw

#endif
