// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/chip/dma/RxRing.hpp"
#include "../../src/chip/firmware/FirmwareImage.hpp"
#include "../../src/chip/mcu/McuMessage.hpp"
#include "../../src/wlan/mac/RxDescriptor.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <set>
#include <vector>

using namespace rzw;
using Bytes = std::vector<uint8_t>;

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); \
            ++failures; \
        } \
    } while (0)

static void be(Bytes &b, size_t at, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (24 - 8 * i));
}

static void le(Bytes &b, size_t at, uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        b[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
}

// Runs a parser on an exact-size heap copy, so ASan sees one byte too many.
template <class Parse> static auto exact(const Bytes &image, size_t size, Parse parse)
{
    auto *copy = static_cast<uint8_t *>(std::malloc(size ? size : 1));
    if (size) /* an empty vector may have no data(): memcpy needs a valid pointer even for 0 bytes */
        std::memcpy(copy, image.data(), size);
    auto result = parse(copy, size);
    std::free(copy);
    return result;
}

static Bytes patch(uint32_t sections, uint32_t security)
{
    Bytes b(96 + 64 * sections + 100 * sections);
    std::memcpy(b.data(), "20260101000000ab", 16);
    be(b, 44, sections);
    for (uint32_t i = 0; i < sections; ++i) {
        const size_t s = 96 + 64 * i;
        be(b, s, 0x00020002);
        be(b, s + 4, 96 + 64 * sections + 100 * i);
        be(b, s + 8, 100);
        be(b, s + 12, 0x900000 + i);
        be(b, s + 16, 100);
        be(b, s + 20, security);
    }
    return b;
}

struct Region {
    uint32_t address, length;
    uint8_t features;
};

static Bytes ram(const std::vector<Region> &regions)
{
    size_t data = 0;
    for (const Region &r : regions)
        data += r.length;
    Bytes b(data + 40 * regions.size() + 36);
    for (size_t i = 0; i < regions.size(); ++i) {
        const size_t at = data + 40 * i;
        le(b, at + 16, regions[i].address);
        le(b, at + 20, regions[i].length);
        b[at + 24] = regions[i].features;
    }
    const size_t t = b.size() - 36;
    b[t + 2] = static_cast<uint8_t>(regions.size());
    std::memcpy(&b[t + 7], "0123456789", 10);
    std::memcpy(&b[t + 17], "20260101000000a", 15);
    return b;
}

static chip::FirmwareError patchError(const Bytes &b)
{
    chip::FirmwarePlan plan;
    return exact(b, b.size(), [&](const void *p, size_t n) { return chip::parsePatch(p, n, &plan); });
}

static chip::FirmwareError ramError(const Bytes &b)
{
    chip::FirmwarePlan plan;
    return exact(b, b.size(), [&](const void *p, size_t n) { return chip::parseRam(p, n, &plan); });
}

static void testPatch()
{
    using chip::FirmwareError;
    const Bytes good = patch(2, 0xffffffff);
    chip::FirmwarePlan plan;
    CHECK(chip::parsePatch(good.data(), good.size(), &plan) == FirmwareError::None);
    CHECK(plan.count == 2 && plan.chunks[1].address == 0x900001 && plan.chunks[1].size == 100);
    CHECK(plan.chunks[1].data == good.data() + 96 + 128 + 100 && plan.chunks[0].mode == 0x80000000);
    CHECK(!std::strcmp(plan.buildDate, "20260101000000ab"));
    const struct {
        uint32_t security, mode;
    } modes[] = {{0x00000000, 0x80000000}, {0x01000000, 0x80000009}, {0x01000001, 0x8000000b},
                 {0x010000ff, 0x8000000f}, {0x02001234, 0x80000049}};
    for (const auto &m : modes) {
        const Bytes b = patch(1, m.security);
        CHECK(chip::parsePatch(b.data(), b.size(), &plan) == FirmwareError::None && plan.chunks[0].mode == m.mode);
    }
    CHECK(patchError(patch(1, 0x03000000)) == FirmwareError::BadEncryption);
    for (uint32_t count : {0u, 33u, 0xffffffffu, 0x04000000u}) {
        Bytes b = good;
        be(b, 44, count);
        CHECK(patchError(b) == FirmwareError::BadCount);
    }
    Bytes b = good;
    be(b, 96, 3);
    CHECK(patchError(b) == FirmwareError::BadSection);
    for (uint32_t offset : {static_cast<uint32_t>(good.size()) - 99, 0xffffffffu, 0xffffffc0u}) {
        b = good;
        be(b, 96 + 4, offset);
        CHECK(patchError(b) == FirmwareError::OutOfRange);
    }
    b = good;
    be(b, 96 + 16, 0);
    CHECK(patchError(b) == FirmwareError::OutOfRange);
    for (size_t size = 0; size < good.size(); ++size)
        CHECK(exact(good, size, [&](const void *p, size_t n) { return chip::parsePatch(p, n, &plan); }) !=
              FirmwareError::None);
    CHECK(chip::parsePatch(nullptr, 500, &plan) == FirmwareError::Truncated);
}

static void testRam()
{
    using chip::FirmwareError;
    chip::FirmwarePlan plan;
    const Bytes good = ram({{0x1000, 64, 0x01}, {0x2000, 32, 0x40}, {0x3000, 16, 0x20 | 0x10 | 0x06}});
    CHECK(chip::parseRam(good.data(), good.size(), &plan) == FirmwareError::None && plan.count == 3);
    CHECK(plan.chunks[0].mode == 0x80000009 && plan.chunks[0].download);
    CHECK(!plan.chunks[1].download);
    CHECK(plan.chunks[2].data == good.data() + 96 && plan.chunks[2].mode == 0x80000046); // skipped bytes count
    CHECK(plan.startAddress == 0x3000 && plan.startOption == 1);
    CHECK(!std::strcmp(plan.version, "0123456789") && !std::strcmp(plan.buildDate, "20260101000000a"));
    const Bytes skipped = ram({{0x9000, 8, 0x60}}); // an override address of a region that isn't downloaded
    CHECK(chip::parseRam(skipped.data(), skipped.size(), &plan) == FirmwareError::None);
    CHECK(plan.startAddress == 0 && plan.startOption == 0);
    CHECK(ramError(ram({})) == FirmwareError::BadCount);
    CHECK(ramError(ram({{0, 0, 0}})) == FirmwareError::BadSection);
    Bytes b = good;
    le(b, 112 + 20, 113); // longer than the data
    CHECK(ramError(b) == FirmwareError::OutOfRange);
    le(b, 112 + 20, 0xffffffff);
    CHECK(ramError(b) == FirmwareError::OutOfRange);
    for (size_t size = 0; size < good.size(); ++size) // the trailer moves: rarely valid, never out of bounds
        exact(good, size, [&](const void *p, size_t n) { return chip::parseRam(p, n, &plan); });
    b = good;
    b[b.size() - 36 + 2] = 200;
    CHECK(ramError(b) == FirmwareError::BadCount);
    b[b.size() - 36 + 2] = 32;
    CHECK(ramError(b) == FirmwareError::Truncated);
    std::mt19937 random(1);
    for (int round = 0; round < 20000; ++round) { // any corruption: no crash, no chunk outside the image
        b = round & 1 ? good : patch(2, 0);
        for (int k = 0; k < 4; ++k)
            b[random() % b.size()] = static_cast<uint8_t>(random());
        const auto error = round & 1 ? chip::parseRam(b.data(), b.size(), &plan)
                                     : chip::parsePatch(b.data(), b.size(), &plan);
        for (size_t i = 0; error == FirmwareError::None && i < plan.count; ++i) {
            const size_t at = static_cast<size_t>(plan.chunks[i].data - b.data());
            CHECK(at <= b.size() && plan.chunks[i].size <= b.size() - at);
        }
    }
}

static Bytes rxFrame(uint32_t w1, uint32_t w2, uint32_t w3, const std::vector<uint32_t> &groups, size_t payload)
{
    std::vector<uint32_t> words = {0, w1, w2, w3, 0, 0};
    words.insert(words.end(), groups.begin(), groups.end());
    Bytes b(words.size() * 4 + payload);
    for (size_t i = 0; i < words.size(); ++i)
        le(b, 4 * i, words[i]);
    return b;
}

static wlan::RxRefusal rx(const Bytes &b, wlan::RxInfo *info, uint8_t chains = 3)
{
    return exact(b, b.size(), [&](const void *p, size_t n) { return wlan::parseRxDescriptor(p, n, chains, info); });
}

static void testRx()
{
    using wlan::RxRefusal;
    wlan::RxInfo info;
    CHECK(rx(rxFrame(5, 0, 36u << 8 | 1u << 16, {}, 24), &info) == RxRefusal::None);
    CHECK(info.headerOffset == 24 && info.channel == 36 && info.toUs && info.wlanIndex == 5 && !info.hasRxVector);
    CHECK(rx(rxFrame(1u << 16, 0, 2u << 16, {}, 24), &info) == RxRefusal::None && info.decrypted && !info.toUs);
    for (uint32_t mismatch : {1u << 23, 1u << 24})
        CHECK(rx(rxFrame(1u << 16 | mismatch, 0, 0, {}, 24), &info) == RxRefusal::None && !info.decrypted);

    Bytes sub = rxFrame(5, 0, 1u << 16, {}, 24);
    CHECK(rx(sub, &info) == RxRefusal::None && info.amsduPosition == 0 && info.bodyPadding == 0);
    for (uint8_t position = 1; position < 4; ++position) {
        sub[16] = position;
        CHECK(rx(sub, &info) == RxRefusal::None && info.amsduPosition == position && info.bodyPadding == 2);
    }

    const uint32_t rcpi = 160 | 140 << 8 | 220u << 16; // -30, -40, 0, -110 dBm
    std::vector<uint32_t> groups(10, 0);
    groups.push_back(0xab);
    groups.push_back(rcpi);
    const uint32_t all = 1u << 14 | 1u << 11 | 1u << 12 | 1u << 13;
    CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info) == RxRefusal::None);
    CHECK(info.headerOffset == 18 * 4 + 2 && info.rateWord == 0xab && info.rssi == -30 && info.hasRxVector);
    CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info, 2) == RxRefusal::None && info.rssi == -40);
    CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info, 0) == RxRefusal::None && info.rssi == -128);
    for (uint32_t value = 0; value < 256; ++value) { // all of them, as mt76's unsigned arithmetic gives them
        groups[11] = value | value << 8 | value << 16 | value << 24;
        const auto level = static_cast<int8_t>((static_cast<uint64_t>(value) - 220) / 2);
        CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info) == RxRefusal::None);
        CHECK(info.rssi == (level < 0 ? level : -128));
    }
    groups[11] = rcpi;
    std::vector<uint32_t> five = {0x77, 0xffffffff, 0, 0, 0, 0, 0, 0, rcpi, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(rx(rxFrame(1u << 13 | 1u << 15, 0, 0, five, 16), &info) == RxRefusal::None);
    CHECK(info.headerOffset == 26 * 4 && info.rssi == -30 && info.rateWord == 0x77);

    const struct {
        uint32_t w1, w2;
        RxRefusal refusal;
    } bad[] = {{1u << 28, 0, RxRefusal::WrongBand},      {0, 1u << 23, RxRefusal::AmsduError},
               {0, 1u << 13, RxRefusal::HeaderTranslation}, {1u << 25, 0, RxRefusal::IntegrityError},
               {1u << 27, 0, RxRefusal::ChecksumError},  {1u << 26, 0, RxRefusal::TkipMic},
               {0, 1u << 24, RxRefusal::TooLong}};
    wlan::RxCounters counters = {};
    for (const auto &c : bad) {
        for (uint32_t ours : {1u << 16, 2u << 16}) {
            CHECK(rx(rxFrame(c.w1, c.w2, ours, {}, 24), &info) == c.refusal);
            CHECK(info.toUs == (ours == 1u << 16)); // known for a refused frame too
            counters.note(c.refusal, info);
        }
        const auto i = static_cast<size_t>(c.refusal);
        CHECK(counters.refused[i] == 2 && counters.refusedToUs[i] == 1);
    }
    CHECK(counters.accepted == 0 && counters.refillFailed == 0);
    counters.note(RxRefusal::None, info);
    counters.note(static_cast<RxRefusal>(99), info);
    CHECK(counters.accepted == 1);
    CHECK(!std::strcmp(wlan::refusalName(RxRefusal::TooLong), "too long"));
    CHECK(!std::strcmp(wlan::refusalName(RxRefusal::Count), "unknown"));

    const Bytes whole = rxFrame(all, 1u << 14, 0, groups, 18);
    for (size_t size = 0; size < whole.size(); ++size) // 16 header bytes after a 74-byte offset
        CHECK((exact(whole, size, [&](const void *p, size_t n) { return wlan::parseRxDescriptor(p, n, 3, &info); }) ==
               RxRefusal::None) == (size >= 74 + 16));
    std::mt19937 random(2);
    for (int round = 0; round < 50000; ++round) {
        Bytes b(random() % 140);
        for (uint8_t &v : b)
            v = static_cast<uint8_t>(random());
        if (rx(b, &info) == RxRefusal::None)
            CHECK(info.headerOffset + 16 <= b.size());
    }
}

static uint32_t word(const Bytes &b, size_t at)
{
    return b[at] | static_cast<uint32_t>(b[at + 1]) << 8 | static_cast<uint32_t>(b[at + 2]) << 16 |
           static_cast<uint32_t>(b[at + 3]) << 24;
}

static Bytes encode(chip::McuCommand command, uint8_t sequence, const Bytes &payload)
{
    Bytes out(4096, 0xcc);
    out.resize(chip::encodeCommand(command, sequence, payload.data(), payload.size(), out.data(), out.size()));
    return out;
}

static Bytes event(uint8_t id, uint8_t sequence, uint8_t option, uint8_t extId, const Bytes &payload)
{
    Bytes b(36);
    b[28] = id;
    b[29] = sequence;
    b[30] = option;
    b[32] = extId;
    b.insert(b.end(), payload.begin(), payload.end());
    return b;
}

static void testMcu()
{
    using namespace chip;
    const Bytes payload = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    Bytes m = encode(mcu::kTargetAddressLength, 5, payload);
    CHECK(m.size() == 76 && word(m, 0) == (76u | 1u << 24 | 1u << 30) && word(m, 4) == 0x80010000);
    CHECK(word(m, 32) == (0x8000u << 16 | 44) && word(m, 36) == (5u << 24 | 3u << 16 | 0xa001) && word(m, 40) == 0);
    for (size_t at = 8; at < 64; at += 4)
        CHECK(at == 32 || at == 36 || word(m, at) == 0);
    CHECK(!std::memcmp(&m[64], payload.data(), payload.size()));
    m = encode({McuKind::Ext, 0x2c}, 1, payload);
    CHECK(word(m, 36) == (1u << 24 | 1u << 16 | 0xa0ed) && word(m, 40) == (1u << 24 | 0x2cu << 8));
    m = encode({McuKind::ExtQuery, 0x01}, 1, payload);
    CHECK(word(m, 36) == (1u << 24 | 0xa0ed));
    m = encode({McuKind::Ce, 0x0a}, 2, {});
    CHECK(m.size() == 64 && word(m, 36) == (2u << 24 | 1u << 16 | 0xa00a) && word(m, 40) == 0);
    m = encode(mcu::kRegisterRead, 2, payload);
    CHECK(word(m, 36) == (2u << 24 | 0xa0c0));
    m = encode(mcu::kBssInfo, 15, payload);
    CHECK(m.size() == 60 && word(m, 32) == (2u << 16 | 28) && word(m, 36) == (15u << 24 | 0xa000));
    CHECK(word(m, 40) == 0x07000000 && word(m, 44) == 0 && m[48] == 1);
    CHECK(encode(mcu::kFirmwareScatter, 1, payload) == payload);
    CHECK(encode(mcu::kFirmwareScatter, 1, {}).empty() && encode(mcu::kBssInfo, 0, payload).empty());
    CHECK(encode(mcu::kBssInfo, 16, payload).empty() && encode(mcu::kBssInfo, 1, Bytes(2049)).empty());
    CHECK(encode(mcu::kBssInfo, 1, Bytes(2048)).size() == 2096);
    CHECK(encode(mcu::kFirmwareScatter, 1, Bytes(4096)).size() == 4096);
    CHECK(!encodeCommand(mcu::kFirmwareScatter, 1, Bytes(4097).data(), 4097, Bytes(5000).data(), 5000));
    uint8_t small[59];
    CHECK(!encodeCommand(mcu::kBssInfo, 1, payload.data(), payload.size(), small, sizeof(small)));
    CHECK(!encodeCommand(mcu::kBssInfo, 1, nullptr, 4, small, sizeof(small)));
    CHECK(downloadCommand(0x900000).id == 5 && downloadCommand(0x200000).id == 5 && downloadCommand(0x91b000).id == 1);
    CHECK(nextSequence(0) == 1 && nextSequence(14) == 15 && nextSequence(15) == 1);

    uint32_t status = 9;
    CHECK(parseEvent(nullptr, 100).kind == McuEventKind::Malformed);
    const Bytes sem = event(0x04, 3, 0, 2, {});
    for (size_t n = 0; n <= sem.size(); ++n)
        CHECK((exact(sem, n, parseEvent).kind == McuEventKind::Malformed) == (n < 36));
    CHECK(matchResponse(parseEvent(sem.data(), sem.size()), mcu::kPatchSemaphore, 3, &status) == McuMatch::Answered);
    CHECK(status == 2);
    CHECK(matchResponse(parseEvent(sem.data(), sem.size()), mcu::kPatchSemaphore, 4, &status) == McuMatch::Mismatch);
    const Bytes uni = event(0x01, 7, 3, 0, {2, 0, 0, 0, 0x78, 0x56, 0x34, 0x12});
    const McuEvent parsed = parseEvent(uni.data(), uni.size());
    CHECK(matchResponse(parsed, mcu::kBssInfo, 7, &status) == McuMatch::Answered && status == 0x12345678);
    CHECK(matchResponse(parsed, mcu::kStationRecord, 7, &status) == McuMatch::Mismatch && status == 0);
    CHECK(matchResponse(parsed, {McuKind::Ce, 2}, 7, &status) == McuMatch::Answered && parsed.payloadSize == 8);
    CHECK(matchResponse(parseEvent(uni.data(), 43), mcu::kBssInfo, 7, &status) == McuMatch::Short);
    const auto kind = [](const Bytes &b) { return parseEvent(b.data(), b.size()).kind; };
    CHECK(kind(event(0x01, 0, 0, 0, {})) == McuEventKind::Unsolicited);
    CHECK(kind(event(0x06, 0, 0, 0, {})) == McuEventKind::Response);
    CHECK(kind(event(0x06, 1, 4, 0, {})) == McuEventKind::Unsolicited);
    for (uint8_t id : std::initializer_list<uint8_t>{0x07, 0x0d, 0x0f, 0x13, 0x23, 0x27, 0x96, 0xf0})
        CHECK(kind(event(id, 5, 0, 0, {})) == McuEventKind::Unsolicited);
    CHECK(kind(event(0xed, 5, 0, 0x87, {})) == McuEventKind::Unsolicited); // rate report
    CHECK(kind(event(0xed, 5, 0, 0x88, {})) == McuEventKind::Response);
    CHECK(kind(event(0x06, 5, 0, 0x87, {})) == McuEventKind::Response); // 0x06 comes first
    const Bytes beacon = event(0x13, 5, 0, 0, Bytes(8));
    CHECK(matchResponse(parseEvent(beacon.data(), beacon.size()), mcu::kBssInfo, 5, &status) == McuMatch::Mismatch);
}

struct Pool final : chip::RxBufferSource {
    std::set<void *> live;
    bool fail = false;
    size_t limit = 100;
    uint64_t base = 0xffff0000;

    bool allocate(chip::RxBuffer *buffer) override
    {
        if (fail || live.size() >= limit)
            return false;
        void *cookie = std::malloc(1);
        live.insert(cookie);
        *buffer = {cookie, base + 0x1000 * live.size()};
        return true;
    }
    void release(const chip::RxBuffer &buffer) override
    {
        CHECK(live.erase(buffer.cookie) == 1); // no double release
        std::free(buffer.cookie);
    }
};

static void testRing()
{
    using namespace chip;
    constexpr uint32_t kCount = 8, kSize = 2048, kDone = 1u << 31, kLast = 1u << 30;
    constexpr uint64_t kBase = (1ull << 32) - sizeof(DmaDescriptor) * kCount; // ends at 4 GB
    Pool pool;
    DmaDescriptor descriptors[kCount];
    RxBuffer buffers[kCount];
    RxRing ring;
    RxSegment segment;
    CHECK(ring.take(&segment) == RxResult::Broken && !ring.fill());
    CHECK(!ring.setUp(descriptors, kBase, buffers, 1, kSize, &pool) && !ring.setUp(descriptors, kBase, buffers, 8, 0x4000, &pool));
    for (uint64_t base : {kBase + 1, uint64_t(1) << 32, ~uint64_t(0), ~uint64_t(0) - 1000, uint64_t(0)}) { // the chip can't reach them
        std::memset(descriptors, 0x5a, sizeof(descriptors));
        CHECK(!ring.setUp(descriptors, base, buffers, kCount, kSize, &pool) && ring.take(&segment) == RxResult::Broken);
        CHECK(ring.baseAddress() == 0 && descriptors[0].control == 0x5a5a5a5a); // untouched
    }
    CHECK(ring.setUp(descriptors, kBase, buffers, kCount, kSize, &pool) && ring.baseAddress() == kBase);
    CHECK(!ring.setUp(descriptors, kBase, buffers, kCount, kSize, &pool)); // only once
    CHECK(ring.take(&segment) == RxResult::Empty);
    pool.fail = true;
    CHECK(!ring.fill() && ring.posted() == 0 && ring.counters().refillFailed == 1);
    pool.fail = false;
    const uint64_t goodBase = pool.base;
    for (uint64_t base : {uint64_t(1) << 32, uint64_t(1) << 36, (uint64_t(1) << 32) - kSize - 0x1000 + 1, ~uint64_t(0) - 0xfff}) {
        pool.base = base; // the first fill refuses them too
        CHECK(!ring.fill() && ring.posted() == 0 && pool.live.empty());
    }
    pool.base = goodBase;
    CHECK(ring.counters().refillFailed == 5);
    CHECK(ring.fill() && ring.posted() == kCount - 1 && ring.cpuIndex() == kCount - 1 && ring.fill());
    CHECK(descriptors[0].control == kSize << 16 && descriptors[0].buffer1 == 0);
    CHECK(descriptors[0].buffer0 == static_cast<uint32_t>(buffers[0].address));
    CHECK(descriptors[kCount - 1].control == kDone); // the gap
    CHECK(ring.take(&segment) == RxResult::Empty);

    // A model of the hardware: completes the next slot the CPU index allows it.
    uint32_t device = 0;
    const auto complete = [&](uint32_t length, uint32_t flags) {
        CHECK(device != ring.cpuIndex());
        CHECK(!(descriptors[device].control & kDone));
        descriptors[device].control = kDone | length << 16 | flags;
        device = (device + 1) % kCount;
    };
    uint64_t frames = 0, failed = 5, dropped = 0, bad = 0;
    std::mt19937 random(3);
    for (int round = 0; round < 20000; ++round) {
        pool.fail = random() % 3 == 0 || (round > 5000 && round < 9000); // also one long outage
        const uint32_t pending = random() % kCount;
        for (uint32_t i = 0; i < pending; ++i) {
            const uint32_t pick = random() % 8;
            complete(pick == 0 ? 0 : pick == 1 ? kSize + 1 : 1 + random() % kSize,
                     (random() & 1 ? kLast : 0) | (pick == 2 ? 1u << 14 : pick == 3 ? 1u << 12 : 0));
        }
        for (uint32_t i = 0; i < pending; ++i) {
            const uint32_t slot = (ring.cpuIndex() + 1) % kCount;
            const uint32_t control = descriptors[slot].control;
            const RxBuffer before = buffers[slot];
            const RxResult result = ring.take(&segment);
            CHECK(segment.last == !!(control & kLast));
            if (control & (1u << 14 | 1u << 12)) {
                CHECK(result == RxResult::Dropped);
                ++dropped;
            } else if ((control >> 16 & 0x3fff) == 0 || (control >> 16 & 0x3fff) > kSize) {
                CHECK(result == RxResult::BadLength);
                ++bad;
            } else if (pool.fail) {
                CHECK(result == RxResult::RefillFailed);
                ++failed;
            } else {
                CHECK(result == RxResult::Frame && segment.length == (control >> 16 & 0x3fff));
                CHECK(segment.buffer.cookie == before.cookie);
                pool.release(segment.buffer);
                ++frames;
            }
            CHECK((result == RxResult::Frame) == (segment.buffer.cookie != nullptr));
            CHECK(ring.posted() == kCount - 1); // full whatever happened: the ring can't drain
        }
        CHECK(ring.take(&segment) == RxResult::Empty);
        CHECK(pool.live.size() == kCount - 1);
    }
    CHECK(frames && dropped && bad && ring.counters().segments == frames && ring.counters().refillFailed == failed);
    CHECK(ring.counters().dropped == dropped && ring.counters().badLength == bad);
    pool.fail = false;
    pool.base = (1ull << 32) - 0x1000 * kCount - kSize + 1; // ends above 4 GB: refused, released, not posted
    complete(100, kLast);
    CHECK(ring.take(&segment) == RxResult::RefillFailed && pool.live.size() == kCount - 1);
    pool.base -= 1; // ends at 4 GB
    complete(100, kLast);
    CHECK(ring.take(&segment) == RxResult::Frame);
    pool.release(segment.buffer);

    complete(100, 0); // three segments, the middle one is lost
    complete(100, 0);
    complete(100, kLast);
    CHECK(ring.take(&segment) == RxResult::Frame && !segment.last);
    pool.release(segment.buffer);
    pool.fail = true;
    CHECK(ring.take(&segment) == RxResult::RefillFailed && !segment.last);
    pool.fail = false;
    CHECK(ring.take(&segment) == RxResult::Frame && segment.last);
    pool.release(segment.buffer);
    ring.tearDown();
    CHECK(pool.live.empty() && ring.posted() == 0 && ring.take(&segment) == RxResult::Broken);
    ring.tearDown();

    pool.base = 0x1000;
    pool.limit = 3; // set up again; allocation fails half way
    CHECK(ring.setUp(descriptors, kBase, buffers, kCount, kSize, &pool) && !ring.fill() && ring.posted() == 3);
    device = 0;
    complete(100, kLast);
    CHECK(ring.take(&segment) == RxResult::RefillFailed && ring.posted() == 3);
    pool.limit = 100;
    for (int i = 0; i < 10; ++i) { // wraps while only partly filled
        complete(100, kLast);
        CHECK(ring.take(&segment) == RxResult::Frame && ring.posted() == 3);
        pool.release(segment.buffer);
        CHECK(ring.take(&segment) == RxResult::Empty);
    }
    CHECK(ring.fill() && ring.posted() == kCount - 1);
    for (uint32_t i = 0; i < kCount; ++i)
        descriptors[i].control = kDone | 100u << 16 | kLast;
    uint32_t taken = 0;
    while (taken < 100 && ring.take(&segment) == RxResult::Frame) { // every slot says done: ends anyway
        pool.release(segment.buffer);
        ++taken;
    }
    CHECK(taken == kCount - 1);
    ring.tearDown();
    CHECK(pool.live.empty());
}

// Optional: real firmware files named on the command line (never in the repository).
static void testFile(const char *path, bool isPatch)
{
    Bytes b;
    if (FILE *file = std::fopen(path, "rb")) {
        uint8_t buffer[4096];
        while (size_t n = std::fread(buffer, 1, sizeof(buffer), file))
            b.insert(b.end(), buffer, buffer + n);
        std::fclose(file);
    }
    chip::FirmwarePlan plan;
    const auto error = isPatch ? chip::parsePatch(b.data(), b.size(), &plan) : chip::parseRam(b.data(), b.size(), &plan);
    CHECK(error == chip::FirmwareError::None);
    std::printf("%s: %zu bytes, %zu chunks, version %s, built %s\n", isPatch ? "patch" : "ram", b.size(), plan.count,
                plan.version, plan.buildDate);
    for (size_t i = 0; error == chip::FirmwareError::None && i < plan.count; ++i)
        std::printf("  %#x +%u mode %#x%s\n", plan.chunks[i].address, plan.chunks[i].size, plan.chunks[i].mode,
                    plan.chunks[i].download ? "" : " (kept)");
}

int main(int argc, char **argv)
{
    testPatch();
    testRam();
    testRx();
    testMcu();
    testRing();
    if (argc == 3) {
        testFile(argv[1], true);
        testFile(argv[2], false);
    }
    std::printf("chip: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
