// SPDX-License-Identifier: GPL-3.0-only
// awdl0 datapath: where RX, TX and TX completion call the Family's per-frame hooks (ADR-0003 §3-§7).
//
// Pure logic: no kernel headers, so the host tests build it. The kernel side implements the small
// interfaces below with RyzentoshAWDLInterface, RyzentoshAWDLPacket and our Skywalk queues, and turns
// each HookSink call into the matching IO80211VirtualInterface virtual call (slots 362, 364, 360).
// Nothing here reports interface data stats to the Family (slot 453): Apple's x86 kexts don't, the
// hooks are the counting path (ADR-0003 §1). tests/abi checks that no source under src/ names that method.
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
constexpr size_t kEncapsulation = 16;          // LLC/SNAP (8) + AWDL data header (8) after the 802.3 length
constexpr size_t kEthernetHeader = 14;         // dst, src, EtherType
constexpr size_t kMinRxFrame = 30;             // 802.3 header (14) + encapsulation + EtherType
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

// Our packet object. Headroom, data offset and link-header offset stay equal (ADR-0003 §3).
class PacketAccess {
public:
    virtual uint8_t *buffer(Packet *packet) = 0; // RyzentoshAWDLPacket::getVirtualAddress()
    virtual uint32_t dataOffset(Packet *packet) = 0;
    virtual uint32_t dataLength(Packet *packet) = 0;
    virtual uint32_t bufferSize(Packet *packet) = 0;
    // Sets headroom, data offset and link-header offset to offset, and the data length.
    virtual void setData(Packet *packet, uint32_t offset, uint32_t length) = 0;
    virtual Scratch *scratch(Packet *packet) = 0;

protected:
    ~PacketAccess() = default;
};

// Our RX completion queue for awdl0. stage() and flush() can run in our RX drain and, for held frames,
// in a Family context at the same time: the kernel side makes them safe against each other (ADR-0003 §7).
class DeliveryQueue {
public:
    // false: the queue is stopping and didn't take the packet; the datapath frees it.
    virtual bool stage(Packet *packet) = 0;
    virtual void flush() = 0;

protected:
    ~DeliveryQueue() = default;
};

// Returns a packet to our pool.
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
    virtual bool interfaceEnabled() = 0; // our isInterfaceEnabled (slot 414 on Apple's)
    virtual bool chipReady() = 0;        // our isChipInterfaceReady (slot 367 on Apple's)

protected:
    ~InterfaceFacts() = default;
};

// The first pass of a group-addressed TX frame. TODO(O2, ADR-0003 open item): how Apple marks the
// duplicate that comes back (scratch +0x28 bit 7, private +0x90 bit 7) and whether the scratch is zeroed
// for it is untraced. Until O2 closes, the kernel side owns the mark and stashMulticastPacketPair.
class MulticastStash {
public:
    virtual bool isMarked(Packet *packet) = 0;
    // Takes the packet. The kernel side duplicates it and hands the pair to
    // IO80211VirtualInterface::stashMulticastPacketPair(IO80211NetworkPacket*, IO80211NetworkPacket*), which the
    // Family exports and doesn't declare virtual; its return type is unverified until O2 closes.
    virtual void stash(Packet *packet) = 0;

protected:
    ~MulticastStash() = default;
};

// The firmware TX ring.
class FirmwareRing {
public:
    // false: the ring refused it; the datapath frees it.
    virtual bool submit(Packet *packet) = 0;

protected:
    ~FirmwareRing() = default;
};

enum class RxOutcome : uint8_t {
    Delivered,   // inputPacket 1 with the held byte clear: staged on our queue
    Held,        // inputPacket 1 with the held byte set: the Family owns it (slots 486/487)
    Dropped,     // inputPacket 0: freed (unknown peer, or the Family's descriptor pool is full)
    Malformed,   // not 802.3 + LLC/SNAP + AWDL: freed without the hook
    NotRoutable, // no peer manager or role isn't 6: freed without the hook
    QueueGone,   // inputPacket 1 but our queue refused it: freed
};

enum class TxOutcome : uint8_t {
    Submitted,   // the hook ran and the ring took it
    Requeue,     // interface disabled or chip not ready: untouched, back to the queue
    Stashed,     // group-addressed first pass: handed to MulticastStash without the hook
    Malformed,   // too short, too long, no headroom or a bad AC: freed without the hook
    NotRoutable, // no peer manager or role isn't 6: freed without the hook
    RingRefused, // the hook ran but the ring refused it: freed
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
struct Counters {
    uint64_t rxDelivered, rxHeld, rxDropped, rxMalformed, rxNotRoutable, rxQueueGone, rxTidOutOfRange;
    uint64_t txSubmitted, txRequeued, txStashed, txMalformed, txNotRoutable, txRingRefused;
    uint64_t txCompleted, txCompletionRequeued, txCompletionNotRoutable;
    uint64_t heldDelivered, heldFreed;
};

struct Environment {
    HookSink *hooks;
    PacketAccess *packets;
    DeliveryQueue *queue; // null once our queue is gone (interface stopping)
    FreePath *freePath;
    InterfaceFacts *facts;
    MulticastStash *multicast;
    FirmwareRing *ring;
};

class Datapath {
public:
    explicit Datapath(const Environment &environment);

    // Our RX completion queue is going away: held frames from now on are freed, not staged.
    void detachQueue();

    // An RX buffer is posted to the firmware: zero its scratch (Apple 0x6607).
    void postRxBuffer(Packet *packet);
    // One received awdl0 data frame at its data offset, as 802.3 + LLC/SNAP + AWDL header.
    // TODO(O1): what the MT7922 hands up is unknown; the kernel side converts to this form first.
    RxOutcome receive(Packet *packet, uint8_t tid, uint32_t rxTimeMicroseconds);
    // After a drain: flushes our queue if receive() staged anything.
    void endReceive();

    // One Ethernet II frame dequeued from Skywalk for awdl0 on access category ac.
    TxOutcome transmit(Packet *packet, uint8_t ac);
    void complete(const TxCompletion &completion);

    // Slot 486 (sendPendingPacketsToStack) and 487 (freePendingPackets). Every non-null packet in the
    // Family's array is staged or freed exactly once; the array isn't kept.
    void sendPendingPacketsToStack(Packet *const *packets, uint32_t count);
    void freePendingPackets(Packet *const *packets, uint32_t count);

    const Counters &counters() const { return counters_; }

private:
    bool routable();
    void drop(Packet *packet, uint64_t *counter);

    Environment env_;
    Counters counters_;
    uint16_t sequence_[kAcCount];
    bool staged_;
};

} // namespace awdl
} // namespace rzw

#endif
