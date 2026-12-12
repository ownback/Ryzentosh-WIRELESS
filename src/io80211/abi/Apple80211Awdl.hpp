// SPDX-License-Identifier: GPL-3.0-only
// Complete layouts of the Apple80211 types in the AWDL channel-sequence contract, 25G241 x86_64 (RE-W6d, ADR-0004).
//
// Kernel-safe and host-safe: only <stddef.h> and <stdint.h>. The types sit at global namespace with the names the
// Family's mangled symbols use (slots 514/540 take apple80211_awdl_sync_channel_sequence*; monitorTimeline and
// logAWStart take apple80211_availability_window_start*), so a translation unit that includes this header next to
// the generated Family.hpp sees the complete types behind its forward declarations.
// Field names are ours [I] unless a note says otherwise; offsets and sizes are [V] (RE-W6d §2, §3; unknown names in §6).
#ifndef RZW_ABI_APPLE80211_AWDL_HPP
#define RZW_ABI_APPLE80211_AWDL_HPP

#include <stddef.h>
#include <stdint.h>

// One channel: a channel number and APPLE80211_C_FLAG_* bits. The sequence's 12-byte entry and the event-41
// payload's channel at +0x18 are both this type [V].
struct apple80211_channel {
    uint32_t version; // +0x0 (1 in what the Family builds [I])
    uint32_t channel; // +0x4 channel number; 0 marks an off slot in a sequence
    uint32_t flags;   // +0x8 band, width, DFS bits (below)
};
static_assert(sizeof(apple80211_channel) == 0xc, "apple80211_channel: 12 bytes");
static_assert(offsetof(apple80211_channel, version) == 0x0, "apple80211_channel.version");
static_assert(offsetof(apple80211_channel, channel) == 0x4, "apple80211_channel.channel");
static_assert(offsetof(apple80211_channel, flags) == 0x8, "apple80211_channel.flags");

// The Family's AWDL synchronisation channel sequence, sent through slot 540 and read back through slot 514.
// Built by the Family at 0x48710-0x487cd (RE-W6d §2).
struct apple80211_awdl_sync_channel_sequence {
    uint32_t version;                // +0x0   1 (the Family stores 1 at 0x48710)
    uint8_t flags;                   // +0x4   low nibble: max-bandwidth request (enum [U]); 0x10 SDB on, 0x20 SDB off
    uint8_t length;                  // +0x5   number of coded entries, 1-32
    uint8_t encoding;                // +0x6   0 channel numbers, 1 chanspec
    uint8_t step_count;              // +0x7   each entry lasts step_count + 1 AWs
    uint8_t duplicate_count;         // +0x8   the sequence repeats duplicate_count + 1 times (expanded length only)
    uint8_t fill_channel;            // +0x9   0xff: none
    uint8_t reserved_0a[2];          // +0xa   alignment of the entries; never read [I]
    apple80211_channel channels[32]; // +0xc   the coded entries; only the first `length` count
    uint32_t reserved_18c;           // +0x18c meaning [U]
};
static_assert(sizeof(apple80211_awdl_sync_channel_sequence) == 0x190, "sequence: 0x190 bytes");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, version) == 0x0, "sequence.version");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, flags) == 0x4, "sequence.flags");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, length) == 0x5, "sequence.length");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, encoding) == 0x6, "sequence.encoding");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, step_count) == 0x7, "sequence.step_count");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, duplicate_count) == 0x8, "sequence.duplicate_count");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, fill_channel) == 0x9, "sequence.fill_channel");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, reserved_0a) == 0xa, "sequence.reserved_0a");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, channels) == 0xc, "sequence.channels");
static_assert(offsetof(apple80211_awdl_sync_channel_sequence, reserved_18c) == 0x18c, "sequence.reserved_18c");

// Payload of APPLE80211_M_AWDL_AVAILABILITY_WINDOW_START (event 41), 0x24 bytes. The type name is Apple's, from
// IO80211AWDLPeerManager::monitorTimeline(apple80211_availability_window_start*) [V].
// - The Family's case 41 (0x5cb2e) loads +0x0 as 32 bits (0x5cbb2) and copies +0x18..+0x23 (0x5cb50, 0x5cb5a) [V].
// - Apple's producer (AppleBCMWLANProximityInterface::handleAvailabilityWindowStart, 0x15f756) also fills
//   +0x4..+0x17 from the firmware event: a u32 at +0x4 mapped from one firmware byte, a u32 at +0x8, a u16 at +0xc,
//   six bytes at +0xe, a u32 at +0x14 [V]. Their meaning, and whether monitorTimeline or logAWStart read them,
//   is [U]; they stay reserved and zero here (ADR-0004 open items).
struct apple80211_availability_window_start {
    uint32_t aw_seq_number;     // +0x0  the AW sequence number the Family indexes the sequence with
    uint8_t reserved_04[0x14];  // +0x4  [U], see above
    apple80211_channel channel; // +0x18 the channel the radio is on for this AW
};
static_assert(sizeof(apple80211_availability_window_start) == 0x24, "event 41 payload: 0x24 bytes");
static_assert(offsetof(apple80211_availability_window_start, aw_seq_number) == 0x0, "event 41: sequence number");
static_assert(offsetof(apple80211_availability_window_start, reserved_04) == 0x4, "event 41: reserved");
static_assert(offsetof(apple80211_availability_window_start, channel) == 0x18, "event 41: channel");
static_assert(offsetof(apple80211_availability_window_start, channel) + offsetof(apple80211_channel, channel) == 0x1c,
              "event 41: channel number at +0x1c");
static_assert(offsetof(apple80211_availability_window_start, channel) + offsetof(apple80211_channel, flags) == 0x20,
              "event 41: channel flags at +0x20");

// Event number of the payload above.
enum { kApple80211MAwdlAvailabilityWindowStart = 41 };

// apple80211_channel.flags bits used by the sequence contract (RE-W6d §2).
enum : uint32_t {
    kApple80211ChanWidth20 = 0x2,
    kApple80211ChanWidth40 = 0x4,
    kApple80211ChanBand2GHz = 0x8,
    kApple80211ChanBand5GHz = 0x10,
    kApple80211ChanDfs = 0x100,              // set by the Family from CHANNELS_INFO; we don't trust it (ADR-0004 D2)
    kApple80211ChanWidth80 = 0x400,
    kApple80211ChanWidth160 = 0x800,
    kApple80211ChanBand6GHz = 0x2000,
    kApple80211ChanFamilyBandwidth = 0x10000, // the Family set the width (name [U])
    kApple80211ChanBandMask = 0x2018,         // what sanityCheckAWStart compares (0x5f1de)
};

// apple80211_awdl_sync_channel_sequence.flags bits.
enum : uint8_t {
    kApple80211SeqBandwidthNibble = 0x0f, // encoding 1's request: 1/2/3 → 20/40/80 MHz, else the driver default
                                          // (ADR-0004 D2; enum [I], A10). Encoding 0 doesn't use it
    kApple80211SeqSdbOn = 0x10,
    kApple80211SeqSdbOff = 0x20,
};

#endif
