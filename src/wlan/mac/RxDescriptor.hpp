// SPDX-License-Identifier: GPL-3.0-only
// Descriptor layout ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/
// mt76_connac2_mac.h and mt7921/mac.c (mt7921_mac_fill_rx):
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2022 MediaTek Inc.
//
// RX descriptor in front of a received 802.11 frame. Pure logic: host tests build this file.
#ifndef RZW_RX_DESCRIPTOR_HPP
#define RZW_RX_DESCRIPTOR_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace wlan {

// Why a frame is refused. Each reason has its own counter (RB-W2 R7).
enum class RxRefusal : uint32_t {
    None = 0,
    TooShort,
    WrongBand,
    AmsduError,
    HeaderTranslation,
    IntegrityError,
    ChecksumError,
    TkipMic,
    TooLong,
    Count,
};

struct RxInfo {
    uint32_t headerOffset; // from the descriptor to the 802.11 header
    uint32_t rateWord;     // P-RXV word 0; valid with hasRxVector
    uint16_t wlanIndex;
    uint8_t channel; // the descriptor's channel number field
    uint8_t amsduPosition; // 0: not part of an A-MSDU
    uint8_t bodyPadding;   // bytes between the end of the 802.11 header and the body; the parser
                           // doesn't know the header's length: check header + padding against the size
    int8_t rssi; // strongest chain in dBm; valid with hasRxVector
    bool toUs;   // unicast to an address the hardware owns
    bool decrypted;
    bool hasRxVector;
};

// chainMask: the receive chains in use (bits 0-3). info is filled as far as it is known,
// also for a refused frame, so that counters can tell our frames from others'.
RxRefusal parseRxDescriptor(const void *frame, size_t size, uint8_t chainMask, RxInfo *info);

struct RxCounters {
    uint64_t accepted;
    uint64_t refused[static_cast<size_t>(RxRefusal::Count)];
    uint64_t refusedToUs[static_cast<size_t>(RxRefusal::Count)];
    uint64_t refillFailed; // a ring slot couldn't get a buffer: never mixed with refusals

    void note(RxRefusal refusal, const RxInfo &info);
};

const char *refusalName(RxRefusal refusal);

} // namespace wlan
} // namespace rzw

#endif
