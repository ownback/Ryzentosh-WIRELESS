// SPDX-License-Identifier: GPL-3.0-only
// Container layout and download-mode rules ported from Linux v6.18
// drivers/net/wireless/mediatek/mt76/mt76_connac_mcu.{h,c}:
// SPDX-License-Identifier: ISC
// Copyright (C) 2020 MediaTek Inc.
//
// MT7921/MT7922 Wi-Fi firmware containers. Pure logic: host tests build this file.
#ifndef RZW_FIRMWARE_IMAGE_HPP
#define RZW_FIRMWARE_IMAGE_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace chip {

enum class FirmwareError : uint32_t {
    None = 0,
    Truncated,
    BadCount,
    BadSection,
    OutOfRange,
    BadEncryption, // unknown patch encryption; mt76 only logs it
};

// One download: size bytes at data go to address with this mode word.
struct FirmwareChunk {
    const uint8_t *data;
    uint32_t size;
    uint32_t address;
    uint32_t mode;
    bool download; // false: the region is described but stays on the host
};

constexpr size_t kMaxFirmwareChunks = 32;

struct FirmwarePlan {
    FirmwareChunk chunks[kMaxFirmwareChunks];
    size_t count;
    uint32_t startAddress; // RAM code: override address, or 0
    uint32_t startOption;
    char version[11]; // RAM code only, terminated
    char buildDate[17]; // terminated
};

// ROM patch (WIFI_MT7922_patch_mcu_*_hdr.bin).
FirmwareError parsePatch(const void *image, size_t size, FirmwarePlan *plan);

// RAM code for the WM processor (WIFI_RAM_CODE_MT7922_*.bin).
FirmwareError parseRam(const void *image, size_t size, FirmwarePlan *plan);

} // namespace chip
} // namespace rzw

#endif
