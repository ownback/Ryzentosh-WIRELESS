// SPDX-License-Identifier: GPL-3.0-only
// Ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt7921/pci.c (mt7921_pci_probe),
// mt7921/pci_mac.c (mt7921e_mac_reset), mt7921/pci_mcu.c (mt7921e_driver_own, mt7921e_mcu_init),
// mt792x_core.c (__mt792xe_mcu_drv_pmctrl, mt792xe_mcu_fw_pmctrl, mt792x_load_firmware),
// mt792x_dma.c (mt792x_wfsys_reset), mt76_connac_mcu.c (mt76_connac2_load_patch,
// mt76_connac_mcu_send_ram_firmware) and util.c (____mt76_poll_msec):
// SPDX-License-Identifier: ISC
// Copyright (C) 2016 Felix Fietkau <nbd@nbd.name>
// Copyright (C) 2020, 2021, 2023 MediaTek Inc.
#include "Bringup.hpp"

#include "../regs/RegisterMap.hpp"

namespace rzw {
namespace chip {

namespace {

constexpr uint32_t kGone = 0xffffffff;
constexpr uint32_t kChipId = 0x7922;
constexpr uint32_t kCommandMs = 3000;
constexpr uint32_t kReleaseMs = 500; // the release after an error or a cancel must not hold up a stop
constexpr int kOwnAttempts = 10;
constexpr size_t kScatterSize = 4096;
constexpr uint32_t kSemaphoreGet = 1, kSemaphoreRelease = 0;
constexpr uint32_t kPatchPresent = 1, kSemaphoreTaken = 2, kSemaphoreReleased = 3;

struct Step {
    BringupError error = BringupError::None;
    uint32_t detail = 0;
    bool ok() const { return error == BringupError::None; }
};

// Waits until (register & mask) == value.
Step poll(ChipAccess &chip, uint32_t address, uint32_t mask, uint32_t value, uint32_t timeoutMs, uint32_t tickMs,
          BringupError onTimeout)
{
    uint32_t now = 0;
    for (uint32_t waited = 0;; waited += tickMs) {
        if (chip.cancelled())
            return {BringupError::Cancelled, 0};
        now = chip.read(address);
        if (now == kGone)
            return {BringupError::DeviceGone, address};
        if ((now & mask) == value)
            return {};
        if (waited >= timeoutMs)
            return {onTimeout, now};
        chip.sleepMs(tickMs);
    }
}

Step own(ChipAccess &chip, uint32_t request, uint32_t expected, BringupError onTimeout)
{
    Step step;
    for (int i = 0; i < kOwnAttempts; ++i) {
        chip.write(reg::kOwn, request);
        if (request == reg::kOwnClear)
            chip.sleepMs(2); // the link may be in a low-power state
        step = poll(chip, reg::kOwn, reg::kOwnByFirmware, expected, 50, 1, onTimeout);
        if (step.error != onTimeout)
            return step;
    }
    return step;
}

Step setBits(ChipAccess &chip, uint32_t address, uint32_t clear, uint32_t set)
{
    const uint32_t now = chip.read(address);
    if (now == kGone)
        return {BringupError::DeviceGone, address};
    chip.write(address, (now & ~clear) | set);
    return {};
}

Step resetWifi(ChipAccess &chip)
{
    Step step = setBits(chip, reg::kWifiReset, reg::kWifiResetRelease, 0);
    if (!step.ok())
        return step;
    chip.sleepMs(50);
    step = setBits(chip, reg::kWifiReset, 0, reg::kWifiResetRelease);
    if (!step.ok())
        return step;
    return poll(chip, reg::kWifiReset, reg::kWifiInitDone, reg::kWifiInitDone, 500, 10, BringupError::ResetTimeout);
}

void put32(uint8_t *at, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        at[i] = static_cast<uint8_t>(v >> (8 * i));
}

// *status is the firmware's answer; a non-zero one isn't an error here.
Step ask(ChipAccess &chip, McuCommand command, const void *payload, size_t size, uint32_t *status)
{
    *status = 0;
    if (chip.cancelled())
        return {BringupError::Cancelled, 0};
    switch (chip.command(command, payload, size, kCommandMs, status)) {
    case McuOutcome::Answered:
        return {};
    case McuOutcome::Timeout:
        return {BringupError::CommandTimeout, command.id};
    case McuOutcome::Failed:
        break;
    }
    return {BringupError::CommandFailed, command.id};
}

Step order(ChipAccess &chip, McuCommand command, const void *payload, size_t size)
{
    uint32_t status = 0;
    Step step = ask(chip, command, payload, size, &status);
    if (step.ok() && status)
        step = {BringupError::CommandRejected, status};
    return step;
}

Step download(ChipAccess &chip, const FirmwareChunk &chunk)
{
    uint8_t request[12];
    put32(request, chunk.address);
    put32(request + 4, chunk.size);
    put32(request + 8, chunk.mode);
    Step step = order(chip, downloadCommand(chunk.address), request, sizeof(request));
    for (size_t at = 0; step.ok() && at < chunk.size;) {
        const size_t left = chunk.size - at;
        const size_t piece = left < kScatterSize ? left : kScatterSize;
        if (chip.cancelled())
            return {BringupError::Cancelled, 0};
        if (!chip.scatter(chunk.data + at, piece))
            return {BringupError::ScatterFailed, static_cast<uint32_t>(at)};
        at += piece;
    }
    return step;
}

Step downloadAll(ChipAccess &chip, const FirmwarePlan &plan)
{
    Step step;
    for (size_t i = 0; step.ok() && i < plan.count; ++i) {
        if (plan.chunks[i].download)
            step = download(chip, plan.chunks[i]);
    }
    return step;
}

Step loadPatch(ChipAccess &chip, const FirmwarePlan &patch, bool *present)
{
    uint8_t request[4];
    put32(request, kSemaphoreGet);
    uint32_t status = 0;
    Step step = ask(chip, mcu::kPatchSemaphore, request, sizeof(request), &status);
    if (!step.ok())
        return step;
    if (status == kPatchPresent) {
        *present = true;
        return {};
    }
    if (status != kSemaphoreTaken)
        return {BringupError::SemaphoreRefused, status};

    step = downloadAll(chip, patch);
    if (step.ok()) {
        const uint8_t finish[4] = {}; // no CRC check
        step = order(chip, mcu::kPatchFinish, finish, sizeof(finish));
    }
    // Released also after an error or a cancel, since Bluetooth's patch may need it; the first
    // error stays.
    put32(request, kSemaphoreRelease);
    const uint32_t timeoutMs = step.ok() && !chip.cancelled() ? kCommandMs : kReleaseMs;
    const bool sent =
        chip.command(mcu::kPatchSemaphore, request, sizeof(request), timeoutMs, &status) == McuOutcome::Answered;
    if (step.ok() && (!sent || status != kSemaphoreReleased))
        step = {BringupError::SemaphoreNotReleased, sent ? status : 0};
    return step;
}

Step loadRam(ChipAccess &chip, const FirmwarePlan &ram)
{
    Step step = downloadAll(chip, ram);
    if (!step.ok())
        return step;
    uint8_t request[8];
    put32(request, ram.startOption);
    put32(request + 4, ram.startAddress);
    step = order(chip, mcu::kFirmwareStart, request, sizeof(request));
    if (!step.ok())
        return step;
    return poll(chip, reg::kMisc, reg::kMiscReady, reg::kMiscReady, 1500, 10, BringupError::ReadyTimeout);
}

Step identify(ChipAccess &chip, BringupResult *result)
{
    const uint32_t id = chip.read(reg::kChipId), revision = chip.read(reg::kRevision);
    if (id == kGone || revision == kGone)
        return {BringupError::DeviceGone, reg::kChipId};
    result->chipId = id & 0xffff; // mt76 keeps 16 bits as well
    result->revision = revision & 0xff;
    return result->chipId == kChipId ? Step{} : Step{BringupError::WrongChip, id};
}

Step run(ChipAccess &chip, BringupMode mode, const FirmwarePlan &patch, const FirmwarePlan &ram,
         BringupResult *result, bool *touched)
{
    Step step;
    *touched = mode == BringupMode::Reset;
    if (mode == BringupMode::First) {
        step = own(chip, reg::kOwnSet, reg::kOwnByFirmware, BringupError::FirmwareOwnTimeout);
        if (step.ok())
            step = own(chip, reg::kOwnClear, 0, BringupError::DriverOwnTimeout);
        if (step.ok())
            step = identify(chip, result);
    } else {
        step = own(chip, reg::kOwnClear, 0, BringupError::DriverOwnTimeout);
        if (step.error == BringupError::DriverOwnTimeout) {
            result->ownershipForced = true;
            step = {}; // firmware that hangs can't grant it: the reset below is the way out
        }
        if (step.ok())
            chip.quiesce();
    }
    if (!step.ok())
        return step;
    *touched = true;
    step = resetWifi(chip);
    if (step.ok() && !chip.prepareDma())
        step = {BringupError::DmaFailed, 0};
    if (step.ok()) {
        chip.write(reg::kHostOwn, reg::kHostOwnDriver);
        step = poll(chip, reg::kHostOwn, reg::kHostOwnFirmware, 0, 500, 10, BringupError::HostOwnTimeout);
    }
    if (step.ok())
        step = setBits(chip, reg::kPciePower, 0, reg::kPciePowerL0sOff);
    if (step.ok())
        step = loadPatch(chip, patch, &result->patchWasLoaded);
    if (step.ok())
        step = loadRam(chip, ram);
    return step;
}

} // namespace

BringupResult bringUp(ChipAccess &chip, BringupMode mode, const FirmwarePlan &patch, const FirmwarePlan &ram)
{
    BringupResult result = {BringupError::None, 0, 0, 0, false, false};
    bool touched = false;
    const Step step = run(chip, mode, patch, ram, &result, &touched);
    result.error = step.error;
    result.detail = step.detail;
    if (!step.ok() && touched) { // a half-started chip must not interrupt or move data
        chip.quiesce();
        chip.halt();
    }
    return result;
}

BringupEnd bringupEnd(BringupError error)
{
    switch (error) {
    case BringupError::None:
        return BringupEnd::Ok;
    case BringupError::Cancelled:
    case BringupError::DeviceGone:
    case BringupError::WrongChip:
        return BringupEnd::GivenUp; // another attempt can't help
    case BringupError::FirmwareOwnTimeout:
    case BringupError::DriverOwnTimeout:
    case BringupError::ResetTimeout:
    case BringupError::DmaFailed:
    case BringupError::HostOwnTimeout:
    case BringupError::SemaphoreRefused:
    case BringupError::SemaphoreNotReleased:
    case BringupError::CommandFailed:
    case BringupError::CommandTimeout:
    case BringupError::CommandRejected:
    case BringupError::ScatterFailed:
    case BringupError::ReadyTimeout:
        return BringupEnd::Failed;
    }
    return BringupEnd::GivenUp; // not a BringupError: don't retry what nobody knows
}

const char *bringupErrorName(BringupError error)
{
    switch (error) {
    case BringupError::None:
        return "none";
    case BringupError::Cancelled:
        return "cancelled";
    case BringupError::DeviceGone:
        return "device gone";
    case BringupError::FirmwareOwnTimeout:
        return "firmware ownership timeout";
    case BringupError::DriverOwnTimeout:
        return "driver ownership timeout";
    case BringupError::WrongChip:
        return "unexpected chip";
    case BringupError::ResetTimeout:
        return "Wi-Fi reset timeout";
    case BringupError::DmaFailed:
        return "DMA setup failed";
    case BringupError::HostOwnTimeout:
        return "host ownership timeout";
    case BringupError::SemaphoreRefused:
        return "patch semaphore refused";
    case BringupError::SemaphoreNotReleased:
        return "patch semaphore not released";
    case BringupError::CommandFailed:
        return "command not sent";
    case BringupError::CommandTimeout:
        return "command timeout";
    case BringupError::CommandRejected:
        return "command rejected";
    case BringupError::ScatterFailed:
        return "firmware piece not sent";
    case BringupError::ReadyTimeout:
        return "firmware not ready";
    }
    return "unknown";
}

} // namespace chip
} // namespace rzw
