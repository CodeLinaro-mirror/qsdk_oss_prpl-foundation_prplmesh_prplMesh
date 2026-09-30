/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_AP_WLAN_HAL_WHM_H_
#define _BWL_AP_WLAN_HAL_WHM_H_

#include "base_wlan_hal_whm.h"
#include <bwl/ap_wlan_hal.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_set>

namespace bwl {
namespace whm {

/*!
 * Hardware abstraction layer for WLAN Access Point.
 */
class ap_wlan_hal_whm : public base_wlan_hal_whm, public ap_wlan_hal {

    // Public methods
public:
    /*!
     * Constructor.
     *
     * @param [in] iface_name AP interface name.
     * @param [in] callback Callback for handling internal events.
     */
    ap_wlan_hal_whm(const std::string &iface_name, hal_event_cb_t callback,
                    const hal_conf_t &hal_conf);

    virtual ~ap_wlan_hal_whm();

    virtual HALState attach(bool block = false) override;
    virtual bool enable() override;
    virtual bool disable() override;
    virtual bool
    set_channel(int chan, beerocks::eWiFiBandwidth bw = beerocks::eWiFiBandwidth::BANDWIDTH_UNKNOWN,
                int center_channel = 0) override;
    virtual bool sta_allow(const sMacAddr &mac, const sMacAddr &bssid) override;
    virtual bool sta_deny(const sMacAddr &mac, const sMacAddr &bssid) override;
    virtual bool
    sta_association_control(const sMacAddr &mac, const sMacAddr &bssid,
                            wfa_map::tlvClientAssociationControlRequest::eAssociationControl
                                association_control) override;
    virtual bool clear_blacklist() override;
    virtual bool sta_acceptlist_modify(const sMacAddr &mac, const sMacAddr &bssid,
                                       bwl::sta_acl_action action) override;
    virtual bool set_macacl_type(const eMacACLType &acl_type, const sMacAddr &bssid) override;
    virtual bool sta_disassoc(int8_t vap_id, const std::string &mac, uint32_t reason = 0) override;
    virtual bool sta_deauth(int8_t vap_id, const std::string &mac, uint32_t reason = 0) override;
    virtual bool sta_bss_steer(const sBtmRequestParams &params) override;
    virtual bool
    update_vap_credentials(std::list<son::wireless_utils::sBssInfoConf> &bss_info_conf_list,
                           const std::string &backhaul_wps_ssid,
                           const std::string &backhaul_wps_passphrase,
                           const std::string &bridge_ifname) override;
    virtual bool sta_unassoc_rssi_measurement(const std::string &mac, int chan,
                                              beerocks::eWiFiBandwidth bw, int vht_center_frequency,
                                              int delay, int window_size) override;
    virtual bool sta_softblock_add(const std::string &vap_name, const std::string &client_mac,
                                   uint8_t reject_error_code, uint8_t probe_snr_threshold_hi,
                                   uint8_t probe_snr_threshold_lo,
                                   uint8_t authetication_snr_threshold_hi,
                                   uint8_t authetication_rsnr_threshold_lo) override;

    virtual bool sta_softblock_remove(const std::string &vap_name,
                                      const std::string &client_mac) override;
    virtual bool switch_channel(int chan, beerocks::eWiFiBandwidth bw, int vht_center_frequency,
                                int csa_beacon_count) override;
    virtual bool cancel_cac(int chan, beerocks::eWiFiBandwidth bw, int vht_center_frequency,
                            int secondary_chan) override;
    virtual bool failsafe_channel_set(int chan, int bw, int vht_center_frequency) override;
    virtual bool failsafe_channel_get(int &chan, int &bw) override;
    virtual bool is_zwdfs_supported() override;
    virtual bool set_zwdfs_antenna(bool enable) override;
    virtual bool is_zwdfs_antenna_enabled() override;
    virtual bool hybrid_mode_supported() override;
    virtual bool restricted_channels_set(char *channel_list) override;
    virtual bool restricted_channels_get(char *channel_list) override;

    /**
     * @brief Retrieves the rank of the channel.
     *
     * @param chanNum channel.
     * @param chan_survey_report channel survey report vector(channel, rank)
     *
     * @return rank on success, INT32_MAX on failure.
     */
    virtual int32_t
    get_rank_of_channel(uint8_t chanNum,
                        std::vector<std::tuple<uint8_t, int32_t>> &chan_survey_report);

    /**
     * @brief Assigns interference factor is directly assigned as rank to each channel
     * to determine multi-AP preference further.
     *
     * @param chan_survey_report Vector of tuples (channel number, interference factor * 1e6).
     * @return True on success, false if radio info is not available.
     */
    virtual bool
    update_rank_for_channel(std::vector<std::tuple<uint8_t, int32_t>> &chan_survey_report);

    /**
     * @brief The Channel Survey Report is fetched from the pwhm module.
     * Each channel's interference factor is reported in the format: factor * 10^6.
     * The interference factor for each channel is directly used as its "rank".
     * Channels with lower interference factors (better conditions) receive a lower rank value.
     * These ranks are later translated into Multi-AP preference values in the `build_channels_list()` function.
     * Final channel selection is performed at the controller level, based on these rankings.
     *
     * @return true on success, fasle on failure
     */
    virtual bool read_acs_report() override;
    virtual bool set_tx_power_limit(int tx_pow_limit) override;

    /**
     * @brief Generates connected events for already connected clients.
     *
     * @see ap_wlan_hal::generate_connected_clients_events
     */
    virtual bool generate_connected_clients_events(
        bool &is_finished_all_clients,
        const std::chrono::steady_clock::time_point max_iteration_timeout =
            std::chrono::steady_clock::time_point::max()) override;

    /**
     * @brief Clear progress of generate-connected-clients-events.
     * 
     * @see ap_wlan_hal::pre_generate_connected_clients_events
     */
    virtual bool pre_generate_connected_clients_events() override;

    virtual bool start_wps_pbc() override;
    virtual bool set_mbo_assoc_disallow(const std::string &bssid, bool enable) override;
    virtual bool set_radio_mbo_assoc_disallow(bool enable) override;
    virtual bool set_primary_vlan_id(uint16_t primary_vlan_id) override;
    virtual bool set_disabled_subchannels(uint16_t bitmap) override;
    virtual bool set_cce_indication(uint16_t advertise_cce) override;
    virtual bool set_dpp_onboarding(bool enable) override;
    virtual int add_bss(std::string &ifname, son::wireless_utils::sBssInfoConf &bss_conf,
                        std::string &bridge, bool vbss) override;
    virtual bool remove_bss(std::string &ifname) override;
    virtual bool add_key(const std::string &ifname, const sKeyInfo &key_info) override;
    virtual bool add_station(const std::string &ifname, const sMacAddr &mac,
                             std::vector<uint8_t> &raw_assoc_req) override;
    virtual bool get_key(const std::string &ifname, sKeyInfo &key_info) override;
    virtual bool send_delba(const std::string &ifname, const sMacAddr &dst, const sMacAddr &src,
                            const sMacAddr &bssid) override;
    virtual void send_unassoc_sta_link_metric_query(
        std::shared_ptr<wfa_map::tlvUnassociatedStaLinkMetricsQuery> &query) override;
    virtual bool prepare_unassoc_sta_link_metrics_response(
        std::shared_ptr<wfa_map::tlvUnassociatedStaLinkMetricsResponse> &response) override;
    virtual bool set_beacon_da(const std::string &ifname, const sMacAddr &mac) override;
    virtual bool update_beacon(const std::string &ifname) override;
    virtual bool set_no_deauth_unknown_sta(const std::string &ifname, bool value) override;

    /**
     * @see ap_wlan_hal::supports_qos_management
     */
    virtual bool supports_qos_management() const override { return true; }

    /**
     * @see ap_wlan_hal::handle_qos_management_descriptor
     */
    virtual bool
    handle_qos_management_descriptor(const sMacAddr &bssid, uint16_t qmid,
                                     const sMacAddr &client_mac,
                                     const std::vector<uint8_t> &descriptor_element) override;

    /**
     * @see ap_wlan_hal::set_mscs_disallowed_sta_list
     */
    virtual bool set_mscs_disallowed_sta_list(const sMacAddr &bssid,
                                              const std::vector<sMacAddr> &sta_list) override;

    /**
     * @see ap_wlan_hal::set_scs_disallowed_sta_list
     */
    virtual bool set_scs_disallowed_sta_list(const sMacAddr &bssid,
                                             const std::vector<sMacAddr> &sta_list) override;

    /**
     * @see ap_wlan_hal::set_qos_management_settings
     */
    virtual bool set_qos_management_settings(const sMacAddr &bssid, bool mscs_enable,
                                             bool scs_enable) override;
    virtual bool set_spatial_reuse_config(
        son::wireless_utils::sSpatialReuseParams &spatial_reuse_params) override;
    virtual bool get_spatial_reuse_config(
        son::wireless_utils::sSpatialReuseParams &spatial_reuse_params) override;
    virtual bool change_radio_mode_config(
        const airties::tlvAirtiesRadioCapability::sStandards &operating_standards) override;
    virtual bool update_mld_mode(std::string ssid, uint8_t mld_mode) override;
    virtual bool update_mld_unit(std::string ssid_alias, int8_t mld_unit,
                                 bool reconfigure) override;
    /**
     * @brief Read AFC spectrum inquiry data from the WHM/pWHM datamodel.
     *
     * Reads Device.WiFi.AFC.Stats (AvailableSpectrumRequest, AvailableSpectrumResponse,
     * GrantStatus), Device.WiFi.AFC.Status (to detect an expired grant) and the PowerType and
     * PossibleChannels parameters of the radio.
     *
     * @param[out] data AFC spectrum inquiry data. Reset first.
     * @return true if the inquiry request and response were read, false otherwise.
     */
    virtual bool get_afc_spectrum_update_data(sAfcSpectrumUpdateData &data) override;
    virtual bool configure_service_priority(const uint8_t *data) override;
    virtual bool
    start_platform_acs(const std::shared_ptr<airties::cACSChannelList> &acs_list) override;
    // Protected methods:
protected:
    // Overload for AP events
    bool event_queue_push(ap_wlan_hal::Event event, std::shared_ptr<void> data = {})
    {
        return base_wlan_hal::event_queue_push(int(event), data);
    }

    virtual bool set(const std::string &param, const std::string &value, int vap_id) override;

private:
    bool sta_allow_temp(const sMacAddr &mac, const sMacAddr &bssid);
    bool sta_deny_temp(const sMacAddr &mac, const sMacAddr &bssid);

    /**
     * @brief MLO client association information
     */
    struct sMloClientInfo {
        uint8_t mlo_modes;
        sMacAddr client_mld_mac;
        sMacAddr ap_mld_bssid;
        std::vector<sAffiliatedStaInfo> affiliated_links;
        sMloClientInfo() : mlo_modes(0) {}
    };

    beerocks::wbapi::AmbiorixVariantSmartPtr get_last_assoc_frame(const std::string &vap_iface,
                                                                  const std::string &sta_mac);
    bool process_radio_event(const std::string &interface, const std::string &key,
                             const beerocks::wbapi::AmbiorixVariant *value) override;
    bool process_radio_channel_change_event(const beerocks::wbapi::AmbiorixVariant *value) override;
    bool process_radio_probe_request_event(const beerocks::wbapi::AmbiorixVariant *value) override;
    bool process_ap_event(const std::string &interface, const std::string &key,
                          const beerocks::wbapi::AmbiorixVariant *value) override;
    bool process_sta_connected_event(const std::string &interface, const std::string &sta_mac,
                                     const std::string &key,
                                     const beerocks::wbapi::AmbiorixVariant *value,
                                     const std::string &sta_path,
                                     const std::string &vap_path) override;
    bool process_sta_disassoc_event(const std::string &interface,
                                    const beerocks::wbapi::AmbiorixVariant *event_data) override;
    bool process_afc_update_event(const beerocks::wbapi::AmbiorixVariant *value) override;
    bool process_affiliated_link_changed_event(const std::string &interface,
                                               std::shared_ptr<void> event_data) override;

    /**
     * @brief Subscribe to Ap event "BSS-TM-RESP" from pwhm
     */
    void subscribe_to_ap_bss_tm_events();

    /**
     * @brief Subscribe to Ap event "MgmtActionFrameReceived" from pwhm
     */
    void subscribe_to_ap_mgmt_frame_events();

    /**
     * @brief Process event "BSS-TM-RESP"
     */
    bool process_ap_bss_event(const std::string &interface,
                              const beerocks::wbapi::AmbiorixVariant *value);

    /**
    * @brief Process event "RssiUpdate"
    */
    void process_rssi_eventing_event(const std::string &interface,
                                     beerocks::wbapi::AmbiorixVariant *value) override;

    std::unordered_set<std::string> m_unassociated_stations;

    /**
     * @brief Process event "wpaCtrlEvents"
     */
    bool process_wpa_ctrl_event(const beerocks::wbapi::AmbiorixVariant &event_data) override;

    /**
     * @brief Collect MLO client association information from data model
     *
     * @param[in] sta_mac Station MAC address
     * @param[in] sta_path Station path in data model
     * @param[in] ap_mld_bssid AP MLD BSSID
     * @param[out] mlo_info Output structure containing MLO client information
     * @return true on success, false on failure
     */
    bool collect_mlo_client_association_info(const std::string &sta_mac,
                                             const std::string &sta_path,
                                             const sMacAddr &ap_mld_bssid,
                                             sMloClientInfo &mlo_info);

    bool send_wds_iface_notification(const std::string &sta_mac, const sMacAddr &bssid,
                                     int8_t vap_id, const std::string &wds_iface_name);

    void handle_operating_standards_changed();

    /**
     * @brief Whether the fronthaul DPP relay, and with it the CCE, is armed:
     * EnableDPPOnboarding and the latest DPP CCE Indication.
     *
     * @return true when both are set, false otherwise.
     */
    bool dpp_relay_enabled() const;

    /**
     * @brief Write DPP.Enable (and Role=Relay) to the fronthaul VAPs of the radio.
     *
     * A disable is also written to VAPs being torn down: hostapd advertises the
     * CCE on every BSS of its process while any relay controller exists.
     *
     * @return false if a bus write failed.
     */
    bool apply_dpp_relay_state();

    /// Latest DPP CCE Indication. true until the Controller sends a DISABLE.
    bool m_advertise_cce = true;
};

} // namespace whm
} // namespace bwl

#endif // _BWL_AP_WLAN_HAL_WHM_H_
