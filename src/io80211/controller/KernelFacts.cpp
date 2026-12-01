// SPDX-License-Identifier: GPL-3.0-only
#include "KernelFacts.hpp"

#include "../guard/Allowlist.hpp"

#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <string.h>
#include <sys/sysctl.h>

extern "C" kmod_info_t kmod_info;

namespace rzw {
namespace abi {

namespace {

// The kernel lists the kexts we link against in our kmod_info. No list: the family is unknown.
bool familyUuid(void *, const char *bundle, Uuid *uuid)
{
    constexpr int kMaxReferences = 64;
    const kmod_reference_t *reference = kmod_info.reference_list;
    for (int i = 0; reference && i < kMaxReferences; ++i, reference = reference->next) {
        const kmod_info_t *info = reference->info;
        if (info && info->address && strncmp(info->name, bundle, sizeof(info->name)) == 0)
            return machoUuid(reinterpret_cast<const void *>(info->address), info->size, uuid);
    }
    return false;
}

bool classSize(void *, const char *name, uint32_t *size)
{
    const OSSymbol *symbol = OSSymbol::withCString(name);
    if (!symbol)
        return false;
    const OSMetaClass *metaClass = OSMetaClass::getMetaClassWithName(symbol);
    if (metaClass)
        *size = metaClass->getClassSize();
    symbol->release();
    return metaClass != nullptr;
}

} // namespace

Result checkKernel(char (&kernelUuid)[40])
{
    bzero(kernelUuid, sizeof(kernelUuid));
    size_t length = sizeof(kernelUuid) - 1;
    if (sysctlbyname("kern.uuid", kernelUuid, &length, nullptr, 0) != 0)
        return {Verdict::MissingFacts, "kern.uuid"};
    const Facts facts = {kernelUuid, familyUuid, classSize, nullptr};
    return check(facts, kAllowed, sizeof(kAllowed) / sizeof(kAllowed[0]));
}

} // namespace abi
} // namespace rzw
