// SPDX-License-Identifier: GPL-3.0-only
// AWDL channel-sequence contract (ADR-0004 D1-D6). Written from RE-W6d's offsets and prose; no Apple code.
#include "AwdlChannelSequence.hpp"

namespace rzw {
namespace awdl {

namespace {

constexpr uint32_t kBandBits = kApple80211ChanBand2GHz | kApple80211ChanBand5GHz | kApple80211ChanBand6GHz;

// D2: one band bit decides; none falls back to the number (<= 14 is 2.4 GHz); 6 GHz only through 0x2000.
// False for two or more band bits: no valid channel.
bool bandOf(const apple80211_channel &entry, Band *band) {
    switch (entry.flags & kBandBits) {
    case kApple80211ChanBand2GHz:
        *band = Band::GHz2;
        return true;
    case kApple80211ChanBand5GHz:
        *band = Band::GHz5;
        return true;
    case kApple80211ChanBand6GHz:
        *band = Band::GHz6;
        return true;
    case 0:
        *band = entry.channel <= kLast2GHzChannel ? Band::GHz2 : Band::GHz5;
        return true;
    default:
        return false;
    }
}

// Widest width bit set; 20 MHz without one.
Width widthOf(uint32_t flags) {
    if (flags & kApple80211ChanWidth160)
        return Width::MHz160;
    if (flags & kApple80211ChanWidth80)
        return Width::MHz80;
    if (flags & kApple80211ChanWidth40)
        return Width::MHz40;
    return Width::MHz20;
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

bool ChannelSequence::resolve(const apple80211_channel &entry, uint8_t encoding, Width, bool haveAp, const Channel &ap,
                              Slot *out) const {
    *out = Slot();
    if (entry.channel == 0)
        return true; // off slot: no predicate call (D2)
    Band band;
    if (!bandOf(entry, &band))
        return false;
    out->off = false;
    out->channel.number = entry.channel;
    out->channel.band = band;
    out->dfs = regulatory_.isDfs(entry.channel, band);
    out->infra = haveAp && ap.number == entry.channel && ap.band == band;
    if (encoding == 0) {
        out->channel.width = Width::MHz20; // channel numbers: 20 MHz, whatever bits the entry carries
    } else if (!(entry.flags & kApple80211ChanFamilyBandwidth) && out->infra && out->dfs) {
        out->channel = ap; // the AP's live channel, capped at 80 MHz
        if (out->channel.width == Width::MHz160)
            out->channel.width = Width::MHz80;
    } else {
        out->channel.width = widthOf(entry.flags);
    }
    Width granted;
    if (!regulatory_.grant(out->channel.number, out->channel.band, out->channel.width, &granted))
        return false;
    out->channel.width = granted;
    return true;
}

int ChannelSequence::set(const apple80211_awdl_sync_channel_sequence &in) {
    if (in.version != kSeqVersion || in.length == 0 || in.length > kMaxEntries || in.encoding > kMaxEncoding)
        return kSeqInvalid;
    Channel ap;
    const bool haveAp = infra_.apChannel(&ap);
    for (uint8_t i = 0; i < in.length; ++i)
        if (!resolve(in.channels[i], in.encoding, defaultWidth_, haveAp, ap, &staged_[i]))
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
    if (!cached_ || raw_.length == 0)
        return false;
    const uint32_t step = uint32_t{raw_.step_count} + 1;
    const uint32_t i = (awSeq % (uint32_t{raw_.length} * step)) / step;
    *index = static_cast<uint8_t>(i < kMaxSlotIndex ? i : kMaxSlotIndex);
    return true;
}

const Slot &ChannelSequence::slot(uint8_t i) const { return slots_[i < kMaxEntries ? i : 0]; }

bool ChannelSequence::entryIndex(uint32_t awSeq, uint32_t *index) const {
    uint8_t i;
    if (!slotIndex(awSeq, &i))
        return false;
    *index = i;
    return true;
}

bool ChannelSequence::active(uint32_t awSeq, Slot *out) const { return desired(awSeq, out); }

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
