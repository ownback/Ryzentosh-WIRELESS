// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/io80211/guard/Allowlist.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace rzw::abi;

static int failures;
#define CHECK(x) \
    do { \
        if (!(x)) { \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); \
            ++failures; \
        } \
    } while (0)

struct Host {
    std::string badUuid, noUuid, badClass, noClass;
};

static bool hostUuid(void *context, const char *bundle, Uuid *uuid)
{
    auto *host = static_cast<Host *>(context);
    if (host->noUuid == bundle)
        return false;
    for (const Family &family : kFamilies) {
        if (!std::strcmp(family.bundle, bundle)) {
            *uuid = family.uuid;
            if (host->badUuid == bundle)
                uuid->bytes[15] ^= 1;
            return true;
        }
    }
    return false;
}

static bool hostSize(void *context, const char *name, uint32_t *size)
{
    auto *host = static_cast<Host *>(context);
    if (host->noClass == name)
        return false;
    for (const ClassSize &entry : kClasses) {
        if (!std::strcmp(entry.name, name)) {
            *size = entry.size + (host->badClass == name ? 8 : 0);
            return true;
        }
    }
    return false;
}

static Result run(Host &host, const char *kernelUuid)
{
    const Facts facts = {kernelUuid, hostUuid, hostSize, &host};
    return check(facts, kAllowed, sizeof(kAllowed) / sizeof(kAllowed[0]));
}

static const char *const kKernel = kAllowed[0].kernelUuid;

static void testCheck()
{
    Host good;
    CHECK(run(good, kKernel).verdict == Verdict::Accepted);
    const std::string kernel = kKernel;
    CHECK(kernel.size() == 36);
    for (const std::string &other : {kernel.substr(0, 35), kernel + "0", std::string("25G241")})
    {
        const Result result = run(good, other.c_str());
        CHECK(result.verdict == Verdict::WrongKernel && result.subject == other.c_str()); // the log names it
    }
    CHECK(run(good, "").verdict == Verdict::MissingFacts); // a fact not set yet isn't a match or a mismatch
    CHECK(!std::strcmp(run(good, "").subject, "kern.uuid"));
    CHECK(run(good, nullptr).verdict == Verdict::MissingFacts);
    for (const Family &family : kFamilies) {
        Host bad;
        bad.badUuid = family.bundle;
        CHECK(run(bad, kKernel).verdict == Verdict::WrongFamily);
        CHECK(!std::strcmp(run(bad, kKernel).subject, family.bundle));
        Host none;
        none.noUuid = family.bundle;
        CHECK(run(none, kKernel).verdict == Verdict::MissingFacts);
        CHECK(!std::strcmp(run(none, kKernel).subject, family.bundle));
    }
    for (const ClassSize &entry : kClasses) {
        Host bad;
        bad.badClass = entry.name;
        CHECK(run(bad, kKernel).verdict == Verdict::WrongClassSize);
        Host none;
        none.noClass = entry.name;
        CHECK(run(none, kKernel).verdict == Verdict::MissingFacts);
    }
    const Allowed empty = {"25G241", kKernel, nullptr, 0, nullptr, 0};
    const Facts facts = {kKernel, hostUuid, hostSize, &good};
    CHECK(check(facts, &empty, 1).verdict == Verdict::WrongKernel);
    const Facts noCallback = {kKernel, nullptr, hostSize, &good};
    CHECK(check(noCallback, kAllowed, 1).verdict == Verdict::MissingFacts);
    CHECK(!std::strcmp(check(noCallback, kAllowed, 1).subject, "no callback"));
    CHECK(!std::strcmp(run(good, nullptr).subject, "kern.uuid"));
}

static void put32(std::vector<uint8_t> &out, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

static std::vector<uint8_t> image(uint32_t commands, uint32_t bytes)
{
    std::vector<uint8_t> out;
    for (uint32_t word : {0xfeedfacfu, 0x01000007u, 3u, 11u, commands, bytes, 0u, 0u})
        put32(out, word);
    return out;
}

static void addUuid(std::vector<uint8_t> &out, uint32_t length = 24)
{
    put32(out, 0x1b);
    put32(out, length);
    for (int i = 0; i < 16; ++i)
        out.push_back(static_cast<uint8_t>(i + 1));
}

static void testMacho()
{
    Uuid uuid = {};
    auto good = image(2, 40);
    put32(good, 0x19);
    put32(good, 16);
    put32(good, 0);
    put32(good, 0);
    addUuid(good);
    CHECK(machoUuid(good.data(), good.size(), &uuid) && uuid.bytes[0] == 1 && uuid.bytes[15] == 16);
    for (size_t size = 0; size < good.size(); ++size) { // every truncation, in an exact-size block for ASan
        auto *copy = static_cast<uint8_t *>(std::malloc(size ? size : 1));
        std::memcpy(copy, good.data(), size);
        CHECK(!machoUuid(copy, size, &uuid));
        std::free(copy);
    }
    for (size_t i = 0; i < good.size(); ++i) { // any single corrupted byte must stay in bounds
        auto bad = good;
        bad[i] ^= 0xff;
        machoUuid(bad.data(), bad.size(), &uuid);
    }
    auto zero = image(1, 24); // a command of length 0 must not loop
    addUuid(zero, 0);
    CHECK(!machoUuid(zero.data(), zero.size(), &uuid));
    auto wrongLength = image(1, 24);
    addUuid(wrongLength, 23);
    CHECK(!machoUuid(wrongLength.data(), wrongLength.size(), &uuid));
    auto many = image(0xffffffff, 24);
    put32(many, 0x19);
    put32(many, 24);
    many.resize(many.size() + 16);
    CHECK(!machoUuid(many.data(), many.size(), &uuid));
    CHECK(!machoUuid(nullptr, 64, &uuid));
    CHECK(!machoUuid(good.data(), good.size(), nullptr));
}

int main()
{
    testCheck();
    testMacho();
    std::printf("abi guard: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
