// SPDX-License-Identifier: GPL-3.0-only
#include "AbiGuard.hpp"

namespace rzw {
namespace abi {

namespace {

constexpr uint32_t kMagic64 = 0xfeedfacf;
constexpr uint32_t kLoadUuid = 0x1b;
constexpr size_t kHeaderSize = 32;
constexpr size_t kUuidCommandSize = 24;

bool equal(const char *a, const char *b)
{
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

bool equal(const Uuid &a, const Uuid &b)
{
    uint8_t difference = 0;
    for (size_t i = 0; i < sizeof(a.bytes); ++i)
        difference = static_cast<uint8_t>(difference | (a.bytes[i] ^ b.bytes[i]));
    return difference == 0;
}

uint32_t load32(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

Result checkOne(const Facts &facts, const Allowed &allowed)
{
    for (size_t i = 0; i < allowed.familyCount; ++i) {
        const Family &family = allowed.families[i];
        Uuid uuid = {};
        if (!facts.familyUuid(facts.context, family.bundle, &uuid))
            return {Verdict::MissingFacts, family.bundle};
        if (!equal(uuid, family.uuid))
            return {Verdict::WrongFamily, family.bundle};
    }
    for (size_t i = 0; i < allowed.classCount; ++i) {
        const ClassSize &entry = allowed.classes[i];
        uint32_t size = 0;
        if (!facts.classSize(facts.context, entry.name, &size))
            return {Verdict::MissingFacts, entry.name};
        if (size != entry.size)
            return {Verdict::WrongClassSize, entry.name};
    }
    return {Verdict::Accepted, nullptr};
}

} // namespace

Result check(const Facts &facts, const Allowed *allowed, size_t count)
{
    if (!facts.kernelUuid || !*facts.kernelUuid)
        return {Verdict::MissingFacts, "kern.uuid"};
    if (!facts.familyUuid || !facts.classSize)
        return {Verdict::MissingFacts, "no callback"};
    for (size_t i = 0; i < count; ++i) {
        // An entry without families or classes would accept a kernel unchecked.
        if (equal(facts.kernelUuid, allowed[i].kernelUuid) && allowed[i].familyCount && allowed[i].classCount)
            return checkOne(facts, allowed[i]);
    }
    return {Verdict::WrongKernel, facts.kernelUuid};
}

bool machoUuid(const void *image, size_t size, Uuid *uuid)
{
    const uint8_t *base = static_cast<const uint8_t *>(image);
    if (!base || !uuid || size < kHeaderSize || load32(base) != kMagic64)
        return false;
    const uint32_t commands = load32(base + 16);
    const size_t commandBytes = load32(base + 20);
    if (commandBytes > size - kHeaderSize)
        return false;
    size_t offset = 0;
    for (uint32_t i = 0; i < commands; ++i) {
        if (commandBytes - offset < 8)
            return false;
        const uint8_t *command = base + kHeaderSize + offset;
        const size_t length = load32(command + 4);
        if (length < 8 || length > commandBytes - offset)
            return false;
        if (load32(command) == kLoadUuid) {
            if (length != kUuidCommandSize)
                return false;
            for (size_t k = 0; k < sizeof(uuid->bytes); ++k)
                uuid->bytes[k] = command[8 + k];
            return true;
        }
        offset += length;
    }
    return false;
}

const char *verdictName(Verdict verdict)
{
    switch (verdict) {
    case Verdict::Accepted:
        return "accepted";
    case Verdict::MissingFacts:
        return "missing facts";
    case Verdict::WrongKernel:
        return "unsupported kernel";
    case Verdict::WrongFamily:
        return "unexpected family UUID";
    case Verdict::WrongClassSize:
        return "unexpected class size";
    }
    return "unknown";
}

} // namespace abi
} // namespace rzw
