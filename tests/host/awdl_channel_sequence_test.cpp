// SPDX-License-Identifier: GPL-3.0-only
// Host tests of the AWDL channel-sequence contract against ADR-0004 AC1-AC5 (TESTPLAN row 15, host sub-row), with a
// width-aware mock component 5 that records every predicate call and a mock infra link.
#include "../../src/io80211/awdl/AwdlChannelSequence.hpp"

#include <cstdio>
#include <cstring>
#include <type_traits>
#include <utility>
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

// Component 5 for the tests, width-aware like getChanSpec (0xe5464): the locale lists 2.4 GHz 1-14 at 20 MHz, 5 GHz
// 36-165 up to 160 MHz except 165 (20 MHz only), and 6 GHz 1-233 up to 160 MHz when allowed. grant() returns the
// widest listed width up to the ceiling. 5 GHz 52-144 is DFS (EU-like), plus any (number, band) in extraDfs.
struct GrantCall {
    uint32_t number;
    Band band;
    Width ceiling;
};

// Like getChanSpec (0xe5476), and as the Regulatory contract requires, channel 0 is in no band: the fill-0 cases in
// ac2FillChannel and ac2FillChannelEncodingZero rely on it, and mockRefusesChannelZero checks it.
struct MockRegulatory : awdl::Regulatory {
    bool allow6GHz = true;
    std::vector<uint32_t> refuse;                        // channel numbers not in the locale at all
    std::vector<std::pair<uint32_t, Band>> extraDfs;     // more DFS channels, e.g. a 6 GHz one
    std::vector<std::pair<uint32_t, Width>> narrow;      // channels the locale lists only up to this width
    mutable std::vector<GrantCall> grantCalls;
    mutable std::vector<uint32_t> dfsCalls;

    bool inLocale(uint32_t number, Band band) const {
        for (uint32_t r : refuse)
            if (r == number)
                return false;
        switch (band) {
        case Band::GHz2:
            return number >= 1 && number <= 14;
        case Band::GHz5:
            return number >= 36 && number <= 165;
        case Band::GHz6:
            return allow6GHz && number >= 1 && number <= 233;
        }
        return false;
    }
    Width widest(uint32_t number, Band band) const {
        for (const auto &n : narrow)
            if (n.first == number)
                return n.second;
        if (band == Band::GHz2 || (band == Band::GHz5 && number == 165))
            return Width::MHz20;
        return Width::MHz160;
    }
    bool grant(uint32_t number, Band band, Width ceiling, Width *granted) const override {
        grantCalls.push_back({number, band, ceiling});
        if (!inLocale(number, band))
            return false;
        const Width w = widest(number, band);
        *granted = ceiling < w ? ceiling : w;
        return true;
    }
    bool isDfs(uint32_t number, Band band) const override {
        dfsCalls.push_back(number);
        for (const auto &d : extraDfs)
            if (d.first == number && d.second == band)
                return true;
        return band == Band::GHz5 && number >= 52 && number <= 144;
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

// Fixture guard: an encoding-1 entry without a band bit is an off slot now (D2), so a fixture that forgets its band bit
// silently tests an off slot. Every nonzero encoding-1 fixture entry passes through here.
static bool banded(const Sequence &s) {
    if (s.encoding != 1)
        return true;
    for (uint8_t i = 0; i < s.length; ++i)
        if (s.channels[i].channel != 0 && !(s.channels[i].flags & kApple80211ChanBandMask))
            return false;
    return true;
}

// AC1's bench vector: [100 0 44 0 0 0 0 0 6 0 44 0 0 0 0 0], encoding 1, step 3, fill 0xff, header nibble 0 (the
// injected default applies).
static Sequence benchVector(uint32_t slot0Flags) {
    Sequence s = pattern(16, 1, 3);
    entry(s, 0, 100, slot0Flags);
    entry(s, 2, 44, k5 | kW80);
    entry(s, 8, 6, k24 | kW20);
    entry(s, 10, 44, k5 | kW80);
    return s;
}

static MockInfra apOn(uint32_t number, Width width, Band band = Band::GHz5) {
    MockInfra infra;
    infra.associated = true;
    infra.ap = ch(number, band, width);
    return infra;
}

static bool sameBytes(const Sequence &a, const Sequence &b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

static void ac1BenchVector() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra, Width::MHz80);
    const Sequence in = benchVector(k5 | kDfsBit | kW80 | kFamBw);
    CHECK(banded(in));
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(seq.hasSequence() && seq.length() == 16);
    CHECK(is(seq.slot(0), 100, Band::GHz5, Width::MHz80));
    CHECK(seq.slot(0).dfs && seq.slot(0).infra);
    CHECK(is(seq.slot(2), 44, Band::GHz5, Width::MHz80) && !seq.slot(2).dfs);
    CHECK(is(seq.slot(8), 6, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(10), 44, Band::GHz5, Width::MHz80));
    for (int i : {1, 3, 4, 5, 6, 7, 9, 11, 12, 13, 14, 15})
        CHECK(seq.slot(static_cast<uint8_t>(i)).off);
    // Off slots never reach component 5: four nonzero entries, four calls each, none for channel 0.
    CHECK(reg.grantCalls.size() == 4 && reg.dfsCalls.size() == 4);
    for (const GrantCall &c : reg.grantCalls)
        CHECK(c.number != 0);
    for (uint32_t n : reg.dfsCalls)
        CHECK(n != 0);
    // Rule 1: slot 0's own 80 MHz is the ceiling it asks for.
    if (!reg.grantCalls.empty())
        CHECK(reg.grantCalls[0].number == 100 && reg.grantCalls[0].ceiling == Width::MHz80);
    // GET: the cached copy is the input, byte for byte, including padding, +0x18c and the unused entries.
    Sequence out;
    std::memset(&out, 0, sizeof(out));
    CHECK(seq.get(&out) && sameBytes(out, in));
    // The Family's log "length 64" is the expanded length 16 × (3+1) × (0+1).
    CHECK(seq.expandedLength() == 64);

    // Variant: slot 0 = ch 100 with only the band bit; component 5 says DFS, so rule 2 asks component 5 for the AP's
    // channel with the AP's 80 MHz as ceiling, and the locale grants 80.
    MockRegulatory reg2;
    ChannelSequence seq2(reg2, infra, Width::MHz80);
    const Sequence in2 = benchVector(k5);
    CHECK(banded(in2));
    CHECK(seq2.set(in2) == awdl::kSeqOk);
    CHECK(is(seq2.slot(0), 100, Band::GHz5, Width::MHz80));
    CHECK(seq2.slot(0).dfs && seq2.slot(0).infra);
    CHECK(seq2.get(&out) && sameBytes(out, in2));
}

static void ac2Refusals() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra, Width::MHz80);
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

    // An entry the locale doesn't have at any width: 6, in either encoding.
    MockRegulatory refusing;
    refusing.refuse = {44};
    ChannelSequence seq2(refusing, infra, Width::MHz80);
    CHECK(seq2.set(good) == awdl::kSeqUntunable);
    CHECK(!seq2.hasSequence() && !seq2.get(&out));
    Sequence enc0 = good;
    enc0.encoding = 0;
    CHECK(seq2.set(enc0) == awdl::kSeqUntunable);

    // The predicate is a ceiling, not a test: ch 165 asked at 80 MHz in a locale that lists it at 20 only is accepted
    // at 20 (getChanSpec grants a narrower width, 0xe54db).
    MockRegulatory narrow;
    ChannelSequence s165(narrow, infra, Width::MHz80);
    Sequence in165 = pattern(2, 1, 0);
    entry(in165, 0, 165, k5 | kW80 | kFamBw);
    entry(in165, 1, 149, k5); // rule 4: the default 80
    CHECK(banded(in165));
    CHECK(s165.set(in165) == awdl::kSeqOk);
    CHECK(is(s165.slot(0), 165, Band::GHz5, Width::MHz20));
    CHECK(is(s165.slot(1), 149, Band::GHz5, Width::MHz80));
    CHECK(narrow.grantCalls.size() == 2 && narrow.grantCalls[0].ceiling == Width::MHz80);

    // Band precedence 0x10, then 0x8, then 0x2000 (0x16cb43-0x16cb68); several band bits never refuse.
    MockRegulatory bands;
    ChannelSequence sb(bands, infra, Width::MHz80);
    Sequence multi = pattern(4, 1, 0);
    entry(multi, 0, 44, k5 | k24 | kW80);
    entry(multi, 1, 6, k24 | k6 | kW20);
    entry(multi, 2, 36, k5 | k24 | k6);
    entry(multi, 3, 37, k6);
    CHECK(sb.set(multi) == awdl::kSeqOk);
    CHECK(is(sb.slot(0), 44, Band::GHz5, Width::MHz80));
    CHECK(is(sb.slot(1), 6, Band::GHz2, Width::MHz20));
    CHECK(is(sb.slot(2), 36, Band::GHz5, Width::MHz80));
    CHECK(is(sb.slot(3), 37, Band::GHz6, Width::MHz80));

    // Encoding 1 with no band bit: "has no band info", an empty slot, no predicate call, no refusal (0x16cb6e).
    MockRegulatory noBand;
    ChannelSequence sn(noBand, infra, Width::MHz80);
    Sequence nb = pattern(3, 1, 0);
    entry(nb, 0, 44, kW80 | kFamBw);
    entry(nb, 1, 6, k24);
    entry(nb, 2, 100, kDfsBit | kW80);
    CHECK(sn.set(nb) == awdl::kSeqOk);
    CHECK(sn.slot(0).off && sn.slot(2).off && is(sn.slot(1), 6, Band::GHz2, Width::MHz20));
    CHECK(noBand.grantCalls.size() == 1 && noBand.dfsCalls.size() == 1);
    CHECK(sn.get(&out) && sameBytes(out, nb));

    // Never refused: the Family's 0x100 and 0x10000, no association, the SDB bits, any bandwidth nibble. The nibble
    // sets the request of a non-DFS entry (rule 4): 1/2/3 → 20/40/80, anything else the default (160 here), capped at
    // 80 on 5 GHz.
    MockInfra none;
    for (uint32_t slot0 : {k5, k5 | kDfsBit, k5 | kFamBw, k5 | kDfsBit | kFamBw | kW80})
        for (const MockInfra *link : {&infra, &none})
            for (int seqFlags : {0x00, 0x10, 0x20, 0x30, 0x01, 0x02, 0x03, 0x0f, 0x3f}) {
                ChannelSequence s(reg, *link, Width::MHz160);
                Sequence in = benchVector(slot0);
                in.flags = static_cast<uint8_t>(seqFlags);
                CHECK(s.set(in) == awdl::kSeqOk);
                const int nibble = seqFlags & 0xf;
                const Width want = nibble == 1 ? Width::MHz20 : nibble == 2 ? Width::MHz40 : Width::MHz80;
                CHECK(is(s.slot(2), 44, Band::GHz5, want));
                CHECK(is(s.slot(8), 6, Band::GHz2, Width::MHz20)); // the 2.4 GHz locale has 20 only
            }
    // Not associated: ch 100 is a plain DFS entry; its 160 bit is a wide bit, so it takes the request (default 160,
    // capped at 80 on 5 GHz).
    ChannelSequence noAp(reg, none, Width::MHz160);
    CHECK(noAp.set(benchVector(k5 | kW160)) == awdl::kSeqOk);
    CHECK(is(noAp.slot(0), 100, Band::GHz5, Width::MHz80) && noAp.slot(0).dfs && !noAp.slot(0).infra);
}

// Encoding 0: channel numbers. The band comes from the number only (1-14 2.4 GHz, else 5 GHz), the entry flags are
// ignored, the request is 20 MHz, and 6 GHz can't be expressed. Component 5 still checks every nonzero entry
// (ADR-0004 D2, the "encoding-0 predicate check").
static void ac2EncodingZero() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra, Width::MHz160);
    Sequence in = pattern(8, 0, 0);
    entry(in, 0, 149, 0);
    entry(in, 1, 6, 0);
    entry(in, 2, 100, kW80 | kFamBw); // width bits don't lift the 20 MHz request
    entry(in, 3, 1, k6);              // 0x2000 ignored: 2.4 GHz ch 1
    entry(in, 4, 1, 0);
    entry(in, 5, 14, k5);             // 0x10 ignored: 14 is 2.4 GHz
    entry(in, 6, 36, k24 | kW80);     // 0x8 ignored: 36 is 5 GHz
    in.flags = 0x03;                  // bandwidth nibble: encoding 0 doesn't use it
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 149, Band::GHz5, Width::MHz20));
    CHECK(is(seq.slot(1), 6, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(2), 100, Band::GHz5, Width::MHz20) && seq.slot(2).dfs && seq.slot(2).infra);
    CHECK(is(seq.slot(3), 1, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(4), 1, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(5), 14, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(6), 36, Band::GHz5, Width::MHz20));
    CHECK(seq.slot(7).off);
    // The predicate saw each nonzero entry once, with the band from the number and a 20 MHz ceiling.
    CHECK(reg.grantCalls.size() == 7);
    for (const GrantCall &c : reg.grantCalls)
        CHECK(c.ceiling == Width::MHz20);
    if (reg.grantCalls.size() == 7) {
        CHECK(reg.grantCalls[0].number == 149 && reg.grantCalls[0].band == Band::GHz5);
        CHECK(reg.grantCalls[3].number == 1 && reg.grantCalls[3].band == Band::GHz2);
        CHECK(reg.grantCalls[6].number == 36 && reg.grantCalls[6].band == Band::GHz5);
    }
    Sequence out;
    CHECK(seq.get(&out) && sameBytes(out, in));
    // 6 GHz isn't reachable from encoding 0, so a locale without 6 GHz changes nothing.
    MockRegulatory no6;
    no6.allow6GHz = false;
    ChannelSequence seq2(no6, infra, Width::MHz160);
    CHECK(seq2.set(in) == awdl::kSeqOk);
    // 15 is the first 5 GHz number, and 5 GHz ch 15 isn't in the locale: 6.
    Sequence fifteen = pattern(1, 0, 0);
    entry(fifteen, 0, 15, k24);
    CHECK(seq2.set(fifteen) == awdl::kSeqUntunable);
    CHECK(no6.grantCalls.back().number == 15 && no6.grantCalls.back().band == Band::GHz5);
}

static void ac3DfsSixGhzWidth() {
    // Rule 3: a DFS entry that isn't infra keeps a 20 or 40 MHz bit and otherwise takes the header's request (an
    // 80/160/0x4000 bit or none, 0x16cde3-0x16ce0b).
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    Sequence in = pattern(8, 1, 0);
    entry(in, 0, 52, k5 | kW160 | kDfsBit);
    entry(in, 1, 116, k5 | kW40);
    entry(in, 2, 120, k5 | kW20);
    entry(in, 3, 124, k5 | kW20 | kW40);
    entry(in, 4, 128, k5);
    entry(in, 5, 132, k5 | kW40 | kW80);
    entry(in, 6, 136, k5 | kW40 | 0x4000u);
    entry(in, 7, 44, k5 | kW40); // rule 4: the entry's bits don't count
    CHECK(banded(in));
    ChannelSequence seq(reg, infra, Width::MHz160);
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 52, Band::GHz5, Width::MHz80) && seq.slot(0).dfs && !seq.slot(0).infra);
    CHECK(is(seq.slot(1), 116, Band::GHz5, Width::MHz40) && seq.slot(1).dfs);
    CHECK(is(seq.slot(2), 120, Band::GHz5, Width::MHz20));
    CHECK(is(seq.slot(3), 124, Band::GHz5, Width::MHz40));
    CHECK(is(seq.slot(4), 128, Band::GHz5, Width::MHz80));
    CHECK(is(seq.slot(5), 132, Band::GHz5, Width::MHz80));
    CHECK(is(seq.slot(6), 136, Band::GHz5, Width::MHz80));
    CHECK(is(seq.slot(7), 44, Band::GHz5, Width::MHz80) && !seq.slot(7).dfs);
    // A 20 MHz header: the wide and bare DFS entries follow it, the narrow ones keep their own bit.
    Sequence in20 = in;
    in20.flags = 0x01;
    CHECK(seq.set(in20) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 52, Band::GHz5, Width::MHz20) && is(seq.slot(1), 116, Band::GHz5, Width::MHz40));
    CHECK(is(seq.slot(4), 128, Band::GHz5, Width::MHz20) && is(seq.slot(7), 44, Band::GHz5, Width::MHz20));

    // The Family's 0x100 on a channel component 5 calls non-DFS isn't DFS: rule 4, header 80, AWDL TX allowed.
    Sequence fake = pattern(1, 1, 0);
    entry(fake, 0, 44, k5 | kDfsBit | kW40);
    fake.flags = 0x03;
    CHECK(seq.set(fake) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 44, Band::GHz5, Width::MHz80) && !seq.slot(0).dfs && awdl::mayTransmitAwdl(seq.slot(0)));

    // An off entry with nonzero flags stays off and reaches no predicate.
    MockRegulatory offReg;
    ChannelSequence soff(offReg, infra, Width::MHz80);
    Sequence offIn = pattern(2, 1, 0);
    entry(offIn, 0, 0, k5 | kW80 | kFamBw | kDfsBit);
    entry(offIn, 1, 6, k24);
    CHECK(soff.set(offIn) == awdl::kSeqOk);
    CHECK(soff.slot(0).off && offReg.grantCalls.size() == 1 && offReg.dfsCalls.size() == 1);

    // Infra on a non-DFS channel: rule 4 (the header), not the AP's width or the entry's.
    MockInfra ap44 = apOn(44, Width::MHz160);
    ChannelSequence s44(reg, ap44, Width::MHz160);
    CHECK(s44.set(in) == awdl::kSeqOk);
    CHECK(is(s44.slot(7), 44, Band::GHz5, Width::MHz80) && s44.slot(7).infra && !s44.slot(7).dfs);

    // Rule 2: the infra DFS entry without 0x10000 asks component 5 with the AP's width as ceiling, capped at 80 MHz
    // only for 5 GHz at 160; the locale has 100 up to 160, so the grant is that ceiling. The entry asks 80 and the
    // header 80, so an AP at 20 or 40 shows the AP's width is the ceiling.
    for (Width apWidth : {Width::MHz20, Width::MHz40, Width::MHz80, Width::MHz160}) {
        MockInfra ap = apOn(100, apWidth);
        ChannelSequence s(reg, ap, Width::MHz80);
        CHECK(s.set(benchVector(k5 | kW80)) == awdl::kSeqOk);
        const Width want = apWidth == Width::MHz160 ? Width::MHz80 : apWidth;
        CHECK(is(s.slot(0), 100, Band::GHz5, want) && s.slot(0).infra);
        // With 0x10000 the entry's own width stands, uncapped (rule 1).
        CHECK(s.set(benchVector(k5 | kW160 | kFamBw | kDfsBit)) == awdl::kSeqOk);
        CHECK(is(s.slot(0), 100, Band::GHz5, Width::MHz160));
    }
    // Rule 2 on a DFS 6 GHz AP at 160: no cap.
    MockRegulatory dfs6;
    dfs6.extraDfs = {{37, Band::GHz6}};
    MockInfra ap37 = apOn(37, Width::MHz160, Band::GHz6);
    ChannelSequence s37(dfs6, ap37, Width::MHz20);
    Sequence six37 = pattern(1, 1, 0);
    entry(six37, 0, 37, k6 | kW20);
    CHECK(s37.set(six37) == awdl::kSeqOk);
    CHECK(is(s37.slot(0), 37, Band::GHz6, Width::MHz160) && s37.slot(0).infra && s37.slot(0).dfs);
    // The AP on the same number in another band isn't infra for this entry: rule 3 keeps its 40.
    MockInfra ap6 = apOn(100, Width::MHz80, Band::GHz6);
    ChannelSequence s6(reg, ap6, Width::MHz80);
    CHECK(s6.set(benchVector(k5 | kW40)) == awdl::kSeqOk);
    CHECK(is(s6.slot(0), 100, Band::GHz5, Width::MHz40) && !s6.slot(0).infra);

    // 6 GHz: accepted iff component 5 allows it, numbers above 165 included. Rule 4 isn't capped outside 5 GHz.
    Sequence six = pattern(2, 1, 0);
    entry(six, 0, 37, k6 | kW80);
    entry(six, 1, 233, k6 | kW20);
    MockRegulatory yes;
    ChannelSequence sy(yes, infra, Width::MHz160);
    CHECK(sy.set(six) == awdl::kSeqOk);
    CHECK(is(sy.slot(0), 37, Band::GHz6, Width::MHz160) && is(sy.slot(1), 233, Band::GHz6, Width::MHz160));
    MockRegulatory no;
    no.allow6GHz = false;
    ChannelSequence sn(no, infra, Width::MHz160);
    CHECK(sn.set(six) == awdl::kSeqUntunable);
}

// ADR-0004 D2: rule 2 asks component 5 like Apple, with the AP's channel and band and the AP's width as ceiling, capped
// at 80 MHz for a 5 GHz AP at 160 before the call (0x16cc56-0x16cc98, else 0x16ceaa-0x16cec5). It never refuses:
// Apple stores the result unchecked (0x16cca5, 0x16cf19), so a locale miss is an empty slot and set() returns 0.
static void ac2RuleTwoNeverRefuses() {
    // Not in the locale: 44 is refused, component 5 calls it DFS, the AP is on it. Accepted, slot 0 empty.
    for (Width apWidth : {Width::MHz20, Width::MHz40, Width::MHz80, Width::MHz160}) {
        MockRegulatory reg;
        reg.refuse = {44};
        reg.extraDfs = {{44, Band::GHz5}};
        MockInfra ap = apOn(44, apWidth);
        ChannelSequence seq(reg, ap, Width::MHz80);
        Sequence in = pattern(2, 1, 0);
        entry(in, 0, 44, k5 | kW40);
        entry(in, 1, 6, k24);
        CHECK(banded(in));
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(seq.hasSequence());
        const Slot &s0 = seq.slot(0);
        CHECK(s0.off && !s0.dfs && !s0.infra && s0.channel.number == 0);
        CHECK(!awdl::mayTransmitAwdl(s0) && !seq.mayTransmitAt(Traffic::AwdlFrame, 0));
        CHECK(seq.mayTransmitAt(Traffic::InfraStaFrame, 0));
        apple80211_availability_window_start p;
        CHECK(!seq.buildAwStart(0, TunedChannel::fromRadio(44, Band::GHz5, Width::MHz80), &p)); // no payload
        CHECK(is(seq.slot(1), 6, Band::GHz2, Width::MHz20));
        // One grant call for 44: the AP's channel and band, the ceiling capped only for 5 GHz at 160.
        const Width ceiling = apWidth == Width::MHz160 ? Width::MHz80 : apWidth;
        CHECK(reg.grantCalls.size() == 2);
        if (reg.grantCalls.size() == 2)
            CHECK(reg.grantCalls[0].number == 44 && reg.grantCalls[0].band == Band::GHz5 &&
                  reg.grantCalls[0].ceiling == ceiling);
        Sequence out;
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // In the locale with a narrower grant: AP on 100 at 80, the locale lists 100 only up to 40 → 40.
    {
        MockRegulatory reg;
        reg.narrow = {{100, Width::MHz40}};
        MockInfra ap = apOn(100, Width::MHz80);
        ChannelSequence seq(reg, ap, Width::MHz80);
        const Sequence in = benchVector(k5 | kW80);
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(is(seq.slot(0), 100, Band::GHz5, Width::MHz40) && seq.slot(0).infra && seq.slot(0).dfs);
        CHECK(!reg.grantCalls.empty() && reg.grantCalls[0].number == 100 && reg.grantCalls[0].ceiling == Width::MHz80);
    }
    // AP at 160: on 5 GHz the cap comes first and the ceiling is 80 (0x16cc79 movl $0x4 → 0x16cc98); on 6 GHz the
    // AP's own 160 is the ceiling (0x16ceae → 0x16cec5).
    {
        MockRegulatory reg;
        MockInfra ap = apOn(100, Width::MHz160);
        ChannelSequence seq(reg, ap, Width::MHz80);
        CHECK(seq.set(benchVector(k5 | kW160)) == awdl::kSeqOk);
        CHECK(is(seq.slot(0), 100, Band::GHz5, Width::MHz80));
        CHECK(!reg.grantCalls.empty() && reg.grantCalls[0].number == 100 && reg.grantCalls[0].band == Band::GHz5 &&
              reg.grantCalls[0].ceiling == Width::MHz80);
        MockRegulatory reg6;
        reg6.extraDfs = {{37, Band::GHz6}};
        MockInfra ap37 = apOn(37, Width::MHz160, Band::GHz6);
        ChannelSequence s37(reg6, ap37, Width::MHz20);
        Sequence six = pattern(1, 1, 0);
        entry(six, 0, 37, k6 | kW20);
        CHECK(s37.set(six) == awdl::kSeqOk);
        CHECK(is(s37.slot(0), 37, Band::GHz6, Width::MHz160));
        CHECK(reg6.grantCalls.size() == 1 && reg6.grantCalls[0].band == Band::GHz6 &&
              reg6.grantCalls[0].ceiling == Width::MHz160);
    }
    // Same channel, infra not DFS: rule 4 goes through grant and refuses.
    MockRegulatory plain;
    plain.refuse = {44};
    MockInfra ap = apOn(44, Width::MHz80);
    ChannelSequence seq(plain, ap, Width::MHz80);
    Sequence in = pattern(1, 1, 0);
    entry(in, 0, 44, k5 | kW40);
    CHECK(seq.set(in) == awdl::kSeqUntunable);
    CHECK(!seq.hasSequence());
    CHECK(plain.grantCalls.size() == 1 && plain.grantCalls[0].number == 44);
    // Encoding 0 has no rule 2: the infra DFS entry still goes through grant (D2's encoding-0 predicate check).
    MockRegulatory enc0;
    enc0.refuse = {44};
    enc0.extraDfs = {{44, Band::GHz5}};
    ChannelSequence s0(enc0, ap, Width::MHz80);
    Sequence in0 = pattern(1, 0, 0);
    entry(in0, 0, 44, 0);
    CHECK(s0.set(in0) == awdl::kSeqUntunable);
}

// ADR-0004 D2: the encoding-1 fill channel (+0x9, 0xff = none) is resolved with getChanSpec before the entries:
// band 5 GHz if >= 15, else 2.4 GHz; the header's request before the 5 GHz cap as ceiling; 6 when it fails
// (0x16ca6a-0x16ca9c → 0x16d157). Encoding 0 is ac2FillChannelEncodingZero.
static void ac2FillChannel() {
    MockInfra none;
    Sequence out;
    // 0xff: no fill lookup, only the entry's.
    {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(1, 1, 0);
        entry(in, 0, 6, k24);
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(reg.grantCalls.size() == 1 && reg.grantCalls[0].number == 6);
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // A tunable 5 GHz fill: one call first, ceiling the uncapped header request (nibble 0 → default 160).
    {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(1, 1, 0);
        entry(in, 0, 6, k24);
        in.fill_channel = 149;
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(reg.grantCalls.size() == 2);
        if (reg.grantCalls.size() == 2) {
            CHECK(reg.grantCalls[0].number == 149 && reg.grantCalls[0].band == Band::GHz5);
            CHECK(reg.grantCalls[0].ceiling == Width::MHz160);
            CHECK(reg.grantCalls[1].number == 6);
        }
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // A tunable 2.4 GHz fill (14 is the last 2.4 GHz number), ceiling the header's 40.
    {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(1, 1, 0);
        entry(in, 0, 6, k24);
        in.fill_channel = 14;
        in.flags = 0x02;
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(!reg.grantCalls.empty() && reg.grantCalls[0].number == 14 && reg.grantCalls[0].band == Band::GHz2 &&
              reg.grantCalls[0].ceiling == Width::MHz40);
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // A fill not in the locale: 6, before any entry is looked at; the previous sequence stays.
    {
        MockRegulatory reg;
        reg.refuse = {149};
        ChannelSequence seq(reg, none, Width::MHz80);
        Sequence good = pattern(1, 1, 0);
        entry(good, 0, 6, k24);
        CHECK(seq.set(good) == awdl::kSeqOk);
        reg.grantCalls.clear();
        Sequence in = good;
        in.fill_channel = 149;
        CHECK(seq.set(in) == awdl::kSeqUntunable);
        CHECK(reg.grantCalls.size() == 1 && reg.grantCalls[0].number == 149);
        CHECK(seq.get(&out) && sameBytes(out, good));
        // 15 is the first 5 GHz number: 5 GHz ch 15 isn't in the locale.
        in.fill_channel = 15;
        CHECK(seq.set(in) == awdl::kSeqUntunable);
        CHECK(reg.grantCalls.back().number == 15 && reg.grantCalls.back().band == Band::GHz5);
        // Only 0xff means none: fill 0 goes to getChanSpec, which has no channel 0 (R8, 0xe5476). The 6 comes from
        // the Regulatory contract (grant refuses channel 0), not from set() special-casing 0.
        in.fill_channel = 0;
        CHECK(seq.set(in) == awdl::kSeqUntunable);
        CHECK(reg.grantCalls.back().number == 0);
        CHECK(seq.get(&out) && sameBytes(out, good));
    }
}

// ADR-0004 D2, owner decision 2026-12-12 (option C): the encoding-0 fill channel is checked against the locale too,
// stricter than Apple, which copies it raw (0x16c9db → 0x16ca2f). Band as for encoding-0 entries (1-14 is 2.4 GHz,
// else 5 GHz), ceiling 20 MHz, before the entries; 6 when the locale lacks it, 0 included.
static void ac2FillChannelEncodingZero() {
    MockInfra none;
    Sequence out;
    // 0xff: no fill lookup, only the entry's.
    {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(1, 0, 0);
        entry(in, 0, 6, 0);
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(reg.grantCalls.size() == 1 && reg.grantCalls[0].number == 6);
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // A tunable 5 GHz fill: one call first, at 20 MHz, whatever the header's nibble (40) or the default (160) say.
    {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(1, 0, 0);
        entry(in, 0, 6, 0);
        in.fill_channel = 149;
        in.flags = 0x02;
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(reg.grantCalls.size() == 2);
        if (reg.grantCalls.size() == 2) {
            CHECK(reg.grantCalls[0].number == 149 && reg.grantCalls[0].band == Band::GHz5);
            CHECK(reg.grantCalls[0].ceiling == Width::MHz20);
            CHECK(reg.grantCalls[1].number == 6);
        }
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // A tunable 2.4 GHz fill: 14 is the last 2.4 GHz number.
    {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(1, 0, 0);
        entry(in, 0, 6, 0);
        in.fill_channel = 14;
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(reg.grantCalls.size() == 2);
        if (reg.grantCalls.size() == 2) {
            CHECK(reg.grantCalls[0].number == 14 && reg.grantCalls[0].band == Band::GHz2);
            CHECK(reg.grantCalls[0].ceiling == Width::MHz20);
            CHECK(reg.grantCalls[1].number == 6);
        }
        CHECK(seq.get(&out) && sameBytes(out, in));
    }
    // A fill not in the locale: 6, no entry lookups; the previous sequence, its slots and GET stay.
    {
        MockRegulatory reg;
        reg.refuse = {149};
        ChannelSequence seq(reg, none, Width::MHz80);
        Sequence good = pattern(1, 0, 0);
        entry(good, 0, 44, 0);
        CHECK(seq.set(good) == awdl::kSeqOk);
        reg.grantCalls.clear();
        reg.dfsCalls.clear();
        Sequence in = pattern(1, 0, 0);
        entry(in, 0, 6, 0);
        in.fill_channel = 149;
        CHECK(seq.set(in) == awdl::kSeqUntunable);
        CHECK(reg.grantCalls.size() == 1 && reg.grantCalls[0].number == 149 &&
              reg.grantCalls[0].band == Band::GHz5 && reg.grantCalls[0].ceiling == Width::MHz20);
        CHECK(reg.dfsCalls.empty());
        CHECK(seq.get(&out) && sameBytes(out, good));
        CHECK(is(seq.slot(0), 44, Band::GHz5, Width::MHz20));
        // 15 is the first 5 GHz number: 5 GHz ch 15 isn't in the locale.
        reg.grantCalls.clear();
        in.fill_channel = 15;
        CHECK(seq.set(in) == awdl::kSeqUntunable);
        CHECK(reg.grantCalls.size() == 1 && reg.grantCalls[0].number == 15 && reg.grantCalls[0].band == Band::GHz5);
        // Only 0xff means none: fill 0 goes to grant(), which refuses channel 0 by contract.
        reg.grantCalls.clear();
        in.fill_channel = 0;
        CHECK(seq.set(in) == awdl::kSeqUntunable);
        CHECK(reg.grantCalls.size() == 1 && reg.grantCalls[0].number == 0);
        CHECK(seq.get(&out) && sameBytes(out, good));
        CHECK(is(seq.slot(0), 44, Band::GHz5, Width::MHz20));
    }
}

// The Regulatory contract: grant() refuses channel 0 in every band at every ceiling (getChanSpec 0xe5476). The fill-0
// refusals in ac2FillChannel and ac2FillChannelEncodingZero rest on this, so the mock must honour it.
static void mockRefusesChannelZero() {
    MockRegulatory reg;
    for (Band b : {Band::GHz2, Band::GHz5, Band::GHz6})
        for (Width w : {Width::MHz20, Width::MHz40, Width::MHz80, Width::MHz160}) {
            Width granted = Width::MHz20;
            CHECK(!reg.grant(0, b, w, &granted));
        }
}

// The header's nibble on a path the 5 GHz cap doesn't hide: 6 GHz rule-4 entries and the encoding-1 fill channel's
// ceiling (both uncapped), with a default of 160 so that 80 (nibble 3) and the default are told apart. The SDB bits
// 0x10/0x20 don't change the nibble's width: the mask is 0xf (0x16ca02-0x16ca18).
static void ac3HeaderNibble() {
    MockInfra none;
    struct Case {
        uint8_t flags;
        Width want;
    };
    for (const Case &c : {Case{0x00, Width::MHz160}, Case{0x01, Width::MHz20}, Case{0x02, Width::MHz40},
                          Case{0x03, Width::MHz80}, Case{0x04, Width::MHz160}, Case{0x0f, Width::MHz160},
                          Case{0x11, Width::MHz20}, Case{0x12, Width::MHz40}, Case{0x13, Width::MHz80},
                          Case{0x21, Width::MHz20}, Case{0x22, Width::MHz40}, Case{0x23, Width::MHz80},
                          Case{0x31, Width::MHz20}, Case{0x32, Width::MHz40}, Case{0x33, Width::MHz80},
                          Case{0x10, Width::MHz160}, Case{0x30, Width::MHz160}}) {
        MockRegulatory reg;
        ChannelSequence seq(reg, none, Width::MHz160);
        Sequence in = pattern(2, 1, 0);
        entry(in, 0, 37, k6 | kW160); // rule 4: the entry's width bits don't count; 6 GHz isn't capped
        entry(in, 1, 44, k5);         // rule 4 on 5 GHz: capped at 80
        in.flags = c.flags;
        in.fill_channel = 149;
        CHECK(banded(in));
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(is(seq.slot(0), 37, Band::GHz6, c.want));
        CHECK(is(seq.slot(1), 44, Band::GHz5, c.want > Width::MHz80 ? Width::MHz80 : c.want));
        // The fill's ceiling is the header's request before the cap.
        CHECK(reg.grantCalls.size() == 3);
        if (reg.grantCalls.size() == 3) {
            CHECK(reg.grantCalls[0].number == 149 && reg.grantCalls[0].ceiling == c.want);
            CHECK(reg.grantCalls[1].number == 37 && reg.grantCalls[1].ceiling == c.want);
        }
    }
    // A default other than 160 still yields to nibble 3: 80, not 20.
    MockRegulatory reg;
    ChannelSequence seq(reg, none, Width::MHz20);
    Sequence in = pattern(1, 1, 0);
    entry(in, 0, 37, k6);
    in.flags = 0x13;
    CHECK(seq.set(in) == awdl::kSeqOk);
    CHECK(is(seq.slot(0), 37, Band::GHz6, Width::MHz80));
}

// Rule 1 (0x10000): the entry's own width, 0x4 → 40 (0x16cd49), whatever the header asks; also on the infra DFS
// channel, where rule 1 comes before rule 2.
static void ac3RuleOneForty() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz160);
    for (int nibble : {0x00, 0x01, 0x03}) {
        ChannelSequence seq(reg, infra, Width::MHz160);
        Sequence in = pattern(3, 1, 0);
        entry(in, 0, 44, k5 | kW40 | kFamBw);
        entry(in, 1, 100, k5 | kW40 | kFamBw | kDfsBit); // infra DFS: rule 1 wins over the AP's 160
        entry(in, 2, 37, k6 | kW40 | kFamBw);
        in.flags = static_cast<uint8_t>(nibble);
        CHECK(banded(in));
        CHECK(seq.set(in) == awdl::kSeqOk);
        CHECK(is(seq.slot(0), 44, Band::GHz5, Width::MHz40));
        CHECK(is(seq.slot(1), 100, Band::GHz5, Width::MHz40) && seq.slot(1).infra && seq.slot(1).dfs);
        CHECK(is(seq.slot(2), 37, Band::GHz6, Width::MHz40));
    }
}

// A shorter set after a longer one: the slots past the new length are off, not the old entries.
static void ac1ShorterSetClearsSlots() {
    MockRegulatory reg;
    MockInfra none;
    ChannelSequence seq(reg, none, Width::MHz80);
    Sequence longer = pattern(20, 1, 0);
    for (uint8_t i = 0; i < 20; ++i)
        entry(longer, i, i % 2 ? 6 : 44, i % 2 ? k24 : k5);
    CHECK(banded(longer));
    CHECK(seq.set(longer) == awdl::kSeqOk);
    for (uint8_t i = 0; i < 20; ++i)
        CHECK(!seq.slot(i).off);
    Sequence shorter = pattern(3, 1, 0);
    entry(shorter, 0, 149, k5);
    entry(shorter, 1, 1, k24);
    entry(shorter, 2, 36, k5);
    CHECK(seq.set(shorter) == awdl::kSeqOk);
    CHECK(seq.length() == 3);
    CHECK(is(seq.slot(0), 149, Band::GHz5, Width::MHz80) && is(seq.slot(1), 1, Band::GHz2, Width::MHz20));
    CHECK(is(seq.slot(2), 36, Band::GHz5, Width::MHz80));
    for (uint8_t i = 3; i < 32; ++i) {
        const Slot &s = seq.slot(i);
        CHECK(s.off && !s.dfs && !s.infra && s.channel.number == 0);
    }
    // A refused set after that doesn't bring back the longer sequence's slots either.
    reg.refuse = {44};
    CHECK(seq.set(longer) == awdl::kSeqUntunable);
    CHECK(seq.length() == 3 && is(seq.slot(0), 149, Band::GHz5, Width::MHz80));
    for (uint8_t i = 3; i < 32; ++i)
        CHECK(seq.slot(i).off);
}

static uint8_t indexOf(const ChannelSequence &s, uint32_t awSeq) {
    uint8_t i = 0xee;
    CHECK(s.slotIndex(awSeq, &i));
    return i;
}

static void ac4Index() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra, Width::MHz80);
    uint8_t idx = 0;
    // Nothing cached: no index, no payload, no division.
    CHECK(!seq.slotIndex(0, &idx) && !seq.slotIndex(12345, &idx));
    apple80211_availability_window_start payload;
    std::memset(&payload, 0x5a, sizeof(payload));
    CHECK(!seq.buildAwStart(7, TunedChannel::fromRadio(44, Band::GHz5, Width::MHz80), &payload));
    CHECK(payload.aw_seq_number == 0x5a5a5a5a);
    Slot d;
    CHECK(!seq.desired(7, &d) && !seq.active(7, &d));
    CHECK(seq.expandedLength() == 0);
    // Past the 32 entries: an off slot, never entry 0.
    CHECK(seq.slot(32).off && seq.slot(255).off);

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
    CHECK(seq.slot(0).channel.number == 100 && seq.slot(32).off);
    // len 20 > 16, step 0: the index caps at 15.
    Sequence long20 = pattern(20, 1, 0);
    for (uint8_t i = 0; i < 20; ++i)
        entry(long20, i, i % 2 ? 6 : 44, i % 2 ? k24 : k5);
    CHECK(banded(long20));
    CHECK(seq.set(long20) == awdl::kSeqOk);
    CHECK(indexOf(seq, 15) == 15 && indexOf(seq, 16) == 15 && indexOf(seq, 19) == 15);
    CHECK(indexOf(seq, 20) == 0 && indexOf(seq, 21) == 1);
    // The AW sequence number is 32 bits: 65541 mod 20 = 1 (a 16-bit counter would give 5).
    CHECK(indexOf(seq, 65541) == 1);
    CHECK(seq.active(65541, &d) && d.channel.number == 6);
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
    ChannelSequence seq(reg, infra, Width::MHz80);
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
    // D3: the flags at +0x20 come from the tuned channel too, never the desired slot. AW 9's desired slot is ch 44,
    // 5 GHz, 80 MHz; the radio reports something else in band and width, and the payload carries exactly that.
    CHECK(is(seq.slot(2), 44, Band::GHz5, Width::MHz80));
    struct Tuned {
        uint32_t number;
        Band band;
        Width width;
        uint32_t flags;
    };
    for (const Tuned &t : {Tuned{6, Band::GHz2, Width::MHz20, k24 | kW20}, Tuned{44, Band::GHz5, Width::MHz40, k5 | kW40},
                           Tuned{44, Band::GHz5, Width::MHz20, k5 | kW20}, Tuned{44, Band::GHz5, Width::MHz160, k5 | kW160},
                           Tuned{37, Band::GHz6, Width::MHz160, k6 | kW160}}) {
        std::memset(&p, 0x5a, sizeof(p));
        CHECK(seq.buildAwStart(9, TunedChannel::fromRadio(t.number, t.band, t.width), &p));
        CHECK(p.aw_seq_number == 9 && p.channel.channel == t.number);
        CHECK(p.channel.flags == t.flags); // exact: band and width bits, nothing from the desired slot
        // apple80211_channel.version 1 (ADR-0004 D3 [I]). RE-W6d §3 doesn't pin it: the producer fills +0x18 from
        // getAppleChannelSpec, and the Family copies +0x18 as one u64 (version and channel, 0x5cb5a).
        CHECK(p.channel.version == 1);
    }
    // Off slots: no payload, nothing written.
    std::memset(&p, 0x5a, sizeof(p));
    for (uint32_t off : {4u, 7u, 12u, 60u, 68u})
        CHECK(!seq.buildAwStart(off, TunedChannel::fromRadio(100, Band::GHz5, Width::MHz80), &p));
    CHECK(p.aw_seq_number == 0x5a5a5a5a);
    // The flags the echo carries.
    CHECK(awdl::channelFlags(Band::GHz6, Width::MHz160) == (k6 | kW160));
    CHECK(awdl::channelFlags(Band::GHz2, Width::MHz40) == (k24 | kW40));
    CHECK(awdl::channelFlags(Band::GHz2, Width::MHz20) == (k24 | kW20)); // the 20 MHz bit is set, not left out
    CHECK(awdl::channelFlags(Band::GHz5, Width::MHz80) == (k5 | kW80));
}

static void ac5TxPolicy() {
    MockRegulatory reg;
    MockInfra infra = apOn(100, Width::MHz80);
    ChannelSequence seq(reg, infra, Width::MHz80);
    // Nothing cached: no AWDL frame; infra traffic not gated.
    CHECK(!seq.mayTransmitAt(Traffic::AwdlFrame, 0) && seq.mayTransmitAt(Traffic::InfraStaFrame, 0));
    Sequence in = benchVector(k5 | kDfsBit | kW80 | kFamBw);
    entry(in, 12, 52, k5 | kW80); // a DFS entry that isn't the AP's
    CHECK(banded(in));
    CHECK(seq.set(in) == awdl::kSeqOk);
    Slot s;
    CHECK(seq.active(0, &s) && s.infra && s.dfs);
    CHECK(!awdl::mayTransmitAwdl(s) && !awdl::mayTransmit(Traffic::AwdlFrame, s));
    CHECK(!seq.mayTransmitAt(Traffic::AwdlFrame, 0));
    // The infra STA frame on the AP's DFS channel during the infra slot isn't gated by this policy.
    CHECK(awdl::mayTransmit(Traffic::InfraStaFrame, s) && seq.mayTransmitAt(Traffic::InfraStaFrame, 0));
    CHECK(seq.active(48, &s) && s.dfs && !s.infra && s.channel.number == 52);
    CHECK(!awdl::mayTransmitAwdl(s) && !seq.mayTransmitAt(Traffic::AwdlFrame, 48));
    CHECK(awdl::mayTransmit(Traffic::InfraStaFrame, s));
    // AC5 keeps 44 and 6 as real slots: AWDL frames allowed there.
    CHECK(seq.active(8, &s) && !s.off && s.channel.number == 44 && awdl::mayTransmitAwdl(s));
    CHECK(seq.active(32, &s) && !s.off && s.channel.number == 6 && awdl::mayTransmitAwdl(s));
    CHECK(seq.mayTransmitAt(Traffic::AwdlFrame, 8) && seq.mayTransmitAt(Traffic::AwdlFrame, 32));
    // Off slot: no AWDL frame; infra traffic still not gated.
    CHECK(seq.active(4, &s) && s.off && !awdl::mayTransmitAwdl(s));
    CHECK(awdl::mayTransmit(Traffic::InfraStaFrame, s));

    // len 20, step 0: past entry 15 the Family's index stays at 15, but the radio moves on. Entry 15 = ch 44, entry
    // 17 = DFS ch 100: at the AW for entry 17 the policy follows the radio, not the capped index.
    Sequence long20 = pattern(20, 1, 0);
    for (uint8_t i = 0; i < 20; ++i)
        entry(long20, i, 6, k24);
    entry(long20, 15, 44, k5);
    entry(long20, 17, 100, k5);
    CHECK(banded(long20));
    CHECK(seq.set(long20) == awdl::kSeqOk);
    CHECK(seq.desired(17, &s) && s.channel.number == 44);
    CHECK(seq.active(17, &s) && s.channel.number == 100 && s.dfs);
    CHECK(!seq.mayTransmitAt(Traffic::AwdlFrame, 17) && seq.mayTransmitAt(Traffic::InfraStaFrame, 17));
    CHECK(seq.mayTransmitAt(Traffic::AwdlFrame, 15) && seq.mayTransmitAt(Traffic::AwdlFrame, 16));
    CHECK(!seq.mayTransmitAt(Traffic::AwdlFrame, 20 + 17));
}

int main() {
    ac1BenchVector();
    ac2Refusals();
    ac2EncodingZero();
    ac2RuleTwoNeverRefuses();
    ac2FillChannel();
    ac2FillChannelEncodingZero();
    mockRefusesChannelZero();
    ac3DfsSixGhzWidth();
    ac3HeaderNibble();
    ac3RuleOneForty();
    ac1ShorterSetClearsSlots();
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
