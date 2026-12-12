// SPDX-License-Identifier: GPL-3.0-only
// AWDL channel-sequence contract with the Family (R-AWDL-HOME, ADR-0004, evidence in RE-W6d).
//
// Pure logic: no kernel headers, so the host tests build it. The kernel side (W6) calls set() from slot 540,
// get() from slot 514, and buildAwStart() for each AW start the radio reports, then posts the payload as event 41.
// Component 5 (regulatory) and the infra link are injected as the small interfaces below; this file never decides
// on its own what the locale has or what is DFS.
//
// - set() accepts what AppleBCMWLAN accepts: a valid header, then every entry the locale has at some width up to the
//   request. It refuses with 22 for a malformed header and 6 for a fill channel (either encoding) or a non-rule-2
//   entry that isn't in the locale; in encoding 0 (entries and fill) that is stricter than Apple, by owner decision
//   (ADR-0004 D2). Rule 2 (the infra entry on a DFS infra channel) never refuses: a locale miss there is an off
//   slot, as in Apple (ADR-0004 D2). DFS, association, the Family's 0x100 and 0x10000 bits, a missing band bit and
//   the SDB bits never refuse (ADR-0004 D1, D2, D6).
// - The cache is the Family's input, byte for byte. Resolution is a separate output (D1, D4).
// - The event-41 payload is built from a TunedChannel: what the radio reports it is on, never the desired entry (D3).
// - mayTransmit() is the AWDL TX policy on DFS entries (D5). It gates AWDL frames only, on the entry the radio is
//   actually on (active()), not on the Family's capped index (desired()).
//
// Concurrency: none inside. The kernel side serialises set(), get() and the echo on its AWDL workloop.
#ifndef RZW_AWDL_CHANNEL_SEQUENCE_HPP
#define RZW_AWDL_CHANNEL_SEQUENCE_HPP

#include <stddef.h>
#include <stdint.h>

#include "../abi/Apple80211Awdl.hpp"

namespace rzw {
namespace awdl {

// set()'s return values, as AppleBCMWLAN's set returns them (RE-W6d §1).
constexpr int kSeqOk = 0;
constexpr int kSeqInvalid = 22;   // EINVAL: malformed header
constexpr int kSeqUntunable = 6;  // ENXIO: a fill channel or non-rule-2 entry the locale lacks up to its request
constexpr uint32_t kSeqVersion = 1;
constexpr uint8_t kMaxEntries = 32;
constexpr uint8_t kMaxEncoding = 1;
constexpr uint8_t kMaxSlotIndex = 15; // the Family caps its index at 15 (0x5d21b)
constexpr uint32_t kLast2GHzChannel = 14;

enum class Band : uint8_t { GHz2, GHz5, GHz6 };
// Ordered: a wider width compares greater. Apple's builder passes 2/3/4/5 for 20/40/80/160 to getChanSpec [I].
enum class Width : uint8_t { MHz20, MHz40, MHz80, MHz160 };

// A desired or resolved channel: what the Family asked for, after resolution.
struct Channel {
    uint32_t number = 0;
    Band band = Band::GHz2;
    Width width = Width::MHz20;
};

inline bool sameChannel(const Channel &a, const Channel &b) {
    return a.number == b.number && a.band == b.band && a.width == b.width;
}

// Component 5: the regulatory layer. The kernel side backs it with the locale and CHANNELS_INFO.
class Regulatory {
public:
    // The locale's channel at a width up to `ceiling`, as Apple's getChanSpec (0xe5464) treats the request: true, with
    // the width it grants (never wider than `ceiling`) in *granted, when the locale lists this primary channel in this
    // band at some width up to `ceiling`; false when it doesn't (getChanSpec returns 0 → set() returns 6, except for
    // rule 2, where the slot is left off and set() returns 0; ADR-0004 D2). Channel 0 must return false in every band:
    // getChanSpec fails it first (0xe5476), and set() relies on that for a fill channel of 0 (either encoding), the
    // one path that passes 0 here (entries of 0 are off slots and never reach it).
    virtual bool grant(uint32_t number, Band band, Width ceiling, Width *granted) const = 0;
    // The channel needs radar detection here. Never taken from the Family's 0x100 bit.
    virtual bool isDfs(uint32_t number, Band band) const = 0;

protected:
    ~Regulatory() = default;
};

// The infra interface's association, read at set() time.
class InfraLink {
public:
    // The associated AP's live primary channel number, band and width; false when not associated.
    virtual bool apChannel(Channel *out) const = 0;

protected:
    ~InfraLink() = default;
};

// One coded entry after resolution.
struct Slot {
    bool off = true;   // channel 0, an encoding-1 entry with no band bit, or a rule-2 locale miss: no channel here
    bool dfs = false;  // component 5 says DFS
    bool infra = false; // same channel and band as the associated AP
    Channel channel;   // resolved channel (number 0 when off)
};

// What the radio reports it is tuned to. Distinct from Channel and Slot on purpose: nothing desired or resolved
// converts to it, so the echo can't report the desired channel (ADR-0004 D3).
class TunedChannel {
public:
    // The kernel side calls this with the radio's own channel state (MCU report), nothing else.
    static TunedChannel fromRadio(uint32_t number, Band band, Width width) { return TunedChannel(number, band, width); }
    TunedChannel(const Channel &) = delete;
    TunedChannel(const Slot &) = delete;
    TunedChannel(const apple80211_channel &) = delete;

    uint32_t number() const { return number_; }
    Band band() const { return band_; }
    Width width() const { return width_; }

private:
    TunedChannel(uint32_t number, Band band, Width width) : number_(number), band_(band), width_(width) {}
    uint32_t number_;
    Band band_;
    Width width_;
};

// Traffic class for the TX policy.
enum class Traffic : uint8_t {
    AwdlFrame,     // a frame on awdl0
    InfraStaFrame, // a frame of the infra STA interface (en1)
};

// ADR-0004 D5: AWDL frames are listen-only on DFS entries (infra or not) and on off slots. Infra STA frames are
// never gated here: their DFS rules are the infra interface's, and gating them would break DFS APs. Pass the slot
// from ChannelSequence::active(), or use ChannelSequence::mayTransmitAt().
bool mayTransmit(Traffic traffic, const Slot &slot);
inline bool mayTransmitAwdl(const Slot &slot) { return mayTransmit(Traffic::AwdlFrame, slot); }

// apple80211_channel.flags for a channel: band and width bits, as the event-41 echo carries them.
uint32_t channelFlags(Band band, Width width);

class ChannelSequence {
public:
    // defaultWidth: the request when the header's bandwidth nibble (+0x4 & 0xf) isn't 1, 2 or 3. Apple reads it from
    // a driver ivar (CoreMac 0x16ca12, core+0x128 → +0x408); its value is [U] (ADR-0004 open items).
    ChannelSequence(const Regulatory &regulatory, const InfraLink &infra, Width defaultWidth);

    // Slot 540. Returns kSeqOk, kSeqInvalid or kSeqUntunable. A refusal leaves the previous sequence in place.
    int set(const apple80211_awdl_sync_channel_sequence &in);
    // Slot 514: the cached input, byte for byte. False when nothing is cached (the kernel side then returns
    // kIOReturnUnsupported, which the Family accepts, RE-W6d §1 item 6).
    bool get(apple80211_awdl_sync_channel_sequence *out) const;

    bool hasSequence() const { return cached_; }
    // Coded length (+0x5) of the cached sequence; 0 when nothing is cached.
    uint8_t length() const { return cached_ ? raw_.length : 0; }
    // length × (step + 1) × (duplicate + 1): the Family's logged "length" (RE-W6d §1 item 3). 0 when nothing is cached.
    uint32_t expandedLength() const;
    // Resolved entry i; an off slot for i >= 32.
    const Slot &slot(uint8_t i) const;

    // The Family's index for an AW sequence number: (seq mod (length × (step + 1))) / (step + 1), capped at 15
    // (0x5cbb2-0x5d226). The duplicate count doesn't enter it. False when nothing is cached.
    bool slotIndex(uint32_t awSeq, uint8_t *index) const;
    // The resolved entry the Family expects for this AW, at the capped index: only for the echo comparison. False
    // when nothing is cached.
    bool desired(uint32_t awSeq, Slot *out) const;
    // The resolved entry the radio is actually on for this AW: the same formula without the cap at 15. Use it for
    // anything the radio does (the TX policy). False when nothing is cached.
    bool active(uint32_t awSeq, Slot *out) const;
    // D5 at an AW: mayTransmit() on active(awSeq). With nothing cached, AWDL frames may not be sent; infra STA frames
    // are never gated.
    bool mayTransmitAt(Traffic traffic, uint32_t awSeq) const;

    // Event-41 payload for an AW start: seq at +0x0, the tuned channel at +0x18. False, and nothing written, when
    // nothing is cached or the AW falls on an off slot (ADR-0004 open item: off-slot AW starts).
    bool buildAwStart(uint32_t awSeq, const TunedChannel &tuned, apple80211_availability_window_start *out) const;

private:
    // Resolves one entry into *out; false when the locale doesn't have it (6). Rule 2 never fails: a locale miss leaves
    // *out off. maxRequest is the header's request before the 5 GHz cap.
    bool resolve(const apple80211_channel &entry, uint8_t encoding, Width maxRequest, bool haveAp, const Channel &ap,
                 Slot *out) const;
    // Uncapped index for an AW sequence number; false when nothing is cached.
    bool entryIndex(uint32_t awSeq, uint32_t *index) const;

    const Regulatory &regulatory_;
    const InfraLink &infra_;
    const Width defaultWidth_;
    bool cached_ = false;
    apple80211_awdl_sync_channel_sequence raw_{};
    Slot slots_[kMaxEntries];
    Slot staged_[kMaxEntries]; // resolution of a set() in progress: a member, so set() stays off the kernel stack
};

} // namespace awdl
} // namespace rzw

#endif
