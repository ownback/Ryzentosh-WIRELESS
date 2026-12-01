// SPDX-License-Identifier: GPL-3.0-only
// Decides whether this kernel's IO80211/IOSkywalk ABI is the one we were built for.
// No kernel dependencies: the host tests build this file too.
#ifndef RZW_ABI_GUARD_HPP
#define RZW_ABI_GUARD_HPP

#include <stddef.h>
#include <stdint.h>

namespace rzw {
namespace abi {

enum class Verdict : uint32_t {
    Accepted = 0,
    MissingFacts,
    WrongKernel,
    WrongFamily,
    WrongClassSize,
};

struct Uuid {
    uint8_t bytes[16];
};

struct ClassSize {
    const char *name;
    uint32_t size;
};

struct Family {
    const char *bundle;
    Uuid uuid;
};

// One supported build: everything must match.
struct Allowed {
    const char *build; // a label; kern.osversion is empty until launchd sets it
    const char *kernelUuid;
    const Family *families;
    size_t familyCount;
    const ClassSize *classes;
    size_t classCount;
};

// What the running kernel says. A null callback result means "unknown" and declines.
struct Facts {
    const char *kernelUuid;
    bool (*familyUuid)(void *context, const char *bundle, Uuid *uuid);
    bool (*classSize)(void *context, const char *name, uint32_t *size);
    void *context;
};

struct Result {
    Verdict verdict;
    const char *subject; // what failed: a fact, a bundle, a class or the observed kernel UUID (the caller's string); null if accepted
};

Result check(const Facts &facts, const Allowed *allowed, size_t count);

// LC_UUID of a 64-bit Mach-O header whose header and load commands lie in [image, image + size).
bool machoUuid(const void *image, size_t size, Uuid *uuid);

const char *verdictName(Verdict verdict);

} // namespace abi
} // namespace rzw

#endif
