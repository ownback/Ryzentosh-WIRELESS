// SPDX-License-Identifier: GPL-3.0-only
#include "RyzentoshWLANController.hpp"

#include "KernelFacts.hpp"

#include <os/log.h>

#define super IO80211Controller
OSDefineMetaClassAndStructors(RyzentoshWLANController, IO80211Controller)

IOService *RyzentoshWLANController::probe(IOService *provider, SInt32 *score)
{
    char kernelUuid[40];
    const rzw::abi::Result result = rzw::abi::checkKernel(kernelUuid);
    if (result.verdict != rzw::abi::Verdict::Accepted) {
        os_log_t log = os_log_create("com.ryzentosh.wireless", "io80211");
        os_log_error(log, "Wi-Fi declined: %{public}s (%{public}s)",
                     rzw::abi::verdictName(result.verdict), result.subject ? result.subject : "-");
        os_release(log);
        return nullptr;
    }
    return super::probe(provider, score);
}

bool RyzentoshWLANController::start(IOService *)
{
    return false; // bring-up starts with W3
}

IOReturn RyzentoshWLANController::getHardwareAddress(IOEthernetAddress *)
{
    return kIOReturnNotReady;
}

IOReturn RyzentoshWLANController::isCommandProhibited(int)
{
    return kIOReturnNotReady; // any non-zero status rejects the command
}

IOReturn RyzentoshWLANController::handleCardSpecific(IO80211SkywalkInterface *, unsigned long, void *, bool)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::getDRIVER_VERSION(IO80211SkywalkInterface *, apple80211_version_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::getHARDWARE_VERSION(IO80211SkywalkInterface *, apple80211_version_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::getCARD_CAPABILITIES(IO80211SkywalkInterface *, apple80211_capability_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::getPOWER(IO80211SkywalkInterface *, apple80211_power_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::setPOWER(IO80211SkywalkInterface *, apple80211_power_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::getCOUNTRY_CODE(IO80211SkywalkInterface *, apple80211_country_code_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::setCOUNTRY_CODE(IO80211SkywalkInterface *, apple80211_country_code_data *)
{
    return kIOReturnUnsupported;
}

IOReturn RyzentoshWLANController::setGET_DEBUG_INFO(IO80211SkywalkInterface *, apple80211_debug_command *)
{
    return kIOReturnUnsupported;
}

OSObject *RyzentoshWLANController::getLogger() const
{
    return nullptr;
}

OSObject *RyzentoshWLANController::getFaultReporterFromDriver()
{
    return nullptr;
}
