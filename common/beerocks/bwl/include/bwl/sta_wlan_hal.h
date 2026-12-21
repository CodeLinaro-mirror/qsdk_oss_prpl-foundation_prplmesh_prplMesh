/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_STA_WLAN_HAL_H_
#define _BWL_STA_WLAN_HAL_H_

#include "base_wlan_hal.h"
#include "sta_dpp_enrollee.h"
#include "sta_wlan_hal_types.h"

namespace bwl {

/*!
 * Hardware abstraction layer for WLAN Station/Client.
 * Read more about virtual inheritance: https://en.wikipedia.org/wiki/Virtual_inheritance
 */
class sta_wlan_hal : public virtual base_wlan_hal {

    // Public definitions
public:
    // STA Evnets
    enum class Event {
        Invalid = 0,

        Connected,
        Disconnected,
        Terminating,
        Affiliated_Link_Connected,
        ScanResults,
        ChannelSwitch,

        STA_Unassoc_RSSI,

        Interface_Connected_OK,
        Interface_Reconnected_OK,
        Interface_Disconnected,
        Primary_VLAN_ID_Changed,

        /// Payload: sta_dpp::sEnrolleeEvent. Appended so existing values keep their numbers.
        Dpp_Enrollee_Event,

        /// Payload: sta_dpp::sCceScanDone. End of a scan started by request_dpp_cce_scan().
        Dpp_Cce_Scan_Done
    };

    using ChannelFreqPair = std::pair<uint8_t, beerocks::eFreqType>;

    // Public methods:
public:
    virtual ~sta_wlan_hal() = default;

    virtual bool start_wps_pbc() = 0;

    virtual bool initiate_scan() = 0;

    /*
     * @brief Trigger a scan for a specific BSS.
     * 
     * Do scan requests for the given BSS on the given channel. It is necessary to do this before 
     * connecting to the BSS, unless a full channel scan (triggered by initiate_scan()) has been 
     * done before.
     *
     * @param[in] bssid The BSSID to scan for.
     * @param[in] channel The channel to scan on.
     * If not provided, all channels are scanned.
     */
    virtual bool scan_bss(const sMacAddr &bssid, uint8_t channel,
                          beerocks::eFreqType freq_type) = 0;

    virtual int get_scan_results(const std::string &ssid, std::vector<sScanResult> &list,
                                 bool parse_vsie = false) = 0;

    virtual bool connect(const std::string &ssid, const std::string &pass, WiFiSec sec,
                         bool mem_only_psk, const std::string &bssid, ChannelFreqPair channel,
                         bool hidden_ssid) = 0;

    virtual bool disconnect() = 0;

    /**
     * @brief Clear station profiles stored persistently by the platform.
     *
     * Backends without persistent platform profiles have nothing to clear.
     *
     * @return true when all profiles were cleared, otherwise false.
     */
    virtual bool clear_persistent_profiles() { return true; }

    /**
     * @brief Check whether the EndPoint has an enabled persistent profile.
     *
     * @param[out] configured True when an enabled profile with an SSID exists.
     * @return True when the complete profile table was read; false means unsupported or
     *         unreadable, not empty. Backends without endpoint DPP return false.
     */
    virtual bool dpp_has_enabled_profile(bool &configured)
    {
        configured = false;
        return false;
    }

    /**
     * @brief Read the EndPoint state that bootstrap registration depends on.
     *
     * @param[out] state EndPoint Enable and DPP Enable and Role.
     * @return True when the state was read. Backends without endpoint DPP return false.
     */
    virtual bool dpp_read_preparation_state(sta_dpp::sPreparationState &state)
    {
        state = {};
        return false;
    }

    /**
     * @brief Read the EndPoint DPP.GeneratedURI rows.
     *
     * @param[out] entries The rows; ID 0 = not registered in the running supplicant.
     * @return True when the rows were read. Backends without endpoint DPP return false.
     */
    virtual bool dpp_read_generated_uri(std::vector<sta_dpp::sGeneratedUri> &entries)
    {
        entries.clear();
        return false;
    }

    /**
     * @brief Check that a registered bootstrap ID is still in the running supplicant.
     *
     * Read-only; never registers an entry.
     *
     * @param[in] id Bootstrap ID returned by dpp_bootstrap_gen().
     * @param[in] uri URI the ID was registered with.
     * @param[out] reason Why the ID is not VALID.
     * @return Validation result; unsupported or unreadable is UNAVAILABLE, not proof of loss.
     */
    virtual sta_dpp::eBootstrapValidation
    dpp_validate_bootstrap(uint32_t id, const std::string &uri, std::string &reason)
    {
        reason = "not supported";
        return sta_dpp::eBootstrapValidation::UNAVAILABLE;
    }

    /**
     * @brief Register the enrollee bootstrap key and read its bootstrap ID.
     *
     * @param[in] private_key_hex Enrollee private key. Never logged.
     * @param[in] chan_list URI channel list ("115/36,40,124/149"), empty for none.
     * @param[out] result ID and URI on success, reason on failure.
     * @return true on success. Backends without endpoint DPP return false.
     */
    virtual bool dpp_bootstrap_gen(const std::string &private_key_hex, const std::string &chan_list,
                                   sta_dpp::sBootstrapResult &result)
    {
        result       = sta_dpp::sBootstrapResult();
        result.error = "not supported";
        return false;
    }

    /**
     * @brief Start one DPP Presence Announcement pass for a registered bootstrap ID.
     *
     * The pass ends by itself; progress is reported with Event::Dpp_Enrollee_Event.
     *
     * @param[in] id Bootstrap ID returned by dpp_bootstrap_gen().
     * @return true if the pass was started. Backends without endpoint DPP return false.
     */
    virtual bool dpp_chirp(uint32_t id) { return false; }

    /**
     * @brief Stop an ongoing DPP Presence Announcement pass.
     *
     * Safe to call when nothing is chirping. Used when the Agent gives up on a
     * pass (watchdog/timeout) so the supplicant does not keep chirping.
     *
     * @return true if the stop request was accepted. Backends without endpoint DPP return false.
     */
    virtual bool dpp_chirp_stop() { return false; }

    /**
     * @brief Request one radio scan for the DPP CCE watcher, without preempting any scan.
     *
     * Refused, with no side effect, while a scan of this HAL or of the platform runs or when
     * that cannot be read. Never stops a scan. Results are read with get_scan_results(); the
     * end of a started scan is reported with Event::Dpp_Cce_Scan_Done and does not change the
     * regular-scan state.
     *
     * @return true if a scan was started. Backends without CCE scan metadata return false.
     */
    virtual bool request_dpp_cce_scan() { return false; }

    virtual bool roam(const sMacAddr &bssid, ChannelFreqPair channel) = 0;

    virtual bool get_4addr_mode()             = 0;
    virtual bool set_4addr_mode(bool enable)  = 0;
    virtual bool set_3addr_mcast(bool enable) = 0;

    virtual bool unassoc_rssi_measurement(const std::string &mac, int chan,
                                          beerocks::eWiFiBandwidth bw, int vht_center_frequency,
                                          int delay, int window_size) = 0;

    virtual bool is_connected()  = 0;
    virtual int get_channel()    = 0;
    virtual bool update_status() = 0;

    virtual std::string get_ssid()                 = 0;
    virtual std::string get_bssid()                = 0;
    virtual bool clear_non_associated_devices()    = 0;
    virtual bool update_mld_mode(uint8_t mld_mode) = 0;
    virtual bool update_mld_unit(int8_t mld_unit)  = 0;

    /*!
     * Returns the Backhaul Mac address.
     */
    virtual std::string get_wireless_backhaul_mac() = 0;

    virtual bool enable_disable_ep(bool enable) = 0;
};

// STA HAL factory types
std::shared_ptr<sta_wlan_hal> sta_wlan_hal_create(const std::string &iface_name,
                                                  base_wlan_hal::hal_event_cb_t cb,
                                                  const bwl::hal_conf_t &hal_conf);

} // namespace bwl

#endif // _BWL_STA_WLAN_HAL_H_
