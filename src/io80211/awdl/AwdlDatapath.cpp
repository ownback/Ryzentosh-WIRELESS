// SPDX-License-Identifier: GPL-3.0-only
// awdl0 datapath (ADR-0003 §3-§7). Facts from RE-W6 and RE-W6b; addresses there are 25G241 x86_64.
#include "AwdlDatapath.hpp"

namespace rzw {
namespace awdl {

namespace {

// The 802.3 + LLC/SNAP + AWDL data header Apple builds on TX (0x42dd-0x4358) and strips on RX (0xb20f-0xb276):
// dst(6) src(6) length(2, BE) AA AA 03 00 17 F2 08 00, 03 04, sequence (2, LE), 0 (2), EtherType (2).
constexpr size_t kAddresses = 12;
constexpr size_t kLengthAt = 12;
constexpr size_t kSnapAt = 14;
constexpr uint8_t kSnap[8] = {0xaa, 0xaa, 0x03, 0x00, 0x17, 0xf2, 0x08, 0x00};
// Apple compares the first seven SNAP bytes on RX; the trailing 00 at +0x15 isn't checked (RE-W6b §4.1).
constexpr size_t kSnapChecked = 7;
constexpr size_t kTypeAt = 22;
constexpr uint8_t kDataType[2] = {0x03, 0x04};
constexpr size_t kSequenceAt = 24;
constexpr size_t kPadAt = 26;
constexpr size_t kEtherTypeAt = 28;
constexpr uint32_t kMax8023Length = 0xffff;
constexpr uint32_t kShift = static_cast<uint32_t>(kEncapsulation);

static_assert(kEtherTypeAt + 2 == kMinRxFrame, "the smallest frame ends with its EtherType");
static_assert(kEtherTypeAt - kEncapsulation == kAddresses, "the EtherType stays in place");

bool groupAddressed(const uint8_t *dst) { return dst[0] & 1; }

// offset + length inside a buffer of size bytes, without overflow.
bool fits(uint32_t offset, uint32_t length, uint32_t size)
{
    return offset <= size && length <= size - offset;
}

void clear(Scratch *scratch)
{
    for (uint8_t &b : scratch->bytes)
        b = 0;
}

uint64_t load(const uint64_t *counter) { return __atomic_load_n(counter, __ATOMIC_RELAXED); }

} // namespace

Datapath::Datapath(const Environment &environment) : env_(environment), counters_(), sequence_(), staged_(false) {}

bool Datapath::routable()
{
    return env_.facts->hasPeerManager() && env_.facts->role() == kAwdlRole;
}

void Datapath::bump(uint64_t *counter) { __atomic_fetch_add(counter, 1, __ATOMIC_RELAXED); }

void Datapath::drop(Packet *packet, uint64_t *counter)
{
    bump(counter);
    env_.freePath->free(packet);
}

static_assert(sizeof(Counters) == 19 * sizeof(uint64_t), "counters() reads every field: add new ones there");

Counters Datapath::counters() const
{
    Counters c;
    c.rxDelivered = load(&counters_.rxDelivered);
    c.rxHeld = load(&counters_.rxHeld);
    c.rxDropped = load(&counters_.rxDropped);
    c.rxMalformed = load(&counters_.rxMalformed);
    c.rxNotRoutable = load(&counters_.rxNotRoutable);
    c.rxQueueGone = load(&counters_.rxQueueGone);
    c.rxTidOutOfRange = load(&counters_.rxTidOutOfRange);
    c.txSubmitted = load(&counters_.txSubmitted);
    c.txNotReady = load(&counters_.txNotReady);
    c.txStashed = load(&counters_.txStashed);
    c.txMalformed = load(&counters_.txMalformed);
    c.txNotRoutable = load(&counters_.txNotRoutable);
    c.txRingRefused = load(&counters_.txRingRefused);
    c.txCompleted = load(&counters_.txCompleted);
    c.txCompletionRequeued = load(&counters_.txCompletionRequeued);
    c.txCompletionNotRoutable = load(&counters_.txCompletionNotRoutable);
    c.txCompletionMalformed = load(&counters_.txCompletionMalformed);
    c.heldDelivered = load(&counters_.heldDelivered);
    c.heldFreed = load(&counters_.heldFreed);
    return c;
}

uint64_t Datapath::heldOutstanding() const
{
    // The returns first, rxHeld last: both only grow, so a frame counted by 486/487 in between can't make
    // done exceed held by more than the frames still inside inputPacket, and the clamp covers those.
    const uint64_t done = load(&counters_.heldDelivered) + load(&counters_.heldFreed);
    const uint64_t held = load(&counters_.rxHeld);
    return held > done ? held - done : 0;
}

void Datapath::postRxBuffer(Packet *packet) { clear(env_.packets->scratch(packet)); }

RxOutcome Datapath::receive(Packet *packet, uint8_t tid, uint32_t rxTimeMicroseconds)
{
    if (!routable()) {
        drop(packet, &counters_.rxNotRoutable);
        return RxOutcome::NotRoutable;
    }
    PacketAccess &access = *env_.packets;
    uint8_t *base = access.buffer(packet);
    const uint32_t offset = access.dataOffset(packet);
    const uint32_t length = access.dataLength(packet);
    // The stripped frame's offset must fit Skywalk's 8-bit headroom.
    bool wellFormed = base && length >= kMinRxFrame && offset + kShift <= kMaxHeadroom &&
                      fits(offset, length, access.bufferSize(packet));
    for (size_t i = 0; wellFormed && i < kSnapChecked; ++i)
        wellFormed = base[offset + kSnapAt + i] == kSnap[i];
    if (!wellFormed) {
        drop(packet, &counters_.rxMalformed);
        return RxOutcome::Malformed;
    }

    // Move dst and src forward over the encapsulation: Ethernet II at offset + 16, the EtherType in place.
    // The two ranges don't overlap (12 bytes moved by 16).
    uint8_t *frame = base + offset;
    for (size_t i = kAddresses; i-- > 0;)
        frame[kEncapsulation + i] = frame[i];
    const uint32_t newOffset = offset + kShift;
    access.setData(packet, static_cast<uint8_t>(newOffset), length - kShift);

    // The scratch was zeroed at postRxBuffer(); write the two fields the Family reads on awdl0.
    Scratch *info = access.scratch(packet);
    if (tid > kMaxTid) {
        bump(&counters_.rxTidOutOfRange);
        tid = 0;
    }
    info->bytes[kRxTidOffset] = tid;
    for (size_t i = 0; i < 4; ++i)
        info->bytes[kRxTimeOffset + i] = static_cast<uint8_t>(rxTimeMicroseconds >> (8 * i));

    bool held = false;
    const bool accepted = env_.hooks->inputPacket(packet, info, base + newOffset, &held, false);
    if (!accepted) {
        drop(packet, &counters_.rxDropped);
        return RxOutcome::Dropped;
    }
    if (held) {
        bump(&counters_.rxHeld);
        return RxOutcome::Held;
    }
    if (!env_.queue->stage(packet)) {
        drop(packet, &counters_.rxQueueGone);
        return RxOutcome::QueueGone;
    }
    staged_ = true;
    bump(&counters_.rxDelivered);
    return RxOutcome::Delivered;
}

void Datapath::endReceive()
{
    if (staged_)
        env_.queue->flush();
    staged_ = false;
}

TxOutcome Datapath::transmit(Packet *packet, uint8_t ac)
{
    // Apple's gates; a failure frees the packet and counts it (bus kext 0x36ba -> 0x3d19).
    InterfaceFacts &facts = *env_.facts;
    if (!facts.interfaceEnabled() || facts.interfaceId() == kNoInterfaceId || !facts.chipReady()) {
        drop(packet, &counters_.txNotReady);
        return TxOutcome::NotReady;
    }
    if (!routable()) {
        drop(packet, &counters_.txNotRoutable);
        return TxOutcome::NotRoutable;
    }
    PacketAccess &access = *env_.packets;
    uint8_t *base = access.buffer(packet);
    const uint32_t offset = access.dataOffset(packet);
    const uint32_t length = access.dataLength(packet);
    if (!base || ac >= kAcCount || length < kEthernetHeader || offset < kEncapsulation || offset > kMaxHeadroom ||
        length > kMax8023Length - 2 || !fits(offset, length, access.bufferSize(packet))) {
        drop(packet, &counters_.txMalformed);
        return TxOutcome::Malformed;
    }

    // Zero the scratch of every dequeued packet except a marked multicast duplicate (Apple 0x322f-0x324e).
    Scratch *scratch = access.scratch(packet);
    const bool marked = env_.multicast->isMarked(packet);
    if (!marked)
        clear(scratch);

    // The second pass clears the stash-or-send flag before the hook (Apple 0x421f-0x4225).
    if (marked)
        scratch->bytes[kTxGroupFlagOffset] &= static_cast<uint8_t>(~kTxGroupFlag);

    const uint8_t *ethernet = base + offset;
    const bool group = groupAddressed(ethernet);
    // TODO(O2): the first pass of a group frame goes to the stash before any header is built, so the marked
    // duplicate that comes back is encapsulated once.
    if (group && !marked) {
        bump(&counters_.txStashed);
        env_.multicast->stash(packet);
        return TxOutcome::Stashed;
    }

    uint8_t addresses[kAddresses];
    for (size_t i = 0; i < kAddresses; ++i)
        addresses[i] = ethernet[i];
    const uint8_t etherType[2] = {ethernet[kAddresses], ethernet[kAddresses + 1]};

    uint8_t *header = base + offset - kEncapsulation;
    for (size_t i = 0; i < kAddresses; ++i)
        header[i] = addresses[i];
    const uint32_t lengthField = length + 2; // the bytes after the length field
    header[kLengthAt] = static_cast<uint8_t>(lengthField >> 8);
    header[kLengthAt + 1] = static_cast<uint8_t>(lengthField);
    for (size_t i = 0; i < sizeof(kSnap); ++i)
        header[kSnapAt + i] = kSnap[i];
    header[kTypeAt] = kDataType[0];
    header[kTypeAt + 1] = kDataType[1];
    // Apple uses the counter's value before the increment (0x432f-0x4358). 65536 is a multiple of 4096,
    // so the 16-bit counter wraps in step with the 12-bit field.
    const uint32_t word = static_cast<uint32_t>(ac) << 12 | (sequence_[ac]++ & kSequenceMask);
    header[kSequenceAt] = static_cast<uint8_t>(word);
    header[kSequenceAt + 1] = static_cast<uint8_t>(word >> 8);
    header[kPadAt] = 0;
    header[kPadAt + 1] = 0;
    header[kEtherTypeAt] = etherType[0];
    header[kEtherTypeAt + 1] = etherType[1];
    access.setData(packet, static_cast<uint8_t>(offset - kShift), length + kShift);

    // The Family may tap the packet here, so it is already in its on-air form (ADR-0003 §5.3).
    env_.hooks->logSkywalkTxReqPacket(packet, scratch, header, ac, !group);
    if (!env_.ring->submit(packet)) {
        drop(packet, &counters_.txRingRefused);
        return TxOutcome::RingRefused;
    }
    bump(&counters_.txSubmitted);
    return TxOutcome::Submitted;
}

void Datapath::complete(const TxCompletion &completion)
{
    if (completion.requeued) {
        bump(&counters_.txCompletionRequeued);
        return;
    }
    if (!routable()) {
        bump(&counters_.txCompletionNotRoutable);
        return;
    }
    PacketAccess &access = *env_.packets;
    Packet *packet = completion.packet;
    uint8_t *base = access.buffer(packet);
    if (!base || completion.ac >= kAcCount) {
        bump(&counters_.txCompletionMalformed);
        return;
    }
    // The frame as sent: virtual address + headroom, the dst MAC first.
    uint8_t *frame = base + access.dataOffset(packet);
    env_.hooks->logTxCompletionPacket(packet, access.scratch(packet), frame, completion.ac, completion.status,
                                      completion.queueCapacity, completion.linkMulticast, false);
    bump(&counters_.txCompleted);
}

void Datapath::sendPendingPacketsToStack(Packet *const *packets, uint32_t count)
{
    bool staged = false;
    for (uint32_t i = 0; i < count; ++i) {
        Packet *packet = packets[i];
        if (!packet)
            continue;
        if (env_.queue->stage(packet)) {
            staged = true;
            bump(&counters_.heldDelivered);
        } else {
            drop(packet, &counters_.heldFreed);
        }
    }
    if (staged)
        env_.queue->flush();
}

void Datapath::freePendingPackets(Packet *const *packets, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i)
        if (packets[i])
            drop(packets[i], &counters_.heldFreed);
}

} // namespace awdl
} // namespace rzw
