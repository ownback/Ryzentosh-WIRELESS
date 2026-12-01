// SPDX-License-Identifier: GPL-3.0-only
#ifndef RZW_KERNEL_FACTS_HPP
#define RZW_KERNEL_FACTS_HPP

#include "../guard/AbiGuard.hpp"

namespace rzw {
namespace abi {

// Runs the guard against the running kernel. Unknown facts decline.
// The result may point into kernelUuid.
Result checkKernel(char (&kernelUuid)[40]);

} // namespace abi
} // namespace rzw

#endif
