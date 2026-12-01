// SPDX-License-Identifier: GPL-3.0-only
// Ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt76_connac2_mac.h and
// mt7921/mac.c (mt7921_mac_fill_rx) and mt7921/mt7921.h (to_rssi):
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2022 MediaTek Inc.
#include "RxDescriptor.hpp"

namespace rzw {
namespace wlan {

namespace {

constexpr size_t kWord = 4;
constexpr size_t kFixedWords = 6;
constexpr size_t kGroup4Words = 4;
constexpr size_t kGroup1Words = 4;
constexpr size_t kGroup2Words = 2;
constexpr size_t kGroup3Words = 2;
constexpr size_t kGroup5RcpiOffset = 6;
constexpr size_t kGroup5Words = 18;
constexpr size_t kMinimumHeader = 16; // frame control, duration, two addresses

// Word 1
constexpr uint32_t kWlanIndexMask = 0x3ff;
constexpr uint32_t kGroup1 = 1u << 11;
constexpr uint32_t kGroup2 = 1u << 12;
constexpr uint32_t kGroup3 = 1u << 13;
constexpr uint32_t kGroup4 = 1u << 14;
constexpr uint32_t kGroup5 = 1u << 15;
constexpr uint32_t kSecurityModeMask = 0x1fu << 16;
constexpr uint32_t kCipherMismatch = 1u << 23;
constexpr uint32_t kCipherLengthMismatch = 1u << 24;
constexpr uint32_t kIntegrityError = 1u << 25;
constexpr uint32_t kTkipMicError = 1u << 26;
constexpr uint32_t kChecksumError = 1u << 27;
constexpr uint32_t kBandIndex = 1u << 28;
// Word 2
constexpr uint32_t kHeaderTranslated = 1u << 13;
constexpr uint32_t kHeaderPadShift = 14;
constexpr uint32_t kAmsduError = 1u << 23;
constexpr uint32_t kMaxLengthError = 1u << 24;
// Word 3
constexpr uint32_t kChannelShift = 8;
constexpr uint32_t kAddressTypeShift = 16;
constexpr uint32_t kAddressToUs = 1;

uint32_t word(const uint8_t *frame, size_t index)
{
    const uint8_t *p = frame + index * kWord;
    return static_cast<uint32_t>(p[3]) << 24 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[1]) << 8 |
           p[0];
}

int8_t strongest(uint32_t rcpi, uint8_t chainMask)
{
    int best = -128;
    for (unsigned chain = 0; chain < 4; ++chain) {
        if (!(chainMask & (1u << chain)))
            continue;
        // Rounds down, as mt76 does: RCPI 219 is -1 dBm.
        const int level = static_cast<int>(((rcpi >> (8 * chain)) & 0xff) / 2) - 110;
        if (level < 0 && level > best)
            best = level;
    }
    return static_cast<int8_t>(best);
}

} // namespace

RxRefusal parseRxDescriptor(const void *frame, size_t size, uint8_t chainMask, RxInfo *info)
{
    const uint8_t *data = static_cast<const uint8_t *>(frame);
    *info = RxInfo();
    if (!data || size < kFixedWords * kWord)
        return RxRefusal::TooShort;
    const uint32_t word1 = word(data, 1);
    const uint32_t word2 = word(data, 2);
    const uint32_t word3 = word(data, 3);
    info->wlanIndex = static_cast<uint16_t>(word1 & kWlanIndexMask);
    info->channel = static_cast<uint8_t>(word3 >> kChannelShift);
    info->toUs = ((word3 >> kAddressTypeShift) & 3) == kAddressToUs;
    info->amsduPosition = static_cast<uint8_t>(word(data, 4) & 3);
    info->bodyPadding = info->amsduPosition ? 2 : 0;

    if (word1 & kBandIndex)
        return RxRefusal::WrongBand;
    if (word2 & kAmsduError)
        return RxRefusal::AmsduError;
    if (word2 & kHeaderTranslated) // we don't ask the hardware to translate headers
        return RxRefusal::HeaderTranslation;
    if (word1 & kIntegrityError)
        return RxRefusal::IntegrityError;
    if (word1 & kChecksumError)
        return RxRefusal::ChecksumError;
    if (word1 & kTkipMicError)
        return RxRefusal::TkipMic;
    if (word2 & kMaxLengthError)
        return RxRefusal::TooLong;
    info->decrypted =
        (word1 & kSecurityModeMask) != 0 && (word1 & (kCipherMismatch | kCipherLengthMismatch)) == 0;

    size_t words = kFixedWords;
    words += word1 & kGroup4 ? kGroup4Words : 0;
    words += word1 & kGroup1 ? kGroup1Words : 0;
    words += word1 & kGroup2 ? kGroup2Words : 0;
    if (word1 & kGroup3) {
        const size_t vector = words;
        size_t rcpi = vector + 1;
        words += kGroup3Words;
        if (word1 & kGroup5) {
            rcpi = words + kGroup5RcpiOffset;
            words += kGroup5Words;
        }
        if (size < words * kWord)
            return RxRefusal::TooShort;
        info->rateWord = word(data, vector);
        info->rssi = strongest(word(data, rcpi), chainMask);
        info->hasRxVector = true;
    }
    const size_t offset = words * kWord + 2 * ((word2 >> kHeaderPadShift) & 3);
    if (size < offset || size - offset < kMinimumHeader)
        return RxRefusal::TooShort;
    info->headerOffset = static_cast<uint32_t>(offset);
    return RxRefusal::None;
}

void RxCounters::note(RxRefusal refusal, const RxInfo &info)
{
    const size_t index = static_cast<size_t>(refusal);
    if (refusal == RxRefusal::None) {
        ++accepted;
    } else if (index < static_cast<size_t>(RxRefusal::Count)) {
        ++refused[index];
        if (info.toUs)
            ++refusedToUs[index];
    }
}

const char *refusalName(RxRefusal refusal)
{
    static const char *const names[] = {"none",          "too short",      "wrong band", "A-MSDU error",
                                        "header translation", "integrity error", "checksum error", "TKIP MIC",
                                        "too long"};
    const size_t index = static_cast<size_t>(refusal);
    return index < sizeof(names) / sizeof(names[0]) ? names[index] : "unknown";
}

} // namespace wlan
} // namespace rzw
