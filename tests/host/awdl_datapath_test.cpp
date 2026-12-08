// SPDX-License-Identifier: GPL-3.0-only
// Host tests of the awdl0 datapath against ADR-0003 §3-§7 (TESTPLAN row 13), with a mock interface that
// records every hook call.
#include "../../src/io80211/awdl/AwdlDatapath.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace rzw;
using awdl::Datapath;
using awdl::RxOutcome;
using awdl::TxOutcome;
using Bytes = std::vector<uint8_t>;

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); \
            ++failures; \
        } \
    } while (0)

namespace rzw {
namespace awdl {
struct Packet {
    Bytes buffer;
    uint32_t offset = 0;
    uint32_t length = 0;
    Scratch scratch;
    bool marked = false;
};
} // namespace awdl
} // namespace rzw
using awdl::Packet;

// Locally administered example addresses, not real devices.
static const uint8_t kDst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
static const uint8_t kSrc[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
static const uint8_t kGroup[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb};
static const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const uint8_t kSnap[8] = {0xaa, 0xaa, 0x03, 0x00, 0x17, 0xf2, 0x08, 0x00};

enum class Kind { Input, TxReq, TxCompletion, Stage, Flush, Free, Stash, Submit };

struct Event {
    Kind kind;
    Packet *packet = nullptr;
    // Hook arguments and the packet as the Family would see it at the call.
    awdl::Scratch *scratch = nullptr;
    uint8_t *frame = nullptr;
    uint8_t ac = 0;
    int status = 0;
    uint32_t capacity = 0;
    bool flag = false;  // isUnicast or linkMulticast
    bool extended = true;
    bool heldOnEntry = true;
    uint32_t offset = 0, length = 0;
    Bytes data;          // data at the call, from the data offset
    Bytes scratchBytes;  // the scratch at the call
};

struct Mock : awdl::HookSink, awdl::PacketAccess, awdl::DeliveryQueue, awdl::FreePath, awdl::InterfaceFacts,
              awdl::MulticastStash, awdl::FirmwareRing {
    std::vector<Event> events;
    // inputPacket behaviour
    bool inputResult = true;
    bool inputHolds = false;
    // facts
    bool peerManager = true;
    uint8_t roleValue = awdl::kAwdlRole;
    bool enabled = true;
    bool ready = true;
    // queue and ring
    bool queueAccepts = true;
    int queueRefuseAfter = -1; // refuse every stage after this many
    bool ringAccepts = true;

    Event snap(Kind kind, Packet *p)
    {
        Event e;
        e.kind = kind;
        e.packet = p;
        if (p) {
            e.offset = p->offset;
            e.length = p->length;
            if (p->offset <= p->buffer.size() && p->offset + p->length <= p->buffer.size())
                e.data.assign(p->buffer.begin() + p->offset, p->buffer.begin() + p->offset + p->length);
            e.scratchBytes.assign(p->scratch.bytes, p->scratch.bytes + sizeof(p->scratch.bytes));
        }
        return e;
    }

    bool inputPacket(Packet *p, awdl::Scratch *info, uint8_t *eh, bool *held, bool extendedStats) override
    {
        Event e = snap(Kind::Input, p);
        e.scratch = info;
        e.frame = eh;
        e.heldOnEntry = *held;
        e.extended = extendedStats;
        events.push_back(e);
        *held = inputHolds;
        return inputResult;
    }
    void logSkywalkTxReqPacket(Packet *p, awdl::Scratch *s, uint8_t *frame, uint8_t ac, bool isUnicast) override
    {
        Event e = snap(Kind::TxReq, p);
        e.scratch = s;
        e.frame = frame;
        e.ac = ac;
        e.flag = isUnicast;
        events.push_back(e);
    }
    void logTxCompletionPacket(Packet *p, awdl::Scratch *s, uint8_t *frame, uint8_t ac, int status, uint32_t capacity,
                               bool linkMulticast, bool extendedStats) override
    {
        Event e = snap(Kind::TxCompletion, p);
        e.scratch = s;
        e.frame = frame;
        e.ac = ac;
        e.status = status;
        e.capacity = capacity;
        e.flag = linkMulticast;
        e.extended = extendedStats;
        events.push_back(e);
    }

    uint8_t *buffer(Packet *p) override { return p->buffer.data(); }
    uint32_t dataOffset(Packet *p) override { return p->offset; }
    uint32_t dataLength(Packet *p) override { return p->length; }
    uint32_t bufferSize(Packet *p) override { return static_cast<uint32_t>(p->buffer.size()); }
    void setData(Packet *p, uint32_t offset, uint32_t length) override
    {
        p->offset = offset;
        p->length = length;
    }
    awdl::Scratch *scratch(Packet *p) override { return &p->scratch; }

    bool stage(Packet *p) override
    {
        if (!queueAccepts || queueRefuseAfter == 0)
            return false;
        if (queueRefuseAfter > 0)
            --queueRefuseAfter;
        events.push_back(snap(Kind::Stage, p));
        return true;
    }
    void flush() override { events.push_back(snap(Kind::Flush, nullptr)); }
    void free(Packet *p) override { events.push_back(snap(Kind::Free, p)); }

    bool hasPeerManager() override { return peerManager; }
    uint8_t role() override { return roleValue; }
    bool interfaceEnabled() override { return enabled; }
    bool chipReady() override { return ready; }

    bool isMarked(Packet *p) override { return p->marked; }
    void stash(Packet *p) override { events.push_back(snap(Kind::Stash, p)); }

    bool submit(Packet *p) override
    {
        if (!ringAccepts)
            return false;
        events.push_back(snap(Kind::Submit, p));
        return true;
    }

    awdl::Environment env() { return {this, this, this, this, this, this, this}; }

    size_t count(Kind kind, const Packet *p = nullptr) const
    {
        size_t n = 0;
        for (const Event &e : events)
            n += e.kind == kind && (!p || e.packet == p);
        return n;
    }
    const Event *first(Kind kind) const
    {
        for (const Event &e : events)
            if (e.kind == kind)
                return &e;
        return nullptr;
    }
};

static void fill(awdl::Scratch &s, uint8_t value) { std::memset(s.bytes, value, sizeof(s.bytes)); }

static bool zero(const Bytes &b, size_t from, size_t to, size_t skipFrom = 0, size_t skipTo = 0)
{
    for (size_t i = from; i < to; ++i)
        if ((i < skipFrom || i >= skipTo) && b[i])
            return false;
    return true;
}

// An awdl0 RX frame as RE-W6b §4.1 describes it, at data offset headroom.
static std::unique_ptr<Packet> rxPacket(const uint8_t *dst, size_t payload, uint32_t headroom = 32)
{
    auto p = std::make_unique<Packet>();
    Bytes f;
    f.insert(f.end(), dst, dst + 6);
    f.insert(f.end(), kSrc, kSrc + 6);
    const size_t after = awdl::kEncapsulation + 2 + payload;
    f.push_back(static_cast<uint8_t>(after >> 8));
    f.push_back(static_cast<uint8_t>(after));
    f.insert(f.end(), kSnap, kSnap + 8);
    f.insert(f.end(), {0x03, 0x04, 0x05, 0x10, 0x00, 0x00, 0x08, 0x00}); // type, seq (LE), 0, IPv4
    for (size_t i = 0; i < payload; ++i)
        f.push_back(static_cast<uint8_t>(0xa0 + i));
    p->buffer.assign(headroom, 0xee);
    p->buffer.insert(p->buffer.end(), f.begin(), f.end());
    p->buffer.insert(p->buffer.end(), 16, 0xdd); // tailroom
    p->offset = headroom;
    p->length = static_cast<uint32_t>(f.size());
    return p;
}

// An Ethernet II frame as Skywalk hands it to the TX queue.
static std::unique_ptr<Packet> txPacket(const uint8_t *dst, size_t payload, uint32_t headroom = 32,
                                        uint16_t etherType = 0x86dd)
{
    auto p = std::make_unique<Packet>();
    p->buffer.assign(headroom, 0xee);
    p->buffer.insert(p->buffer.end(), dst, dst + 6);
    p->buffer.insert(p->buffer.end(), kSrc, kSrc + 6);
    p->buffer.push_back(static_cast<uint8_t>(etherType >> 8));
    p->buffer.push_back(static_cast<uint8_t>(etherType));
    for (size_t i = 0; i < payload; ++i)
        p->buffer.push_back(static_cast<uint8_t>(0x30 + i));
    p->offset = headroom;
    p->length = static_cast<uint32_t>(awdl::kEthernetHeader + payload);
    fill(p->scratch, 0x5a);
    return p;
}

static void testScratch()
{
    Mock m;
    Datapath d(m.env());
    auto p = rxPacket(kDst, 8);
    fill(p->scratch, 0xa5);
    d.postRxBuffer(p.get());
    CHECK(zero(Bytes(p->scratch.bytes, p->scratch.bytes + 0x30), 0, 0x30));

    // RX fills only the TID and the RX time, little-endian, before the hook.
    CHECK(d.receive(p.get(), 5, 0x11223344) == RxOutcome::Delivered);
    const Event *in = m.first(Kind::Input);
    CHECK(in && in->scratch == &p->scratch);
    if (in) {
        const Bytes &s = in->scratchBytes;
        CHECK(s[awdl::kRxTidOffset] == 5);
        CHECK(s[0x14] == 0x44 && s[0x15] == 0x33 && s[0x16] == 0x22 && s[0x17] == 0x11);
        CHECK(zero(s, 0, 0x30, 0x14, 0x19));
    }

    // TID 8 or more would make the Family log a line per frame: it becomes 0 (best effort) and is counted.
    for (uint8_t tid : {uint8_t(7), uint8_t(8), uint8_t(15), uint8_t(255)}) {
        Mock m2;
        Datapath d2(m2.env());
        auto q = rxPacket(kDst, 8);
        d2.postRxBuffer(q.get());
        d2.receive(q.get(), tid, 0);
        const Event *e = m2.first(Kind::Input);
        CHECK(e && e->scratchBytes[awdl::kRxTidOffset] == (tid <= 7 ? tid : 0));
        CHECK(d2.counters().rxTidOutOfRange == (tid <= 7 ? 0u : 1u));
        CHECK(e && zero(e->scratchBytes, 0, 0x30, 0x18, 0x19)); // time 0: the Family skips the histogram
    }

    // TX zeroes the scratch at every dequeue, before the hook.
    Mock m3;
    Datapath d3(m3.env());
    auto t = txPacket(kDst, 4);
    fill(t->scratch, 0x77);
    CHECK(d3.transmit(t.get(), 0) == TxOutcome::Submitted);
    const Event *req = m3.first(Kind::TxReq);
    CHECK(req && req->scratch == &t->scratch && zero(req->scratchBytes, 0, 0x30));
    CHECK(alignof(awdl::Scratch) == 8 && sizeof(awdl::Scratch) == 0x30);
}

static void testRxStrip()
{
    Mock m;
    Datapath d(m.env());
    auto p = rxPacket(kDst, 20, 32);
    const uint32_t length = p->length;
    CHECK(d.receive(p.get(), 0, 1) == RxOutcome::Delivered);
    CHECK(m.count(Kind::Input) == 1);
    const Event *in = m.first(Kind::Input);
    CHECK(in != nullptr);
    if (!in)
        return;
    // At the hook the frame is Ethernet II at virtual address + data offset (RE-W6b §4.1).
    CHECK(in->offset == 48 && in->length == length - 16);
    CHECK(in->frame == p->buffer.data() + 48);
    Bytes want(kDst, kDst + 6);
    want.insert(want.end(), kSrc, kSrc + 6);
    want.insert(want.end(), {0x08, 0x00});
    for (size_t i = 0; i < 20; ++i)
        want.push_back(static_cast<uint8_t>(0xa0 + i));
    CHECK(in->data == want);
    CHECK(!in->heldOnEntry);  // a zeroed out byte
    CHECK(!in->extended);     // Apple always passes false
    CHECK(p->offset == 48 && p->length == length - 16);

    // The minimum frame still has its EtherType after the strip.
    Mock m2;
    Datapath d2(m2.env());
    auto min = rxPacket(kDst, 0);
    CHECK(min->length == awdl::kMinRxFrame);
    CHECK(d2.receive(min.get(), 0, 0) == RxOutcome::Delivered);
    CHECK(m2.first(Kind::Input) && m2.first(Kind::Input)->length == awdl::kEthernetHeader);
}

static void testRxMalformed()
{
    // Too short, and each of the seven SNAP bytes Apple compares (RE-W6b §4.1, 0xb20f-0xb238).
    std::vector<std::unique_ptr<Packet>> bad;
    auto shortFrame = rxPacket(kDst, 0);
    shortFrame->length = awdl::kMinRxFrame - 1;
    bad.push_back(std::move(shortFrame));
    for (size_t i = 0; i < 7; ++i) {
        auto p = rxPacket(kDst, 8);
        p->buffer[p->offset + 14 + i] ^= 0x01;
        bad.push_back(std::move(p));
    }
    auto outside = rxPacket(kDst, 8);
    outside->length = static_cast<uint32_t>(outside->buffer.size()); // runs past the buffer
    bad.push_back(std::move(outside));
    for (auto &p : bad) {
        Mock m;
        Datapath d(m.env());
        const Bytes before = p->buffer;
        const uint32_t offset = p->offset;
        CHECK(d.receive(p.get(), 0, 0) == RxOutcome::Malformed);
        CHECK(m.count(Kind::Input) == 0 && m.count(Kind::Stage) == 0);
        CHECK(m.count(Kind::Free, p.get()) == 1);
        CHECK(p->buffer == before && p->offset == offset);
        CHECK(d.counters().rxMalformed == 1);
    }
    // Apple doesn't compare the SNAP byte at +0x15; neither do we.
    Mock m;
    Datapath d(m.env());
    auto p = rxPacket(kDst, 8);
    p->buffer[p->offset + 21] = 0x42;
    CHECK(d.receive(p.get(), 0, 0) == RxOutcome::Delivered);
}

static void testRxResults()
{
    // 0: drop and free.
    {
        Mock m;
        m.inputResult = false;
        Datapath d(m.env());
        auto p = rxPacket(kDst, 8);
        CHECK(d.receive(p.get(), 0, 0) == RxOutcome::Dropped);
        CHECK(m.count(Kind::Input) == 1 && m.count(Kind::Free, p.get()) == 1 && m.count(Kind::Stage) == 0);
        d.endReceive();
        CHECK(m.count(Kind::Flush) == 0);
        CHECK(d.counters().rxDropped == 1);
    }
    // 0 with the held byte set still drops: the result decides first.
    {
        Mock m;
        m.inputResult = false;
        m.inputHolds = true;
        Datapath d(m.env());
        auto p = rxPacket(kDst, 8);
        CHECK(d.receive(p.get(), 0, 0) == RxOutcome::Dropped);
        CHECK(m.count(Kind::Free, p.get()) == 1);
    }
    // 1 with the held byte set: neither delivered nor freed.
    {
        Mock m;
        m.inputHolds = true;
        Datapath d(m.env());
        auto p = rxPacket(kDst, 8);
        CHECK(d.receive(p.get(), 0, 0) == RxOutcome::Held);
        CHECK(m.count(Kind::Input) == 1 && m.count(Kind::Free) == 0 && m.count(Kind::Stage) == 0);
        d.endReceive();
        CHECK(m.count(Kind::Flush) == 0);
        CHECK(d.counters().rxHeld == 1);
    }
    // 1 with the held byte clear: staged once, no second inputPacket, one flush per drain.
    {
        Mock m;
        Datapath d(m.env());
        auto a = rxPacket(kDst, 8);
        auto b = rxPacket(kGroup, 8);
        CHECK(d.receive(a.get(), 0, 0) == RxOutcome::Delivered);
        CHECK(d.receive(b.get(), 0, 0) == RxOutcome::Delivered);
        d.endReceive();
        d.endReceive();
        CHECK(m.count(Kind::Input) == 2 && m.count(Kind::Stage, a.get()) == 1 && m.count(Kind::Stage, b.get()) == 1);
        CHECK(m.count(Kind::Free) == 0 && m.count(Kind::Flush) == 1);
        CHECK(m.events.back().kind == Kind::Flush);
        CHECK(d.counters().rxDelivered == 2);
    }
    // 1 but our queue is gone or refuses: freed, never leaked.
    {
        Mock m;
        Datapath d(m.env());
        d.detachQueue();
        auto p = rxPacket(kDst, 8);
        CHECK(d.receive(p.get(), 0, 0) == RxOutcome::QueueGone);
        CHECK(m.count(Kind::Free, p.get()) == 1 && m.count(Kind::Stage) == 0);
        Mock m2;
        m2.queueAccepts = false;
        Datapath d2(m2.env());
        auto q = rxPacket(kDst, 8);
        CHECK(d2.receive(q.get(), 0, 0) == RxOutcome::QueueGone);
        CHECK(m2.count(Kind::Free, q.get()) == 1);
        CHECK(d2.counters().rxQueueGone == 1);
    }
}

static Bytes txHeaderVector(const uint8_t *dst, uint16_t lengthField, uint8_t seqLow, uint8_t seqHigh,
                            uint16_t etherType)
{
    Bytes b(dst, dst + 6);
    b.insert(b.end(), kSrc, kSrc + 6);
    b.push_back(static_cast<uint8_t>(lengthField >> 8));
    b.push_back(static_cast<uint8_t>(lengthField));
    b.insert(b.end(), kSnap, kSnap + 8);
    b.insert(b.end(), {0x03, 0x04, seqLow, seqHigh, 0x00, 0x00});
    b.push_back(static_cast<uint8_t>(etherType >> 8));
    b.push_back(static_cast<uint8_t>(etherType));
    return b;
}

static void testTxHeader()
{
    Mock m;
    Datapath d(m.env());
    auto p = txPacket(kDst, 10, 32, 0x86dd);
    CHECK(p->length == 24);
    CHECK(d.transmit(p.get(), 2) == TxOutcome::Submitted);
    // ADR-0003 §5.2: 802.3 length = 24 + 2 (BE), SNAP, 03 04, seq word 2 << 12 | 0 stored LE as Apple
    // does (0x4358), 0, the EtherType. Then the payload.
    Bytes want = txHeaderVector(kDst, 26, 0x00, 0x20, 0x86dd);
    for (size_t i = 0; i < 10; ++i)
        want.push_back(static_cast<uint8_t>(0x30 + i));
    CHECK(p->offset == 16 && p->length == 40);
    CHECK(Bytes(p->buffer.begin() + 16, p->buffer.begin() + 56) == want);
    for (size_t i = 0; i < 16; ++i)
        CHECK(p->buffer[i] == 0xee); // nothing before the header changed

    // One hook per frame, after the header is built, before the ring.
    CHECK(m.count(Kind::TxReq) == 1 && m.count(Kind::Submit) == 1);
    const Event *req = m.first(Kind::TxReq);
    CHECK(req && req->data == want && req->offset == 16 && req->length == 40);
    CHECK(req && req->frame == p->buffer.data() + 16);
    CHECK(req && req->ac == 2 && req->flag);
    CHECK(m.events.size() == 2 && m.events[0].kind == Kind::TxReq && m.events[1].kind == Kind::Submit);

    // The 12-bit sequence counts per AC from 0 and wraps.
    Mock m2;
    Datapath d2(m2.env());
    std::vector<std::unique_ptr<Packet>> keep;
    auto seqOf = [&](uint8_t ac) {
        keep.push_back(txPacket(kDst, 0));
        d2.transmit(keep.back().get(), ac);
        const Packet &q = *keep.back();
        return static_cast<uint16_t>(q.buffer[q.offset + 24] | q.buffer[q.offset + 25] << 8);
    };
    CHECK(seqOf(0) == 0x0000);
    CHECK(seqOf(0) == 0x0001);
    CHECK(seqOf(3) == 0x3000);
    CHECK(seqOf(1) == 0x1000);
    CHECK(seqOf(0) == 0x0002);
    for (int i = 3; i < 4095; ++i)
        seqOf(0);
    keep.clear();
    CHECK(seqOf(0) == 0x0fff);
    CHECK(seqOf(0) == 0x0000);
    CHECK(seqOf(3) == 0x3001);

    // The largest frame whose 802.3 length still fits.
    Mock m3;
    Datapath d3(m3.env());
    auto big = txPacket(kDst, 0xfffd - awdl::kEthernetHeader);
    CHECK(d3.transmit(big.get(), 1) == TxOutcome::Submitted);
    CHECK(big->buffer[big->offset + 12] == 0xff && big->buffer[big->offset + 13] == 0xff);
}

static void testTxGatesAndMulticast()
{
    for (int gate = 0; gate < 2; ++gate) {
        Mock m;
        (gate ? m.ready : m.enabled) = false;
        Datapath d(m.env());
        auto p = txPacket(kDst, 4);
        const Bytes before = p->buffer;
        CHECK(d.transmit(p.get(), 0) == TxOutcome::Requeue);
        CHECK(m.events.empty());
        CHECK(p->buffer == before && p->offset == 32 && p->length == 18);
        CHECK(p->scratch.bytes[0] == 0x5a); // not even zeroed
        CHECK(d.counters().txRequeued == 1);
    }
    // Group-addressed first pass: stashed, no hook, no header (it comes back marked).
    for (const uint8_t *dst : {kGroup, kBroadcast}) {
        Mock m;
        Datapath d(m.env());
        auto p = txPacket(dst, 4);
        const Bytes before = p->buffer;
        CHECK(d.transmit(p.get(), 0) == TxOutcome::Stashed);
        CHECK(m.count(Kind::Stash, p.get()) == 1 && m.events.size() == 1);
        CHECK(p->buffer == before && p->offset == 32);
        CHECK(d.counters().txStashed == 1);
        // The marked frame gets the hook with isUnicast 0.
        p->marked = true;
        CHECK(d.transmit(p.get(), 0) == TxOutcome::Submitted);
        const Event *req = m.first(Kind::TxReq);
        CHECK(req && !req->flag);
        CHECK(req && req->length == 18 + awdl::kEncapsulation);
        CHECK(req && Bytes(req->data.begin(), req->data.begin() + 30) == txHeaderVector(dst, 20, 0x00, 0x00, 0x86dd));
    }
}

static void testTxRefusals()
{
    struct Case {
        uint32_t headroom;
        size_t payload;
        uint8_t ac;
        int lengthDelta;
    };
    const Case cases[] = {
        {15, 4, 0, 0},                                              // no room for 16 bytes of header
        {32, 0, 0, -1},                                             // shorter than an Ethernet header
        {32, 4, awdl::kAcCount, 0},                                 // not an AC
        {32, 0xfffe - awdl::kEthernetHeader, 0, 0},                 // 802.3 length would overflow
        {32, 4, 0, 1000},                                           // runs past the buffer
    };
    for (const Case &c : cases) {
        Mock m;
        Datapath d(m.env());
        auto p = txPacket(kDst, c.payload, c.headroom);
        p->length = static_cast<uint32_t>(static_cast<int>(p->length) + c.lengthDelta);
        const Bytes before = p->buffer;
        CHECK(d.transmit(p.get(), c.ac) == TxOutcome::Malformed);
        CHECK(m.count(Kind::TxReq) == 0 && m.count(Kind::Submit) == 0);
        CHECK(m.count(Kind::Free, p.get()) == 1);
        CHECK(p->buffer == before);
        CHECK(d.counters().txMalformed == 1);
    }
    // The ring refuses after the hook ran: freed once.
    Mock m;
    m.ringAccepts = false;
    Datapath d(m.env());
    auto p = txPacket(kDst, 4);
    CHECK(d.transmit(p.get(), 0) == TxOutcome::RingRefused);
    CHECK(m.count(Kind::TxReq) == 1 && m.count(Kind::Free, p.get()) == 1);
    CHECK(d.counters().txRingRefused == 1);
}

static void testCompletion()
{
    Mock m;
    Datapath d(m.env());
    auto a = txPacket(kDst, 4);
    auto b = txPacket(kGroup, 4);
    b->marked = true;
    auto c = txPacket(kDst, 4);
    d.transmit(a.get(), 1);
    d.transmit(b.get(), 3);
    d.transmit(c.get(), 2);
    m.events.clear();
    d.complete({a.get(), 0, 512, 1, false, false});
    d.complete({b.get(), 5, 512, 3, true, false});
    d.complete({c.get(), 0, 512, 2, false, true}); // requeued: skipped
    CHECK(m.count(Kind::TxCompletion) == 2);
    CHECK(m.count(Kind::TxCompletion, a.get()) == 1 && m.count(Kind::TxCompletion, b.get()) == 1);
    CHECK(m.count(Kind::TxCompletion, c.get()) == 0);
    CHECK(m.count(Kind::Free) == 0); // completion frees nothing itself
    const Event &ea = m.events[0];
    CHECK(ea.scratch == &a->scratch && ea.frame == a->buffer.data() + a->offset);
    CHECK(ea.frame && std::memcmp(ea.frame, kDst, 6) == 0); // frame start = dst MAC (findCachedPeer)
    CHECK(ea.ac == 1 && ea.status == 0 && ea.capacity == 512 && !ea.flag && !ea.extended);
    const Event &eb = m.events[1];
    CHECK(eb.ac == 3 && eb.status == 5 && eb.flag && !eb.extended);
    CHECK(d.counters().txCompleted == 2 && d.counters().txCompletionRequeued == 1);
}

// Who got each packet: stage and free together must be exactly one per held packet.
static void checkLedger(const Mock &m, const std::vector<std::unique_ptr<Packet>> &held)
{
    for (const auto &p : held)
        CHECK(m.count(Kind::Stage, p.get()) + m.count(Kind::Free, p.get()) == 1);
}

static std::vector<std::unique_ptr<Packet>> holdFrames(Mock &m, Datapath &d, size_t n)
{
    std::vector<std::unique_ptr<Packet>> held;
    m.inputHolds = true;
    for (size_t i = 0; i < n; ++i) {
        held.push_back(rxPacket(kDst, 8));
        d.postRxBuffer(held.back().get());
        CHECK(d.receive(held.back().get(), 0, 0) == RxOutcome::Held);
    }
    m.inputHolds = false;
    return held;
}

static void testHeldFrames()
{
    // 486: a full Family batch, each delivered once, one flush, the array not kept.
    {
        Mock m;
        Datapath d(m.env());
        auto held = holdFrames(m, d, awdl::kFamilyPendingBatch);
        m.events.clear();
        auto *array = new Packet *[awdl::kFamilyPendingBatch];
        for (uint32_t i = 0; i < awdl::kFamilyPendingBatch; ++i)
            array[i] = held[i].get();
        d.sendPendingPacketsToStack(array, awdl::kFamilyPendingBatch);
        delete[] array; // ASan reports any later use of it
        CHECK(m.count(Kind::Stage) == awdl::kFamilyPendingBatch && m.count(Kind::Free) == 0);
        CHECK(m.count(Kind::Flush) == 1 && m.events.back().kind == Kind::Flush);
        CHECK(m.count(Kind::Input) == 0); // never a second inputPacket
        checkLedger(m, held);
        // More traffic after the batch touches nothing of the old array.
        auto p = rxPacket(kDst, 8);
        d.receive(p.get(), 0, 0);
        d.endReceive();
        d.sendPendingPacketsToStack(nullptr, 0);
        CHECK(d.counters().heldDelivered == awdl::kFamilyPendingBatch);
    }
    // 487: each freed once, nothing staged.
    {
        Mock m;
        Datapath d(m.env());
        auto held = holdFrames(m, d, 5);
        m.events.clear();
        std::vector<Packet *> array;
        for (auto &p : held)
            array.push_back(p.get());
        array.insert(array.begin() + 2, nullptr); // a hole is skipped
        d.freePendingPackets(array.data(), static_cast<uint32_t>(array.size()));
        CHECK(m.count(Kind::Free) == 5 && m.count(Kind::Stage) == 0 && m.count(Kind::Flush) == 0);
        checkLedger(m, held);
        CHECK(d.counters().heldFreed == 5);
    }
    // Some come back through 486, the rest through 487: never both, never leaked.
    {
        Mock m;
        Datapath d(m.env());
        auto held = holdFrames(m, d, 6);
        Packet *first[] = {held[0].get(), held[2].get(), held[4].get()};
        Packet *second[] = {held[1].get(), held[3].get(), held[5].get()};
        d.sendPendingPacketsToStack(first, 3);
        d.freePendingPackets(second, 3);
        checkLedger(m, held);
    }
    // 486 after our queue is gone frees instead of leaking.
    {
        Mock m;
        Datapath d(m.env());
        auto held = holdFrames(m, d, 4);
        d.detachQueue();
        m.events.clear();
        std::vector<Packet *> array;
        for (auto &p : held)
            array.push_back(p.get());
        d.sendPendingPacketsToStack(array.data(), 4);
        CHECK(m.count(Kind::Free) == 4 && m.count(Kind::Stage) == 0 && m.count(Kind::Flush) == 0);
        checkLedger(m, held);
        CHECK(d.counters().heldFreed == 4 && d.counters().heldDelivered == 0);
    }
    // The queue stops in the middle of a batch: the rest is freed.
    {
        Mock m;
        Datapath d(m.env());
        auto held = holdFrames(m, d, 4);
        m.events.clear();
        m.queueRefuseAfter = 2;
        std::vector<Packet *> array;
        for (auto &p : held)
            array.push_back(p.get());
        d.sendPendingPacketsToStack(array.data(), 4);
        CHECK(m.count(Kind::Stage) == 2 && m.count(Kind::Free) == 2 && m.count(Kind::Flush) == 1);
        checkLedger(m, held);
    }
}

static void testPreconditions()
{
    // Without a peer manager or with a role other than 6, no hook is called: RX and TX frames are freed and
    // counted, a completion skips its hook. Held frames still come back (the Family owns them).
    for (int which = 0; which < 2; ++which) {
        Mock m;
        if (which)
            m.roleValue = 7;
        else
            m.peerManager = false;
        Datapath d(m.env());
        auto r = rxPacket(kDst, 8);
        CHECK(d.receive(r.get(), 0, 0) == RxOutcome::NotRoutable);
        CHECK(m.count(Kind::Free, r.get()) == 1);
        auto t = txPacket(kDst, 4);
        const Bytes before = t->buffer;
        CHECK(d.transmit(t.get(), 0) == TxOutcome::NotRoutable);
        CHECK(m.count(Kind::Free, t.get()) == 1 && t->buffer == before);
        auto g = txPacket(kGroup, 4);
        CHECK(d.transmit(g.get(), 0) == TxOutcome::NotRoutable);
        d.complete({t.get(), 0, 64, 0, false, false});
        CHECK(m.count(Kind::Input) == 0 && m.count(Kind::TxReq) == 0 && m.count(Kind::TxCompletion) == 0);
        CHECK(m.count(Kind::Stash) == 0 && m.count(Kind::Submit) == 0 && m.count(Kind::Stage) == 0);
        const awdl::Counters &c = d.counters();
        CHECK(c.rxNotRoutable == 1 && c.txNotRoutable == 2 && c.txCompletionNotRoutable == 1);
        auto h = rxPacket(kDst, 8);
        Packet *array[] = {h.get()};
        d.sendPendingPacketsToStack(array, 1);
        CHECK(m.count(Kind::Stage, h.get()) == 1);
    }
    // The gates come first: a disabled interface requeues even without a peer manager.
    Mock m;
    m.enabled = false;
    m.peerManager = false;
    Datapath d(m.env());
    auto t = txPacket(kDst, 4);
    CHECK(d.transmit(t.get(), 0) == TxOutcome::Requeue);
    CHECK(m.events.empty());
}

int main()
{
    testScratch();
    testRxStrip();
    testRxMalformed();
    testRxResults();
    testTxHeader();
    testTxGatesAndMulticast();
    testTxRefusals();
    testCompletion();
    testHeldFrames();
    testPreconditions();
    if (failures) {
        std::printf("awdl_datapath_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("awdl_datapath_test: all passed\n");
    return 0;
}
