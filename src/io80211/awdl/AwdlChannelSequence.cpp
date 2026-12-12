// SPDX-License-Identifier: GPL-3.0-only
// Stub: the tests in tests/host/awdl_channel_sequence_test.cpp come first (ADR-0004).
#include "AwdlChannelSequence.hpp"

namespace rzw {
namespace awdl {

bool mayTransmit(Traffic, const Slot &) { return false; }

uint32_t channelFlags(Band, Width) { return 0; }

ChannelSequence::ChannelSequence(const Regulatory &regulatory, const InfraLink &infra)
    : regulatory_(regulatory), infra_(infra) {}

int ChannelSequence::set(const apple80211_awdl_sync_channel_sequence &) {
    (void)regulatory_;
    (void)infra_;
    return -1;
}

bool ChannelSequence::get(apple80211_awdl_sync_channel_sequence *) const { return false; }

uint32_t ChannelSequence::expandedLength() const { return 0; }

bool ChannelSequence::slotIndex(uint32_t, uint8_t *) const { return false; }

bool ChannelSequence::desired(uint32_t, Slot *) const { return false; }

bool ChannelSequence::buildAwStart(uint32_t, const TunedChannel &, apple80211_availability_window_start *) const {
    return false;
}

bool ChannelSequence::resolve(const apple80211_channel &, uint8_t, bool, const Channel &, Slot *) const {
    return false;
}

} // namespace awdl
} // namespace rzw
