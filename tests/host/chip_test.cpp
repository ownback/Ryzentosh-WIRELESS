// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/chip/firmware/FirmwareImage.hpp"
#include "../../src/wlan/mac/RxDescriptor.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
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

    const uint32_t rcpi = 160 | 140 << 8 | 219u << 16; // -30, -40, 0, -110 dBm
    std::vector<uint32_t> groups(10, 0);
    groups.push_back(0xab);
    groups.push_back(rcpi);
    const uint32_t all = 1u << 14 | 1u << 11 | 1u << 12 | 1u << 13;
    CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info) == RxRefusal::None);
    CHECK(info.headerOffset == 18 * 4 + 2 && info.rateWord == 0xab && info.rssi == -30 && info.hasRxVector);
    CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info, 2) == RxRefusal::None && info.rssi == -40);
    CHECK(rx(rxFrame(all, 1u << 14, 0, groups, 18), &info, 0) == RxRefusal::None && info.rssi == -128);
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
    if (argc == 3) {
        testFile(argv[1], true);
        testFile(argv[2], false);
    }
    std::printf("chip: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
