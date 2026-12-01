// SPDX-License-Identifier: GPL-3.0-only
// Ported from Linux v6.18 drivers/net/wireless/mediatek/mt76/mt76_connac_mcu.{h,c}
// (mt76_connac2_mcu_fill_message, mt76_connac_mcu_init_download), mt76_connac2_mac.h and
// mt7921/mcu.{h,c} (mt7921_mcu_parse_response, mt7921_mcu_rx_event):
// SPDX-License-Identifier: ISC
// Copyright (C) 2020, 2022 MediaTek Inc.
#include "McuMessage.hpp"

namespace rzw {
namespace chip {

namespace {

// Hardware TX descriptor in front of every command.
constexpr uint32_t kTxd0Command = 2u << 23;   // packet format: command
constexpr uint32_t kTxd0McuQueue = 0x20u << 25;
constexpr uint32_t kTxd1LongFormat = 1u << 31;
constexpr uint32_t kTxd1CommandHeader = 1u << 16;
constexpr size_t kTxdSize = 32;

constexpr uint8_t kPacketId = 0xa0;
constexpr uint16_t kMcuPortQueue = static_cast<uint16_t>((1u << 15) | (0x20u << 10));
constexpr uint8_t kExtCommand = 0xed;
constexpr uint8_t kQuery = 0, kSet = 1, kNotApplicable = 3;
constexpr uint8_t kUniOption = 0x07; // ack, unified, set

constexpr size_t kEventHeaderSize = 36;
constexpr size_t kEventId = 28, kEventSequence = 29, kEventOption = 30, kEventExtId = 32;
constexpr uint8_t kOptionUnsolicited = 1u << 2;
constexpr uint8_t kExtRateReport = 0x87;

void put16(uint8_t *at, uint32_t v)
{
    at[0] = static_cast<uint8_t>(v);
    at[1] = static_cast<uint8_t>(v >> 8);
}

void put32(uint8_t *at, uint32_t v)
{
    put16(at, v);
    put16(at + 2, v >> 16);
}

uint32_t get32(const uint8_t *at)
{
    return at[0] | static_cast<uint32_t>(at[1]) << 8 | static_cast<uint32_t>(at[2]) << 16 |
           static_cast<uint32_t>(at[3]) << 24;
}

bool same(McuCommand a, McuCommand b)
{
    return a.kind == b.kind && a.id == b.id;
}

// Unified commands whose answer is {command id, status}.
bool hasUniStatus(McuCommand c)
{
    return same(c, mcu::kDeviceInfo) || same(c, mcu::kBssInfo) || same(c, mcu::kStationRecord) ||
           same(c, mcu::kHifControl) || same(c, mcu::kOffload) || same(c, mcu::kSuspend);
}

bool isUnsolicitedId(uint8_t id)
{
    switch (id) {
    case 0x07: // low power info
    case 0x0d: // scan done
    case 0x0f: // TX done
    case 0x13: // beacon loss
    case 0x23: // scheduled scan done
    case 0x27: // debug message
    case 0x96: // RSSI notification
    case 0xf0: // core dump
        return true;
    default:
        return false;
    }
}

} // namespace

McuCommand downloadCommand(uint32_t address)
{
    return address == 0x900000 || address == 0x200000 ? mcu::kPatchStart : mcu::kTargetAddressLength;
}

size_t mcuHeaderSize(McuKind kind)
{
    switch (kind) {
    case McuKind::Scatter:
        return 0;
    case McuKind::Uni:
        return kMcuUniHeaderSize;
    default:
        return kMcuHeaderSize;
    }
}

uint8_t nextSequence(uint8_t last)
{
    const uint8_t next = static_cast<uint8_t>((last + 1) & 0xf);
    return next ? next : 1;
}

size_t encodeCommand(McuCommand command, uint8_t sequence, const void *payload, size_t payloadSize, void *out,
                     size_t capacity)
{
    const size_t header = mcuHeaderSize(command.kind);
    if (!out || (payloadSize && !payload) || sequence == 0 || sequence > 15)
        return 0;
    const bool scatter = command.kind == McuKind::Scatter;
    if (payloadSize > (scatter ? kMcuMaxScatter : kMcuMaxPayload) || (scatter && payloadSize == 0))
        return 0;
    const size_t total = header + payloadSize;
    if (total > capacity)
        return 0;

    auto *bytes = static_cast<uint8_t *>(out);
    for (size_t i = 0; i < header; ++i)
        bytes[i] = 0;
    const auto *source = static_cast<const uint8_t *>(payload);
    for (size_t i = 0; i < payloadSize; ++i)
        bytes[header + i] = source[i];
    if (scatter)
        return total;

    put32(bytes, static_cast<uint32_t>(total) | kTxd0Command | kTxd0McuQueue);
    put32(bytes + 4, kTxd1LongFormat | kTxd1CommandHeader);
    uint8_t *mcu = bytes + kTxdSize;
    put16(mcu, static_cast<uint32_t>(total - kTxdSize));
    mcu[5] = kPacketId;
    mcu[7] = sequence;
    if (command.kind == McuKind::Uni) {
        put16(mcu + 2, command.id);
        mcu[11] = kUniOption;
        return total;
    }
    put16(mcu + 2, kMcuPortQueue);
    const bool extended = command.kind == McuKind::Ext || command.kind == McuKind::ExtQuery;
    mcu[4] = extended ? kExtCommand : command.id;
    mcu[9] = extended ? command.id : 0;
    mcu[11] = extended && command.id ? 1 : 0;
    if (command.kind == McuKind::Init || (extended && !command.id))
        mcu[6] = kNotApplicable;
    else
        mcu[6] = command.kind == McuKind::ExtQuery || command.kind == McuKind::CeQuery ? kQuery : kSet;
    return total;
}

McuEvent parseEvent(const void *data, size_t size)
{
    McuEvent event = {McuEventKind::Malformed, 0, 0, 0, nullptr, 0};
    if (!data || size < kEventHeaderSize)
        return event;
    const auto *bytes = static_cast<const uint8_t *>(data);
    event.id = bytes[kEventId];
    event.extId = bytes[kEventExtId];
    event.sequence = bytes[kEventSequence];
    event.payload = bytes + kEventHeaderSize;
    event.payloadSize = size - kEventHeaderSize;
    // The order is the firmware's contract: 0x06 is a response whatever its sequence number.
    if (bytes[kEventOption] & kOptionUnsolicited)
        event.kind = McuEventKind::Unsolicited;
    else if (event.id == 0x06)
        event.kind = McuEventKind::Response;
    else if (event.extId == kExtRateReport || isUnsolicitedId(event.id) || event.sequence == 0)
        event.kind = McuEventKind::Unsolicited;
    else
        event.kind = McuEventKind::Response;
    return event;
}

McuMatch matchResponse(const McuEvent &event, McuCommand command, uint8_t sequence, uint32_t *status)
{
    *status = 0;
    if (event.kind != McuEventKind::Response || event.sequence != sequence || command.kind == McuKind::Scatter)
        return McuMatch::Mismatch;
    if (same(command, mcu::kPatchSemaphore) || same(command, mcu::kPatchFinish)) {
        *status = event.extId; // these two put the result where the extended id normally is
        return McuMatch::Answered;
    }
    if (!hasUniStatus(command))
        return McuMatch::Answered;
    if (event.payloadSize < 8)
        return McuMatch::Short;
    if (event.payload[0] != command.id)
        return McuMatch::Mismatch;
    *status = get32(event.payload + 4);
    return McuMatch::Answered;
}

} // namespace chip
} // namespace rzw
