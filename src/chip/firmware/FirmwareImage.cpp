// SPDX-License-Identifier: GPL-3.0-only
// Ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt76_connac_mcu.{h,c}:
// SPDX-License-Identifier: ISC
// Copyright (C) 2020 MediaTek Inc.
#include "FirmwareImage.hpp"

namespace rzw {
namespace chip {

namespace {

// Patch container, big endian.
constexpr size_t kPatchHeaderSize = 96;
constexpr size_t kPatchRegionCount = 44;
constexpr size_t kPatchSectionSize = 64;
constexpr uint32_t kSectionTypeMask = 0xffff;
constexpr uint32_t kSectionTypeInfo = 2;
constexpr uint32_t kSecurityUnsupported = 0xffffffff;

// RAM container, little endian, described by a trailer.
constexpr size_t kTrailerSize = 36;
constexpr size_t kRegionSize = 40;
constexpr uint8_t kFeatureEncrypt = 1 << 0;
constexpr uint8_t kFeatureEncryptMode = 1 << 4;
constexpr uint8_t kFeatureOverrideAddress = 1 << 5;
constexpr uint8_t kFeatureNoDownload = 1 << 6;

constexpr uint32_t kModeEncrypt = 1u << 0;
constexpr uint32_t kModeKeyIndexShift = 1;
constexpr uint32_t kModeKeyIndexMask = 3u << kModeKeyIndexShift;
constexpr uint32_t kModeResetIv = 1u << 3;
constexpr uint32_t kModeEncryptSelect = 1u << 6;
constexpr uint32_t kModeNeedResponse = 1u << 31;
constexpr uint32_t kStartOverride = 1u << 0;

uint32_t be32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 |
           p[3];
}

uint32_t le32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[3]) << 24 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[1]) << 8 |
           p[0];
}

bool inside(size_t offset, size_t length, size_t size)
{
    return offset <= size && length <= size - offset;
}

void copyText(char *out, const uint8_t *in, size_t length)
{
    for (size_t i = 0; i < length; ++i)
        out[i] = static_cast<char>(in[i]);
    out[length] = 0;
}

bool patchMode(uint32_t info, uint32_t *mode)
{
    *mode = kModeNeedResponse;
    if (info == kSecurityUnsupported)
        return true;
    switch (info >> 24) {
    case 0: // plain
        return true;
    case 1: // AES
        *mode |= kModeEncrypt | kModeResetIv | (((info & 0xff) << kModeKeyIndexShift) & kModeKeyIndexMask);
        return true;
    case 2: // scrambled
        *mode |= kModeEncrypt | kModeEncryptSelect | kModeResetIv;
        return true;
    default:
        return false;
    }
}

uint32_t ramMode(uint8_t features)
{
    uint32_t mode = kModeNeedResponse;
    if (features & kFeatureEncrypt)
        mode |= kModeEncrypt | kModeResetIv;
    if (features & kFeatureEncryptMode)
        mode |= kModeEncryptSelect;
    // The key index has the same two bits in the feature set and in the mode word.
    return mode | (features & kModeKeyIndexMask);
}

} // namespace

FirmwareError parsePatch(const void *image, size_t size, FirmwarePlan *plan)
{
    const uint8_t *base = static_cast<const uint8_t *>(image);
    if (!base || !plan || size < kPatchHeaderSize)
        return FirmwareError::Truncated;
    *plan = FirmwarePlan();
    const uint32_t count = be32(base + kPatchRegionCount);
    if (count == 0 || count > kMaxFirmwareChunks)
        return FirmwareError::BadCount;
    if (!inside(kPatchHeaderSize, count * kPatchSectionSize, size))
        return FirmwareError::Truncated;
    copyText(plan->buildDate, base, 16);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *section = base + kPatchHeaderSize + i * kPatchSectionSize;
        if ((be32(section) & kSectionTypeMask) != kSectionTypeInfo)
            return FirmwareError::BadSection;
        const uint32_t offset = be32(section + 4);
        const uint32_t length = be32(section + 16);
        if (length == 0 || !inside(offset, length, size))
            return FirmwareError::OutOfRange;
        uint32_t mode = 0;
        if (!patchMode(be32(section + 20), &mode))
            return FirmwareError::BadEncryption;
        plan->chunks[i] = {base + offset, length, be32(section + 12), mode, true};
    }
    plan->count = count;
    return FirmwareError::None;
}

FirmwareError parseRam(const void *image, size_t size, FirmwarePlan *plan)
{
    const uint8_t *base = static_cast<const uint8_t *>(image);
    if (!base || !plan || size < kTrailerSize)
        return FirmwareError::Truncated;
    *plan = FirmwarePlan();
    const uint8_t *trailer = base + size - kTrailerSize;
    const size_t count = trailer[2];
    if (count == 0 || count > kMaxFirmwareChunks)
        return FirmwareError::BadCount;
    if (size - kTrailerSize < count * kRegionSize)
        return FirmwareError::Truncated;
    const size_t dataSize = size - kTrailerSize - count * kRegionSize;
    copyText(plan->version, trailer + 7, 10);
    copyText(plan->buildDate, trailer + 17, 15);
    size_t offset = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *region = base + dataSize + i * kRegionSize;
        const uint32_t address = le32(region + 16);
        const uint32_t length = le32(region + 20);
        const uint8_t features = region[24];
        // A region that isn't downloaded still occupies its bytes in the file.
        if (!inside(offset, length, dataSize))
            return FirmwareError::OutOfRange;
        const bool download = (features & kFeatureNoDownload) == 0;
        if (download && length == 0)
            return FirmwareError::BadSection;
        if (download && (features & kFeatureOverrideAddress))
            plan->startAddress = address;
        plan->chunks[i] = {base + offset, length, address, ramMode(features), download};
        offset += length;
    }
    if (plan->startAddress)
        plan->startOption |= kStartOverride;
    plan->count = count;
    return FirmwareError::None;
}

} // namespace chip
} // namespace rzw
