// SPDX-License-Identifier: GPL-3.0-only
// Host tests of the AWDL channel-sequence contract against ADR-0004 AC1-AC5 (TESTPLAN row 15, host sub-row), with a
// mock component 5 that records every predicate call and a mock infra link.
#include "../../src/io80211/awdl/AwdlChannelSequence.hpp"

#include <cstdio>
#include <cstring>
#include <type_traits>
#include <vector>

using namespace rzw;
using awdl::Band;
using awdl::Channel;
using awdl::ChannelSequence;
using awdl::Slot;
using awdl::Traffic;
using awdl::TunedChannel;
using awdl::Width;
using Sequence = apple80211_awdl_sync_channel_sequence;

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); \
            ++failures; \
        } \
    } while (0)

// AC4: the echo can't be built from a desired or resolved channel; only TunedChannel::fromRadio makes one.
static_assert(!std::is_convertible<Channel, TunedChannel>::value, "a desired channel isn't a tuned one");
static_assert(!std::is_constructible<TunedChannel, const Channel &>::value, "no explicit conversion either");
static_assert(!std::is_convertible<Slot, TunedChannel>::value, "a resolved slot isn't a tuned channel");
static_assert(!std::is_constructible<TunedChannel, const Slot &>::value, "no explicit conversion either");
static_assert(!std::is_convertible<apple80211_channel, TunedChannel>::value, "a raw entry isn't a tuned channel");
static_assert(!std::is_constructible<TunedChannel, const apple80211_channel &>::value, "no explicit conversion");
static_assert(!std::is_constructible<TunedChannel, uint32_t, Band, Width>::value, "only fromRadio() makes one");

constexpr uint32_t k5 = kApple80211ChanBand5GHz;
constexpr uint32_t k24 = kApple80211ChanBand2GHz;
constexpr uint32_t k6 = kApple80211ChanBand6GHz;
constexpr uint32_t kW20 = kApple80211ChanWidth20;
constexpr uint32_t kW40 = kApple80211ChanWidth40;
constexpr uint32_t kW80 = kApple80211ChanWidth80;
constexpr uint32_t kW160 = kApple80211ChanWidth160;
constexpr uint32_t kDfsBit = kApple80211ChanDfs;
constexpr uint32_t kFamBw = kApple80211ChanFamilyBandwidth;

// Component 5 for the tests: 5 GHz 52-144 is DFS (EU-like); refusals and 6 GHz are configurable.
struct MockRegulatory : awdl::Regulatory {
    bool allow6GHz = true;
    std::vector<uint32_t> refuse;          // channel numbers refused at any width
    mutable std::vector<Channel> tunableCalls;
    mutable std::vector<uint32_t> dfsCalls;

    bool tunable(const Channel &c) const override {
        tunableCalls.push_back(c);
        if (c.band == Band::GHz6 && !allow6GHz)
            return false;
        for (uint32_t r : refuse)
            if (r == c.number)
                return false;
        return true;
    }
    bool isDfs(uint32_t number, Band band) const override {
        dfsCalls.push_back(number);
        return band == Band::GHz5 && number >= 52 && number <= 144;
    }
    void clear() const {
        tunableCalls.clear();
        dfsCalls.clear();
    }
};

struct MockInfra : awdl::InfraLink {
    bool associated = false;
    Channel ap;
    bool apChannel(Channel *out) const override {
        if (associated)
            *out = ap;
        return associated;
    }
};

static Channel ch(uint32_t number, Band band, Width width) {
    Channel c;
    c.number = number;
    c.band = band;
    c.width = width;
    return c;
}

static bool is(const Slot &s, uint32_t number, Band band, Width width) {
    return !s.off && sameChannel(s.channel, ch(number, band, width));
}

// A sequence with every byte that isn't an input filled with a pattern, so the cache comparison covers padding,
// +0x18c, entry versions and the unused entries past `length`.
static Sequence pattern(uint8_t length, uint8_t encoding, uint8_t step) {
    Sequence s;
    std::memset(&s, 0xa5, sizeof(s));
    s.version = 1;
    s.flags = 0;
    s.length = length;
    s.encoding = encoding;
    s.step_count = step;
    s.duplicate_count = 0;
    s.fill_channel = 0xff;
    s.reserved_18c = 0xdeadbeef;
    for (uint8_t i = 0; i < 32; ++i) {
        s.channels[i].version = 0x11000000u | i;
        s.channels[i].channel = 0xee; // unused entries: never resolved
        s.channels[i].flags = 0x7777;
    }
    for (uint8_t i = 0; i < length; ++i) {
        s.channels[i].version = 1;
        s.channels[i].channel = 0;
        s.channels[i].flags = 0;
    }
    return s;
}

static void entry(Sequence &s, uint8_t i, uint32_t number, uint32_t flags) {
    s.channels[i].channel = number;
    s.channels[i].flags = flags;
}

// AC1's bench vector: [100 0 44 0 0 0 0 0 6 0 44 0 0 0 0 0], encoding 1, step 3, fill 0xff.
static Sequence benchVector(uint32_t slot0Flags) {
    Sequence s = pattern(16, 1, 3);
    entry(s, 0, 100, slot0Flags);
    entry(s, 2, 44, k5 | kW80);
    entry(s, 8, 6, k24 | kW20);
    entry(s, 10, 44, k5 | kW80);
    return s;
}

static MockInfra apOn(uint32_t number, Width width) {
    MockInfra infra;
    infra.associated = true;
    infra.ap = ch(number, Band::GHz5, width);
    return infra;
}

static bool sameBytes(const Sequence &a, const Sequence &b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

static void ac1BenchVector() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    const Sequence in = benchVector(k5 | kDfsBit | kW80 | kFamBw);
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(seq.hasSequence() && seq.length() == 16);
    CHECK(is(seq.slot(0), 100, Band::GHz5, Width::MHz80));
    CHECK(seq.slot(0).dfs && seq.slot(0).infra);
    CHECK(is(seq.slot(2), 44, Band::GHz5, Width::MHz80) && !seq.slot(2).dfs);
    CHECK(is(seq.slot(8), 6, Band::GHz2, Width::MHz20));
    for (int i : {1, 3, 4, 5, 6, 7, 9, 11, 12, 13, 14, 15})
        CHECK(seq.slot(static_cast<uint8_t>(i)).off);
    // Off slots never reach component 5: four nonzero entries, four calls, none for channel 0.
    CHECK(reg.tunableCalls.size() == 4);
    for (const Channel &c : reg.tunableCalls)
        CHECK(c.number != 0);
    for (uint32_t n : reg.dfsCalls)
        CHECK(n != 0);
    // GET: the cached copy is the input, byte for byte, including padding, +0x18c and the unused entries.
    Sequence out;
    std::memset(&out, 0, sizeof(out));
    CHECK(seq.get(&out) && sameBytes(out, in));
    // The Family's log "length 64" is the expanded length 16 × (3+1) × (0+1).
    CHECK(seq.expandedLength() == 64);

    // Variant: slot 0 = ch 100 with only the band bit; component 5 says DFS; the AP's live 80 MHz wins.
    MockRegulatory reg2;
    ChannelSequence seq2(reg2, infra);
    const Sequence in2 = benchVector(k5);
    CHECK(seq2.set(in2) == awdl::kSeqOk);
    CHECK(is(seq2.slot(0), 100, Band::GHz5, Width::MHz80));
    CHECK(seq2.slot(0).dfs && seq2.slot(0).infra);
    CHECK(seq2.get(&out) && sameBytes(out, in2));
}

static void ac2Refusals() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    const Sequence good = benchVector(k5 | kDfsBit | kW80 | kFamBw);
    CHECK(seq.set(good) == awdl::kSeqOk);

    Sequence bad = good;
    for (uint32_t v : {0u, 2u, 0xffffffffu}) {
        bad = good;
        bad.version = v;
        CHECK(seq.set(bad) == awdl::kSeqInvalid);
    }
    for (int len : {0, 33, 0xff}) {
        bad = good;
        bad.length = static_cast<uint8_t>(len);
        CHECK(seq.set(bad) == awdl::kSeqInvalid);
    }
    for (int enc : {2, 3, 0xff}) {
        bad = good;
        bad.encoding = static_cast<uint8_t>(enc);
        CHECK(seq.set(bad) == awdl::kSeqInvalid);
    }
    // A refusal leaves the previous sequence and its resolution in place.
    Sequence out;
    CHECK(seq.get(&out) && sameBytes(out, good));
    CHECK(is(seq.slot(0), 100, Band::GHz5, Width::MHz80));

    // An entry component 5 refuses: 6, in either encoding.
    MockRegulatory refusing;
    refusing.refuse = {44};
    ChannelSequence seq2(refusing, infra);
    CHECK(seq2.set(good) == awdl::kSeqUntunable);
    CHECK(!seq2.hasSequence() && !seq2.get(&out));
    Sequence enc0 = good;
    enc0.encoding = 0;
    CHECK(seq2.set(enc0) == awdl::kSeqUntunable);
    // An entry with two band bits has no valid channel: 6.
    Sequence twoBands = good;
    entry(twoBands, 2, 44, k5 | k24);
    CHECK(seq.set(twoBands) == awdl::kSeqUntunable);
    CHECK(seq.get(&out) && sameBytes(out, good));

    // Never refused: the Family's 0x100 and 0x10000, no association, the SDB bits, a bandwidth nibble.
    MockInfra none;
    for (uint32_t slot0 : {k5, k5 | kDfsBit, k5 | kFamBw, k5 | kDfsBit | kFamBw | kW80})
        for (const MockInfra *link : {&infra, &none})
            for (int seqFlags : {0x00, 0x10, 0x20, 0x30, 0x01, 0x0f, 0x3f}) {
                ChannelSequence s(reg, *link);
                Sequence in = benchVector(slot0);
                in.flags = static_cast<uint8_t>(seqFlags);
                CHECK(s.set(in) == awdl::kSeqOk);
                // The bandwidth nibble isn't a cap: ch 44 keeps 80 MHz.
                CHECK(is(s.slot(2), 44, Band::GHz5, Width::MHz80));
            }
    // Not associated: ch 100 is a plain DFS entry and keeps its own width.
    ChannelSequence noAp(reg, none);
    CHECK(noAp.set(benchVector(k5 | kW160)) == awdl::kSeqOk);
    CHECK(is(noAp.slot(0), 100, Band::GHz5, Width::MHz160) && noAp.slot(0).dfs && !noAp.slot(0).infra);
}

// Encoding 0: channel numbers. Band from the entry's band bits if any, else <= 14 is 2.4 GHz and the rest 5 GHz;
// 6 GHz only through 0x2000. Width always 20 MHz. Component 5 checks every nonzero entry (ADR-0004 D2).
static void ac2EncodingZero() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    Sequence in = pattern(8, 0, 0);
    entry(in, 0, 149, 0);
    entry(in, 1, 6, 0);
    entry(in, 2, 100, kW80 | kFamBw); // width bits don't lift the 20 MHz cap
    entry(in, 3, 1, k6);              // 6 GHz ch 1, not 2.4 GHz ch 1
    entry(in, 4, 1, 0);               // 2.4 GHz ch 1
    entry(in, 5, 14, 0);
    entry(in, 6, 36, k24 | kW80);     // the band bit wins over the number rule
    in.flags = 0x03;                  // bandwidth nibble: not applied
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 149, Band::GHz5, Width::MHz20));
    CHECK(is(seq.slot(1), 6, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(2), 100, Band::GHz5, Width::MHz20) && seq.slot(2).dfs && seq.slot(2).infra);
    CHECK(is(seq.slot(3), 1, Band::GHz6, Width::MHz20));
    CHECK(is(seq.slot(4), 1, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(5), 14, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(6), 36, Band::GHz2, Width::MHz20));
    CHECK(seq.slot(7).off);
    // The predicate saw each nonzero entry once, with the band and the 20 MHz the radio would tune.
    CHECK(reg.tunableCalls.size() == 7);
    if (reg.tunableCalls.size() == 7) {
        CHECK(sameChannel(reg.tunableCalls[0], ch(149, Band::GHz5, Width::MHz20)));
        CHECK(sameChannel(reg.tunableCalls[3], ch(1, Band::GHz6, Width::MHz20)));
        CHECK(sameChannel(reg.tunableCalls[2], ch(100, Band::GHz5, Width::MHz20)));
    }
    Sequence out;
    CHECK(seq.get(&out) && sameBytes(out, in));
    // 6 GHz in encoding 0 follows the predicate too.
    MockRegulatory no6;
    no6.allow6GHz = false;
    ChannelSequence seq2(no6, infra);
    CHECK(seq2.set(in) == awdl::kSeqUntunable);
}

static void ac3DfsSixGhzWidth() {
    MockRegulatory reg;
    // A DFS entry that isn't the AP's channel keeps its width.
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    Sequence in = pattern(4, 1, 0);
    entry(in, 0, 52, k5 | kW160 | kDfsBit);
    entry(in, 1, 116, k5 | kW80);
    entry(in, 2, 44, k5 | kW80);
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 52, Band::GHz5, Width::MHz160) && seq.slot(0).dfs && !seq.slot(0).infra);
    CHECK(is(seq.slot(1), 116, Band::GHz5, Width::MHz80) && seq.slot(1).dfs && !seq.slot(1).infra);
    // Infra on a non-DFS channel: the entry's width (rule 4), not the AP's.
    MockInfra ap44 = apOn(44, Width::MHz160);
    ChannelSequence s44(reg, ap44);
    CHECK(s44.set(in) == awdl::kSeqOk);
    CHECK(is(s44.slot(2), 44, Band::GHz5, Width::MHz80) && s44.slot(2).infra && !s44.slot(2).dfs);

    // The infra DFS entry without 0x10000 takes the AP's live width, capped at 80 MHz.
    for (Width apWidth : {Width::MHz20, Width::MHz40, Width::MHz80, Width::MHz160}) {
        MockInfra ap = apOn(100, apWidth);
        ChannelSequence s(reg, ap);
        CHECK(s.set(benchVector(k5 | kW20)) == awdl::kSeqOk);
        const Width want = apWidth == Width::MHz160 ? Width::MHz80 : apWidth;
        CHECK(is(s.slot(0), 100, Band::GHz5, want));
        // With 0x10000 the entry's own width stands (rule 1).
        CHECK(s.set(benchVector(k5 | kW160 | kFamBw | kDfsBit)) == awdl::kSeqOk);
        CHECK(is(s.slot(0), 100, Band::GHz5, Width::MHz160));
    }
    // The AP on the same number in another band isn't infra for this entry.
    MockInfra ap6 = apOn(100, Width::MHz80);
    ap6.ap.band = Band::GHz6;
    ChannelSequence s6(reg, ap6);
    CHECK(s6.set(benchVector(k5 | kW40)) == awdl::kSeqOk);
    CHECK(is(s6.slot(0), 100, Band::GHz5, Width::MHz40) && !s6.slot(0).infra);

    // 6 GHz: accepted iff component 5 allows it, channel numbers above 165 included.
    Sequence six = pattern(2, 1, 0);
    entry(six, 0, 37, k6 | kW80);
    entry(six, 1, 233, k6 | kW20);
    MockRegulatory yes;
    ChannelSequence sy(yes, infra);
    CHECK(sy.set(six) == awdl::kSeqOk);
    CHECK(is(sy.slot(0), 37, Band::GHz6, Width::MHz80) && is(sy.slot(1), 233, Band::GHz6, Width::MHz20));
    MockRegulatory no;
    no.allow6GHz = false;
    ChannelSequence sn(no, infra);
    CHECK(sn.set(six) == awdl::kSeqUntunable);
}

static uint8_t indexOf(const ChannelSequence &s, uint32_t awSeq) {
    uint8_t i = 0xee;
    CHECK(s.slotIndex(awSeq, &i));
    return i;
}

static void ac4Index() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    uint8_t idx = 0;
    // Nothing cached: no index, no payload, no division.
    CHECK(!seq.slotIndex(0, &idx) && !seq.slotIndex(12345, &idx));
    apple80211_availability_window_start payload;
    std::memset(&payload, 0x5a, sizeof(payload));
    CHECK(!seq.buildAwStart(7, TunedChannel::fromRadio(44, Band::GHz5, Width::MHz80), &payload));
    CHECK(payload.aw_seq_number == 0x5a5a5a5a);
    Slot d;
    CHECK(!seq.desired(7, &d));
    CHECK(seq.expandedLength() == 0);

    // len 16, step 3: each entry 4 AWs, period 64, wraps.
    for (int dup : {0, 1, 3, 7, 0xff}) {
        Sequence in = benchVector(k5 | kDfsBit | kW80 | kFamBw);
        in.duplicate_count = static_cast<uint8_t>(dup);
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(seq.expandedLength() == 16u * 4u * static_cast<uint32_t>(dup + 1));
        CHECK(indexOf(seq, 0) == 0 && indexOf(seq, 3) == 0 && indexOf(seq, 4) == 1);
        CHECK(indexOf(seq, 8) == 2 && indexOf(seq, 63) == 15);
        CHECK(indexOf(seq, 64) == 0 && indexOf(seq, 64 + 9) == 2);  // wrap-around
        CHECK(indexOf(seq, 0xffffffffu) == 15);                     // 2^32 - 1 mod 64 = 63
        CHECK(indexOf(seq, 0x80000000u + 32) == 8);
    }
    // len 20 > 16, step 0: the index caps at 15.
    Sequence long20 = pattern(20, 1, 0);
    for (uint8_t i = 0; i < 20; ++i)
        entry(long20, i, i % 2 ? 6 : 44, i % 2 ? k24 : k5);
    CHECK(seq.set(long20) == awdl::kSeqOk);
    CHECK(indexOf(seq, 15) == 15 && indexOf(seq, 16) == 15 && indexOf(seq, 19) == 15);
    CHECK(indexOf(seq, 20) == 0 && indexOf(seq, 21) == 1);
    // len 32, step 255: the period 8192 doesn't fit a byte.
    Sequence big = pattern(32, 1, 255);
    entry(big, 0, 44, k5);
    CHECK(seq.set(big) == awdl::kSeqOk);
    CHECK(indexOf(seq, 255) == 0 && indexOf(seq, 256) == 1 && indexOf(seq, 8191) == 15 && indexOf(seq, 8192) == 0);
    // len 1: always index 0.
    Sequence one = pattern(1, 1, 0);
    entry(one, 0, 6, k24);
    CHECK(seq.set(one) == awdl::kSeqOk);
    CHECK(indexOf(seq, 0) == 0 && indexOf(seq, 0xffffffffu) == 0);
}

static void ac4Echo() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    CHECK(seq.set(benchVector(k5 | kDfsBit | kW80 | kFamBw)) == awdl::kSeqOk);

    apple80211_availability_window_start p;
    std::memset(&p, 0x5a, sizeof(p));
    // AW 1 → index 0 → ch 100; the radio reports ch 100 at 80 MHz.
    CHECK(seq.buildAwStart(1, TunedChannel::fromRadio(100, Band::GHz5, Width::MHz80), &p));
    uint8_t raw[0x24];
    std::memcpy(raw, &p, sizeof(raw));
    uint32_t seqWord, number, flags;
    std::memcpy(&seqWord, raw + 0x0, 4);
    std::memcpy(&number, raw + 0x1c, 4);
    std::memcpy(&flags, raw + 0x20, 4);
    CHECK(seqWord == 1 && number == 100);
    CHECK((flags & kApple80211ChanBandMask) == k5);
    CHECK((flags & kW80) != 0);
    for (size_t i = 0x4; i < 0x18; ++i)
        CHECK(raw[i] == 0); // reserved [U]: zero

    // AW 9 → index 2 → ch 44 (band 0x10); AW 32 → index 8 → ch 6 (band 0x8).
    CHECK(seq.buildAwStart(9, TunedChannel::fromRadio(44, Band::GHz5, Width::MHz80), &p));
    CHECK(p.aw_seq_number == 9 && p.channel.channel == 44 && (p.channel.flags & kApple80211ChanBandMask) == k5);
    CHECK(seq.buildAwStart(32, TunedChannel::fromRadio(6, Band::GHz2, Width::MHz20), &p));
    CHECK(p.aw_seq_number == 32 && p.channel.channel == 6 && (p.channel.flags & kApple80211ChanBandMask) == k24);
    // The payload reports the tuned channel even when it differs from the desired one (the Family counts it).
    CHECK(seq.buildAwStart(0, TunedChannel::fromRadio(44, Band::GHz5, Width::MHz80), &p));
    CHECK(p.channel.channel == 44);
    // Off slots: no payload, nothing written.
    std::memset(&p, 0x5a, sizeof(p));
    for (uint32_t off : {4u, 7u, 12u, 60u, 68u})
        CHECK(!seq.buildAwStart(off, TunedChannel::fromRadio(100, Band::GHz5, Width::MHz80), &p));
    CHECK(p.aw_seq_number == 0x5a5a5a5a);
    // The flags the echo carries.
    CHECK(awdl::channelFlags(Band::GHz6, Width::MHz160) == (k6 | kW160));
    CHECK(awdl::channelFlags(Band::GHz2, Width::MHz40) == (k24 | kW40));
}

static void ac5TxPolicy() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra);
    Sequence in = benchVector(k5 | kDfsBit | kW80 | kFamBw);
    entry(in, 12, 52, k5 | kW80); // a DFS entry that isn't the AP's
    CHECK(seq.set(in) == awdl::kSeqOk);
    Slot s;
    CHECK(seq.desired(0, &s) && s.infra && s.dfs);
    CHECK(!awdl::mayTransmitAwdl(s) && !awdl::mayTransmit(Traffic::AwdlFrame, s));
    // The infra STA frame on the AP's DFS channel during the infra slot isn't gated by this policy.
    CHECK(awdl::mayTransmit(Traffic::InfraStaFrame, s));
    CHECK(seq.desired(48, &s) && s.dfs && !s.infra && s.channel.number == 52);
    CHECK(!awdl::mayTransmitAwdl(s));
    CHECK(awdl::mayTransmit(Traffic::InfraStaFrame, s));
    CHECK(seq.desired(8, &s) && s.channel.number == 44 && awdl::mayTransmitAwdl(s));
    CHECK(seq.desired(32, &s) && s.channel.number == 6 && awdl::mayTransmitAwdl(s));
    // Off slot: no AWDL frame; infra traffic still not gated.
    CHECK(seq.desired(4, &s) && s.off && !awdl::mayTransmitAwdl(s));
    CHECK(awdl::mayTransmit(Traffic::InfraStaFrame, s));
}

int main() {
    ac1BenchVector();
    ac2Refusals();
    ac2EncodingZero();
    ac3DfsSixGhzWidth();
    ac4Index();
    ac4Echo();
    ac5TxPolicy();
    if (failures) {
        std::printf("awdl_channel_sequence_test: %d failures\n", failures);
        return 1;
    }
    std::printf("awdl_channel_sequence_test: all passed\n");
    return 0;
}
