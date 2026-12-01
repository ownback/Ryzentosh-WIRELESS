// SPDX-License-Identifier: GPL-3.0-only
#ifndef RZW_WLAN_CONTROLLER_HPP
#define RZW_WLAN_CONTROLLER_HPP

#include "../abi/Family.hpp"

// Skeleton: proves the Family ABI headers compile. It matches no device and start() declines.
class RyzentoshWLANController : public IO80211Controller {
    OSDeclareDefaultStructors(RyzentoshWLANController)

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;

    IOReturn getHardwareAddress(IOEthernetAddress *address) override;

    IOReturn isCommandProhibited(int command) override;
    IOReturn handleCardSpecific(IO80211SkywalkInterface *interface, unsigned long command, void *data,
                                bool isSet) override;
    IOReturn getDRIVER_VERSION(IO80211SkywalkInterface *interface, apple80211_version_data *data) override;
    IOReturn getHARDWARE_VERSION(IO80211SkywalkInterface *interface, apple80211_version_data *data) override;
    IOReturn getCARD_CAPABILITIES(IO80211SkywalkInterface *interface, apple80211_capability_data *data) override;
    IOReturn getPOWER(IO80211SkywalkInterface *interface, apple80211_power_data *data) override;
    IOReturn setPOWER(IO80211SkywalkInterface *interface, apple80211_power_data *data) override;
    IOReturn getCOUNTRY_CODE(IO80211SkywalkInterface *interface, apple80211_country_code_data *data) override;
    IOReturn setCOUNTRY_CODE(IO80211SkywalkInterface *interface, apple80211_country_code_data *data) override;
    IOReturn setGET_DEBUG_INFO(IO80211SkywalkInterface *interface, apple80211_debug_command *data) override;
    OSObject *getLogger() const override;
    OSObject *getFaultReporterFromDriver() override;
};

#endif
