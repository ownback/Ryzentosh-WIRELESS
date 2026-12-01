// SPDX-License-Identifier: GPL-3.0-only
// Ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt7921/pci.c (__mt7921_reg_addr) and
// mt7921/mt7921.h (mt7921_reg_map_l1):
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2023 MediaTek Inc.
#include "RegisterMap.hpp"

#include <stddef.h>

namespace rzw {
namespace chip {

namespace {

struct Range {
    uint32_t address, offset, size;
};

constexpr uint32_t kDirectEnd = 0x100000;
constexpr uint32_t kWindow = 0x40000;

constexpr Range kRanges[] = {
    {0x820d0000, 0x30000, 0x10000}, // WF_LMAC_TOP (WF_WTBLON)
    {0x820ed000, 0x24800, 0x00800}, // WF_LMAC_TOP BN0 (WF_MIB)
    {0x820e4000, 0x21000, 0x00400}, // WF_LMAC_TOP BN0 (WF_TMAC)
    {0x820e7000, 0x21e00, 0x00200}, // WF_LMAC_TOP BN0 (WF_DMA)
    {0x820eb000, 0x24200, 0x00400}, // WF_LMAC_TOP BN0 (WF_LPON)
    {0x820e2000, 0x20800, 0x00400}, // WF_LMAC_TOP BN0 (WF_AGG)
    {0x820e3000, 0x20c00, 0x00400}, // WF_LMAC_TOP BN0 (WF_ARB)
    {0x820e5000, 0x21400, 0x00800}, // WF_LMAC_TOP BN0 (WF_RMAC)
    {0x00400000, 0x80000, 0x10000}, // WF_MCU_SYSRAM
    {0x00410000, 0x90000, 0x10000}, // WF_MCU_SYSRAM (configure register)
    {0x40000000, 0x70000, 0x10000}, // WF_UMAC_SYSRAM
    {0x54000000, 0x02000, 0x01000}, // WFDMA PCIE0 MCU DMA0
    {0x55000000, 0x03000, 0x01000}, // WFDMA PCIE0 MCU DMA1
    {0x58000000, 0x06000, 0x01000}, // WFDMA PCIE1 MCU DMA0 (MEM_DMA)
    {0x59000000, 0x07000, 0x01000}, // WFDMA PCIE1 MCU DMA1
    {0x7c000000, 0xf0000, 0x10000}, // CONN_INFRA
    {0x7c020000, 0xd0000, 0x10000}, // CONN_INFRA, WFDMA
    {0x7c060000, 0xe0000, 0x10000}, // CONN_INFRA, conn_host_csr_top
    {0x80020000, 0xb0000, 0x10000}, // WF_TOP_MISC_OFF
    {0x81020000, 0xc0000, 0x10000}, // WF_TOP_MISC_ON
    {0x820c0000, 0x08000, 0x04000}, // WF_UMAC_TOP (PLE)
    {0x820c8000, 0x0c000, 0x02000}, // WF_UMAC_TOP (PSE)
    {0x820cc000, 0x0e000, 0x01000}, // WF_UMAC_TOP (PP)
    {0x820cd000, 0x0f000, 0x01000}, // WF_MDP_TOP
    {0x74030000, 0x10000, 0x10000}, // PCIE_MAC_IREG
    {0x820ce000, 0x21c00, 0x00200}, // WF_LMAC_TOP (WF_SEC)
    {0x820cf000, 0x22000, 0x01000}, // WF_LMAC_TOP (WF_PF)
    {0x820e0000, 0x20000, 0x00400}, // WF_LMAC_TOP BN0 (WF_CFG)
    {0x820e1000, 0x20400, 0x00200}, // WF_LMAC_TOP BN0 (WF_TRB)
    {0x820e9000, 0x23400, 0x00200}, // WF_LMAC_TOP BN0 (WF_WTBLOFF)
    {0x820ea000, 0x24000, 0x00200}, // WF_LMAC_TOP BN0 (WF_ETBF)
    {0x820ec000, 0x24600, 0x00200}, // WF_LMAC_TOP BN0 (WF_INT)
    {0x820f0000, 0xa0000, 0x00400}, // WF_LMAC_TOP BN1 (WF_CFG)
    {0x820f1000, 0xa0600, 0x00200}, // WF_LMAC_TOP BN1 (WF_TRB)
    {0x820f2000, 0xa0800, 0x00400}, // WF_LMAC_TOP BN1 (WF_AGG)
    {0x820f3000, 0xa0c00, 0x00400}, // WF_LMAC_TOP BN1 (WF_ARB)
    {0x820f4000, 0xa1000, 0x00400}, // WF_LMAC_TOP BN1 (WF_TMAC)
    {0x820f5000, 0xa1400, 0x00800}, // WF_LMAC_TOP BN1 (WF_RMAC)
    {0x820f7000, 0xa1e00, 0x00200}, // WF_LMAC_TOP BN1 (WF_DMA)
    {0x820f9000, 0xa3400, 0x00200}, // WF_LMAC_TOP BN1 (WF_WTBLOFF)
    {0x820fa000, 0xa4000, 0x00200}, // WF_LMAC_TOP BN1 (WF_ETBF)
    {0x820fb000, 0xa4200, 0x00400}, // WF_LMAC_TOP BN1 (WF_LPON)
    {0x820fc000, 0xa4600, 0x00200}, // WF_LMAC_TOP BN1 (WF_INT)
    {0x820fd000, 0xa4800, 0x00800}, // WF_LMAC_TOP BN1 (WF_MIB)
};

constexpr Range kWindowed[] = {
    {0x18000000, 0, 0x00c00000},
    {0x70000000, 0, 0x08000000},
    {0x7c000000, 0, 0x00400000},
};

} // namespace

Mapping mapRegister(uint32_t address)
{
    if (address < kDirectEnd)
        return {MapKind::Direct, address, 0};
    for (const Range &r : kRanges) {
        // mt76 also takes the first byte after a range; we don't.
        if (address >= r.address && address - r.address < r.size)
            return {MapKind::Direct, r.offset + (address - r.address), 0};
    }
    for (const Range &r : kWindowed) {
        if (address >= r.address && address - r.address < r.size)
            return {MapKind::Window, kWindow + (address & 0xffff), static_cast<uint16_t>(address >> 16)};
    }
    return {MapKind::Unsupported, 0, 0};
}

} // namespace chip
} // namespace rzw
