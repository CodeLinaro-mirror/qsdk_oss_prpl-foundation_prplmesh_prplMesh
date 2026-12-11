/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_STA_WLAN_HAL_WHM_H_
#define _BWL_STA_WLAN_HAL_WHM_H_

#include "base_wlan_hal_whm.h"
#include <bwl/sta_wlan_hal.h>

namespace bwl {
namespace whm {

/*!
 * Hardware abstraction layer for WLAN Station/Client.
 */
class sta_wlan_hal_whm : public base_wlan_hal_whm, public sta_wlan_hal {

    // Public methods
public:
    /*!
     * Constructor.
     *
     * @param [in] iface_name STA/Client interface name.
     * @param [in] callback Callback for handling internal events.
     */
    sta_wlan_hal_whm(const std::string &iface_name, hal_event_cb_t callback,
                     const bwl::hal_conf_t &hal_conf);
    virtual ~sta_wlan_hal_whm();

    virtual bool start_wps_pbc() override;
    virtual bool detach() override;

    virtual bool initiate_scan() override;
    bool scan_bss(const sMacAddr &bssid, uint8_t channel, beerocks::eFreqType freq_type) override;
    virtual int get_scan_results(const std::string &ssid, std::vector<sScanResult> &list,
                                 bool parse_vsie = false) override;

    virtual bool connect(const std::string &ssid, const std::string &pass, WiFiSec sec,
                         bool mem_only_psk, const std::string &bssid, ChannelFreqPair channel,
                         bool hidden_ssid) override;

    virtual bool disconnect() override;
    bool clear_persistent_profiles() override;
    bool dpp_has_enabled_profile(bool &configured) override;
    bool dpp_read_preparation_state(sta_dpp::sPreparationState &state) override;
    bool dpp_read_generated_uri(std::vector<sta_dpp::sGeneratedUri> &entries) override;
    sta_dpp::eBootstrapValidation dpp_validate_bootstrap(uint32_t id, const std::string &uri,
                                                         std::string &reason) override;
    bool dpp_bootstrap_gen(const std::string &private_key_hex, const std::string &chan_list,
                           sta_dpp::sBootstrapResult &result) override;
    bool dpp_chirp(uint32_t id) override;
    bool dpp_chirp_stop() override;
    bool request_dpp_cce_scan() override;

    virtual bool reassociate() override;

    virtual bool roam(const sMacAddr &bssid, ChannelFreqPair channel) override;

    virtual bool get_4addr_mode() override;
    virtual bool set_4addr_mode(bool enable) override;
    virtual bool set_3addr_mcast(bool enable) override;

    virtual bool unassoc_rssi_measurement(const std::string &mac, int chan,
                                          beerocks::eWiFiBandwidth bw, int vht_center_frequency,
                                          int delay, int window_size) override;

    virtual bool is_connected() override;
    virtual int get_channel() override;
    virtual bool update_status() override;
    virtual bool clear_non_associated_devices() override;
    virtual bool update_mld_mode(uint8_t mld_mode) override;
    virtual bool update_mld_unit(int8_t mld_unit) override;

    std::string get_ssid() override;
    std::string get_bssid() override;
    std::string get_wireless_backhaul_mac() override;

    virtual bool enable_disable_ep(bool enable) override;

    virtual sMacAddr get_bsta_mld_mac() override;
    virtual sMacAddr get_ap_mld_mac() override;

    const std::vector<int> &get_ext_events_fds() const;
    bool unique_file_descriptors() const { return false; }

protected:
    // Overload for Monitor events
    bool event_queue_push(sta_wlan_hal::Event event, std::shared_ptr<void> data = {})
    {
        return base_wlan_hal::event_queue_push(int(event), data);
    }

private:
    /**
     * Possible Endpoint WPS ConnectionStatus values
     */
    enum class eWpsConnectionStatus {
        eDisabled,
        eIdle,
        eDiscovering,
        eConnecting,
        eWPS_Pairing,
        eWPS_PairingDone,
        eConnected,
        eDisconnected,
        eError,
        eError_Misconfigured
    };

    /**
     * @brief Subscribe to Endpoint connection, interface and Multi-AP VLAN ID changes.
     */
    void subscribe_to_ep_events();

    /**
     * @brief Process an Endpoint connection, interface or Multi-AP VLAN ID change.
     *
     * @param interface the interface name
     * @param key the object name
     * @param new_value the object new value
     *
     * @return true on success, false otherwise.
     */
    bool process_ep_event(const std::string &interface, const std::string &key,
                          const beerocks::wbapi::AmbiorixVariant *new_value);

    /**
     * *@brief Update internal WPS connection status
     */
    bool update_wps_connection_status(const std::string &status);

    /**
     * *@brief Helper to convert eWpsConnectionStatus type to readble string
     */
    std::string connection_status_to_string() const;

    /**
     * @brief subscribe to WiFi.EndPoint.*.WPS. pairingDone dm notification
     */
    void subscribe_to_ep_wps_events();

    /**
     * @brief Subscribe to WiFi.EndPoint.*.DPP. CredentialsReceived dm notification
     * (network received by DPP, same keys as WPS pairingDone).
     */
    void subscribe_to_ep_dpp_creds_events();

    /**
     * @brief Subscribe to EndPoint wpaCtrlEvents and push DPP Enrollee progress events.
     */
    void subscribe_to_ep_dpp_events();

    /**
     * *@brief Process the event "pairingDone" when received from the dm
     */
    bool process_ep_wps_event(const std::string &interface,
                              const beerocks::wbapi::AmbiorixVariant *data);

    /**
     * @brief Process the event "CredentialsReceived" when received from the dm:
     * store the DPP network as EndPoint Profile "DPP", with its security mode (DPP-only).
     */
    bool process_ep_dpp_creds_event(const std::string &interface,
                                    const beerocks::wbapi::AmbiorixVariant *data);

    /**
     * @brief Process the event "ScanComplete" when received from the dm
     */
    bool process_scan_complete_event(const std::string &result) override;

    struct Endpoint {
        std::string bssid;
        std::string ssid;
        std::string connection_status;
        uint8_t multi_ap_profile         = 0;
        uint8_t peer_multi_ap_profile    = 0;
        uint16_t multi_ap_primary_vlanid = 0;
        int channel                      = 0;
        int selected_profile_id          = -1;
    };

    struct Profile {
        int id;
        std::string alias;
        std::string ssid;
        std::string bssid;
        WiFiSec sec;
        bool mem_only_psk;
        std::string pass;
        bool hidden_ssid;
        ChannelFreqPair channel;
        // DPP-only. When true, set_profile_params() writes ModeEnabled/MFPConfig from
        // 'sec' instead of the hardcoded WPA3-Personal-Transition config.
        // Set only by process_ep_dpp_creds_event(). WPS and connect() leave it false.
        // Honoring 'sec' for all callers: see pwhm_488_wpa3_profile_sec_followup.md.
        bool apply_sec = false;
    };

    bool set_profile(Profile &profile);
    int add_profile(const std::string &alias);
    int find_profile_by_alias(const std::string &alias);
    bool remove_profile(int profile_id);
    bool set_profile_params(const Profile &profile);
    bool enable_profile(int profile_id);

    bool read_status(Endpoint &endpoint);
    void update_status(const Endpoint &endpoint);
    void clear_conn_state();
    bool is_connected(const std::string &status);
    std::string resolve_bstamld_path(int8_t mld_unit);
    void emit_affiliated_link_status(bool connected);
    bool get_mld_link_local_mac(std::string &out_mac_str);

    std::string m_ep_path;
    int8_t m_mld_unit{beerocks::DISABLED_MLDUNIT};
    // Active profile parameters
    std::string m_active_ssid;
    std::string m_active_bssid;
    std::string m_active_pass;
    std::string m_active_connection_status;
    WiFiSec m_active_secutiry = WiFiSec::Invalid;
    uint8_t m_active_channel  = 0;
    bool m_scan_active        = false;
    // A DPP CCE watcher scan was started and its ScanComplete was not seen yet.
    bool m_dpp_cce_scan_pending = false;
    // Internal EndPoint WPS connection status
    eWpsConnectionStatus m_current_connection_status;
};

} // namespace whm
} // namespace bwl

#endif // _BWL_STA_WLAN_HAL_WHM_H_
