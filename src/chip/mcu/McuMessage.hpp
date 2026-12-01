// SPDX-License-Identifier: GPL-3.0-only
// Message layout ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/
// mt76_connac_mcu.{h,c}, mt76_connac2_mac.h and mt7921/mcu.{h,c}:
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2022 MediaTek Inc.
//
// Commands to the MT7921/MT7922 firmware and its events. Pure logic: host tests build this file.
#ifndef RZW_MCU_MESSAGE_HPP
#define RZW_MCU_MESSAGE_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace chip {

enum class McuKind : uint8_t {
    Init,     // plain command, before and during firmware start
    Ext,      // extended command: id is the extended id
    ExtQuery, // extended command that asks for data
    Ce,       // run-time command
    CeQuery,  // run-time command that asks for data
    Uni,      // unified command
    Scatter,  // a piece of firmware: goes out without a header
};

struct McuCommand {
    McuKind kind;
    uint8_t id;
};

namespace mcu {
constexpr McuCommand kTargetAddressLength = {McuKind::Init, 0x01};
constexpr McuCommand kFirmwareStart = {McuKind::Init, 0x02};
constexpr McuCommand kPatchStart = {McuKind::Init, 0x05};
constexpr McuCommand kPatchFinish = {McuKind::Init, 0x07};
constexpr McuCommand kPatchSemaphore = {McuKind::Init, 0x10};
constexpr McuCommand kRestartDownload = {McuKind::Init, 0xef};
constexpr McuCommand kFirmwareScatter = {McuKind::Scatter, 0xee};
constexpr McuCommand kDeviceInfo = {McuKind::Uni, 0x01};
constexpr McuCommand kBssInfo = {McuKind::Uni, 0x02};
constexpr McuCommand kStationRecord = {McuKind::Uni, 0x03};
constexpr McuCommand kSuspend = {McuKind::Uni, 0x05};
constexpr McuCommand kOffload = {McuKind::Uni, 0x06};
constexpr McuCommand kHifControl = {McuKind::Uni, 0x07};
constexpr McuCommand kRegisterRead = {McuKind::CeQuery, 0xc0};
} // namespace mcu

// The command that announces a firmware chunk for this chip address.
McuCommand downloadCommand(uint32_t address);

constexpr size_t kMcuHeaderSize = 64;
constexpr size_t kMcuUniHeaderSize = 48;
constexpr size_t kMcuMaxPayload = 2048;
constexpr size_t kMcuMaxScatter = 4096;

size_t mcuHeaderSize(McuKind kind);

// The next sequence number: 1 to 15, never 0 (0 marks unsolicited events).
uint8_t nextSequence(uint8_t last);

// Writes header and payload to out. Returns the message size, or 0 if it doesn't fit, the
// sequence number is not 1 to 15, or the payload is missing.
// payload and out must not overlap.
size_t encodeCommand(McuCommand command, uint8_t sequence, const void *payload, size_t payloadSize, void *out,
                     size_t capacity);

enum class McuEventKind : uint8_t {
    Malformed,
    Unsolicited,
    Response,
};

struct McuEvent {
    McuEventKind kind;
    uint8_t id;
    uint8_t extId;
    uint8_t sequence; // Response only: the command it may answer
    const uint8_t *payload;
    size_t payloadSize;
};

McuEvent parseEvent(const void *data, size_t size);

enum class McuMatch : uint8_t {
    Mismatch, // answers another command: keep waiting
    Short,    // answers this one but is too short to hold a result
    Answered,
};

// Matches a Response event to the pending command. On Answered, status is the firmware's
// result code; it is 0 for commands whose answer carries only data, which is event.payload.
McuMatch matchResponse(const McuEvent &event, McuCommand command, uint8_t sequence, uint32_t *status);

} // namespace chip
} // namespace rzw

#endif
