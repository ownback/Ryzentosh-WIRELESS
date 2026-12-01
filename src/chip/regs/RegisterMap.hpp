// SPDX-License-Identifier: GPL-3.0-only
// Ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt7921/pci.c (__mt7921_reg_addr), mt7921/regs.h,
// mt792x_regs.h:
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2023 MediaTek Inc.
//
// Chip addresses of the MT7921/MT7922 and where BAR 0 shows them. Pure logic.
#ifndef RZW_REGISTER_MAP_HPP
#define RZW_REGISTER_MAP_HPP

#include <stdint.h>

namespace rzw {
namespace chip {

enum class MapKind : uint8_t {
    Unsupported,
    Direct, // offset in BAR 0
    Window, // write windowBase to the low half of kWindowRegister, read it back, then use offset
};

struct Mapping {
    MapKind kind;
    uint32_t offset;
    uint16_t windowBase;
};

Mapping mapRegister(uint32_t address);

constexpr uint32_t kWindowRegister = 0xfe24c;
constexpr uint32_t kWindowMask = 0xffff;

namespace reg {
constexpr uint32_t kOwn = 0x7c060010; // LPCTL
constexpr uint32_t kOwnSet = 1u << 0;
constexpr uint32_t kOwnClear = 1u << 1;
constexpr uint32_t kOwnByFirmware = 1u << 2;
constexpr uint32_t kMisc = 0x7c0600f0;
constexpr uint32_t kMiscReady = 3;
constexpr uint32_t kHostOwn = 0x18060010; // band 0
constexpr uint32_t kHostOwnFirmware = 1u << 0;
constexpr uint32_t kHostOwnDriver = 1u << 1;
constexpr uint32_t kChipId = 0x70010200;
constexpr uint32_t kRevision = 0x70010204;
constexpr uint32_t kWifiReset = 0x18000140;
constexpr uint32_t kWifiResetRelease = 1u << 0;
constexpr uint32_t kWifiInitDone = 1u << 4;
constexpr uint32_t kPciePower = 0x10194;
constexpr uint32_t kPciePowerL0sOff = 1u << 8;
} // namespace reg

} // namespace chip
} // namespace rzw

#endif
