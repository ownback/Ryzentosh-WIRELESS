# Provenance

Every file derived from third-party code gets one row. Study-only sources (Vermilion, NullMoth, nullarc, GPL amdgpu logic in non-GPL repos) are never copied.

| File | Source repo @ commit | Source path | License | What changed |
|---|---|---|---|---|
| src/chip/firmware/FirmwareImage.{hpp,cpp} | torvalds/linux @ 7d0a66e4bb90 (v6.18) | drivers/net/wireless/mediatek/mt76/mt76_connac_mcu.{h,c} | ISC | Container layout and download-mode rules; rewritten as bounds-checked parsers that return a plan; an unknown patch encryption is refused, mt76 only logs it |
| src/chip/mcu/McuMessage.{hpp,cpp} | torvalds/linux @ 7d0a66e4bb90 (v6.18) | drivers/net/wireless/mediatek/mt76/mt76_connac_mcu.{h,c}, mt76_connac2_mac.h, mt7921/mcu.{h,c} | ISC | Command headers, event routing and result offsets; rewritten as pure functions with length checks |
| src/chip/dma/RxRing.{hpp,cpp} | torvalds/linux @ 7d0a66e4bb90 (v6.18) | drivers/net/wireless/mediatek/mt76/dma.{h,c} | ISC | Descriptor bits and posting order; refill policy (replace first, else post the same buffer again) and the 4 GB check are ours |
| src/wlan/mac/RxDescriptor.{hpp,cpp} | torvalds/linux @ 7d0a66e4bb90 (v6.18) | drivers/net/wireless/mediatek/mt76/mt76_connac2_mac.h, mt7921/mac.c, mt7921/mt7921.h | ISC | Field layout and refusal checks; rewritten with bounds checks and a reason per refusal |
| src/chip/regs/RegisterMap.{hpp,cpp} | torvalds/linux @ 7d0a66e4bb90 (v6.18) | drivers/net/wireless/mediatek/mt76/mt7921/{pci.c,regs.h,mt7921.h}, mt792x_regs.h | ISC | Address table and bits; pure lookup, range ends exclusive |
| src/chip/bringup/Bringup.{hpp,cpp} | torvalds/linux @ 7d0a66e4bb90 (v6.18) | drivers/net/wireless/mediatek/mt76/mt7921/{pci,pci_mac,pci_mcu}.c, mt792x_core.c, mt792x_dma.c, mt76_connac_mcu.c, util.c | ISC | Order and timeouts; rewritten over an interface, with device-gone and cancel checks, halts after an error |

Source SHA-256 (first 16 digits): mt76_connac_mcu.c cdbd608a8b355638, mt76_connac_mcu.h 485626db0e5e7b09, mt76_connac2_mac.h 5cbaf0972b9c1631, mt7921/mac.c c9103976b5023d00, mt7921/mcu.c efa1d8c12b192f11, mt7921/mcu.h bd657fcbdee68c76, mt7921/mt7921.h c944681230dfbb04, dma.c f499529da982d290, dma.h 78fdc71bd643509b, mt7921/pci.c 7491ac54955d8645, mt7921/pci_mac.c da39bca2baf36f05, mt7921/pci_mcu.c 6d361df7ec163099, mt7921/regs.h e699696f832eae9d, mt792x_core.c a9e7be6b35b7535f, mt792x_dma.c 114d59d6229de188, mt792x_regs.h 28cd3c2742001bf0, util.c 0fd49b7732f5c5fe. Each carries `SPDX-License-Identifier: ISC`. Later kernels relicensed parts of mt76: don't port from newer trees without checking the file.
