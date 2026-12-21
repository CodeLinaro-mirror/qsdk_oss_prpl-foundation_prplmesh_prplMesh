/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "sta_wlan_hal_whm.h"

#include <bcl/beerocks_utils.h>
#include <bcl/network/network_utils.h>

#include <easylogging++.h>

#include <algorithm>

using namespace beerocks;
using namespace wbapi;

namespace bwl {
namespace whm {

static struct {
    std::mutex m_mutex;
    const sta_wlan_hal_whm *owner;
    std::set<sta_wlan_hal_whm const *> instances;
    std::vector<int> empty_vector;
} call_once_impl;

sta_wlan_hal_whm::sta_wlan_hal_whm(const std::string &iface_name, hal_event_cb_t callback,
                                   const bwl::hal_conf_t &hal_conf)
    : base_wlan_hal(bwl::HALType::Station, iface_name, IfaceType::Intel, callback, hal_conf),
      base_wlan_hal_whm(bwl::HALType::Station, iface_name, callback, hal_conf)
{
    int amx_fd = m_ambiorix_cl.get_fd();
    LOG_IF((amx_fd == -1), FATAL) << "Failed to get amx  fd";
    int amxp_fd = m_ambiorix_cl.get_signal_fd();
    LOG_IF((amxp_fd == -1), FATAL) << "Failed to get amx signal fd";

    m_fds_ext_events = {amx_fd, amxp_fd};

    m_ambiorix_cl.resolve_path(wbapi_utils::search_path_ep_by_iface(iface_name), m_ep_path);

    // get radio path from m_ep_path
    std::string radRef;
    auto obj = m_ambiorix_cl.get_object(m_ep_path);
    if (obj) {
        radRef = wbapi_utils::get_path_radio_reference(*obj);
        m_ambiorix_cl.resolve_path(radRef, m_radio_path);

        if (!m_ambiorix_cl.get_param(m_radio_info.iface_name, m_radio_path, "Name")) {
            LOG(ERROR) << "Failed to update m_radio_info interface name";
        }
    } else {
        LOG(ERROR) << "Failed to get object from " << m_ep_path;
    }

    if (!m_ep_path.empty() && hal_conf.is_repeater) {
        // Enable the endpoint instance
        AmbiorixVariant params(AMXC_VAR_ID_HTABLE);
        params.add_child<bool>("Enable", true);
        params.add_child("MultiAPProfile", hal_conf.multi_ap_profile);
        bool ret = m_ambiorix_cl.update_object(m_ep_path, params);
        LOG_IF((!ret), ERROR) << "Failed to enable endpoint, path:" << m_ep_path;
    }

    LOG(DEBUG) << "init sta_wlan_hal_whm for " << m_ep_path << " with radio " << m_radio_path;
    m_current_connection_status = eWpsConnectionStatus::eDisconnected;
    subscribe_to_ep_events();
    subscribe_to_ep_wps_events();
    subscribe_to_ep_dpp_creds_events();
    subscribe_to_scan_complete_events();
    subscribe_to_ep_dpp_events();
}

const std::vector<int> &sta_wlan_hal_whm::get_ext_events_fds() const
{

    std::lock_guard<std::mutex> lock(call_once_impl.m_mutex);

    if (call_once_impl.owner == nullptr) {
        call_once_impl.owner = this;
    }

    if (call_once_impl.instances.find(this) == call_once_impl.instances.end()) {
        call_once_impl.instances.insert(this);
        LOG(DEBUG) << "add " << this << " to instance list";
    } else {
        LOG(DEBUG) << "second call for " << this;
    }

    if (call_once_impl.owner == this) {
        LOG(DEBUG) << "first call return good values";
        return (m_fds_ext_events);
    } else {
        LOG(DEBUG) << "return empty vector";
        return call_once_impl.empty_vector;
    }
}

sta_wlan_hal_whm::~sta_wlan_hal_whm()
{
    std::lock_guard<std::mutex> lock(call_once_impl.m_mutex);

    if (call_once_impl.owner == this) {
        LOG(DEBUG) << "reset owner " << this;
        call_once_impl.owner = nullptr;
    }

    auto it = call_once_impl.instances.find(this);

    if (it != call_once_impl.instances.end()) {
        call_once_impl.instances.erase(it);
    } else {
        LOG(INFO) << "should not happen";
    }
    sta_wlan_hal_whm::detach();
}

void sta_wlan_hal_whm::subscribe_to_ep_events()
{
    std::string wifi_ep_path  = wbapi_utils::search_path_ep();
    auto event_handler        = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type = AMX_CL_OBJECT_CHANGED_EVT;

    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string ep_path;
        if (!event_data.read_child(ep_path, "path") || ep_path.empty()) {
            return;
        }

        auto parameters = event_data.find_child("parameters");
        if (!parameters || parameters->empty()) {
            return;
        }
        auto params_map = parameters->read_children<AmbiorixVariantMapSmartPtr>();
        if (!params_map) {
            return;
        }
        // if endpoint path already resolved, then event path must match it
        if (!m_ep_path.empty()) {
            if (m_ep_path != ep_path) {
                return;
            }
        } else {
            //otherwise check first for notif param intfname
            std::string intf_name;
            for (auto &param_it : *params_map) {
                auto key   = param_it.first;
                auto value = param_it.second.find_child("to");
                if (key.empty() || !value || value->empty()) {
                    continue;
                }
                if (key == "IntfName") {
                    intf_name = value->get<std::string>();
                    break;
                }
            }
            //If not in the notif param, try querying itfname
            if (intf_name.empty() && !m_ambiorix_cl.get_param<>(intf_name, ep_path, "IntfName")) {
                return;
            }
            //endpoint itfname must match
            if (intf_name != get_iface_name()) {
                return;
            }
            //Then save the resolved endpoint path
            m_ep_path = ep_path;
        }
        for (auto &param_it : *params_map) {
            auto key       = param_it.first;
            auto new_value = param_it.second.find_child("to");
            if (key.empty() || !new_value || new_value->empty()) {
                continue;
            }
            process_ep_event(get_iface_name(), key, new_value.get());
        }
    };

    std::string filter = "(path matches '" + wifi_ep_path +
                         "[0-9]+.$')"
                         " && (notification == '" +
                         AMX_CL_OBJECT_CHANGED_EVT +
                         "')"
                         " && ((contains('parameters.ConnectionStatus'))"
                         " || (contains('parameters.IntfName'))"
                         " || (contains('parameters.MultiAPVlanId')))";

    m_ambiorix_cl.subscribe_to_object_event(wifi_ep_path, event_handler, filter);
}

void sta_wlan_hal_whm::subscribe_to_ep_wps_events()
{
    std::string wifi_wps_path = m_ep_path + "WPS.";
    auto event_handler        = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type = AMX_CL_WPS_PAIRING_DONE;

    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        if (!event_data) {
            return;
        }

        process_ep_wps_event(get_iface_name(), &event_data);
    };

    std::string filter = "path matches '" + wifi_wps_path + "'";
    m_ambiorix_cl.subscribe_to_object_event(wifi_wps_path, event_handler, filter);
}

void sta_wlan_hal_whm::subscribe_to_ep_dpp_creds_events()
{
    // m_ep_path may be resolved after construction: subscribe on all EndPoints and
    // keep only ours in the callback (same pattern as subscribe_to_ep_dpp_events()).
    std::string wifi_ep_path   = wbapi_utils::search_path_ep();
    auto event_handler         = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type  = AMX_CL_DPP_CREDENTIALS_RECEIVED;
    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string path;
        event_data.read_child(path, "path");
        if (m_ep_path.empty()) {
            LOG(WARNING) << "DPP credentials on " << path
                         << " before EndPoint path is known, iface=" << get_iface_name();
            return;
        }
        if (path != m_ep_path + "DPP.") {
            return;
        }
        process_ep_dpp_creds_event(get_iface_name(), &event_data);
    };
    std::string filter = "(path matches '" + wifi_ep_path + "[0-9]+.DPP.$') && (notification == '" +
                         AMX_CL_DPP_CREDENTIALS_RECEIVED + "')";
    if (!m_ambiorix_cl.subscribe_to_object_event(wifi_ep_path, event_handler, filter)) {
        LOG(ERROR) << "Failed to subscribe to EndPoint DPP " << AMX_CL_DPP_CREDENTIALS_RECEIVED
                   << " for " << get_iface_name();
    }
}

void sta_wlan_hal_whm::subscribe_to_ep_dpp_events()
{
    // pWHM forwards only DPP progress lines here; DPP-CONFOBJ-* (credentials) is never forwarded.
    std::string wifi_ep_path   = wbapi_utils::search_path_ep();
    auto event_handler         = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type  = AMX_CL_WPA_CTRL_EVT;
    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string line, path, if_name;
        if (!event_data.read_child(line, "eventData") || line.empty()) {
            return;
        }
        // Keep only this EndPoint: match the resolved path, else the interface name.
        event_data.read_child(path, "path");
        event_data.read_child(if_name, "ifName");
        if ((m_ep_path.empty() || path != m_ep_path) && if_name != get_iface_name()) {
            return;
        }
        uint32_t freq   = 0;
        const auto type = sta_dpp::parse_enrollee_event(line, &freq);
        if (type == sta_dpp::eEnrolleeEvent::NONE) {
            return;
        }
        // DPP-TX comes once per chirp channel: DEBUG only, the pass end log counts the chirps.
        if (type == sta_dpp::eEnrolleeEvent::CHIRP_TX) {
            LOG(DEBUG) << "DPP enrollee event iface=" << get_iface_name() << ": " << line;
        } else {
            LOG(INFO) << "DPP enrollee event iface=" << get_iface_name() << ": " << line;
        }
        auto event  = std::make_shared<sta_dpp::sEnrolleeEvent>();
        event->type = type;
        event->freq = freq;
        event_queue_push(Event::Dpp_Enrollee_Event, std::move(event));
    };

    std::string filter = "(path matches '" + wifi_ep_path + "[0-9]+.$') && (notification == '" +
                         AMX_CL_WPA_CTRL_EVT + "')";
    if (!m_ambiorix_cl.subscribe_to_object_event(wifi_ep_path, event_handler, filter)) {
        LOG(ERROR) << "Failed to subscribe to EndPoint " << AMX_CL_WPA_CTRL_EVT << " for "
                   << get_iface_name();
    }
}

bool sta_wlan_hal_whm::process_scan_complete_event(const std::string &result)
{
    // End of a DPP CCE watcher scan: report it. The regular scan state below is unchanged.
    const auto cce_end = sta_dpp::cce_scan_complete(m_dpp_cce_scan_pending, result);
    if (cce_end != sta_dpp::eCceScanComplete::NONE) {
        m_dpp_cce_scan_pending = false;
        auto done              = std::make_shared<sta_dpp::sCceScanDone>();
        done->ok               = (cce_end == sta_dpp::eCceScanComplete::DONE);
        event_queue_push(Event::Dpp_Cce_Scan_Done, std::move(done));
    }

    if (result == "error") {
        LOG(DEBUG) << " received ScanComplete event with Error indication!";
        m_scan_active = false;
        return false;
    }
    if (result == "done" && m_scan_active) {
        event_queue_push(Event::ScanResults);
        m_scan_active = false;
    }
    return true;
}

bool sta_wlan_hal_whm::start_wps_pbc()
{
    std::string wps_path = m_ep_path + "WPS.";
    bool enabled         = false;

    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].WPS
    auto wps_obj = m_ambiorix_cl.get_object(wps_path);
    if (!wps_obj) {
        LOG(ERROR) << "failed to get wps object";
        return false;
    }

    wps_obj->read_child(enabled, "Enable");
    if (!enabled) {
        LOG(INFO) << "WPS is disabled on EndPoint: " << m_ep_path;
        return false;
    }

    auto ep_obj = m_ambiorix_cl.get_object(m_ep_path);
    if (!ep_obj) {
        LOG(ERROR) << "failed to get EP object";
        return false;
    }

    std::string con_status;
    if (!ep_obj->read_child(con_status, "ConnectionStatus")) {
        LOG(WARNING) << "failed to read ConnectionStatus for " << m_ep_path
                     << ", proceeding cautiously";
    } else {
        if (con_status == std::string("Discovering") || con_status == std::string("Connecting") ||
            con_status == std::string("WPS_Pairing")) {
            LOG(INFO) << "Skipping WPS PBC: EndPoint " << m_ep_path
                      << " is busy (ConnectionStatus=" << con_status << ")";
            return false;
        }
    }

    // MultiAPEnable default value may be false, do not rely only on
    // an outside entity to configure the EndPoint correctly
    AmbiorixVariant enable_map(AMXC_VAR_ID_HTABLE);
    enable_map.add_child("MultiAPEnable", true);
    bool ret = m_ambiorix_cl.update_object(m_ep_path, enable_map);
    if (!ret) {
        LOG(WARNING) << "failed to enable multi ap mode for" << m_ep_path;
    }

    AmbiorixVariant args, result;
    ret = m_ambiorix_cl.call(wps_path, "pushButton", args, result);
    if (!ret) {
        LOG(ERROR) << "start_wps_pbc() failed!";
        return false;
    }

    return true;
}

bool sta_wlan_hal_whm::detach() { return true; }

bool sta_wlan_hal_whm::initiate_scan()
{

    //scan is already active, as per spec, cancel the old one and start new one
    if (m_scan_active) {
        AmbiorixVariant result_abort;
        AmbiorixVariant args_abort(AMXC_VAR_ID_HTABLE);
        if (!m_ambiorix_cl.call(m_radio_path, "stopScan", args_abort, result_abort)) {
            LOG(INFO) << " remote function stopScan Failed!";
        }
        m_scan_active =
            false; // if for some reasons, no scan is active, stopScan will return error, thus the need to reset m_scan_active
    }

    AmbiorixVariant result;
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE);
    if (!m_ambiorix_cl.call(m_radio_path, "startScan", args, result)) {
        LOG(ERROR) << " remote function call startScan Failed!";
        return false;
    }
    m_scan_active = true;
    return true;
}

bool sta_wlan_hal_whm::scan_bss(const sMacAddr &bssid, uint8_t channel,
                                beerocks::eFreqType freq_type)
{
    if (bssid == beerocks::net::network_utils::ZERO_MAC || channel == 0) {
        LOG(ERROR) << "Invalid parameters";
        return false;
    }

    //scan is already active, as per spec, cancel the old one and start new one
    if (m_scan_active) {
        AmbiorixVariant result_abort;
        AmbiorixVariant args_abort(AMXC_VAR_ID_HTABLE);
        if (!m_ambiorix_cl.call(m_radio_path, "stopScan", args_abort, result_abort)) {
            LOG(INFO) << " remote function stopScan Failed!";
        }
        m_scan_active =
            false; // if for some reasons, no scan is active, stopScan will return error, thus the need to reset m_scan_active
    }

    AmbiorixVariant result;
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE);
    args.add_child("BSSID", tlvf::mac_to_string(bssid));
    args.add_child("channels", channel);
    if (!m_ambiorix_cl.call(m_radio_path, "startScan", args, result)) {
        LOG(ERROR) << " remote function call startScan Failed!";
        return false;
    }
    m_scan_active = true;
    return true;
}

int sta_wlan_hal_whm::get_scan_results(const std::string &ssid, std::vector<sScanResult> &list,
                                       bool parse_vsie)
{
    AmbiorixVariant result;
    list.clear();
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE);
    if (!m_ambiorix_cl.call(m_radio_path, "getScanResults", args, result)) {
        LOG(ERROR) << " remote function call getScanResults Failed!";
        return 0;
    }
    AmbiorixVariantListSmartPtr scan_results_list =
        result.read_children<AmbiorixVariantListSmartPtr>();
    if (!scan_results_list) {
        LOG(ERROR) << "failed reading scan_results!";
        return 0;
    }

    if (scan_results_list->empty()) {
        LOG(ERROR) << "scan_results are empty";
        return 0;
    }

    auto results_as_wrapped_list = scan_results_list->front();

    auto ssid_results_as_list =
        results_as_wrapped_list.read_children<AmbiorixVariantListSmartPtr>();

    // Named std::string keys avoid a temporary key on every map.find() (Coverity CWE-1176).
    const std::string k_dpp_cce     = "DPPCCE";
    const std::string k_seen_ms_ago = "SeenMsAgo";

    for (auto &ssid_results_map : *ssid_results_as_list) {
        auto data_map = ssid_results_map.read_children<AmbiorixVariantMapSmartPtr>();
        auto &map     = *data_map;

        if (map.find("BSSID") == map.end()) {
            LOG(DEBUG) << " no BSSID, skipping...";
            continue;
        }

        sScanResult ap;

        std::string bssid;
        map["BSSID"].get(bssid);
        ap.bssid = tlvf::mac_from_string(bssid);

        int32_t center_channel(0);
        if (map.find("CentreChannel") != map.end()) {
            map["CentreChannel"].get(center_channel);
        }
        int32_t bandwidth(0);
        if (map.find("Bandwidth") != map.end()) {
            map["Bandwidth"].get(bandwidth);
        }
        if (map.find("Channel") != map.end()) {
            int32_t channel(0);
            map["Channel"].get(channel);
            ap.channel = (uint8_t)channel;
            if (bandwidth != 0 && center_channel != 0) {
                WifiChannel wifi_chan(channel, center_channel,
                                      utils::convert_bandwidth_to_enum(bandwidth));
                ap.freq_type = wifi_chan.get_freq_type();
            }
        }

        if (map.find("RSSI") != map.end()) {
            int32_t rssi(UINT8_MAX);
            map["RSSI"].get(rssi);
            ap.rssi = (int8_t)rssi;
        }

        // DPP CCE metadata (DPPCCE, SeenMsAgo); an unreadable key leaves it unknown.
        sta_dpp::sCceScanKeys cce_keys;
        auto key          = map.find(k_dpp_cce);
        cce_keys.has_cce  = key != map.end() && key->second.get(cce_keys.cce);
        key               = map.find(k_seen_ms_ago);
        cce_keys.has_seen = key != map.end() && key->second.get(cce_keys.seen_ms_ago);
        sta_dpp::apply_cce_scan_keys(cce_keys, ap);

        list.push_back(ap);
    }

    return list.size();
}

bool sta_wlan_hal_whm::connect(const std::string &ssid, const std::string &pass, WiFiSec sec,
                               bool mem_only_psk, const std::string &bssid, ChannelFreqPair channel,
                               bool hidden_ssid)
{
    LOG(DEBUG) << "Connect interface " << get_iface_name() << " to SSID = " << ssid
               << ", BSSID = " << bssid << ", Channel = " << int(channel.first)
               << ", freq type =" << channel.second << ", Sec = " << sec
               << ", mem_only_psk=" << int(mem_only_psk);

    if (ssid.empty() || sec == WiFiSec::Invalid) {
        LOG(ERROR) << "Invalid params!";
        return false;
    }

    // First disconnect (or do nothing if not connected)
    if (!disconnect()) {
        LOG(WARNING) << "Failed disconnecting before connecting to the new BSSID";
        return false;
    }

    // Set profile
    Profile profile = {-1, "prplMesh", ssid, bssid, sec, mem_only_psk, pass, hidden_ssid, channel};
    if (!set_profile(profile)) {
        LOG(ERROR) << "Unable to connect to profile, on interface: " << get_iface_name();
        return false;
    }

    return true;
}

bool sta_wlan_hal_whm::set_profile(Profile &profile)
{
    // Find profile
    int profile_id = find_profile_by_alias(profile.alias);
    if (profile_id <= 0) {
        // Add a new profile
        profile_id = add_profile(profile.alias);
        if (profile_id <= 0) {
            LOG(ERROR) << "Failed (" << profile_id
                       << ") adding new profile to interface: " << get_iface_name();
            return false;
        }
    }
    // Update profile id
    profile.id = profile_id;

    // Update profile parameters
    if (!set_profile_params(profile)) {
        LOG(ERROR) << "Failed setting profile id = " << profile_id
                   << " on interface: " << get_iface_name();
        return false;
    }

    // Enable the profile
    if (!enable_profile(profile_id)) {
        LOG(ERROR) << "Failed enabling profile id = " << profile_id
                   << " on interface: " << get_iface_name();
        return false;
    }

    LOG(DEBUG) << "Profile with id " << profile_id << " has been added and enabled on interface "
               << get_iface_name();

    return true;
}

bool sta_wlan_hal_whm::disconnect()
{
    Endpoint endpoint;
    if (!read_status(endpoint)) {
        LOG(ERROR) << "Failed reading status for " << get_iface_name() << "! can't disconnect";
        return false;
    }

    // Return gracefully if endpoint connection_status is not connected
    if (!is_connected(endpoint.connection_status)) {
        LOG(DEBUG) << "Active profile is not connected";
        clear_conn_state();
        return true;
    }

    LOG(TRACE) << "Disconnect profile id " << endpoint.selected_profile_id
               << " on interface: " << get_iface_name();

    if (endpoint.selected_profile_id <= 0) {
        LOG(ERROR) << "Cannot disconnect connected EndPoint " << m_ep_path
                   << ": ProfileReference is empty or cannot be resolved";
        return false;
    }

    if (!remove_profile(endpoint.selected_profile_id)) {
        LOG(ERROR) << "Failed to disconnect profile " << endpoint.selected_profile_id;
        return false;
    }

    // Clear state
    clear_conn_state();

    return true;
}

bool sta_wlan_hal_whm::roam(const sMacAddr &bssid, ChannelFreqPair channel)
{
    if (!is_connected()) {
        LOG(ERROR) << get_iface_name() << " Not connected, can't roam";
        return false;
    }

    LOG(DEBUG) << "Starting asynchronous roam to BSSID " << bssid << " on channel "
               << channel.first;

    AmbiorixVariant args(AMXC_VAR_ID_HTABLE);
    args.add_child("bssid", tlvf::mac_to_string(bssid));
    // Use a single attempt to avoid starting a retry while the first association is still
    // completing. Keep the timeout below the EasyMesh 10-second steering deadline to leave time
    // for the preceding scan and Connected-event processing.
    args.add_child("tries", 1);
    args.add_child("timeoutInSec", 8);
    if (!m_ambiorix_cl.call_async(m_ep_path, "roamTo", args)) {
        LOG(ERROR) << "Failed to start asynchronous roamTo call";
        return false;
    }

    // The endpoint Connected event updates the active BSSID and channel. Returning true here only
    // means that pWHM accepted the asynchronous request.
    return true;
}

bool sta_wlan_hal_whm::get_4addr_mode()
{
    // API get_4addr_mode is not required with PWHM, see set_4addr_mode first
    // get_4addr_mode is not called in prplMesh
    // Hence no implementation is required.
    return true;
}

bool sta_wlan_hal_whm::set_4addr_mode(bool enable)
{

    // API set_4addr_mode is not required with PWHM
    // PWHM implicitly set the 4addr_mode on endpoint interface in both generic and vendor module
    // It is implicit to manage STA mac management behind repeater
    // Analysis of prplMesh code base only 4_addr_mode is set in FSM of backhaul manager
    // EState::WIRELESS_CONFIG_4ADDR_MODE (sta_wlan_hal->set_4addr_mode(true))
    // No instance of disabling of 4addr_mode exists
    // Niether the get_4addr_mode is called
    // This is set only in dwpal backend when prplMesh backhaul manager is controlling
    // the connection sequence through wpa_supplicabt and is specific to MXL target.
    // see also get_4addr_mode.
    // Hence no implementation is required.
    return true;
}

bool sta_wlan_hal_whm::set_3addr_mcast(bool enable) { return true; }

bool sta_wlan_hal_whm::unassoc_rssi_measurement(const std::string &mac, int chan,
                                                beerocks::eWiFiBandwidth bw,
                                                int vht_center_frequency, int delay,
                                                int window_size)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED";
    return true;
}

bool sta_wlan_hal_whm::reassociate()
{
    Endpoint endpoint;
    if (read_status(endpoint)) {
        if (endpoint.bssid == beerocks::net::network_utils::ZERO_MAC_STRING) {
            LOG(ERROR) << "Got zero BSSID after read status";
            return false;
        }
        update_status(endpoint);
        if (is_connected(endpoint.connection_status)) {
            LOG(TRACE) << "reassociate: - EP already connected";
            auto msg_buff = ALLOC_SMART_BUFFER(sizeof(sACTION_BACKHAUL_CONNECTED_NOTIFICATION));
            auto msg = reinterpret_cast<sACTION_BACKHAUL_CONNECTED_NOTIFICATION *>(msg_buff.get());
            LOG_IF(!msg, FATAL) << "Memory allocation failed!";
            memset(msg_buff.get(), 0, sizeof(sACTION_BACKHAUL_CONNECTED_NOTIFICATION));
            if (endpoint.peer_multi_ap_profile) {
                msg->multi_ap_profile = endpoint.peer_multi_ap_profile;
            } else if (endpoint.multi_ap_profile) {
                msg->multi_ap_profile = endpoint.multi_ap_profile;
                LOG(WARNING) << "Failed reading 'PeerMultiAPProfile' parameter, fallback to "
                             << "'MultiAPProfile'";
            } else {
                msg->multi_ap_profile = 1;
                LOG(ERROR) << "Failed reading 'PeerMultiAPProfile' and 'MultiAPProfile' "
                              "parameters!";
            }

            // Multi-AP Primary VLAN ID - Not mandatory
            if (endpoint.multi_ap_primary_vlanid) {
                msg->multi_ap_primary_vlan_id = endpoint.multi_ap_primary_vlanid;
            } else {
                msg->multi_ap_primary_vlan_id = beerocks::net::UNCONFIGURED_VLAN_ID;
            }

            msg->ap_mld_mac_addr   = get_ap_mld_mac();
            msg->bsta_mld_mac_addr = get_bsta_mld_mac();
            LOG(DEBUG) << "Filled msg buffer with ap_mld_mac =" << msg->ap_mld_mac_addr
                       << " bsta_mld_mac =" << msg->bsta_mld_mac_addr;
            event_queue_push(Event::Connected, msg_buff);
            return true;
        } else {
            LOG(TRACE) << "reassociate: - Toggle EP";
            AmbiorixVariant params(AMXC_VAR_ID_HTABLE);
            params.add_child<bool>("Enable", false);
            params.add_child<bool>("Enable", true);
            bool ret = m_ambiorix_cl.update_object(m_ep_path, params);
            if (!ret) {
                LOG(ERROR) << "Failed to toggle endpoint " << get_iface_name();
                return false;
            }
            return false;
        }
    }
    return false;
}

bool sta_wlan_hal_whm::is_connected()
{
    Endpoint endpoint;
    if (!read_status(endpoint)) {
        LOG(ERROR) << "Failed reading endpoint status for iface: " << get_iface_name();
        return false;
    }

    return is_connected(endpoint.connection_status);
}
int sta_wlan_hal_whm::get_channel() { return m_active_channel; }

std::string sta_wlan_hal_whm::get_ssid() { return m_active_ssid; }

std::string sta_wlan_hal_whm::get_bssid() { return m_active_bssid; }

std::string sta_wlan_hal_whm::get_wireless_backhaul_mac()
{
    std::string mac("");
    std::string ssid_ref, ssid_path;
    if (m_ambiorix_cl.get_param(ssid_ref, m_ep_path, "SSIDReference") &&
        m_ambiorix_cl.resolve_path(ssid_ref + ".", ssid_path)) {
        m_ambiorix_cl.get_param(mac, ssid_path, "MACAddress");
    }
    return mac;
}

bool sta_wlan_hal_whm::get_mld_link_local_mac(std::string &out_mac_str)
{
    out_mac_str.clear();
    if (m_ep_path.empty()) {
        LOG(ERROR) << "Empty m_ep_path";
        return false;
    }

    std::string ssid_ref, ssid_path;
    if (!m_ambiorix_cl.get_param(ssid_ref, m_ep_path, "SSIDReference") ||
        !m_ambiorix_cl.resolve_path(ssid_ref + ".", ssid_path) || ssid_path.empty()) {
        LOG(ERROR) << "SSIDReference get_param failed, m_ep_path=" << m_ep_path;
        return false;
    }

    if (m_ambiorix_cl.get_param(out_mac_str, ssid_path, "MLDLinkLocalMACAddress") &&
        !out_mac_str.empty() && beerocks::net::network_utils::is_valid_mac(out_mac_str)) {
        LOG(DEBUG) << "Link local MAC address retrieved successfully: " << out_mac_str;
        return true;
    }
    return false;
}

namespace {

/**
 * @brief Endpoint DPP access over Ambiorix.
 *
 * Never logs the key; never writes DPP Enable or Role.
 */
class WhmEndpointDppBus : public sta_dpp::EndpointDppBus {
public:
    /**
     * @brief Construct the bus on one EndPoint.
     *
     * @param[in] cl Ambiorix client used for every access.
     * @param[in] ep_path EndPoint object path, ending with ".".
     */
    WhmEndpointDppBus(AmbiorixClient &cl, const std::string &ep_path)
        : m_cl(cl), m_ep_path(ep_path), m_dpp_path(ep_path + "DPP.")
    {
    }

    bool read_dpp_intent(bool &enable, std::string &role) override
    {
        auto obj = m_cl.get_object(m_dpp_path);
        return obj && obj->read_child(enable, "Enable") && obj->read_child(role, "Role");
    }

    bool call_bootstrap_gen(const std::string &curve, const std::string &chan_list,
                            const std::string &key_hex, uint32_t &id) override
    {
        id = 0;
        AmbiorixVariant args(AMXC_VAR_ID_HTABLE), result;
        args.add_child("curve", curve);
        if (!chan_list.empty()) {
            args.add_child("chanlist", chan_list);
        }
        args.add_child("key", key_hex);
        // The call logs only path and method on failure, never args.
        if (!m_cl.call(m_dpp_path, "GenerateBootstrapURI", args, result)) {
            return false;
        }
        // The call returns the GeneratedURI instance index; that row holds the
        // wpa_supplicant bootstrap ID (and the URI).
        uint32_t index = 0;
        auto values    = result.read_children<AmbiorixVariantListSmartPtr>();
        if (!values || values->empty() || !values->front().get(index) || !index) {
            return false;
        }
        auto row = m_cl.get_object(m_dpp_path + "GeneratedURI." + std::to_string(index) + ".");
        return row && row->read_child(id, "ID");
    }

    bool read_generated_uri(std::vector<sta_dpp::sGeneratedUri> &entries) override
    {
        entries.clear();
        auto qrs =
            m_cl.get_object_multi<AmbiorixVariantMapSmartPtr>(m_dpp_path + "GeneratedURI.*.");
        if (!qrs) {
            return false;
        }
        for (auto const &it : *qrs) {
            sta_dpp::sGeneratedUri entry;
            if (!it.second.read_child(entry.id, "ID") || !it.second.read_child(entry.uri, "URI")) {
                // Incomplete enumeration is not proof that a URI is missing.
                entries.clear();
                return false;
            }
            entries.push_back(std::move(entry));
        }
        return true;
    }

    /**
     * @brief Find the object path of the one GeneratedURI row that holds a bootstrap ID.
     *
     * Used to call Chirp() on that row.
     *
     * @param[in] id Bootstrap ID to look for.
     * @param[out] path Row object path, empty on failure.
     * @param[out] reason Why no path was found, empty on success.
     * @return True when exactly one readable row holds the ID.
     */
    bool find_generated_uri_path(uint32_t id, std::string &path, const char *&reason)
    {
        path.clear();
        reason = "GeneratedURI unreadable";
        auto qrs =
            m_cl.get_object_multi<AmbiorixVariantMapSmartPtr>(m_dpp_path + "GeneratedURI.*.");
        if (!qrs) {
            return false;
        }
        for (auto const &it : *qrs) {
            uint32_t row_id  = 0;
            const auto index = wbapi_utils::get_object_id(it.first);
            if (index <= 0 || !it.second.read_child(row_id, "ID")) {
                path.clear();
                return false;
            }
            if (row_id != id) {
                continue;
            }
            if (!path.empty()) {
                path.clear();
                reason = "several GeneratedURI rows have the ID";
                return false;
            }
            path = m_dpp_path + "GeneratedURI." + std::to_string(index) + ".";
        }
        reason = path.empty() ? "no GeneratedURI row has the ID" : "";
        return !path.empty();
    }

private:
    AmbiorixClient &m_cl;   ///< Ambiorix client used for every access.
    std::string m_ep_path;  ///< EndPoint object path.
    std::string m_dpp_path; ///< EndPoint DPP object path.
};

/**
 * @brief EndPoint Profile table over Ambiorix.
 *
 * pWHM has no ProfileNumberOfEntries: the instances are enumerated.
 */
class WhmProfileTableBus : public sta_dpp::ProfileTableBus {
public:
    /**
     * @brief Construct the bus on the Profile table of one EndPoint.
     *
     * @param[in] cl Ambiorix client used for every access.
     * @param[in] ep_path EndPoint object path, ending with ".".
     */
    WhmProfileTableBus(AmbiorixClient &cl, const std::string &ep_path)
        : m_cl(cl), m_ep_path(ep_path)
    {
    }

    bool read_profiles(std::vector<sta_dpp::sProfileEntry> &entries) override
    {
        entries.clear();
        // No profile is an empty map; only a failed read is null.
        auto profiles = m_cl.get_object_multi<AmbiorixVariantMapSmartPtr>(m_ep_path + "Profile.*.");
        if (!profiles) {
            return false;
        }
        for (const auto &it : *profiles) {
            sta_dpp::sProfileEntry entry;
            entry.path = it.first;
            if (wbapi_utils::get_object_id(it.first) <= 0 ||
                !it.second.read_child(entry.enable, "Enable") ||
                !it.second.read_child(entry.ssid, "SSID")) {
                entries.clear();
                return false;
            }
            entries.push_back(std::move(entry));
        }
        return true;
    }

private:
    AmbiorixClient &m_cl;  ///< Ambiorix client used for every access.
    std::string m_ep_path; ///< EndPoint object path.
};

/** @brief Radio scan access for the CCE watcher. Has no stopScan on purpose. */
class WhmCceScanBus : public sta_dpp::CceScanBus {
public:
    /**
     * @brief Construct the bus on one radio.
     *
     * @param[in] cl Ambiorix client used for every access.
     * @param[in] radio_path Radio object path, ending with ".".
     */
    WhmCceScanBus(AmbiorixClient &cl, const std::string &radio_path)
        : m_cl(cl), m_radio_path(radio_path)
    {
    }

    bool read_scan_in_progress(bool &in_progress) override
    {
        auto obj = m_cl.get_object(m_radio_path + "ScanResults.");
        return obj && obj->read_child(in_progress, "ScanInProgress");
    }

    bool start_scan(const std::string &reason) override
    {
        AmbiorixVariant args(AMXC_VAR_ID_HTABLE), result;
        args.add_child("scanReason", reason);
        return m_cl.call(m_radio_path, "startScan", args, result);
    }

private:
    AmbiorixClient &m_cl;     ///< Ambiorix client used for every access.
    std::string m_radio_path; ///< Radio object path.
};

} // namespace

bool sta_wlan_hal_whm::dpp_has_enabled_profile(bool &configured)
{
    configured = false;
    if (m_ep_path.empty()) {
        return false;
    }
    WhmProfileTableBus bus(m_ambiorix_cl, m_ep_path);
    return sta_dpp::evaluate_profiles(bus, configured);
}

bool sta_wlan_hal_whm::dpp_read_preparation_state(sta_dpp::sPreparationState &state)
{
    state = {};
    if (m_ep_path.empty()) {
        return false;
    }
    auto ep = m_ambiorix_cl.get_object(m_ep_path);
    WhmEndpointDppBus bus(m_ambiorix_cl, m_ep_path);
    if (!ep || !ep->read_child(state.endpoint_enabled, "Enable") ||
        !bus.read_dpp_intent(state.dpp_enabled, state.role)) {
        return false;
    }
    return true;
}

bool sta_wlan_hal_whm::dpp_read_generated_uri(std::vector<sta_dpp::sGeneratedUri> &entries)
{
    entries.clear();
    if (m_ep_path.empty()) {
        return false;
    }
    WhmEndpointDppBus bus(m_ambiorix_cl, m_ep_path);
    return bus.read_generated_uri(entries);
}

sta_dpp::eBootstrapValidation
sta_wlan_hal_whm::dpp_validate_bootstrap(uint32_t id, const std::string &uri, std::string &reason)
{
    if (m_ep_path.empty()) {
        reason = "endpoint path unknown";
        return sta_dpp::eBootstrapValidation::UNAVAILABLE;
    }
    WhmEndpointDppBus bus(m_ambiorix_cl, m_ep_path);
    return sta_dpp::validate_bootstrap(bus, id, uri, reason);
}

bool sta_wlan_hal_whm::dpp_bootstrap_gen(const std::string &private_key_hex,
                                         const std::string &chan_list,
                                         sta_dpp::sBootstrapResult &result)
{
    if (m_ep_path.empty()) {
        result       = sta_dpp::sBootstrapResult();
        result.error = "endpoint path unknown";
        LOG(ERROR) << "dpp_bootstrap_gen: " << result.error;
        return false;
    }
    WhmEndpointDppBus bus(m_ambiorix_cl, m_ep_path);
    if (!sta_dpp::register_bootstrap(bus, private_key_hex, chan_list, result)) {
        LOG(ERROR) << "dpp_bootstrap_gen " << m_ep_path << " failed: " << result.error;
        return false;
    }
    LOG(DEBUG) << "dpp_bootstrap_gen " << m_ep_path << ": id=" << result.id
               << " uri=" << result.uri;
    return true;
}

bool sta_wlan_hal_whm::dpp_chirp(uint32_t id)
{
    if (m_ep_path.empty() || !id) {
        return false;
    }
    // Do not disturb an association or WPS run on this EndPoint.
    std::string status;
    if (m_ambiorix_cl.get_param(status, m_ep_path, "ConnectionStatus") &&
        (status == "Connected" || status == "Connecting" || status == "WPS_Pairing")) {
        LOG(DEBUG) << "DPP chirp skipped: " << m_ep_path << " is busy (ConnectionStatus=" << status
                   << ")";
        return false;
    }
    // Chirp() is a method of the GeneratedURI row; it chirps with the row's ID.
    WhmEndpointDppBus bus(m_ambiorix_cl, m_ep_path);
    std::string qr_path;
    const char *reason = "";
    if (!bus.find_generated_uri_path(id, qr_path, reason)) {
        LOG(WARNING) << "DPP chirp id=" << id << " on " << m_ep_path << ": " << reason;
        return false;
    }
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE), result;
    if (!m_ambiorix_cl.call(qr_path, "Chirp", args, result)) {
        LOG(WARNING) << "DPP Chirp id=" << id << " rejected by " << qr_path;
        return false;
    }
    bool started = false;
    auto values  = result.read_children<AmbiorixVariantListSmartPtr>();
    if (!values || values->empty() || !values->front().get(started) || !started) {
        LOG(WARNING) << "DPP Chirp id=" << id << " not started by " << qr_path;
        return false;
    }
    return true;
}

bool sta_wlan_hal_whm::dpp_chirp_stop()
{
    if (m_ep_path.empty()) {
        return false;
    }
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE), result;
    if (!m_ambiorix_cl.call(m_ep_path + "DPP.", "StopActiveChirp", args, result)) {
        LOG(WARNING) << "DPP StopActiveChirp rejected by " << m_ep_path;
        return false;
    }
    bool stopped = false;
    auto values  = result.read_children<AmbiorixVariantListSmartPtr>();
    if (!values || values->empty() || !values->front().get(stopped) || !stopped) {
        LOG(WARNING) << "DPP StopActiveChirp failed on " << m_ep_path;
        return false;
    }
    return true;
}

bool sta_wlan_hal_whm::request_dpp_cce_scan()
{
    if (m_radio_path.empty()) {
        return false;
    }
    // m_scan_active is only read, never set: the regular scan flow keeps its own state.
    WhmCceScanBus bus(m_ambiorix_cl, m_radio_path);
    auto outcome = sta_dpp::request_cce_scan(bus, m_scan_active);
    if (outcome == sta_dpp::eCceScanRequest::STARTED) {
        // A refusal keeps the flag: an earlier watcher scan may still run.
        m_dpp_cce_scan_pending = true;
    }
    if (outcome == sta_dpp::eCceScanRequest::START_FAILED) {
        LOG(WARNING) << "DPP CCE scan request on " << m_radio_path << ": "
                     << sta_dpp::cce_scan_request_name(outcome);
    } else {
        LOG(DEBUG) << "DPP CCE scan request on " << m_radio_path << ": "
                   << sta_dpp::cce_scan_request_name(outcome);
    }
    return outcome == sta_dpp::eCceScanRequest::STARTED;
}

bool sta_wlan_hal_whm::enable_disable_ep(bool enable)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED";
    return true;
}

std::string sta_wlan_hal_whm::resolve_bstamld_path(int8_t mld_unit)
{
    if (mld_unit <= beerocks::DISABLED_MLDUNIT) {
        LOG(ERROR) << "MLDUnit is less than the DISABLED_MLDUNIT" << mld_unit;
        return {};
    }
    std::string stamld_path;
    const std::string search = wbapi_utils::search_path_stamld_by_mldid(mld_unit);

    if (!m_ambiorix_cl.resolve_path(search, stamld_path) || stamld_path.empty()) {
        LOG(DEBUG) << "resolve_bstamld_path: no object for MLDID " << static_cast<int>(mld_unit);
        return {};
    }
    return stamld_path;
}

sMacAddr sta_wlan_hal_whm::get_bsta_mld_mac()
{
    const std::string bstamld_path = resolve_bstamld_path(m_mld_unit);
    if (bstamld_path.empty()) {
        LOG(ERROR) << " Empty bstamld_path, returning ZERO_MAC";
        return beerocks::net::network_utils::ZERO_MAC;
    }

    std::string mac_str;
    if (!m_ambiorix_cl.get_param(mac_str, bstamld_path, "MLDMACAddress") || mac_str.empty() ||
        mac_str == beerocks::net::network_utils::ZERO_MAC_STRING ||
        !beerocks::net::network_utils::is_valid_mac(mac_str)) {
        LOG(ERROR) << " Failed to get bstamld mac";
        return beerocks::net::network_utils::ZERO_MAC;
    }

    return tlvf::mac_from_string(mac_str);
}

sMacAddr sta_wlan_hal_whm::get_ap_mld_mac()
{
    const std::string bstamld_path = resolve_bstamld_path(m_mld_unit);
    if (bstamld_path.empty()) {
        LOG(ERROR) << " Empty bstamld_path, returning ZERO_MAC";
        return beerocks::net::network_utils::ZERO_MAC;
    }

    std::string mac_str;
    if (!m_ambiorix_cl.get_param(mac_str, bstamld_path, "BSSID") || mac_str.empty() ||
        mac_str == beerocks::net::network_utils::ZERO_MAC_STRING ||
        !beerocks::net::network_utils::is_valid_mac(mac_str)) {
        LOG(ERROR) << " Failed to get apmld mac";
        return beerocks::net::network_utils::ZERO_MAC;
    }

    return tlvf::mac_from_string(mac_str);
}

bool sta_wlan_hal_whm::update_status()
{
    Endpoint endpoint;
    if (!read_status(endpoint)) {
        LOG(ERROR) << "Failed reading endpoint status for iface: " << get_iface_name();
        return false;
    }
    update_status(endpoint);

    return true;
}

int sta_wlan_hal_whm::add_profile(const std::string &alias)
{
    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].Profile+
    std::string profiles_path = m_ep_path + "Profile.";
    int profile_id            = -1;
    AmbiorixVariant obj_data(AMXC_VAR_ID_HTABLE);
    obj_data.add_child("Alias", alias);
    bool ret = m_ambiorix_cl.add_instance(profiles_path, obj_data, profile_id);
    if (!ret) {
        LOG(ERROR) << "Failed to add profile instance " << get_iface_name();
    }
    return profile_id;
}

int sta_wlan_hal_whm::find_profile_by_alias(const std::string &alias)
{
    std::string profile_find_path = m_ep_path + "Profile.[Alias == '" + alias + "'].";
    int profile_id                = -1;
    std::string profile_path;
    m_ambiorix_cl.resolve_path(profile_find_path, profile_path);
    if (!profile_path.empty()) {
        profile_id = wbapi_utils::get_object_id(profile_path);
    }
    return profile_id;
}

bool sta_wlan_hal_whm::remove_profile(int profile_id)
{
    // Path example: Device.WiFi.EndPoint.1.Profile.2.
    return m_ambiorix_cl.remove_instances(m_ep_path + "Profile." + std::to_string(profile_id) +
                                          ".");
}

bool sta_wlan_hal_whm::clear_persistent_profiles()
{
    if (m_ep_path.empty()) {
        LOG(ERROR) << "Cannot clear profiles: endpoint path is empty for " << get_iface_name();
        return false;
    }

    std::vector<std::string> profile_paths;
    m_ambiorix_cl.resolve_path_multi(m_ep_path + "Profile.*", profile_paths);

    bool success = true;
    for (const auto &profile_path : profile_paths) {
        if (wbapi_utils::get_object_id(profile_path) <= 0) {
            LOG(ERROR) << "Not a profile instance path: " << profile_path;
            success = false;
            continue;
        }

        LOG(DEBUG) << "Removing persistent profile " << profile_path;
        success = m_ambiorix_cl.remove_instances(profile_path) && success;
    }

    return success;
}

bool sta_wlan_hal_whm::set_profile_params(const Profile &profile)
{
    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].Profile.1.
    std::string profile_path = m_ep_path + "Profile." + std::to_string(profile.id) + ".";
    AmbiorixVariant params(AMXC_VAR_ID_HTABLE);

    // Set SSID
    params.add_child("SSID", profile.ssid);
    bool ret = m_ambiorix_cl.update_object(profile_path, params);
    if (!ret) {
        LOG(ERROR) << "Failed setting alias or ssid on interface " << get_iface_name();
        return false;
    }

    // Set BSSID : optional
    if (!profile.bssid.empty()) {
        params.set_type(AMXC_VAR_ID_HTABLE);
        params.add_child("ForceBSSID", profile.bssid);
        ret = m_ambiorix_cl.update_object(profile_path, params);
        if (!ret) {
            LOG(ERROR) << "Failed setting bssid on interface " << get_iface_name();
            return false;
        }
    } else {
        // The profile is reused by alias: clear a ForceBSSID left by an earlier connect.
        // pwhm treats an empty ForceBSSID as no forced BSSID.
        params.set_type(AMXC_VAR_ID_HTABLE);
        params.add_child("ForceBSSID", std::string());
        if (!m_ambiorix_cl.update_object(profile_path, params)) {
            LOG(WARNING) << "Failed clearing ForceBSSID on interface " << get_iface_name();
        }
    }

    // Optional: set channel : not supported by pwhm

    // Set Security
    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].Profile.1.Security.
    std::string profile_security_path = profile_path + "Security.";

    // Configure Profile.Security object
    params.set_type(AMXC_VAR_ID_HTABLE);
    std::string mode_enabled = "WPA3-Personal-Transition";
    std::string mfp_config   = "Optional";
    if (profile.apply_sec) {
        // DPP-only path (Profile::apply_sec): store the security mode from the DPP
        // Configuration Object, so a WPA3-only network stays WPA3-only.
        // WPS and connect() do not set apply_sec and keep the hardcoded values above:
        // WPS can report WPA2-WPA3-Personal, which maps to WiFiSec::Invalid.
        // General fix: pwhm_488_wpa3_profile_sec_followup.md.
        switch (profile.sec) {
        case WiFiSec::WPA3_PSK:
            mode_enabled = "WPA3-Personal";
            mfp_config   = "Required";
            break;
        case WiFiSec::WPA2_PSK:      // WPA2-only: store as Transition so the profile
        case WiFiSec::WPA2_WPA3_PSK: // still works if the AP moves to WPA3 later.
            break;
        default:
            LOG(WARNING) << "DPP profile: unsupported security " << profile.sec << ", using "
                         << mode_enabled;
            break;
        }
    }
    params.add_child("ModeEnabled", mode_enabled);
    params.add_child("KeyPassphrase", profile.pass);
    params.add_child("SAEPassphrase", profile.pass);
    params.add_child("MFPConfig", mfp_config);
    ret = m_ambiorix_cl.update_object(profile_security_path, params);
    if (!ret) {
        LOG(ERROR) << "Failed setting security params on interface " << get_iface_name();
        return false;
    }

    // Optional: set hidden-ssid: not supported by pwhm

    // mem_only_psk not supported by pwhm

    return true;
}

bool sta_wlan_hal_whm::enable_profile(int profile_id)
{
    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].Profile.1.
    std::string profile_path = m_ep_path + "Profile." + std::to_string(profile_id) + ".";
    AmbiorixVariant params(AMXC_VAR_ID_HTABLE);
    params.add_child<bool>("Enable", true);
    bool ret = m_ambiorix_cl.update_object(profile_path, params);
    if (!ret) {
        LOG(ERROR) << "Failed to enable profile " << get_iface_name();
        return false;
    }

    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].
    std::string profile_ref;
    if (!m_ambiorix_cl.resolve_path(profile_path, profile_ref)) {
        LOG(ERROR) << "Failed to resolve profile path: " << profile_path;
        return false;
    } else {
        LOG(DEBUG) << "Resolved profile path: " << profile_path
                   << " -> profile_ref: " << profile_ref;
    }

    // TODO: Handle pWHM DM Radio/SSID/ProfileReferences (PPM-3533)
    constexpr const char *device_prefix = "Device.";
    if (profile_ref.rfind(device_prefix, 0) == 0) {
        profile_ref.erase(0, strlen(device_prefix));
        LOG(DEBUG) << "Stripped Device prefix, new profile_ref: " << profile_ref;
    }

    params.set_type(AMXC_VAR_ID_HTABLE);
    ret = params.add_child("ProfileReference", profile_ref);
    if (!ret) {
        LOG(ERROR) << "Failed to add ProfileReference " << get_iface_name();
    }

    ret = m_ambiorix_cl.update_object(m_ep_path, params);
    if (!ret) {
        LOG(ERROR) << "Failed to set profile preference " << get_iface_name();
        return false;
    } else {
        LOG(DEBUG) << "set ProfileReference: " << profile_ref << " as profile reference for "
                   << get_iface_name();
    }

    return true;
}

bool sta_wlan_hal_whm::read_status(Endpoint &endpoint)
{
    // Path example: WiFi.EndPoint.[IntfName == 'wlan0'].
    auto ep_obj = m_ambiorix_cl.get_object(m_ep_path);
    if (!ep_obj) {
        LOG(ERROR) << "failed to get endpoint object";
        return false;
    }

    ep_obj->read_child(endpoint.connection_status, "ConnectionStatus");
    ep_obj->read_child(endpoint.multi_ap_profile, "MultiAPProfile");
    ep_obj->read_child(endpoint.peer_multi_ap_profile, "PeerMultiAPProfile");
    ep_obj->read_child(endpoint.multi_ap_primary_vlanid, "MultiAPVlanId");

    auto ssid_obj = m_ambiorix_cl.get_object(wbapi_utils::get_path_ssid_reference(*ep_obj));
    if (!ssid_obj) {
        LOG(ERROR) << "failed to get ssid object from endpoint " << m_ep_path;
        return false;
    }

    ssid_obj->read_child(endpoint.bssid, "BSSID");
    ssid_obj->read_child(endpoint.ssid, "SSID");

    if (m_radio_path.empty() ||
        !m_ambiorix_cl.get_param(endpoint.channel, m_radio_path, "Channel")) {
        LOG(WARNING) << "failed to update radio channel from: " << m_radio_path;
        return false;
    }

    std::string profile_ref, profile_path;
    ep_obj->read_child(profile_ref, "ProfileReference");
    if (!profile_ref.empty()) {
        if (!m_ambiorix_cl.resolve_path(profile_ref + ".", profile_path)) {
            LOG(WARNING) << "Failed to resolve EndPoint ProfileReference " << profile_ref;
        } else {
            endpoint.selected_profile_id = wbapi_utils::get_object_id(profile_path);
        }
    }

    return true;
}

void sta_wlan_hal_whm::update_status(const Endpoint &endpoint)
{
    m_active_bssid             = endpoint.bssid;
    m_active_ssid              = endpoint.ssid;
    m_active_connection_status = endpoint.connection_status;
    m_active_channel           = endpoint.channel;

    LOG(DEBUG) << "active_bssid= " << m_active_bssid << ", active_channel= " << m_active_channel
               << ", active_ssid= " << m_active_ssid;
}

void sta_wlan_hal_whm::clear_conn_state()
{
    // Clear state
    m_active_ssid              = "";
    m_active_bssid             = "";
    m_active_pass              = "";
    m_active_connection_status = "";
    m_active_channel           = 0;
}

bool sta_wlan_hal_whm::is_connected(const std::string &status)
{
    return (status.compare("Connected") == 0);
}

bool sta_wlan_hal_whm::update_wps_connection_status(const std::string &status)
{
    static const std::unordered_map<std::string, eWpsConnectionStatus> status_map = {
        {"Disabled", eWpsConnectionStatus::eDisabled},
        {"Idle", eWpsConnectionStatus::eIdle},
        {"Discovering", eWpsConnectionStatus::eDiscovering},
        {"Connecting", eWpsConnectionStatus::eConnecting},
        {"WPS_Pairing", eWpsConnectionStatus::eWPS_Pairing},
        {"WPS_PairingDone", eWpsConnectionStatus::eWPS_PairingDone},
        {"Connected", eWpsConnectionStatus::eConnected},
        {"Disconnected", eWpsConnectionStatus::eDisconnected},
        {"Error", eWpsConnectionStatus::eError},
        {"Error_Misconfigured", eWpsConnectionStatus::eError_Misconfigured}};

    auto it = status_map.find(status);
    if (it == status_map.end()) {
        LOG(ERROR) << "Unkown connection status : " << status;
        return false;
    }

    m_current_connection_status = it->second;
    return true;
}

std::string sta_wlan_hal_whm::connection_status_to_string() const
{
    switch (m_current_connection_status) {
    case eWpsConnectionStatus::eDisabled:
        return "Disabled";
    case eWpsConnectionStatus::eIdle:
        return "Idle";
    case eWpsConnectionStatus::eDiscovering:
        return "Discovering";
    case eWpsConnectionStatus::eConnecting:
        return "Connecting";
    case eWpsConnectionStatus::eWPS_Pairing:
        return "WPS_Pairing";
    case eWpsConnectionStatus::eWPS_PairingDone:
        return "WPS_PairingDone";
    case eWpsConnectionStatus::eConnected:
        return "Connected";
    case eWpsConnectionStatus::eDisconnected:
        return "Disconnected";
    case eWpsConnectionStatus::eError:
        return "Error";
    case eWpsConnectionStatus::eError_Misconfigured:
        return "Error_Misconfigured";
    }
    return "Unknown";
}

void sta_wlan_hal_whm::emit_affiliated_link_status(bool connected)
{
    auto buff = ALLOC_SMART_BUFFER(sizeof(bwl::sACTION_BACKHAUL_UPDATE_MLD_MAC_NOTIFICATION));
    auto *msg = reinterpret_cast<bwl::sACTION_BACKHAUL_UPDATE_MLD_MAC_NOTIFICATION *>(buff.get());
    LOG_IF(!msg, FATAL) << "alloc failed";
    std::memset(buff.get(), 0, sizeof(*msg));

    msg->ruid = tlvf::mac_from_string(get_radio_mac());

    if (connected) {
        std::string local_mac;
        if (!get_mld_link_local_mac(local_mac)) {
            LOG(DEBUG) << "no local link MAC yet";
            event_queue_push(bwl::sta_wlan_hal::Event::Affiliated_Link_Connected, buff);
            return;
        }
        msg->affiliated_mac_address = tlvf::mac_from_string(local_mac);
        msg->ap_mld_mac_address     = get_ap_mld_mac();
        msg->bsta_mld_mac_address   = get_bsta_mld_mac();
    } else {
        msg->affiliated_mac_address = beerocks::net::network_utils::ZERO_MAC;
        msg->ap_mld_mac_address     = beerocks::net::network_utils::ZERO_MAC;
        msg->bsta_mld_mac_address   = beerocks::net::network_utils::ZERO_MAC;
    }
    LOG(DEBUG) << "Filled msg buffer with ruid=" << msg->ruid
               << " local_link_mac=" << msg->affiliated_mac_address
               << " ap_mld_mac=" << msg->ap_mld_mac_address
               << " bsta_mld_mac=" << msg->bsta_mld_mac_address;
    event_queue_push(bwl::sta_wlan_hal::Event::Affiliated_Link_Connected, buff);
}

bool sta_wlan_hal_whm::process_ep_event(const std::string &interface, const std::string &key,
                                        const AmbiorixVariant *new_value)
{
    if (key == "ConnectionStatus") {
        std::string new_status = new_value->get<std::string>();

        LOG(DEBUG) << "process_ep_event: iface: " << interface << " current status: "
                   << connection_status_to_string() << "-> new status: " << new_status;

        if (new_status.empty()) {
            LOG(ERROR) << "Empty new_status !";
            return true;
        }
        if (is_connected(new_status)) {
            Endpoint endpoint;
            if (!read_status(endpoint)) {
                LOG(ERROR) << "Failed reading connection status for iface: " << get_iface_name();
                update_wps_connection_status(new_status);
                return false;
            } else if (endpoint.bssid == beerocks::net::network_utils::ZERO_MAC_STRING) {
                LOG(ERROR) << "Got zero BSSID after read status";
                update_wps_connection_status(new_status);
                return false;
            }
            update_status(endpoint);

            LOG(DEBUG) << get_iface_name() << " - Connected: bssid = " << m_active_bssid
                       << ", channel = " << m_active_channel;
            auto msg_buff = ALLOC_SMART_BUFFER(sizeof(sACTION_BACKHAUL_CONNECTED_NOTIFICATION));
            auto msg = reinterpret_cast<sACTION_BACKHAUL_CONNECTED_NOTIFICATION *>(msg_buff.get());
            LOG_IF(!msg, FATAL) << "Memory allocation failed!";
            memset(msg_buff.get(), 0, sizeof(sACTION_BACKHAUL_CONNECTED_NOTIFICATION));
            if (endpoint.peer_multi_ap_profile) {
                msg->multi_ap_profile = endpoint.peer_multi_ap_profile;
            } else if (endpoint.multi_ap_profile) {
                msg->multi_ap_profile = endpoint.multi_ap_profile;
                LOG(WARNING) << "Failed reading 'PeerMultiAPProfile' parameter, fallback to "
                             << "'MultiAPProfile'";
            } else {
                msg->multi_ap_profile = 1;
                LOG(ERROR) << "Failed reading 'PeerMultiAPProfile' and 'MultiAPProfile' "
                              "parameters!";
            }

            // Multi-AP Primary VLAN ID - Not mandatory
            if (endpoint.multi_ap_primary_vlanid) {
                msg->multi_ap_primary_vlan_id = endpoint.multi_ap_primary_vlanid;
            } else {
                msg->multi_ap_primary_vlan_id = beerocks::net::UNCONFIGURED_VLAN_ID;
            }

            msg->ap_mld_mac_addr   = get_ap_mld_mac();
            msg->bsta_mld_mac_addr = get_bsta_mld_mac();
            LOG(DEBUG) << "Filled msg buffer with ap_mld_mac =" << msg->ap_mld_mac_addr
                       << " bsta_mld_mac =" << msg->bsta_mld_mac_addr;
            event_queue_push(Event::Connected, msg_buff);

            // Push affiliated link change
            if (m_mld_unit > beerocks::DISABLED_MLDUNIT) {
                emit_affiliated_link_status(true);
            }
        } else if (m_current_connection_status == eWpsConnectionStatus::eConnected) {
            auto msg_buff =
                ALLOC_SMART_BUFFER(sizeof(sACTION_BACKHAUL_DISCONNECT_REASON_NOTIFICATION));
            auto msg =
                reinterpret_cast<sACTION_BACKHAUL_DISCONNECT_REASON_NOTIFICATION *>(msg_buff.get());
            LOG_IF(!msg, FATAL) << "Memory allocation failed!";
            memset(msg_buff.get(), 0, sizeof(sACTION_BACKHAUL_DISCONNECT_REASON_NOTIFICATION));
            LOG(DEBUG) << get_iface_name() << " - Disconnected: bssid = " << m_active_bssid
                       << ", channel = " << m_active_channel;
            // TODO: Disconnect reason is not supported by whm, set to UNSPECIFIED_REASON 1: PPM-2416
            msg->disconnect_reason = 1;
            msg->bssid             = tlvf::mac_from_string(m_active_bssid);
            clear_conn_state();
            event_queue_push(Event::Disconnected, msg_buff);

            if (m_mld_unit > beerocks::DISABLED_MLDUNIT) {
                emit_affiliated_link_status(false);
            }
        }
        update_wps_connection_status(new_status);
    } else if (key == "MultiAPVlanId") {
        Endpoint endpoint;
        if (!read_status(endpoint)) {
            LOG(ERROR) << "Failed reading Endpoint status after MultiAPVlanId change on iface: "
                       << interface;
            return false;
        }
        if (!is_connected(endpoint.connection_status)) {
            LOG(DEBUG) << "Ignoring MultiAPVlanId change on disconnected iface: " << interface;
            return true;
        }

        auto msg_buff =
            ALLOC_SMART_BUFFER(sizeof(sACTION_BACKHAUL_PRIMARY_VLAN_ID_CHANGED_NOTIFICATION));
        auto msg = reinterpret_cast<sACTION_BACKHAUL_PRIMARY_VLAN_ID_CHANGED_NOTIFICATION *>(
            msg_buff.get());
        msg->multi_ap_primary_vlan_id = endpoint.multi_ap_primary_vlanid;
        event_queue_push(Event::Primary_VLAN_ID_Changed, msg_buff);
    }
    return true;
}

bool sta_wlan_hal_whm::process_ep_wps_event(const std::string &interface,
                                            const AmbiorixVariant *data)
{
    std::string reason;
    data->read_child(reason, "reason");
    if (reason.empty()) {
        return true;
    }

    LOG(INFO) << "WPS end, interface: " << interface << ", reason: " << reason;

    if (reason == "Success") {
        std::string ssid, key, mode;
        data->read_child(ssid, "SSID");
        data->read_child(key, "KeyPassPhrase");
        data->read_child(mode, "securitymode");
        if (ssid.empty() || key.empty() || mode.empty()) {
            return false;
        }

        WiFiSec sec     = utils_wlan_hal_whm::security_type_from_string(mode);
        Profile profile = {
            .id           = -1,
            .alias        = "WPS",
            .ssid         = ssid,
            .bssid        = "", // will be set in process_ep_event
            .sec          = sec,
            .mem_only_psk = false,
            .pass         = key,
            .hidden_ssid  = false,
        };
        return set_profile(profile);
    }

    return true;
}

bool sta_wlan_hal_whm::process_ep_dpp_creds_event(const std::string &interface,
                                                  const AmbiorixVariant *data)
{
    std::string ssid, key, mode;
    data->read_child(ssid, "SSID");
    data->read_child(key, "KeyPassPhrase");
    data->read_child(mode, "securitymode");
    WiFiSec sec = utils_wlan_hal_whm::security_type_from_string(mode);
    if (ssid.empty() || key.empty() || sec == WiFiSec::Invalid) {
        LOG(ERROR) << "DPP credentials ignored, interface: " << interface << ", SSID: " << ssid
                   << ", securitymode: " << mode << ", key " << (key.empty() ? "missing" : "set");
        std::fill(key.begin(), key.end(), '\0');
        key.clear();
        return false;
    }

    LOG(INFO) << "DPP credentials received, interface: " << interface << ", SSID: " << ssid
              << ", securitymode: " << mode;

    // DPP-only: use the security mode from the DPP Configuration Object
    // (DPP-CONFOBJ-AKM), so a WPA3-only network is not stored as Transition.
    Profile profile = {
        .id           = -1,
        .alias        = "DPP",
        .ssid         = ssid,
        .bssid        = "", // will be set in process_ep_event
        .sec          = sec,
        .mem_only_psk = false,
        .pass         = key,
        .hidden_ssid  = false,
    };
    profile.apply_sec = true; // DPP-only, see Profile::apply_sec
    bool ok           = set_profile(profile);
    // std::string::clear() does not wipe heap bytes: zero them first (best effort,
    // the bus variant still held a copy).
    std::fill(key.begin(), key.end(), '\0');
    key.clear();
    std::fill(profile.pass.begin(), profile.pass.end(), '\0');
    profile.pass.clear();
    if (!ok) {
        LOG(ERROR) << "DPP: set_profile() failed for SSID " << ssid;
    }
    return ok;
}

bool sta_wlan_hal_whm::clear_non_associated_devices()
{
    std::string nasta_monitor_path = m_radio_path + "NaStaMonitor";
    AmbiorixVariant result;
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE);
    if (!m_ambiorix_cl.call(nasta_monitor_path, "clearNonAssociatedDevices", args, result)) {
        LOG(ERROR) << " remote function call clearNonAssociatedDevices for object "
                   << nasta_monitor_path << " Failed!";
        return false;
    }
    return true;
}

bool sta_wlan_hal_whm::update_mld_mode(uint8_t mld_mode)
{
    if (m_ep_path.empty()) {
        LOG(INFO) << "Empty endpoint path for iface " << get_iface_name();
        return false;
    }

    std::string ssid_ref, ssid_path;
    if (!m_ambiorix_cl.get_param(ssid_ref, m_ep_path, "SSIDReference") ||
        !m_ambiorix_cl.resolve_path(ssid_ref + ".", ssid_path) || ssid_path.empty()) {
        return false;
    }

    int8_t mld_id = DISABLED_MLDUNIT;
    if (!m_ambiorix_cl.get_param(mld_id, ssid_path, "MLDUnit")) {
        LOG(ERROR) << "update_mld_mode: Failed to read MLDUnit for SSID: \"" << ssid_ref;
        return false;
    }

    if (mld_id <= DISABLED_MLDUNIT) {
        LOG(DEBUG) << "update_mld_mode: MLDUnit disabled for SSID: \"" << ssid_ref
                   << "\", skip pushing bSTAMLDConfig";
        return true;
    }

    std::string stamld_path;
    std::string stamld_search = wbapi_utils::search_path_stamld_by_mldid(mld_id);

    if (!m_ambiorix_cl.resolve_path(stamld_search, stamld_path) || stamld_path.empty()) {
        LOG(ERROR) << "update_mld_mode: Failed to resolve bSTAMLD path for mld_id: "
                   << static_cast<int>(mld_id);
        return false;
    }

    bool str_enabled   = (mld_mode & beerocks::MLO_MODE_STR);
    bool nstr_enabled  = (mld_mode & beerocks::MLO_MODE_NSTR);
    bool emlsr_enabled = (mld_mode & beerocks::MLO_MODE_EMLSR);
    bool emlmr_enabled = (mld_mode & beerocks::MLO_MODE_EMLMR);

    AmbiorixVariant stamld_config(AMXC_VAR_ID_HTABLE);
    stamld_config.add_child("STREnabled", str_enabled);
    stamld_config.add_child("NSTREnabled", nstr_enabled);
    stamld_config.add_child("EMLSREnabled", emlsr_enabled);
    stamld_config.add_child("EMLMREnabled", emlmr_enabled);

    std::string stamld_config_path = stamld_path + "bSTAMLDConfig.";

    if (!m_ambiorix_cl.update_object(stamld_config_path, stamld_config)) {
        LOG(ERROR) << "update_mld_mode: Failed to update bSTAMLDConfig for SSID: \"" << ssid_ref
                   << "\", mld_id: " << static_cast<int>(mld_id)
                   << ", path: " << stamld_config_path;
        return false;
    }

    LOG(INFO) << "update_mld_mode: Successfully updated bSTAMLDConfig for SSID: \"" << ssid_ref
              << "\", mld_id: " << static_cast<int>(mld_id) << ", STR=" << str_enabled
              << ", NSTR=" << nstr_enabled << ", EMLSR=" << emlsr_enabled
              << ", EMLMR=" << emlmr_enabled;

    return true;
}

bool sta_wlan_hal_whm::update_mld_unit(int8_t mld_unit)
{
    if (m_ep_path.empty()) {
        LOG(INFO) << "Empty endpoint path for iface " << get_iface_name();
        return false;
    }

    std::string ssid_ref, ssid_path;
    if (!m_ambiorix_cl.get_param(ssid_ref, m_ep_path, "SSIDReference") ||
        !m_ambiorix_cl.resolve_path(ssid_ref + ".", ssid_path) || ssid_path.empty()) {
        return false;
    }

    AmbiorixVariant params(AMXC_VAR_ID_HTABLE);
    if (!params.add_child("MLDUnit", mld_unit)) {
        LOG(ERROR) << "Failed to build update params for " << ssid_path;
        return false;
    }

    if (!m_ambiorix_cl.update_object(ssid_path, params)) {
        LOG(ERROR) << "Failed to set MLDUnit=" << static_cast<int>(mld_unit) << " on " << ssid_path;
        return false;
    }
    m_mld_unit = mld_unit;

    if (is_connected() && m_mld_unit > beerocks::DISABLED_MLDUNIT) {
        emit_affiliated_link_status(true);
    }

    LOG(INFO) << " Successfully updated MLDUnit for bSTA, " << static_cast<int>(mld_unit)
              << " SSID: " << ssid_ref << ", Endpoint DM: " << m_ep_path;
    return true;
}

} // namespace whm

std::shared_ptr<sta_wlan_hal> sta_wlan_hal_create(const std::string &iface_name,
                                                  base_wlan_hal::hal_event_cb_t callback,
                                                  const bwl::hal_conf_t &hal_conf)
{
    return std::make_shared<whm::sta_wlan_hal_whm>(iface_name, callback, hal_conf);
}

} // namespace bwl
