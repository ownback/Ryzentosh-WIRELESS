// SPDX-License-Identifier: GPL-3.0-only
// Sequence ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt7921/{pci,pci_mac,pci_mcu}.c,
// mt792x_core.c, mt792x_dma.c and mt76_connac_mcu.c:
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2021, 2023 MediaTek Inc.
//
// Brings the Wi-Fi subsystem from any state to running firmware. Runs on one thread and
// may sleep. Pure logic over ChipAccess: host tests run it against a simulated chip.
// It resets only the Wi-Fi subsystem, never the whole chip.
#ifndef RZW_BRINGUP_HPP
#define RZW_BRINGUP_HPP

#include "../firmware/FirmwareImage.hpp"
#include "../mcu/McuMessage.hpp"
#include "ResetCoordinator.hpp"

namespace rzw {
namespace chip {

enum class McuOutcome : uint8_t {
    Answered,
    Timeout,
    Failed, // couldn't be sent
};

// The kernel side. Every call returns in bounded time: read, write and cancelled don't
// block, sleepMs within 100 ms after its time, command within its timeout plus one second,
// the others within one second. The coordinator relies on that: it can't end a
// bring-up thread that hangs.
class ChipAccess {
public:
    // Chip addresses. A windowed access (RegisterMap.hpp) is several accesses to a shared
    // register, so the implementation serialises all of them.
    virtual uint32_t read(uint32_t address) = 0; // chip address; all ones if the device is gone
    virtual void write(uint32_t address, uint32_t value) = 0;
    virtual void sleepMs(uint32_t ms) = 0;
    // Whether this bring-up has been told to give up. Belongs to its generation: false again
    // for the next one.
    virtual bool cancelled() = 0;
    // Sends a command and waits for its answer. A wait that is under way ends early when
    // cancelled() becomes true, within 100 ms; a command issued after that still gets its own timeout.
    virtual McuOutcome command(McuCommand command, const void *payload, size_t size, uint32_t timeoutMs,
                               uint32_t *status) = 0;
    // Queues a piece of firmware; returns once the memory is free again, or false.
    virtual bool scatter(const uint8_t *data, size_t size) = 0;

    // May be called in any state. Stops traffic, interrupts and MCU waiters. Buffers the hardware may still write stay
    // mapped until prepareDma has stopped DMA.
    virtual void quiesce() = 0;
    // Stops DMA, empties and refills the rings, starts DMA and interrupts. The PCI function
    // becomes bus master here and not earlier: nobody else's DMA setup may run.
    virtual bool prepareDma() = 0;
    // Interrupts off and DMA stopped for good; the buffers may be unmapped afterwards. If the
    // busy bits don't clear, bus mastering is turned off first. Also called after a failed
    // prepareDma, and when the device is gone.
    virtual void halt() = 0;

protected:
    ~ChipAccess() = default;
};

enum class BringupError : uint8_t {
    None,
    Cancelled,
    DeviceGone,
    FirmwareOwnTimeout,
    DriverOwnTimeout,
    WrongChip,
    ResetTimeout,
    DmaFailed,
    HostOwnTimeout,
    SemaphoreRefused,
    SemaphoreNotReleased,
    CommandFailed,
    CommandTimeout,
    CommandRejected,
    ScatterFailed,
    ReadyTimeout,
};

struct BringupResult {
    BringupError error;
    uint32_t detail; // the firmware's status, the chip id or the register value behind the error
    uint32_t chipId; // 0 if not read
    uint32_t revision;
    bool patchWasLoaded; // the ROM said the patch is already there
    bool ownershipForced; // Reset only: the firmware didn't grant ownership
};

enum class BringupMode : uint8_t {
    First,
    Reset, // the driver was running: quiesce first, and go on if ownership isn't granted
};

BringupResult bringUp(ChipAccess &chip, BringupMode mode, const FirmwarePlan &patch, const FirmwarePlan &ram);

// What ResetCoordinator::finished gets.
BringupEnd bringupEnd(BringupError error);

const char *bringupErrorName(BringupError error);

} // namespace chip
} // namespace rzw

#endif
