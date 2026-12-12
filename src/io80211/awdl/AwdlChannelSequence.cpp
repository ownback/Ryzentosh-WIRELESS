// SPDX-License-Identifier: GPL-3.0-only
// AWDL channel-sequence contract (ADR-0004 D1-D6). Written from RE-W6d's offsets and prose; no Apple code.
// D2's rules cite the CoreMac 25G241 addresses they mirror (RE-W6d §5).
#include "AwdlChannelSequence.hpp"

namespace rzw {
namespace awdl {

namespace {

// 0x4000 is read with the 80 and 160 MHz bits by Apple's DFS rule (0x16cde7, mask 0x4c00); its name is [U].
constexpr uint32_t kWideBits = kApple80211ChanWidth80 | kApple80211ChanWidth160 | 0x4000u;
constexpr uint32_t kNarrowBits = kApple80211ChanWidth20 | kApple80211ChanWidth40;
constexpr Slot kOffSlot{}; // slot(i) past the 32 entries: constant-initialised, no guarded static in the kext

// D2, encoding 1: 0x10 first, then 0x8, then 0x2000 (0x16cb43-0x16cb68). Several band bits never refuse. False for
// none: "has no band info", an empty slot.
bool bandOf(uint32_t flags, Band *band) {
    if (flags & kApple80211ChanBand5GHz)
        *band = Band::GHz5;
    else if (flags & kApple80211ChanBand2GHz)
        *band = Band::GHz2;
    else if (flags & kApple80211ChanBand6GHz)
        *band = Band::GHz6;
    else
        return false;
    return true;
}

// Rule 1's width: 0x800 → 160, 0x400 → 80, 0x4 → 40, else 20 (0x16cd31-0x16cd55).
Width widthOf(uint32_t flags) {
    if (flags & kApple80211ChanWidth160)
        return Width::MHz160;
    if (flags & kApple80211ChanWidth80)
        return Width::MHz80;
    if (flags & kApple80211ChanWidth40)
        return Width::MHz40;
    return Width::MHz20;
}

// The request for rules 3 and 4: the header's, capped at 80 MHz on 5 GHz only (0x16cacb, used at 0x16cbde).
Width bandRequest(Width maxRequest, Band band) {
    return band == Band::GHz5 && maxRequest > Width::MHz80 ? Width::MHz80 : maxRequest;
}

} // namespace

bool mayTransmit(Traffic traffic, const Slot &slot) {
    if (traffic == Traffic::InfraStaFrame)
        return true; // D5: never gated here
    return !slot.off && !slot.dfs;
}

uint32_t channelFlags(Band band, Width width) {
    uint32_t flags = 0;
    switch (band) {
    case Band::GHz2:
        flags = kApple80211ChanBand2GHz;
        break;
    case Band::GHz5:
        flags = kApple80211ChanBand5GHz;
        break;
    case Band::GHz6:
        flags = kApple80211ChanBand6GHz;
        break;
    }
    switch (width) {
    case Width::MHz20:
        return flags | kApple80211ChanWidth20;
    case Width::MHz40:
        return flags | kApple80211ChanWidth40;
    case Width::MHz80:
        return flags | kApple80211ChanWidth80;
    case Width::MHz160:
        return flags | kApple80211ChanWidth160;
    }
    return flags;
}

ChannelSequence::ChannelSequence(const Regulatory &regulatory, const InfraLink &infra, Width defaultWidth)
    : regulatory_(regulatory), infra_(infra), defaultWidth_(defaultWidth) {}

bool ChannelSequence::resolve(const apple80211_channel &entry, uint8_t encoding, Width maxRequest, bool haveAp,
                              const Channel &ap, Slot *out) const {
    *out = Slot();
    if (entry.channel == 0)
        return true; // off slot: no predicate call (0x16cb30)
    Band band;
    Width request;
    if (encoding == 0) {
        // Channel numbers: Apple sends them unchecked and ignores the flags (0x16ca4b-0x16ca61). The band follows the
        // Family's own rule, 1-14 is 2.4 GHz (0x4878f-0x487ad); 6 GHz can't be expressed. We still ask component 5,
        // at 20 MHz (D2, the encoding-0 predicate check).
        band = entry.channel <= kLast2GHzChannel ? Band::GHz2 : Band::GHz5;
        request = Width::MHz20;
    } else if (!bandOf(entry.flags, &band)) {
        return true; // no band info: an empty slot, accepted (0x16cb6e → 0x16ce88)
    }
    out->off = false;
    out->channel.number = entry.channel;
    out->channel.band = band;
    out->dfs = regulatory_.isDfs(entry.channel, band);
    out->infra = haveAp && ap.number == entry.channel && ap.band == band;
    if (encoding != 0) {
        if (entry.flags & kApple80211ChanFamilyBandwidth) {
            request = widthOf(entry.flags); // rule 1: the entry's width, uncapped
        } else if (out->infra && out->dfs) {
            // Rule 2: the AP's channel and band, with the AP's width as ceiling, capped at 80 MHz before the call only
            // for a 5 GHz AP at 160 (0x16cc56-0x16cc98; otherwise 0x16ceaa-0x16cec5). It never refuses: Apple stores
            // getChanSpec's result unchecked (0x16cca5, 0x16cf19), so a locale miss is an empty slot and set() still
            // returns 0 (ADR-0004 D2). Apple's "XZ" country alternative isn't coded (A11).
            const Width ceiling = ap.band == Band::GHz5 && ap.width >= Width::MHz160 ? Width::MHz80 : ap.width;
            if (!regulatory_.grant(ap.number, ap.band, ceiling, &out->channel.width))
                *out = Slot(); // chanspec 0: off, no payload, no AWDL TX
            return true;
        } else if (out->dfs && (entry.flags & kNarrowBits) && !(entry.flags & kWideBits)) {
            // Rule 3: a DFS entry keeps a 20 or 40 MHz bit (0x16cde3-0x16ce0b).
            request = entry.flags & kApple80211ChanWidth40 ? Width::MHz40 : Width::MHz20;
        } else {
            request = bandRequest(maxRequest, band); // rules 3 (wide or no width bit) and 4: the header's request
        }
    }
    // getChanSpec treats the request as a ceiling and grants the locale's width up to it (0xe5464).
    return regulatory_.grant(entry.channel, band, request, &out->channel.width);
}

int ChannelSequence::set(const apple80211_awdl_sync_channel_sequence &in) {
    if (in.version != kSeqVersion || in.length == 0 || in.length > kMaxEntries || in.encoding > kMaxEncoding)
        return kSeqInvalid;
    // The header's request: nibble 1/2/3 → 20/40/80 MHz, anything else the driver default (0x16ca02-0x16ca18).
    // Encoding 0 doesn't use it, for the entries or the fill.
    Width maxRequest = defaultWidth_;
    switch (in.flags & kApple80211SeqBandwidthNibble) {
    case 1:
        maxRequest = Width::MHz20;
        break;
    case 2:
        maxRequest = Width::MHz40;
        break;
    case 3:
        maxRequest = Width::MHz80;
        break;
    default:
        break;
    }
    // The fill channel (+0x9, 0xff = none), before any entry: 5 GHz if >= 15, else 2.4 GHz; 6 when the locale lacks
    // it, 0 included. Encoding 1 asks with the header's request before the 5 GHz cap as ceiling (0x16ca6a-0x16ca9c →
    // 0x16d157). Encoding 0 asks at 20 MHz, as for its entries: Apple copies it raw with no lookup (0x16c9db →
    // 0x16ca2f), we don't (ADR-0004 D2, owner decision option C). Only the refusal lives here; programming the fill
    // chanspec is the kernel side's (W6).
    if (in.fill_channel != 0xff) {
        const Band fillBand = in.fill_channel > kLast2GHzChannel ? Band::GHz5 : Band::GHz2;
        const Width fillCeiling = in.encoding == 0 ? Width::MHz20 : maxRequest;
        Width granted;
        if (!regulatory_.grant(in.fill_channel, fillBand, fillCeiling, &granted))
            return kSeqUntunable; // the previous sequence stays
    }
    Channel ap;
    const bool haveAp = infra_.apChannel(&ap);
    for (uint8_t i = 0; i < in.length; ++i)
        if (!resolve(in.channels[i], in.encoding, maxRequest, haveAp, ap, &staged_[i]))
            return kSeqUntunable; // the previous sequence stays
    for (uint8_t i = 0; i < kMaxEntries; ++i)
        slots_[i] = i < in.length ? staged_[i] : Slot();
    raw_ = in;
    cached_ = true;
    return kSeqOk;
}

bool ChannelSequence::get(apple80211_awdl_sync_channel_sequence *out) const {
    if (!cached_)
        return false;
    *out = raw_;
    return true;
}

uint32_t ChannelSequence::expandedLength() const {
    if (!cached_)
        return 0;
    return uint32_t{raw_.length} * (uint32_t{raw_.step_count} + 1) * (uint32_t{raw_.duplicate_count} + 1);
}

bool ChannelSequence::slotIndex(uint32_t awSeq, uint8_t *index) const {
    uint32_t i;
    if (!entryIndex(awSeq, &i))
        return false;
    *index = static_cast<uint8_t>(i < kMaxSlotIndex ? i : kMaxSlotIndex);
    return true;
}

const Slot &ChannelSequence::slot(uint8_t i) const { return i < kMaxEntries ? slots_[i] : kOffSlot; }

bool ChannelSequence::entryIndex(uint32_t awSeq, uint32_t *index) const {
    if (!cached_ || raw_.length == 0)
        return false;
    const uint32_t step = uint32_t{raw_.step_count} + 1;
    *index = (awSeq % (uint32_t{raw_.length} * step)) / step;
    return true;
}

bool ChannelSequence::active(uint32_t awSeq, Slot *out) const {
    uint32_t i;
    if (!entryIndex(awSeq, &i))
        return false;
    *out = slots_[i]; // i < length <= 32
    return true;
}

bool ChannelSequence::mayTransmitAt(Traffic traffic, uint32_t awSeq) const {
    Slot s;
    if (!active(awSeq, &s))
        return traffic == Traffic::InfraStaFrame;
    return mayTransmit(traffic, s);
}

bool ChannelSequence::desired(uint32_t awSeq, Slot *out) const {
    uint8_t i;
    if (!slotIndex(awSeq, &i))
        return false;
    *out = slots_[i];
    return true;
}

bool ChannelSequence::buildAwStart(uint32_t awSeq, const TunedChannel &tuned,
                                   apple80211_availability_window_start *out) const {
    Slot want;
    if (!desired(awSeq, &want) || want.off)
        return false;
    *out = apple80211_availability_window_start{};
    out->aw_seq_number = awSeq;
    out->channel.version = 1;
    out->channel.channel = tuned.number();
    out->channel.flags = channelFlags(tuned.band(), tuned.width());
    return true;
}

} // namespace awdl
} // namespace rzw
