/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "base_wlan_hal_whm.h"

#include <bcl/beerocks_defines.h>
#include <bcl/beerocks_string_utils.h>
#include <bcl/beerocks_utils.h>
#include <bcl/network/network_utils.h>
#include <bcl/son/son_wireless_utils.h>
#include <bwl/key_value_parser.h>
#include <bwl/nl80211_client_factory.h>

#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <easylogging++.h>

extern "C" {
#include <libubox/utils.h>
}

using namespace beerocks;
using namespace wbapi;

namespace {

std::map<uint32_t, std::vector<beerocks::eWiFiBandwidth>>
get_applicable_bandwidths_per_channel(const std::string &radio_path,
                                      beerocks::wbapi::AmbiorixClient &ambiorix_cl)
{
    std::map<uint32_t, std::vector<beerocks::eWiFiBandwidth>> applicable_bandwidths_per_channel;
    AmbiorixVariant args;
    AmbiorixVariant return_value;
    bool result =
        ambiorix_cl.call(radio_path, "getApplicableBandwidthPerChannel", args, return_value);
    if (!result) {
        LOG(ERROR) << "Failed to call getApplicableBandwidthPerChannel";
        return {};
    }

    AmbiorixVariantListSmartPtr return_list;
    result = return_value.get_children(return_list, false);
    if (!result || return_list->size() != 1) {
        LOG(ERROR) << "Failed to read value returned by "
                      "getApplicableChannelBandwidthsPerChannel";
        return {};
    }

    AmbiorixVariantListSmartPtr channel_bandwith_list;
    result = return_list->at(0).get_children(channel_bandwith_list, false);
    if (!result) {
        LOG(ERROR) << "Failed to read value returned by "
                      "getApplicableChannelBandwidthsPerChannel";
        return {};
    }

    for (auto i : *channel_bandwith_list) {
        uint32_t channel;
        i.read_child(channel, "channel");
        std::string bandwidths_str;
        i.read_child(bandwidths_str, "bandwidths");
        auto bandwidths = beerocks::string_utils::str_split(bandwidths_str, ',');
        for (const auto &b : bandwidths) {
            applicable_bandwidths_per_channel[channel].push_back(
                wbapi_utils::bandwith_from_string(b));
        }
    }

    return applicable_bandwidths_per_channel;
}

// SupportedOperatingChannelBandwidth stores all possible bandwidths without
// specifying which channels support which bandwidths. For example 5g channels
// 132, 136, 140, and 144 do not support 160 MHz bandwidth,
// even though it is a valid value for other channels.
// Because we use a Cartesian product to generate configurations, even
// valid configuration can result in errors. To prevent this, we add an exception
// for these channels.
bool is_exception_channel(beerocks::eFreqType freq, uint32_t channel,
                          beerocks::eWiFiBandwidth bandwidth)
{
    switch (freq) {
    case beerocks::eFreqType::FREQ_5G:
        return bandwidth == beerocks::eWiFiBandwidth::BANDWIDTH_160 &&
               (channel == 132 || channel == 136 || channel == 140 || channel == 144);

    case beerocks::eFreqType::FREQ_6G: {
        switch (bandwidth) {
        case beerocks::eWiFiBandwidth::BANDWIDTH_40:
            return channel == 233;
        case beerocks::eWiFiBandwidth::BANDWIDTH_80:
        case beerocks::eWiFiBandwidth::BANDWIDTH_80_80:
        case beerocks::eWiFiBandwidth::BANDWIDTH_160:
            return channel == 225 || channel == 229 || channel == 233;
        case beerocks::eWiFiBandwidth::BANDWIDTH_320_1:
            return channel == 193 || channel == 197 || channel == 201 || channel == 205 ||
                   channel == 209 || channel == 213 || channel == 217 || channel == 221 ||
                   channel == 225 || channel == 229 || channel == 233;
        case beerocks::eWiFiBandwidth::BANDWIDTH_320_2:
            return channel == 1 || channel == 5 || channel == 9 || channel == 13 || channel == 17 ||
                   channel == 21 || channel == 25 || channel == 29 || channel == 225 ||
                   channel == 229 || channel == 233;

        default:
            return false;
        }
    }
    default:
        return false;
    }
}

} // namespace

namespace bwl {
namespace whm {

base_wlan_hal_whm::base_wlan_hal_whm(HALType type, const std::string &iface_name,
                                     hal_event_cb_t callback, const hal_conf_t &hal_conf)
    : base_wlan_hal(type, iface_name, IfaceType::Intel, callback, hal_conf),
      beerocks::beerocks_fsm<whm_fsm_state, whm_fsm_event>(whm_fsm_state::Delay),
      m_iso_nl80211_client(nl80211_client_factory::create_instance())
{

    // TODO: PPM-4425 remove this special case once the DPP relay leaves bwl.
    // Slave (global DPP relay): no Radio; its bus is connected lazily in init_dpp_relay().
    if (type == HALType::Slave) {
        return;
    }

    LOG_IF(!m_ambiorix_cl.connect(AMBIORIX_USP_BACKEND_PATH, AMBIORIX_PWHM_USP_BACKEND_URI), FATAL)
        << "Unable to connect to the ambiorix backend!";

    m_fds_ext_events.clear();
    m_ambiorix_cl.resolve_path(wbapi_utils::search_path_radio_by_iface(iface_name), m_radio_path);

    LOG(DEBUG) << "init base_wlan_hal_whm for " << m_radio_path;
    get_radio_mac();
    refresh_radio_info();
    refresh_radio_capabilities();

    // Initialize the FSM
    fsm_setup();
}

base_wlan_hal_whm::~base_wlan_hal_whm() { base_wlan_hal_whm::detach(); }

void base_wlan_hal_whm::subscribe_to_radio_events()
{
    // subscribe to radio wpaCtrlEvents notifications
    auto wpaCtrl_Event_handler         = std::make_shared<sAmbiorixEventHandler>();
    wpaCtrl_Event_handler->event_type  = AMX_CL_WPA_CTRL_EVT;
    wpaCtrl_Event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string data;
        if (!event_data || !event_data.read_child(data, "eventData")) {
            return;
        }
        process_wpa_ctrl_event(event_data);
    };
    std::string wpaCtrl_filter =
        "(path matches '" + m_radio_path + "$') && (notification == '" + AMX_CL_WPA_CTRL_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(m_radio_path, wpaCtrl_Event_handler, wpaCtrl_filter);

    // subscribe to the WiFi.Radio.iface_name.Status
    auto event_handler        = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type = AMX_CL_OBJECT_CHANGED_EVT;

    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        auto parameters = event_data.find_child("parameters");
        if (!parameters || parameters->empty()) {
            return;
        }
        auto params_map = parameters->read_children<AmbiorixVariantMapSmartPtr>();
        if (!params_map) {
            return;
        }
        for (auto &param_it : *params_map) {
            auto key   = param_it.first;
            auto value = param_it.second.find_child("to");
            if (key.empty() || !value || value->empty()) {
                continue;
            }
            process_radio_event(get_iface_name(), key, value.get());
        }
    };

    std::string filter = "(path matches '" + m_radio_path +
                         "$')"
                         " && (notification == '" +
                         AMX_CL_OBJECT_CHANGED_EVT +
                         "')"
                         " && (contains('parameters.Status')"
                         " || contains('parameters.Enable')"
                         " || contains('parameters.OperatingStandards')"
                         " || contains('parameters.OperatingStandardsFormat'))";

    m_ambiorix_cl.subscribe_to_object_event(m_radio_path, event_handler, filter);

    std::string wifi_radio_channel_path = m_radio_path + "ChannelMgt.TargetChanspec.";
    std::string filter_radio_channel    = "(path matches '" + wifi_radio_channel_path +
                                       "$')"
                                       " && (notification == '" +
                                       AMX_CL_OBJECT_CHANGED_EVT +
                                       "')"
                                       " && (contains('parameters.Channel'))";

    m_ambiorix_cl.subscribe_to_object_event(wifi_radio_channel_path, event_handler,
                                            filter_radio_channel);
}

void base_wlan_hal_whm::subscribe_to_radio_channel_change_events()
{

    auto event_handler         = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type  = AMX_CL_CHANNEL_CHANGE_EVT;
    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string notif_name;
        if (!event_data.read_child(notif_name, "notification")) {
            LOG(ERROR) << "Received Notification  without 'notification' param!";
            return;
        }
        if (notif_name != AMX_CL_CHANNEL_CHANGE_EVT) {
            LOG(ERROR) << "Received wrong Notification : " << notif_name
                       << " instead of: " << AMX_CL_CHANNEL_CHANGE_EVT;
            return;
        }

        process_radio_channel_change_event(&event_data);
    };

    std::string filter = "(path matches '" + m_radio_path +
                         "$')"
                         " && (notification == '" +
                         AMX_CL_CHANNEL_CHANGE_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(m_radio_path, event_handler, filter);
}

void base_wlan_hal_whm::subscribe_to_probe_request_event()
{

    auto event_handler         = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type  = AMX_CL_PROBE_REQ_EVT;
    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string notif_name;
        if (!event_data.read_child(notif_name, "notification")) {
            LOG(ERROR) << "Received Notification  without 'notification' param!";
            return;
        }
        if (notif_name != AMX_CL_PROBE_REQ_EVT) {
            LOG(ERROR) << "Received wrong Notification : " << notif_name
                       << " instead of: " << AMX_CL_PROBE_REQ_EVT;
            return;
        }

        process_radio_probe_request_event(&event_data);
    };

    std::string filter = "(path matches '" + m_radio_path +
                         "$')"
                         " && (notification == '" +
                         AMX_CL_PROBE_REQ_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(m_radio_path, event_handler, filter);
}

void base_wlan_hal_whm::subscribe_to_ap_events()
{
    std::string wifi_ap_path = wbapi_utils::search_path_ap();
    // subscribe to accesspoint wpaCtrlEvents notifications
    auto wpaCtrl_Event_handler         = std::make_shared<sAmbiorixEventHandler>();
    wpaCtrl_Event_handler->event_type  = AMX_CL_WPA_CTRL_EVT;
    wpaCtrl_Event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string ap_path;
        if (!event_data.read_child(ap_path, "path") || ap_path.empty()) {
            return;
        }

        auto vap_it =
            std::find_if(m_vapsExtInfo.begin(), m_vapsExtInfo.end(),
                         [&](const auto &element) { return element.second.path == ap_path; });
        if (vap_it == m_vapsExtInfo.end()) {
            return;
        }
        std::string data;
        if (!event_data || !event_data.read_child(data, "eventData")) {
            return;
        }
        process_wpa_ctrl_event(event_data);
    };
    std::string wpaCtrl_filter = "(path matches '" + wifi_ap_path +
                                 "[0-9]+.$') && (notification == '" + AMX_CL_WPA_CTRL_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(wifi_ap_path, wpaCtrl_Event_handler, wpaCtrl_filter);

    // subscribe to the WiFi.Accesspoint.iface_name.Status
    auto event_handler         = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type  = AMX_CL_OBJECT_CHANGED_EVT;
    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string ap_path;
        if (!event_data.read_child(ap_path, "path") || ap_path.empty()) {
            return;
        }

        auto vap_it =
            std::find_if(m_vapsExtInfo.begin(), m_vapsExtInfo.end(),
                         [&](const auto &element) { return element.second.path == ap_path; });
        if (vap_it == m_vapsExtInfo.end()) {
            return;
        }
        // A failed VAP refresh restores m_vapsExtInfo and invalidates vap_it, so keep a copy.
        const std::string vap_iface = vap_it->first;
        LOG(WARNING) << "event from iface " << vap_iface;
        auto parameters = event_data.find_child("parameters");
        if (!parameters || parameters->empty()) {
            return;
        }
        auto params_map = parameters->read_children<AmbiorixVariantMapSmartPtr>();
        if (!params_map) {
            return;
        }
        for (auto &param_it : *params_map) {
            auto key   = param_it.first;
            auto value = param_it.second.find_child("to");
            if (key.empty() || !value || value->empty()) {
                continue;
            }
            if (key == "Status") {
                auto status = value->get<std::string>();
                if (status == "Enabled" && !has_enabled_vap()) {
                    process_radio_event(get_iface_name(), "AccessPointNumberOfEntries",
                                        AmbiorixVariant::copy(1).get());
                }
                auto ext_it = m_vapsExtInfo.find(vap_iface);
                if (ext_it != m_vapsExtInfo.end()) {
                    ext_it->second.status = std::move(status);
                }
            }
            process_ap_event(vap_iface, key, value.get());
        }
    };

    std::string filter = "(path matches '" + wifi_ap_path +
                         "[0-9]+.$')"
                         " && (notification == '" +
                         AMX_CL_OBJECT_CHANGED_EVT +
                         "')"
                         " && (contains('parameters.Status'))";

    m_ambiorix_cl.subscribe_to_object_event(wifi_ap_path, event_handler, filter);
}

void base_wlan_hal_whm::subscribe_to_affiliated_sta_events()
{
    std::string wifi_ad_path        = wbapi_utils::search_path_ap() + "[0-9]+.AssociatedDevice.";
    std::string affiliated_sta_path = wifi_ad_path + "[0-9]+.AffiliatedSta.";
    LOG(DEBUG) << "Subscribe to Affiliated_sta_path pattern: " << affiliated_sta_path;

    auto affiliated_link_handler        = std::make_shared<sAmbiorixEventHandler>();
    affiliated_link_handler->event_type = AMX_CL_OBJECT_CHANGED_EVT;

    affiliated_link_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        // Step 1: Extract AffiliatedSta path from event
        std::string affiliated_sta_path;
        if (!event_data.read_child(affiliated_sta_path, "path") || affiliated_sta_path.empty()) {
            LOG(WARNING) << "Failed to read path from event_data or path is empty";
            return;
        }

        // Step 2: Extract parent AssociatedDevice path
        // Example: Device.WiFi.AccessPoint.5.AssociatedDevice.1.AffiliatedSta.1.
        //          → Device.WiFi.AccessPoint.5.AssociatedDevice.1.
        size_t aff_sta_pos = affiliated_sta_path.find(".AffiliatedSta.");
        if (aff_sta_pos == std::string::npos) {
            LOG(WARNING) << " Failed to find '.AffiliatedSta.' in path: " << affiliated_sta_path;
            return;
        }

        std::string sta_path = affiliated_sta_path.substr(0, aff_sta_pos) + ".";
        LOG(DEBUG) << " Extracted AssociatedDevice path: " << sta_path;

        // Step 3: Get STA MLD MAC from parent AssociatedDevice
        // This is the MLD MAC address that identifies the MLO client
        std::string sta_mld_mac;
        if (!m_ambiorix_cl.get_param<>(sta_mld_mac, sta_path, "MACAddress")) {
            LOG(WARNING) << " Failed to get STA MLD MAC from path: " << sta_path;
            return;
        }
        LOG(DEBUG) << " STA MLD MAC: " << sta_mld_mac;

        std::string vap_ifname;
        std::string ap_path = wbapi_utils::get_path_ap_of_assocDev(sta_path);

        auto vap_it =
            std::find_if(m_vapsExtInfo.begin(), m_vapsExtInfo.end(),
                         [&](const auto &element) { return element.second.path == ap_path; });
        if (vap_it == m_vapsExtInfo.end()) {
            LOG(DEBUG) << " Ignoring foreign AffiliatedSta event, ap_path=" << ap_path;
            return;
        }
        vap_ifname = vap_it->first;
        LOG(DEBUG) << " Found VAP:  with path: " << vap_ifname;

        // Read Active parameter change
        // Step 4: Read Active parameter change from event_data
        // Logic: We use state-based approach - check current Active value (0 or 1)
        //        No need to check transition (old vs new) because:
        //        1. "from" value may not be available if subscription was set up after change
        //        2. Client may move between AccessPoints (old AP has Active=0, new AP has Active=1)
        //        3. We need to process REMOVE even when ActiveNumberOfAffiliatedSta=0

        LOG(DEBUG) << " Reading Active parameter from event_data";
        auto parameters = event_data.find_child("parameters");
        if (!parameters || parameters->empty()) {
            LOG(WARNING) << " Parameters not found or empty in event_data";
            return;
        }

        auto params_map = parameters->read_children<AmbiorixVariantMapSmartPtr>();
        if (!params_map) {
            LOG(WARNING) << " Failed to read parameters map";
            return;
        }

        // Step 5: Find Active parameter in the map
        bool new_active   = false;
        bool found_active = false;

        static const std::string kTo("to");
        for (const auto &param_it : *params_map) {
            const auto &key = param_it.first;
            if (key != "Active") {
                continue; // Skip other parameters, only process "Active"
            }

            found_active = true;
            LOG(DEBUG) << " Found Active parameter in parameters map";

            // Get "to" value (new value)
            auto new_value = param_it.second.find_child(kTo);
            if (new_value && !new_value->empty()) {
                new_active = new_value->get<bool>();
                LOG(DEBUG) << " New Active value (to): " << (new_active ? "true" : "false");
            } else {
                LOG(WARNING) << " New Active value (to) not available or empty";
                return;
            }

            break; // Found Active parameter, no need to continue iterating
        }

        if (!found_active) {
            LOG(WARNING) << " Active parameter not found in parameters map";
            return;
        }

        // Step 6: Read AffiliatedSta MAC and BSSID
        // These are needed to identify which specific link changed
        std::string affiliated_sta_mac;
        std::string bssid_str;
        eAffiliatedLinkAction action;

        if (!m_ambiorix_cl.get_param<>(affiliated_sta_mac, affiliated_sta_path, "MACAddress")) {
            LOG(WARNING) << " Failed to get AffiliatedSta MACAddress from path: "
                         << affiliated_sta_path;
            return;
        }

        if (!m_ambiorix_cl.get_param<>(bssid_str, affiliated_sta_path, "BSSID")) {
            LOG(WARNING) << " Failed to get AffiliatedSta BSSID from path: " << affiliated_sta_path;
            return;
        }
        LOG(DEBUG) << " AffiliatedSta MACAddress: " << affiliated_sta_mac
                   << " AffiliatedSta BSSID: " << bssid_str;

        if (new_active) {
            action = AFFILIATED_LINK_ACTION_ADD;
            LOG(DEBUG) << " Action determined: ADD (Active: 0 → 1)";
        } else {
            action = AFFILIATED_LINK_ACTION_REMOVE;
            LOG(DEBUG) << " Action determined: REMOVE (Active: 1 → 0)";
        }

        // Step 7: Create notification message based on current state
        // STATE-BASED LOGIC:
        // - If Active = 0 → REMOVE (link is inactive, remove from Agent DB)
        // - If Active = 1 → ADD (link is active, add to Agent DB)
        // This handles:
        // 1. Normal transitions (1→0 or 0→1)
        // 2. Client moving between AccessPoints (old AP: Active=0, new AP: Active=1)
        // 3. Initial state when subscription is set up

        auto msg_buff =
            ALLOC_SMART_BUFFER(sizeof(bwl::sACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION));
        LOG_IF(msg_buff == nullptr, FATAL) << " Memory allocation failed!";
        LOG(DEBUG) << " Memory allocated successfully, size: "
                   << sizeof(bwl::sACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION)
                   << " bytes";

        memset(msg_buff.get(), 0,
               sizeof(bwl::sACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION));
        auto msg = reinterpret_cast<bwl::sACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION *>(
            msg_buff.get());

        msg->sta_mld_mac        = tlvf::mac_from_string(sta_mld_mac);
        msg->affiliated_sta_mac = affiliated_sta_mac.empty()
                                      ? net::network_utils::ZERO_MAC
                                      : tlvf::mac_from_string(affiliated_sta_mac);
        msg->bssid =
            bssid_str.empty() ? net::network_utils::ZERO_MAC : tlvf::mac_from_string(bssid_str);
        msg->action = action;

        LOG(INFO) << " Affiliated link Active change event - STA MLD: " << msg->sta_mld_mac
                  << ", Affiliated MAC: " << msg->affiliated_sta_mac << ", BSSID: " << msg->bssid
                  << ", Action: " << (action == bwl::AFFILIATED_LINK_ACTION_ADD ? "ADD" : "REMOVE")
                  << ", Active: " << (new_active ? "1" : "0");

        if (!process_affiliated_link_changed_event(vap_ifname, msg_buff)) {
            LOG(ERROR) << " process_affiliated_link_changed_event() returned false";
        } else {
            LOG(DEBUG) << " process_affiliated_link_changed_event() returned true";
        }
    };

    // Filter: Subscribe to AffiliatedSTA Active changes only
    std::string affiliated_filter = "(path matches '" + affiliated_sta_path +
                                    "[0-9]+.$')"
                                    " && (notification == '" +
                                    AMX_CL_OBJECT_CHANGED_EVT +
                                    "')"
                                    " && (contains('parameters.Active'))";
    LOG(DEBUG) << " Filter for Active changes: " << affiliated_filter;

    m_ambiorix_cl.subscribe_to_object_event(wbapi_utils::search_path_ap(), affiliated_link_handler,
                                            affiliated_filter);
}

void base_wlan_hal_whm::subscribe_to_sta_events()
{
    std::string wifi_ad_path  = wbapi_utils::search_path_ap() + "[0-9]+.AssociatedDevice.";
    auto event_handler        = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type = AMX_CL_OBJECT_CHANGED_EVT;

    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string sta_path;
        if (!event_data.read_child(sta_path, "path") || sta_path.empty()) {
            return;
        }
        std::string ap_path = wbapi_utils::get_path_ap_of_assocDev(sta_path);

        auto vap_it =
            std::find_if(m_vapsExtInfo.begin(), m_vapsExtInfo.end(),
                         [&](const auto &element) { return element.second.path == ap_path; });
        if (vap_it == m_vapsExtInfo.end()) {
            return;
        }

        auto sta_it = m_stations.find(sta_path);
        std::string sta_mac;
        auto sta_mac_obj = event_data.find_child_deep("parameters.MACAddress.to");
        if (sta_mac_obj && !sta_mac_obj->empty()) {
            sta_mac = sta_mac_obj->get<std::string>();
        } else if (sta_it != m_stations.end()) {
            sta_mac = sta_it->second.mac;
        } else if (!m_ambiorix_cl.get_param<>(sta_mac, sta_path, "MACAddress")) {
            LOG(WARNING) << "unknown sta path " << sta_path;
            return;
        }
        if (sta_it != m_stations.end()) {
            sta_it->second.mac = sta_mac;
        } else if (!sta_mac.empty()) {
            m_stations.emplace(sta_path, sStationInfo(sta_path, sta_mac));
        } else {
            LOG(WARNING) << "missing station mac";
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
        for (auto &param_it : *params_map) {
            auto key   = param_it.first;
            auto value = param_it.second.find_child("to");
            if (key.empty() || key == "MACAddress" || !value || value->empty()) {
                continue;
            }
            process_sta_connected_event(vap_it->first, sta_mac, key, value.get(), sta_path,
                                        vap_it->second.path);
        }
    };

    // Keep Active changes in the shared subscription so the monitor can recover
    // when pWHM misses the primary Disassociation notification.
    std::string filter = "(path matches '" + wifi_ad_path +
                         "[0-9]+.$')"
                         " && (notification == '" +
                         AMX_CL_OBJECT_CHANGED_EVT +
                         "')"
                         " && ((contains('parameters.AuthenticationState'))"
                         " || (contains('parameters.Active'))"
                         " || (contains('parameters.MACAddress'))"
                         " || (contains('parameters.WdsInterfaceName')))";

    // TODO : switch the subscription object path back to wifi_ad_path once libamxb client start supporting large path subscriptions
    m_ambiorix_cl.subscribe_to_object_event(wbapi_utils::search_path_ap(), event_handler, filter);

    // station instances cleanup
    auto sta_del_event_handler        = std::make_shared<sAmbiorixEventHandler>();
    sta_del_event_handler->event_type = AMX_CL_INSTANCE_REMOVED_EVT;

    sta_del_event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string sta_templ_path;
        uint32_t sta_index;
        if (!event_data.read_child(sta_templ_path, "path") || sta_templ_path.empty() ||
            !event_data.read_child(sta_index, "index") || !sta_index) {
            return;
        }
        std::string sta_path = sta_templ_path + std::to_string(sta_index) + ".";
        LOG(DEBUG) << "Station instance " << sta_path << " deleted";

        auto sta_it = m_stations.find(sta_path);
        if (sta_it != m_stations.end()) {
            LOG(DEBUG) << "Clearing Station " << sta_it->second.mac;
            m_stations.erase(sta_it);
        }
    };

    filter = "(path matches '" + wifi_ad_path +
             "$')"
             " && (notification == '" +
             AMX_CL_INSTANCE_REMOVED_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(wbapi_utils::search_path_ap(), sta_del_event_handler,
                                            filter);

    auto disasoc_event_handler         = std::make_shared<sAmbiorixEventHandler>();
    disasoc_event_handler->event_type  = AMX_CL_DISASSOC_EVT;
    disasoc_event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string ap_path;
        if (!event_data.read_child(ap_path, "path") || ap_path.empty()) {
            return;
        }

        auto vap_it =
            std::find_if(m_vapsExtInfo.begin(), m_vapsExtInfo.end(),
                         [&](const auto &element) { return element.second.path == ap_path; });
        if (vap_it == m_vapsExtInfo.end()) {
            LOG(DEBUG) << "vap_it not found";
            return;
        }
        LOG(DEBUG) << AMX_CL_DISASSOC_EVT << " event from iface " << vap_it->first;

        if (!process_sta_disassoc_event(vap_it->first, &event_data)) {
            LOG(ERROR) << "Failed to process sta disassoc event from iface " << vap_it->first;
        }
    };

    filter = "(path matches '" + wbapi_utils::search_path_ap() +
             "[0-9]+.$')"
             " && (notification == '" +
             AMX_CL_DISASSOC_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(wbapi_utils::search_path_ap(), disasoc_event_handler,
                                            filter);
    subscribe_to_affiliated_sta_events();
}

void base_wlan_hal_whm::subscribe_to_rssi_eventing_events()
{

    m_rssi_event_handler              = std::make_shared<sAmbiorixEventHandler>();
    m_rssi_event_handler->event_type  = AMX_CL_RSSI_UPDATE_EVT;
    m_rssi_event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string notif_name;
        if (!event_data.read_child(notif_name, "notification")) {
            LOG(DEBUG) << " Received Notification  without 'notification' param!";
            return;
        }
        if (notif_name != AMX_CL_RSSI_UPDATE_EVT) {
            LOG(DEBUG) << " Received wrong Notification : " << notif_name
                       << " instead of: " << AMX_CL_RSSI_UPDATE_EVT;
            return;
        }

        auto updates = event_data.find_child("Update"); //htable
        if (!updates) {
            LOG(ERROR) << " received ScanComplete event without Updates param!";
            return;
        }

        process_rssi_eventing_event(get_iface_name(), updates.get());
    };

    //std::string filter = "(notification == '" + std::string(AMX_CL_RSSI_UPDATE_EVT) + "')";
    std::string filter = "";
    if (!m_ambiorix_cl.subscribe_to_object_event(m_radio_path + "NaStaMonitor.RssiEventing.",
                                                 m_rssi_event_handler, filter)) {
        LOG(ERROR) << "failed to subscribe to RSSSI eventing";
    };
}

void base_wlan_hal_whm::subscribe_to_afc_update_events()
{
    auto event_handler        = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type = AMX_CL_AFC_UPDATE_EVT;

    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string notif_name;
        if (!event_data.read_child(notif_name, "notification")) {
            LOG(ERROR) << "Received AFC Update Notification without 'notification' param!";
            return;
        }

        if (notif_name != AMX_CL_AFC_UPDATE_EVT) {
            LOG(ERROR) << "Received wrong Notification: " << notif_name
                       << " instead of: " << AMX_CL_AFC_UPDATE_EVT;
            return;
        }

        process_afc_update_event(&event_data);
    };

    std::string filter = "(path matches '" + m_radio_path + "$') && (notification == '" +
                         AMX_CL_AFC_UPDATE_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(m_radio_path, event_handler, filter);
}

bool base_wlan_hal_whm::process_radio_event(const std::string &interface, const std::string &key,
                                            const AmbiorixVariant *value)
{
    return true;
}

bool base_wlan_hal_whm::process_radio_channel_change_event(const AmbiorixVariant *value)
{
    return true;
}

bool base_wlan_hal_whm::process_radio_probe_request_event(const AmbiorixVariant *value)
{
    return true;
}

bool base_wlan_hal_whm::process_ap_event(const std::string &interface, const std::string &key,
                                         const AmbiorixVariant *value)
{
    return true;
}

bool base_wlan_hal_whm::process_sta_connected_event(
    const std::string &interface, const std::string &sta_mac, const std::string &key,
    const AmbiorixVariant *value, const std::string &sta_path, const std::string &vap_path)
{
    return true;
}

bool base_wlan_hal_whm::process_sta_disassoc_event(
    const std::string &interface, const beerocks::wbapi::AmbiorixVariant *event_data)
{
    return true;
}

bool base_wlan_hal_whm::process_affiliated_link_changed_event(const std::string &interface,
                                                              std::shared_ptr<void> event_data)
{
    return true;
}
bool base_wlan_hal_whm::process_afc_update_event(const AmbiorixVariant *value) { return true; }

void base_wlan_hal_whm::process_rssi_eventing_event(const std::string &interface,
                                                    beerocks::wbapi::AmbiorixVariant *updates)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED";
}

bool base_wlan_hal_whm::process_scan_complete_event(const std::string &result) { return true; }

bool base_wlan_hal_whm::process_wpa_ctrl_event(const beerocks::wbapi::AmbiorixVariant &event_data)
{
    return true;
}

bool base_wlan_hal_whm::fsm_setup() { return true; }

HALState base_wlan_hal_whm::attach(bool block)
{
    m_radio_info.radio_state = eRadioState::ENABLED;
    populate_channels_max_tx_power();
    if (!refresh_radio_info()) {
        return (m_hal_state = block ? HALState::Failed : HALState::Initializing);
    }
    return (m_hal_state = HALState::Operational);
}

void base_wlan_hal_whm::update_max_mld_links()
{
    uint8_t ap_max_links   = 0;
    uint8_t bsta_max_links = 0;
    uint8_t max_num_mld    = 0;

    std::string wifi_path = wbapi_utils::search_path_wifi();
    if (wifi_path.empty()) {
        m_ambiorix_cl.resolve_path(wbapi_utils::search_path_wifi(), wifi_path);
    }

    AmbiorixVariantSmartPtr wifi_obj = m_ambiorix_cl.get_object(wifi_path);
    if (!wifi_obj) {
        LOG(ERROR) << "Failed to get " << wifi_path;
        return;
    }

    wifi_obj->read_child(ap_max_links, "APMLDMaxLinks");
    m_radio_info.ap_maximum_links = ap_max_links;

    wifi_obj->read_child(bsta_max_links, "bSTAMLDMaxLinks");
    m_radio_info.bsta_maximum_links = bsta_max_links;

    wifi_obj->read_child(max_num_mld, "MaxNumMLDs");
    m_radio_info.max_num_mlds = max_num_mld;

    LOG(DEBUG) << "[ Max AP MLD Links " << m_radio_info.ap_maximum_links << "\t"
               << ", Max bSTA MLD Links =" << m_radio_info.bsta_maximum_links << "\t"
               << ", Max num of MLDs =" << m_radio_info.max_num_mlds << "]\n";
}

void base_wlan_hal_whm::update_eht_capabilities()
{

    auto *ap_mode_support  = &m_radio_info.ap_modes_support;
    auto *sta_mode_support = &m_radio_info.bsta_modes_support;

    const std::string ap_role_path  = m_radio_path + "Capabilities.WiFi7APRole.";
    const std::string sta_role_path = m_radio_path + "Capabilities.WiFi7STARole.";

    // Wi-Fi 7 AP Role
    AmbiorixVariantSmartPtr ap_role_obj = m_ambiorix_cl.get_object(ap_role_path);
    if (!ap_role_obj) {
        LOG(ERROR) << "Failed to read " << ap_role_path << " object";
    } else {
        bool ap_role_supported = false;

        ap_role_obj->read_child(ap_role_supported, "EMLMRSupport");
        ap_mode_support->emlmr_support = ap_role_supported;

        ap_role_obj->read_child(ap_role_supported, "EMLSRSupport");
        ap_mode_support->emlsr_support = ap_role_supported;

        ap_role_obj->read_child(ap_role_supported, "NSTRSupport");
        ap_mode_support->nstr_support = ap_role_supported;

        ap_role_obj->read_child(ap_role_supported, "STRSupport");
        ap_mode_support->str_support = ap_role_supported;
    }

    // Wi-Fi 7 STA Role
    AmbiorixVariantSmartPtr sta_role_obj = m_ambiorix_cl.get_object(sta_role_path);
    if (!sta_role_obj) {
        LOG(ERROR) << "Failed to read " << sta_role_path << " object";
    } else {
        bool sta_role_supported = false;

        sta_role_obj->read_child(sta_role_supported, "EMLMRSupport");
        sta_mode_support->emlmr_support = sta_role_supported;

        sta_role_obj->read_child(sta_role_supported, "EMLSRSupport");
        sta_mode_support->emlsr_support = sta_role_supported;

        sta_role_obj->read_child(sta_role_supported, "NSTRSupport");
        sta_mode_support->nstr_support = sta_role_supported;

        sta_role_obj->read_child(sta_role_supported, "STRSupport");
        sta_mode_support->str_support = sta_role_supported;
    }

    LOG(DEBUG) << "Param method, EHT Supported: " << m_radio_info.eht_supported << "\n"
               << "AP Modes [STR=" << ap_mode_support->str_support
               << ", NSTR=" << ap_mode_support->nstr_support
               << ", EMLSR=" << ap_mode_support->emlsr_support
               << ", EMLMR=" << ap_mode_support->emlmr_support << "]\n"
               << "STA Modes [STR=" << sta_mode_support->str_support
               << ", NSTR=" << sta_mode_support->nstr_support
               << ", EMLSR=" << sta_mode_support->emlsr_support
               << ", EMLMR=" << sta_mode_support->emlmr_support << "]";
}

bool base_wlan_hal_whm::detach() { return true; }

bool base_wlan_hal_whm::set(const std::string &param, const std::string &value, int vap_id)
{
    LOG(TRACE) << __func__ << " - NOT IMPLEMENTED";
    return true;
}

bool base_wlan_hal_whm::ping() { return true; }
bool base_wlan_hal_whm::reassociate() { return true; }

/* 9.4.2.55.4 Supported MCS Set field: bytes of the Rx MCS Bitmask holding MCS 0..31 */
#define RX_HT_MCS_EQUAL_MOD_LEN 4

/* 9.4.2.157.3 Supported VHT-MCS and NSS Set field */
#define RX_VHT_MCS_MAP_OFFSET 0
#define TX_VHT_MCS_MAP_OFFSET 4

/* 9.4.2.248.4 Supported HE-MCS And NSS Set Field */
#define RX_HE_MCS_MAP_80_OFFSET 0
#define TX_HE_MCS_MAP_80_OFFSET 2
#define RX_HE_MCS_MAP_160_OFFSET 4
#define TX_HE_MCS_MAP_160_OFFSET 6
#define RX_HE_MCS_MAP_8080_OFFSET 8
#define TX_HE_MCS_MAP_8080_OFFSET 10

bool base_wlan_hal_whm::refresh_radio_info()
{
    if (m_radio_path.empty()) {
        m_ambiorix_cl.resolve_path(wbapi_utils::search_path_radio_by_iface(m_radio_info.iface_name),
                                   m_radio_path);
    }
    auto radio = m_ambiorix_cl.get_object(m_radio_path);
    if (!radio) {
        LOG(ERROR) << " cannot refresh radio info, radio object missing ";
        return false;
    }

    std::string s_val;
    if (radio->read_child(s_val, "OperatingFrequencyBand")) {
        m_radio_info.frequency_band = wbapi_utils::band_to_freq(s_val);
    }
    m_radio_info.is_5ghz = (m_radio_info.frequency_band == beerocks::eFreqType::FREQ_5G);
    radio->read_child(m_radio_info.wifi_ctrl_enabled, "Enable");

    if (radio->read_child(s_val, "CurrentOperatingChannelBandwidth")) {
        m_radio_info.bandwidth = wbapi_utils::bandwith_from_string(s_val);
    }
    radio->read_child(m_radio_info.channel, "Channel");
    m_radio_info.is_dfs_channel =
        son::wireless_utils::is_dfs_channel(m_radio_info.channel, m_radio_info.frequency_band);

    refresh_possible_channels_info(radio);

    if (radio->read_child(s_val, "ExtensionChannel")) {
        bool channel_ext_above = (s_val == "AboveControlChannel");
        if (!channel_ext_above && (s_val == "Auto") &&
            (m_radio_info.bandwidth > beerocks::eWiFiBandwidth::BANDWIDTH_20)) {
            if (m_radio_info.frequency_band != beerocks::eFreqType::FREQ_24G) {
                channel_ext_above = ((m_radio_info.channel / 4) % 2);
            } else {
                channel_ext_above = (m_radio_info.channel < 7);
            }
        }
        m_radio_info.channel_ext_above = channel_ext_above;
    }
    m_radio_info.vht_center_freq = son::wireless_utils::channel_to_vht_center_freq(
        m_radio_info.channel, m_radio_info.frequency_band, m_radio_info.bandwidth,
        m_radio_info.channel_ext_above);

    bool enable_flag = false;
    // because of the async nature of pwhm calls, and because of the strict Radio.Status
    // implementation, Radio.Status follows a path that goes through the Status=Down / Disabled
    // when certain operations, like enable(), are performed on AccessPoint instances above it;
    // reading the Radio.Status() during onboarding (system in transient state) returns various
    // values that would be long to enumerate; and some of these transient values forbid enabling
    // AccessPoints when they are non-transient
    // moreover, Radio.Enable constitutes a "promise" that
    // upon activating an AccessPoint, Radio.Status will go to Enable eventually (in a matter of seconds)
    if (radio->read_child(enable_flag, "Enable")) {
        m_radio_info.radio_state = utils_wlan_hal_whm::radio_state_from_bool(enable_flag);
        if (m_radio_info.radio_state == eRadioState::ENABLED) {
            m_radio_info.wifi_ctrl_enabled = 2; // Assume Operational
            m_radio_info.tx_enabled        = 1;
        }
    }
    m_ambiorix_cl.get_param(m_radio_info.ant_num, m_radio_path + "DriverStatus.", "NrTxAntenna");

    if (!m_radio_info.available_vaps.size()) {
        LOG(DEBUG) << "calling refresh_vaps_info because local info struct is empty";
        if (!refresh_vaps_info(beerocks::IFACE_RADIO_ID)) {
            LOG(ERROR) << " could not refresh vaps info for radio " << beerocks::IFACE_RADIO_ID;
            return false;
        }
    }

    read_rsn_support();

    AmbiorixVariant result;
    AmbiorixVariant args;
    if (m_ambiorix_cl.call(m_radio_path, "getCurrentTransmitPowerdBm", args, result)) {
        auto results_as_list = result.read_children<AmbiorixVariantListSmartPtr>();
        if (!results_as_list) {
            LOG(ERROR) << "failed reading results!";
        }
        if (!(*results_as_list)[0].get(m_radio_info.tx_power)) {
            LOG(ERROR) << "failed getting results!";
        }
    }

    return true;
}

bool base_wlan_hal_whm::get_radio_vaps(AmbiorixVariantMap &aps)
{
    aps.clear();

    auto result = m_ambiorix_cl.get_object_multi<AmbiorixVariantMapSmartPtr>(
        wbapi_utils::search_path_ap_inst());

    if (!result) {
        LOG(ERROR) << "could not get ap multi object for " << wbapi_utils::search_path_ap();
        return false;
    }

    auto radio_index = wbapi_utils::get_object_id(m_radio_path);
    std::string radio_path;
    for (auto &it : *result) {
        const std::string &ap_path = it.first;
        auto &ap_obj               = it.second;

        if (ap_obj.empty()) {
            LOG(ERROR) << "iteration on ap " << ap_path << " empty AP object";
            return false;
        }

        const auto ref = wbapi_utils::get_path_radio_reference(ap_obj);
        bool resolved  = m_ambiorix_cl.resolve_path(ref, radio_path);

        // Try #2 (only if first failed)
        if (!resolved) {
            LOG(INFO) << "Radio resolve path re-attempt for ap " << ap_path << " ref=" << ref;
            radio_path.clear(); // avoid stale values
            resolved = m_ambiorix_cl.resolve_path(ref, radio_path);

            if (!resolved) {
                LOG(ERROR) << "ap " << ap_path
                           << ": failed to resolve radio reference after 2 attempts ref=" << ref
                           << ", m_radio_path=" << m_radio_path;
                return false;
            }
        }

        auto vap_radio_index = wbapi_utils::get_object_id(radio_path);

        if (radio_index != vap_radio_index) {
            continue;
        }
        const auto ssid_path = wbapi_utils::get_path_ssid_reference(ap_obj);
        if (ssid_path.empty()) {
            LOG(ERROR) << "SSIDReference is empty for " << ap_path;
            return false;
        }
        auto ssid_obj = m_ambiorix_cl.get_object(ssid_path);
        if (!ssid_obj) {
            LOG(ERROR) << "problem with ssid reference for " << ap_path;
            return false;
        }
        std::string mac_addr = wbapi_utils::get_ssid_mac(*ssid_obj);

        if (mac_addr == "00:00:00:00:00:00" || mac_addr.empty()) {
            LOG(ERROR) << "MACAddress is empty for " << ssid_path;
            return false;
        }
        LOG(DEBUG) << "add " << ap_path << " to list of APs, with MAC " << mac_addr;
        aps.emplace(std::move(mac_addr), std::move(ap_obj));
    }
    return true;
}

bool base_wlan_hal_whm::get_accesspoint_by_ssid(std::string &ssid_path, std::string &ap_path)
{
    auto ssid_index = wbapi_utils::get_object_id(ssid_path);

    auto result = m_ambiorix_cl.get_object_multi<AmbiorixVariantMapSmartPtr>(
        wbapi_utils::search_path_ap_inst());

    if (!result) {
        LOG(ERROR) << "could not get ap multi object for " << wbapi_utils::search_path_ap();
        return false;
    }

    std::string ssid_ref;
    for (auto &it : *result) {
        auto &ap = it.second;
        if (ap.empty() ||
            !m_ambiorix_cl.resolve_path(wbapi_utils::get_path_ssid_reference(ap), ssid_ref)) {
            LOG(ERROR) << "VAP " << it.first << " inconsistent SSIDReference";
            continue;
        }
        auto vap_ssid_index = wbapi_utils::get_object_id(ssid_ref);
        if (vap_ssid_index == ssid_index) {
            ap_path = it.first;
            return true;
        }
    }
    return false;
}

bool base_wlan_hal_whm::has_enabled_vap() const
{
    auto vap_it =
        std::find_if(m_vapsExtInfo.begin(), m_vapsExtInfo.end(),
                     [&](const auto &element) { return element.second.status == "Enabled"; });
    return (vap_it != m_vapsExtInfo.end());
}

bool base_wlan_hal_whm::check_enabled_vap(const std::string &bss) const
{
    auto vap_it = m_vapsExtInfo.find(bss);
    return (vap_it != m_vapsExtInfo.end() && vap_it->second.status == "Enabled");
}

void base_wlan_hal_whm::read_rsn_support()
{
    auto result = m_ambiorix_cl.get_object_multi<AmbiorixVariantMapSmartPtr>(
        wbapi_utils::search_path_ap_inst());

    if (!result) {
        LOG(ERROR) << "could not get ap multi object for " << wbapi_utils::search_path_ap();
        return;
    }

    auto radio_index = wbapi_utils::get_object_id(m_radio_path);
    std::string radio_path;

    for (auto &it : *result) {
        const std::string &ap_path = it.first;
        auto &ap_obj               = it.second;

        if (ap_obj.empty()) {
            LOG(DEBUG) << "iteration on ap " << ap_path << " empty AP object";
            continue;
        }

        const auto ref = wbapi_utils::get_path_radio_reference(ap_obj);
        if (!m_ambiorix_cl.resolve_path(ref, radio_path)) {
            continue;
        }

        auto vap_radio_index = wbapi_utils::get_object_id(radio_path);

        if (radio_index != vap_radio_index) {
            continue;
        }

        auto security_obj = m_ambiorix_cl.get_object(ap_path + "Security.");
        if (!security_obj) {
            continue;
        }
        std::string modes_available;
        if (!security_obj->read_child(modes_available, "ModesAvailable")) {
            continue;
        }

        // OR-ing because capability is true if at least one AccessPoint advertises it
        m_radio_info.rsn_override_support |=
            (modes_available.find("WPA3-Personal-Compatibility") != std::string::npos);
    }

    //radio->wifi_channel.get_freq_type()
    LOG_IF(m_radio_info.rsn_override_support, DEBUG)
        << "Radio "
        << beerocks::utils::convert_frequency_type_to_string(m_radio_info.frequency_band)
        << " RSN Overriding Supported";
}

void base_wlan_hal_whm::read_qos_management_support()
{
    const auto capabilities_path = m_radio_path + "Capabilities.";

    m_radio_info.mscs_supported = false;
    if (!m_ambiorix_cl.get_param(m_radio_info.mscs_supported, capabilities_path, "MSCSSupport")) {
        LOG(DEBUG) << "MSCSSupport is not available at " << capabilities_path;
    }

    m_radio_info.scs_supported = false;
    if (!m_ambiorix_cl.get_param(m_radio_info.scs_supported, capabilities_path, "SCSSupport")) {
        LOG(DEBUG) << "SCSSupport is not available at " << capabilities_path;
    }
}

bool base_wlan_hal_whm::refresh_possible_channels_info(
    const beerocks::wbapi::AmbiorixVariantSmartPtr &radio)
{
    std::string s_val;
    std::unordered_set<uint8_t> cleared_channels_set;
    std::unordered_set<uint8_t> radar_triggered_channels_set;

    std::string channel_mgt_path = m_radio_path + "ChannelMgt.";
    auto channel_mgt_obj         = m_ambiorix_cl.get_object(channel_mgt_path);
    if (!channel_mgt_obj) {
        LOG(ERROR) << "failed to get radio Stats object " << channel_mgt_path;
        return true;
    }
    channel_mgt_obj->read_child(s_val, "ClearedDfsChannels");
    auto cleared_channels_vec = beerocks::string_utils::str_split(s_val, ',');
    for (const std::string &chan : cleared_channels_vec) {
        cleared_channels_set.insert(beerocks::string_utils::stoi(chan));
    }

    channel_mgt_obj->read_child(s_val, "RadarTriggeredDfsChannels");
    auto radar_triggered_channels_vec = beerocks::string_utils::str_split(s_val, ',');
    for (const std::string &chan : radar_triggered_channels_vec) {
        radar_triggered_channels_set.insert(beerocks::string_utils::stoi(chan));
    }

    if (!radio->read_child(s_val, "PossibleChannels")) {
        return false;
    }
    auto channels_vec = beerocks::string_utils::str_split(s_val, ',');

    if (!radio->read_child(s_val, "MaxChannelBandwidth")) {
        return false;
    }

    std::map<uint32_t, std::vector<beerocks::eWiFiBandwidth>> applicable_bandwidths_per_channel =
        get_applicable_bandwidths_per_channel(m_radio_path, m_ambiorix_cl);

    m_radio_info.max_bandwidth = wbapi_utils::bandwith_from_string(s_val);

    std::vector<beerocks::eWiFiBandwidth> bandwidths;
    if (radio->read_child(s_val, "SupportedOperatingChannelBandwidth")) {
        auto supported_bandwidths_vec = beerocks::string_utils::str_split(s_val, ',');
        for (const auto &bw : supported_bandwidths_vec) {
            if (!bw.compare("Auto")) {
                continue;
            }
            bandwidths.push_back(wbapi_utils::bandwith_from_string(bw));
        }
    }

    std::string skipped_channel_bw;
    for (auto &chan_str : channels_vec) {
        uint32_t chanNum   = beerocks::string_utils::stoi(chan_str);
        auto &channel_info = m_radio_info.channels_list[chanNum];

        // Set the DFS state of every possible channel, also one without applicable bandwidths:
        // the DPP chirp-channel check reads it, and the default (USABLE) marks a non-DFS channel
        // as DFS.
        if (son::wireless_utils::is_dfs_channel(chanNum, m_radio_info.frequency_band)) {
            if (cleared_channels_set.find(chanNum) != cleared_channels_set.end()) {
                channel_info.dfs_state = beerocks::eDfsState::AVAILABLE;
            } else if (radar_triggered_channels_set.find(chanNum) !=
                       radar_triggered_channels_set.end()) {
                channel_info.dfs_state = beerocks::eDfsState::UNAVAILABLE;
            } else {
                channel_info.dfs_state = beerocks::eDfsState::USABLE;
            }
        } else {
            channel_info.dfs_state = beerocks::eDfsState::DFS_STATE_MAX;
        }

        if (applicable_bandwidths_per_channel.find(chanNum) ==
            applicable_bandwidths_per_channel.end()) {
            continue;
        }

        auto &applicable_bandwidths = applicable_bandwidths_per_channel[chanNum];
        for (auto &bandw_iter : bandwidths) {
            if (bandw_iter > m_radio_info.max_bandwidth) {
                continue;
            }
            if (is_exception_channel(m_radio_info.frequency_band, chanNum, bandw_iter)) {
                continue;
            }

            if (std::find(applicable_bandwidths.begin(), applicable_bandwidths.end(), bandw_iter) ==
                    applicable_bandwidths.end() ||
                !son::wireless_utils::is_valid_bandwidth(chanNum, m_radio_info.frequency_band,
                                                         bandw_iter)) {
                if (!skipped_channel_bw.empty()) {
                    skipped_channel_bw += ", ";
                }
                skipped_channel_bw +=
                    "{freq: " +
                    beerocks::utils::convert_frequency_type_to_string(m_radio_info.frequency_band) +
                    ", channel: " + std::to_string(chanNum) +
                    ", bandwidth: " + beerocks::utils::convert_bandwidth_to_string(bandw_iter) +
                    "}";
                continue;
            }

            // Fill with the lowest operable preference value
            channel_info.bw_info_list[bandw_iter] = 1;
        }
    }

    if (!skipped_channel_bw.empty()) {
        LOG(WARNING) << "Skipping invalid channel-bandwidth combination: " << skipped_channel_bw;
    }

    return true;
}

bool base_wlan_hal_whm::get_vap_status(
    const std::list<son::wireless_utils::sBssInfoConf> &bss_info_conf_list)
{
    bool ret             = true;
    bool all_teared_down = true;

    for (const auto &bss_info_conf : bss_info_conf_list) {
        if (bss_info_conf.teardown) {
            LOG(DEBUG) << "Teardown is true for BSSID: " << bss_info_conf.bssid;
            continue;
        }
        all_teared_down = false;

        const auto &vap_info =
            m_radio_info
                .available_vaps[get_vap_id_with_mac(tlvf::mac_to_string(bss_info_conf.bssid))];
        const auto &vap_it = m_vapsExtInfo.find(vap_info.bss);

        if (vap_it == m_vapsExtInfo.end()) {
            LOG(ERROR) << "Failed to get ifname for BSS: " << vap_info.bss;
            ret = false;
            continue;
        }

        const auto &wifi_vap_path = vap_it->second.path;
        LOG(DEBUG) << "VAP: " << vap_info.bss << " Path: " << wifi_vap_path;

        std::string status;
        if (!m_ambiorix_cl.get_param(status, wifi_vap_path, "Status")) {
            LOG(ERROR) << "Failed to get status for path: " << wifi_vap_path;
            return false;
        }

        LOG(DEBUG) << "Status of BSS: " << vap_info.bss << " from path: " << wifi_vap_path << " is "
                   << status;

        if (status != "Enabled") {
            LOG(DEBUG) << "Status is 'Disabled' for BSS: " << vap_info.bss;
            ret = false;
            break;
        }
    }

    if (all_teared_down) {
        LOG(DEBUG) << "Detected all vaps teared down. Maybe dev_reset_default is called";
        return true;
    }

    return ret;
}

bool base_wlan_hal_whm::update_mld_status(
    const std::list<son::wireless_utils::sBssInfoConf> &bss_info_conf_list)
{
    for (const auto &bss_info_conf : bss_info_conf_list) {

        const auto &vap = m_radio_info.available_vaps.find(
            get_vap_id_with_mac(tlvf::mac_to_string(bss_info_conf.bssid)));
        if (vap == m_radio_info.available_vaps.end()) {
            LOG(ERROR) << "Failed to get vap for BSS: " << bss_info_conf.bssid;
            continue;
        }

        // Skip disabled BSS and MLO
        auto vap_info = vap->second;
        if (bss_info_conf.teardown || vap_info.ssid.empty() ||
            (vap_info.mld_id == DISABLED_MLDUNIT))
            continue;

        if (!update_vap_mlo_fields(vap_info))
            return false;
    }

    return true;
}

bool base_wlan_hal_whm::refresh_vaps_info(int id)
{
    AmbiorixVariantMap curr_vaps;
    if (!get_radio_vaps(curr_vaps)) {
        return false;
    }

    auto saved_vaps_snapshot     = m_radio_info.available_vaps;
    auto saved_vaps_ext_snapshot = m_vapsExtInfo;
    bool refresh_succeeded       = true;
    bool vap_refreshed           = false;

    bool detectNewVaps = false;
    std::vector<std::string> newEnabledVaps;
    bool wasActive   = has_enabled_vap();
    int nb_curr_vaps = curr_vaps.size();

    auto &saved_vaps = m_radio_info.available_vaps;
    // iterate on saved_vaps and try to update with info from curr_vaps;

    std::vector<int> empty_slots;
    int max_slot = -1;
    // extract at runtime max(saved_vaps.keys()); instead of computing it

    auto handle_vap = [&](int vap_id, const bwl::VAPElement &vap) {
        bool wasEnabled = check_enabled_vap(vap.bss);
        auto updatedVAP = curr_vaps.find(vap.mac);
        vap_refreshed   = true;
        if (updatedVAP != curr_vaps.end()) {
            LOG(INFO) << "update vap mac " << updatedVAP->first << ", insert in " << vap_id;
            refresh_succeeded &= refresh_vap_info(vap_id, updatedVAP->second);
            curr_vaps.erase(vap.mac);
        } else {
            LOG(INFO) << "reset vap_id " << vap_id;
            // The AccessPoint is gone, so there is nothing to read: free its slot.
            remove_vap_info(vap_id);
            empty_slots.push_back(vap_id);
        }
        bool isKnown   = (saved_vaps.find(vap_id) != saved_vaps.end());
        bool isEnabled = isKnown && check_enabled_vap(saved_vaps[vap_id].bss);
        detectNewVaps |= !wasActive && isEnabled;
        //!wasActive : no vaps enabled on this radio previously

        if (!wasEnabled && isEnabled) {
            LOG(INFO) << "wasEnabled :" << wasEnabled << " isEnabled:" << isEnabled;
            newEnabledVaps.push_back(saved_vaps[vap_id].bss);
        }
        max_slot = std::max(max_slot, vap_id);
    };

    if (id != IFACE_RADIO_ID) {
        auto v = saved_vaps.find(id);
        if (v != saved_vaps.end()) {
            handle_vap(id, v->second);
            empty_slots.clear();
        } else {
            LOG(ERROR) << "can't find vap_id " << id;
        }
    } else {
        // Iterate the rollback snapshot while updating the live map.
        for (const auto &vap : saved_vaps_snapshot) {
            if (!vap.second.bss.empty()) {
                handle_vap(vap.first, vap.second);
            }
        }
        for (int e = int(beerocks::IFACE_VAP_ID_MAX) - 1; e > (max_slot); e--) {
            empty_slots.push_back(e);
        }
    }

    while (!curr_vaps.empty() && !empty_slots.empty()) {
        int slot = empty_slots.back();
        LOG(INFO) << "insert new_vap with mac " << curr_vaps.begin()->first << " in slot " << slot;

        vap_refreshed = true;
        refresh_succeeded &= refresh_vap_info(slot, curr_vaps.begin()->second);
        if ((saved_vaps.find(slot) != saved_vaps.end()) &&
            check_enabled_vap(saved_vaps[slot].bss)) {
            newEnabledVaps.push_back(saved_vaps[slot].bss);
        }
        empty_slots.pop_back();
        curr_vaps.erase(curr_vaps.begin()->first);
        detectNewVaps |= true;
    }

    // A radio-wide refresh may succeed without any VAPs; a specific VAP must be found.
    if (!refresh_succeeded || (id != IFACE_RADIO_ID && !vap_refreshed)) {
        m_radio_info.available_vaps = std::move(saved_vaps_snapshot);
        m_vapsExtInfo               = std::move(saved_vaps_ext_snapshot);
        return false;
    }

    if (detectNewVaps) {
        process_radio_event(get_iface_name(), "AccessPointNumberOfEntries",
                            AmbiorixVariant::copy(nb_curr_vaps).get());
    }
    if (!newEnabledVaps.empty()) {
        auto status = AmbiorixVariant::copy("Enabled");
        for (const auto &bss : newEnabledVaps) {
            process_ap_event(bss, "Status", status.get());
        }
    }
    return true;
}

bool base_wlan_hal_whm::update_vap_mlo_fields(VAPElement &vap_element)
{
    std::string apmld_path;
    m_ambiorix_cl.resolve_path(wbapi_utils::search_path_apmld_by_mldid(vap_element.mld_id),
                               apmld_path);
    if (apmld_path.empty()) {
        LOG(ERROR) << "APMLD Path could not be resolved for MLDUnit: " << vap_element.mld_id;
        return false;
    }

    std::string mld_mac_address;
    if (!m_ambiorix_cl.get_param(mld_mac_address, apmld_path, "MLDMACAddress")) {
        LOG(ERROR) << "Failed to read MLDMACAddress from APMLD: " << apmld_path;
        return false;
    }

    if (mld_mac_address == beerocks::net::network_utils::ZERO_MAC_STRING ||
        !beerocks::net::network_utils::is_valid_mac(mld_mac_address)) {
        LOG(ERROR) << "Invalid MLDMACAddress: " << mld_mac_address;
        return false;
    }
    vap_element.ap_mld_mac = std::move(mld_mac_address);

    std::string affiliated_ap_path;
    m_ambiorix_cl.resolve_path(wbapi_utils::search_path_affiliated_ap(apmld_path, vap_element.mac),
                               affiliated_ap_path);
    if (affiliated_ap_path.empty()) {
        LOG(ERROR) << "Affiliated AP Path could not be resolved for BSSID: " << vap_element.mac;
        return false;
    }

    LOG(DEBUG) << "Resolved affiliated_ap_path: " << affiliated_ap_path;

    int8_t link_id = DISABLED_MLDUNIT;
    if (!m_ambiorix_cl.get_param(link_id, affiliated_ap_path, "LinkID")) {
        LOG(ERROR) << "LinkID could not be read from : " << affiliated_ap_path;
        return false;
    }
    vap_element.link_id = link_id;

    LOG(INFO) << "MLO fields populated - bss: " << vap_element.bss
              << ", MLDID: " << vap_element.mld_id << ", LinkID: " << vap_element.link_id
              << ", BSSID: " << vap_element.mac << ", AP MLD MAC: " << vap_element.ap_mld_mac;

    return true;
}

bool base_wlan_hal_whm::populate_mlo_fields(
    VAPElement &vap_element, const std::unique_ptr<beerocks::wbapi::AmbiorixVariant> &ssid_obj,
    const std::string &ifname)
{
    LOG(DEBUG) << "Populate MLO fields for ifname: " << ifname << " ssid: " << vap_element.ssid;

    if (vap_element.mac.empty()) {
        LOG(ERROR) << "VAP element MAC is empty, skipping MLO field population for " << ifname;
        return false;
    }

    vap_element.link_id = DISABLED_MLDUNIT;
    vap_element.ap_mld_mac.clear();

    int8_t mld_unit = DISABLED_MLDUNIT;
    if (!ssid_obj->read_child(mld_unit, "MLDUnit")) {
        LOG(ERROR) << "MLDUnit could not be read for ifname: " << ifname;
        return false;
    }

    vap_element.mld_id = mld_unit;
    if (mld_unit == DISABLED_MLDUNIT) {
        LOG(DEBUG) << "MLDUnit is disabled for ifname: " << ifname;
        return true;
    }

    if (vap_element.ssid.empty()) {
        LOG(DEBUG) << "VAP is disabled, skip operational MLO fields for ifname: " << ifname;
        return true;
    }

    update_vap_mlo_fields(vap_element);
    return true;
}

bool base_wlan_hal_whm::refresh_vap_info(int id, const AmbiorixVariant &ap_obj)
{
    if (!ap_obj) {
        LOG(ERROR) << "AP object is empty";
        remove_vap_info(id);
        return true;
    }

    VAPElement vap_element;
    vap_element.bss = wbapi_utils::get_ap_iface(ap_obj);
    if (vap_element.bss.empty()) {
        LOG(ERROR) << "ifname is empty";
        return false;
    }

    auto wifi_ssid_path = wbapi_utils::get_path_ssid_reference(ap_obj);
    AmbiorixVariantSmartPtr ssid_obj;
    if (wifi_ssid_path.empty()) {
        LOG(ERROR) << "SSIDReferece is empty";
        return false;
    }

    ssid_obj = m_ambiorix_cl.get_object(wifi_ssid_path);
    if (!ssid_obj) {
        LOG(ERROR) << "No SSID found for SSIDReference=" << wifi_ssid_path;
        return false;
    }

    vap_element.mac = wbapi_utils::get_ssid_mac(*ssid_obj);
    if (vap_element.mac == "" || vap_element.mac == beerocks::net::network_utils::ZERO_MAC_STRING) {
        LOG(ERROR) << "MACAddress is empty for " << wifi_ssid_path;
        return false;
    }

    std::string radio_reference = wbapi_utils::get_path_radio_reference(ap_obj);
    if (radio_reference.empty()) {
        LOG(ERROR) << "RadioReference of AP with ifname=" << vap_element.bss << " is empty";
        return false;
    }

    LOG(INFO) << "refresh_vap_info " << id << " path " << wifi_ssid_path;

    // This is to be aligned with NL80211 backend implementation, if ACCESSPOINT is disabled,
    // SSID shall be null in practice, setting SSID to null is not accepted by whm/hostapd.
    bool ap_enabled(false);
    if (!ap_obj.read_child(ap_enabled, "Enable")) {
        LOG(ERROR) << "Enable could not be read for " << vap_element.bss;
        return false;
    }
    if (!ssid_obj->read_child(vap_element.configured_ssid, "SSID")) {
        LOG(ERROR) << "SSID could not be read for " << wifi_ssid_path;
        return false;
    }
    if (ap_enabled) {
        vap_element.ssid = vap_element.configured_ssid;
    } else {
        vap_element.ssid.clear();
    }

    vap_element.fronthaul = false;
    vap_element.backhaul  = false;
    std::string multi_ap_type;
    if (ap_obj.read_child(multi_ap_type, "MultiAPType")) {
        if (multi_ap_type.find("FronthaulBSS") != std::string::npos) {
            vap_element.fronthaul = true;
        }
        if (multi_ap_type.find("BackhaulBSS") != std::string::npos) {
            vap_element.backhaul = true;
        }
    }

    VAPExtInfo vap_extInfo;
    m_ambiorix_cl.resolve_path(wbapi_utils::search_path_ap_by_iface(vap_element.bss),
                               vap_extInfo.path);

    // Reading CustomAlias and deducing VAP type
    const std::string custom_alias = wbapi_utils::get_custom_alias(ap_obj);
    vap_element.vap_type           = wbapi_utils::vap_type_from_custom_alias(custom_alias);
    vap_element.vap_label          = custom_alias;
    LOG(DEBUG) << "base_wlan_hal_whm::refresh_vap_info: vap_type = "
               << eVapType_str(vap_element.vap_type) << " vap_label=" << vap_element.vap_label
               << " for SSID=" << vap_element.ssid;

    m_ambiorix_cl.resolve_path(wifi_ssid_path, vap_extInfo.ssid_path);
    vap_extInfo.status = wbapi_utils::get_ap_status(ap_obj);
    LOG(INFO) << "status for " << vap_element.bss << " " << vap_extInfo.status;

    if (!populate_mlo_fields(vap_element, ssid_obj, vap_element.bss)) {
        return false;
    }

    // Store the VAP element
    LOG(WARNING) << "Detected VAP id (" << id << ") - MAC: " << vap_element.mac
                 << ", SSID: " << vap_element.ssid << ", BSS: " << vap_element.bss;

    auto &mapped_vap_element = m_radio_info.available_vaps[id];
    auto &mapped_vap_extInfo = m_vapsExtInfo[vap_element.bss];
    if (mapped_vap_element.bss.empty()) {
        LOG(WARNING) << "BSS " << vap_element.bss << " is not preconfigured!"
                     << "Overriding VAP element.";

        mapped_vap_element = vap_element;
        mapped_vap_extInfo = std::move(vap_extInfo);
        return true;

    } else if (mapped_vap_element.bss != vap_element.bss) {
        LOG(ERROR) << "bss mismatch! vap_element.bss=" << vap_element.bss
                   << ", mapped_vap_element.bss=" << mapped_vap_element.bss;
        return false;
    } else if (mapped_vap_element.ssid != vap_element.ssid) {
        LOG(DEBUG) << "SSID changed from " << mapped_vap_element.ssid << ", to " << vap_element.ssid
                   << ". Overriding VAP element.";
        mapped_vap_element = vap_element;
        mapped_vap_extInfo = std::move(vap_extInfo);
        return true;
    }

    mapped_vap_element.mac       = vap_element.mac;
    mapped_vap_element.vap_type  = vap_element.vap_type;
    mapped_vap_element.vap_label = vap_element.vap_label;
    mapped_vap_extInfo.status    = vap_extInfo.status;

    mapped_vap_element.mld_id          = vap_element.mld_id;
    mapped_vap_element.configured_ssid = vap_element.configured_ssid;
    mapped_vap_element.link_id         = vap_element.link_id;
    mapped_vap_element.ap_mld_mac      = vap_element.ap_mld_mac;

    return true;
}

bool base_wlan_hal_whm::process_ext_events(int fd)
{
    if (m_ambiorix_cl.get_fd() == fd) {
        m_ambiorix_cl.read();
    } else if (m_ambiorix_cl.get_signal_fd() == fd) {
        m_ambiorix_cl.read_signal();
    }
    return true;
}

int base_wlan_hal_whm::whm_get_vap_id(const std::string &iface)
{
    LOG(INFO) << "whm_get_vap_id " << iface;
    AmbiorixVariantMap aps;
    if (get_radio_vaps(aps) && !aps.empty()) {
        int vap_id = beerocks::IFACE_VAP_ID_MIN;
        for (const auto &ap : aps) {
            if (wbapi_utils::get_ap_iface(ap.second) == iface) {
                return vap_id;
            }
            vap_id++;
        }
    }
    return int(beerocks::IFACE_ID_INVALID);
}

bool base_wlan_hal_whm::whm_get_radio_ref(const std::string &iface, std::string &ref)
{
    ref          = "";
    auto ap_path = wbapi_utils::search_path_ap_by_iface(iface);
    if (!m_ambiorix_cl.get_param(ref, ap_path, "RadioReference")) {
        LOG(ERROR) << "failed to get RadioReference of ap iface " << iface;
        return false;
    }
    if (ref.empty()) {
        LOG(ERROR) << "No radioReference for iface " << iface;
        return false;
    }
    return true;
}

bool base_wlan_hal_whm::whm_get_radio_path(const std::string &iface, std::string &path)
{
    return m_ambiorix_cl.resolve_path(wbapi_utils::search_path_radio_by_iface(iface), path);
}

std::string base_wlan_hal_whm::get_radio_mac()
{
    if (m_radio_mac_address.empty()) {
        if (!beerocks::net::network_utils::linux_iface_get_mac(m_radio_info.iface_name,
                                                               m_radio_mac_address)) {
            LOG(ERROR) << "Failed to get radio mac from ifname " << m_radio_info.iface_name;
        }
    }
    return m_radio_mac_address;
}

sMacAddr base_wlan_hal_whm::get_bsta_mld_mac()
{
    LOG(WARNING) << "not implemented";
    return beerocks::net::network_utils::ZERO_MAC;
}

sMacAddr base_wlan_hal_whm::get_ap_mld_mac()
{
    LOG(WARNING) << "not implemented";
    return beerocks::net::network_utils::ZERO_MAC;
}

bool base_wlan_hal_whm::get_channel_utilization(uint8_t &channel_utilization)
{
    uint16_t chLoad;
    m_ambiorix_cl.get_param(chLoad, m_radio_path, "ChannelLoad");

    //convert channel load from ratio 100 to ratio 255
    channel_utilization = (chLoad * UINT8_MAX) / 100;
    return true;
}

bool base_wlan_hal_whm::refresh_radio_capabilities()
{
    if (m_radio_path.empty()) {
        m_ambiorix_cl.resolve_path(wbapi_utils::search_path_radio_by_iface(m_radio_info.iface_name),
                                   m_radio_path);
    }
    auto radio = m_ambiorix_cl.get_object(m_radio_path);
    if (!radio) {
        LOG(ERROR) << " cannot fill channels max tx power, radio object missing ";
        return false;
    }

    std::string s_chipset_vendor;
    radio->read_child(s_chipset_vendor, "ChipsetVendor");
    m_radio_info.chipset_vendor = s_chipset_vendor;
    radio->read_child(m_radio_info.supported_standards, "SupportedStandards");

    std::string s_val;
    std::string op_std_format;
    std::string operating_standards;
    radio->read_child(op_std_format, "OperatingStandardsFormat");
    radio->read_child(operating_standards, "OperatingStandards");
    const bool is_6ghz = (m_radio_info.frequency_band == beerocks::eFreqType::FREQ_6G);
    if (op_std_format == "Legacy") {
        // Legacy - maximum supported operating standard
        uint8_t rank = 0;
        if (operating_standards == "n")
            rank = 1;
        if (operating_standards == "ac")
            rank = 2;
        if (operating_standards == "ax")
            rank = 3;
        if (operating_standards == "be")
            rank = 4;
        if (operating_standards == "bn")
            rank = 5;

        m_radio_info.ht_supported  = !is_6ghz && (rank >= 1);
        m_radio_info.vht_supported = !is_6ghz && (rank >= 2);
        m_radio_info.he_supported  = (rank >= 3);
        m_radio_info.eht_supported = (rank >= 4);
    } else {
        // Standard - comma separated list
        const auto standards = beerocks::string_utils::str_split(operating_standards, ',');
        const auto has_std   = [&](const char *std_name) {
            return std::find(standards.begin(), standards.end(), std_name) != standards.end();
        };
        m_radio_info.ht_supported  = has_std("n");
        m_radio_info.vht_supported = has_std("ac");
        m_radio_info.he_supported  = has_std("ax");
        m_radio_info.eht_supported = has_std("be");
    }

    //HT capabilities
    if (m_radio_info.ht_supported) {
        struct beerocks::net::sHTCapabilities *ht_caps_ptr =
            (struct beerocks::net::sHTCapabilities *)(&m_radio_info.ht_capability);

        if (radio->read_child(s_val, "RadCapabilitiesHTStr")) {
            m_radio_info.ht_capability = 0;
            auto ht_pwhm_vec           = beerocks::string_utils::str_split(s_val, ',');
            if (std::find(ht_pwhm_vec.begin(), ht_pwhm_vec.end(), "SHORT_GI_20") !=
                ht_pwhm_vec.end()) {
                ht_caps_ptr->short_gi_support_20mhz = 1;
            }
            if (std::find(ht_pwhm_vec.begin(), ht_pwhm_vec.end(), "SHORT_GI_40") !=
                ht_pwhm_vec.end()) {
                ht_caps_ptr->short_gi_support_40mhz = 1;
            }
            if (std::find(ht_pwhm_vec.begin(), ht_pwhm_vec.end(), "CAP_40") != ht_pwhm_vec.end()) {
                ht_caps_ptr->ht_support_40mhz = 1;
            }
        }

        /* 0 means "MCS not supported", so a failed read cannot fabricate streams. */
        m_radio_info.ht_mcs_set.fill(0);
        if (radio->read_child(s_val, "SupportedHtMcsSet")) {
            auto nBytes = b64_decode(s_val.c_str(), m_radio_info.ht_mcs_set.data(),
                                     m_radio_info.ht_mcs_set.size());
            if (nBytes != beerocks::message::HT_MCS_SET_SIZE) {
                LOG(ERROR) << "Failed to decode SupportedHtMcsSet str, got " << nBytes
                           << " bytes, expected " << int(beerocks::message::HT_MCS_SET_SIZE);
            }
        } else {
            LOG(WARNING) << "SupportedHtMcsSet is missing";
        }

        /*
         * 9.4.2.55.4 Supported MCS Set field: bytes 0..9 are the Rx MCS Bitmask, one bit per
         * MCS index. Byte i covers MCS 8i..8i+7, which for the equal-modulation range
         * MCS 0..31 is exactly spatial stream i+1, so a non-zero byte i means stream i+1 is
         * supported. Bytes 4..9 are skipped: MCS 32 is the 40MHz duplicate mode and
         * MCS 33..76 are unequal-modulation rates, neither of which are extra streams.
         */
        uint8_t nss = 0;
        for (uint8_t i = 0; i < RX_HT_MCS_EQUAL_MOD_LEN; i++) {
            if (m_radio_info.ht_mcs_set[i]) {
                nss = i + 1;
            }
        }
        if (!nss) {
            LOG(WARNING) << "HT Rx MCS bitmask advertises no MCS 0..31, assuming 1 SS";
            nss = 1;
        }

        /* The AP HT Capabilities TLV encodes NSS-1, so 0 means one stream. */
        ht_caps_ptr->max_num_of_supported_rx_spatial_streams = nss - 1;
        ht_caps_ptr->max_num_of_supported_tx_spatial_streams = nss - 1;

        LOG(DEBUG) << "HT caps: nss=" << unsigned(nss)
                   << " sgi20=" << unsigned(ht_caps_ptr->short_gi_support_20mhz)
                   << " sgi40=" << unsigned(ht_caps_ptr->short_gi_support_40mhz)
                   << " bw40=" << unsigned(ht_caps_ptr->ht_support_40mhz);
    }

    /*
     * Number of spatial streams held by a VHT (9.4.2.157.3) / HE (9.4.2.248.4) 16-bit MCS map.
     * Each stream occupies 2 bits and 3 is the "not supported" sentinel.
     * Returns the stream count 1..8, or 0 when the map supports no stream at all.
     */
    auto calc_nss = [](const uint8_t *mcsSet, uint8_t offset) {
        uint8_t nss  = 0;
        uint16_t mcs = 0;
        memcpy(&mcs, &mcsSet[offset], sizeof(mcs));
        /* up to 8 ss */
        for (int i = 0; i < 8; i++) {
            if (((mcs >> (2 * i)) & 0x3) < 3) {
                nss = i + 1;
            }
        }
        return nss;
    };

    //VHT capabilities
    if (m_radio_info.vht_supported) {
        struct beerocks::net::sVHTCapabilities *vht_caps_ptr =
            (struct beerocks::net::sVHTCapabilities *)(&m_radio_info.vht_capability);

        if (radio->read_child(s_val, "RadCapabilitiesVHTStr")) {
            m_radio_info.vht_capability = 0;
            auto vht_pwhm_vec           = beerocks::string_utils::str_split(s_val, ',');
            if (std::find(vht_pwhm_vec.begin(), vht_pwhm_vec.end(), "SGI_80") !=
                vht_pwhm_vec.end()) {
                vht_caps_ptr->short_gi_support_80mhz = 1;
            }
            if (std::find(vht_pwhm_vec.begin(), vht_pwhm_vec.end(), "SGI_160") !=
                vht_pwhm_vec.end()) {
                vht_caps_ptr->short_gi_support_160mhz_and_80_80mhz = 1;
                vht_caps_ptr->vht_support_160mhz                   = 1;
            }
            if (std::find(vht_pwhm_vec.begin(), vht_pwhm_vec.end(), "SU_BFR") !=
                vht_pwhm_vec.end()) {
                vht_caps_ptr->su_beamformer_capable = 1;
            }
            if (std::find(vht_pwhm_vec.begin(), vht_pwhm_vec.end(), "MU_BFR") !=
                vht_pwhm_vec.end()) {
                vht_caps_ptr->mu_beamformer_capable = 1;
            }
        }

        /* 0xff is "no stream supported", so a failed read cannot fabricate streams. */
        m_radio_info.vht_mcs_set.fill(0xff);
        if (radio->read_child(s_val, "SupportedVhtMcsNssSet")) {
            auto nBytes = b64_decode(s_val.c_str(), m_radio_info.vht_mcs_set.data(),
                                     m_radio_info.vht_mcs_set.size());
            if (nBytes != beerocks::message::VHT_MCS_SET_SIZE) {
                LOG(ERROR) << "Failed to decode SupportedVhtMcsNssSet str, got " << nBytes
                           << " bytes, expected " << int(beerocks::message::VHT_MCS_SET_SIZE);
            }
        } else {
            LOG(WARNING) << "SupportedVhtMcsNssSet is missing";
        }

        uint8_t rx_nss = calc_nss(m_radio_info.vht_mcs_set.data(), RX_VHT_MCS_MAP_OFFSET);
        uint8_t tx_nss = calc_nss(m_radio_info.vht_mcs_set.data(), TX_VHT_MCS_MAP_OFFSET);
        if (!rx_nss || !tx_nss) {
            LOG(WARNING) << "VHT MCS map advertises no usable stream (rx=" << unsigned(rx_nss)
                         << " tx=" << unsigned(tx_nss) << "), assuming 1 SS";
            rx_nss = std::max<uint8_t>(rx_nss, 1);
            tx_nss = std::max<uint8_t>(tx_nss, 1);
        }

        /* The AP VHT Capabilities TLV encodes NSS-1, so 0 means one stream. */
        vht_caps_ptr->max_num_of_supported_rx_spatial_streams = rx_nss - 1;
        vht_caps_ptr->max_num_of_supported_tx_spatial_streams = tx_nss - 1;

        LOG(DEBUG) << "VHT caps: rx_nss=" << unsigned(rx_nss) << " tx_nss=" << unsigned(tx_nss)
                   << " sgi80=" << unsigned(vht_caps_ptr->short_gi_support_80mhz)
                   << " sgi160=" << unsigned(vht_caps_ptr->short_gi_support_160mhz_and_80_80mhz)
                   << " bw160=" << unsigned(vht_caps_ptr->vht_support_160mhz)
                   << " su_bfr=" << unsigned(vht_caps_ptr->su_beamformer_capable)
                   << " mu_bfr=" << unsigned(vht_caps_ptr->mu_beamformer_capable);
    }

    //HE capabilities
    if (m_radio_info.he_supported) {
        struct beerocks::net::sHECapabilities *he_caps_ptr =
            (struct beerocks::net::sHECapabilities *)(&m_radio_info.he_capability);

        if (radio->read_child(s_val, "RadCapabilitiesHePhysStr")) {
            m_radio_info.he_capability = 0;
            auto he_pwhm_vec           = beerocks::string_utils::str_split(s_val, ',');
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "SU_BEAMFORMER") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->su_beamformer_capable = 1;
            }
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "MU_BEAMFORMER") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->mu_beamformer_capable = 1;
            }
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "160MHZ_5GHZ") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->he_support_160mhz = 1;
            }
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "160_80_80_MHZ_5GHZ") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->he_support_80_80mhz = 1;
            }
        }
        if (radio->read_child(s_val, "HeCapsSupported")) {
            auto he_pwhm_vec = beerocks::string_utils::str_split(s_val, ',');
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "DL_OFDMA") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->dl_ofdm_capable = 1;
            }
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "UL_OFDMA") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->ul_ofdm_capable = 1;
            }
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "DL_MUMIMO") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->dl_mu_mimo_and_ofdm_capable = 1;
            }
            if (std::find(he_pwhm_vec.begin(), he_pwhm_vec.end(), "UL_MUMIMO") !=
                he_pwhm_vec.end()) {
                he_caps_ptr->ul_mu_mimo_and_ofdm_capable = 1;
                he_caps_ptr->ul_mu_mimo_capable          = 1;
            }
        }

        /* 0xff is "no stream supported", so a failed read cannot fabricate streams. */
        m_radio_info.he_mcs_set.fill(0xff);
        if (radio->read_child(s_val, "SupportedHeMcsNssSet")) {
            auto nBytes = b64_decode(s_val.c_str(), m_radio_info.he_mcs_set.data(),
                                     m_radio_info.he_mcs_set.size());
            if (nBytes != beerocks::message::HE_MCS_SET_SIZE) {
                LOG(ERROR) << "Failed to decode SupportedHeMcsNssSet str, got " << nBytes
                           << " bytes, expected " << int(beerocks::message::HE_MCS_SET_SIZE);
            }
        } else {
            LOG(WARNING) << "SupportedHeMcsNssSet is missing";
        }

        /*
         * The 160MHz and 80+80MHz MCS maps are only present when the matching PHY capability
         * bit is set (cf. ieee80211_he_mcs_nss_size()). nl80211 always dumps all 12 bytes, so
         * absent maps arrive zeroed - and an all-zero map decodes as "8 streams at MCS 0-7",
         * which would always win the std::max and overstate the stream count.
         */
        const uint8_t *he_mcs_set = m_radio_info.he_mcs_set.data();

        uint8_t rx_nss = calc_nss(he_mcs_set, RX_HE_MCS_MAP_80_OFFSET);
        uint8_t tx_nss = calc_nss(he_mcs_set, TX_HE_MCS_MAP_80_OFFSET);

        if (he_caps_ptr->he_support_160mhz) {
            rx_nss = std::max(rx_nss, calc_nss(he_mcs_set, RX_HE_MCS_MAP_160_OFFSET));
            tx_nss = std::max(tx_nss, calc_nss(he_mcs_set, TX_HE_MCS_MAP_160_OFFSET));
        }

        if (he_caps_ptr->he_support_80_80mhz) {
            rx_nss = std::max(rx_nss, calc_nss(he_mcs_set, RX_HE_MCS_MAP_8080_OFFSET));
            tx_nss = std::max(tx_nss, calc_nss(he_mcs_set, TX_HE_MCS_MAP_8080_OFFSET));
        }

        if (!rx_nss || !tx_nss) {
            LOG(WARNING) << "HE MCS map advertises no usable stream (rx=" << unsigned(rx_nss)
                         << " tx=" << unsigned(tx_nss) << "), assuming 1 SS";
            rx_nss = std::max<uint8_t>(rx_nss, 1);
            tx_nss = std::max<uint8_t>(tx_nss, 1);
        }

        /* The AP HE Capabilities TLV encodes NSS-1, so 0 means one stream. */
        he_caps_ptr->max_num_of_supported_rx_spatial_streams = rx_nss - 1;
        he_caps_ptr->max_num_of_supported_tx_spatial_streams = tx_nss - 1;

        LOG(DEBUG) << "HE caps: rx_nss=" << unsigned(rx_nss) << " tx_nss=" << unsigned(tx_nss)
                   << " bw160=" << unsigned(he_caps_ptr->he_support_160mhz)
                   << " bw80p80=" << unsigned(he_caps_ptr->he_support_80_80mhz)
                   << " su_bfr=" << unsigned(he_caps_ptr->su_beamformer_capable)
                   << " mu_bfr=" << unsigned(he_caps_ptr->mu_beamformer_capable);

        //Wi-Fi 6 capabilities
        struct beerocks::net::sWIFI6Capabilities *wifi6_caps_ptr =
            (struct beerocks::net::sWIFI6Capabilities *)(&m_radio_info.wifi6_capability);
        wifi6_caps_ptr->spatial_reuse = 0;

        const std::string spatial_reuse_path = m_radio_path + "IEEE80211ax.";
        std::string tmp_bitmap;

        AmbiorixVariantSmartPtr spatial_reuse_path_obj =
            m_ambiorix_cl.get_object(spatial_reuse_path);
        if (!spatial_reuse_path_obj) {
            LOG(ERROR) << "Failed to get object: " << spatial_reuse_path;
        } else {
            bool spatial_reuse_supported = false;

            uint8_t tmp_bss_color = 0;
            if (spatial_reuse_path_obj->read_child(tmp_bss_color, "BssColor")) {
                spatial_reuse_supported = true;
            }

            bool tmp_bool = false;
            if (spatial_reuse_path_obj->read_child(tmp_bool, "BssColorPartial")) {
                spatial_reuse_supported = true;
            }
            if (spatial_reuse_path_obj->read_child(tmp_bool, "SRGInformationValid") && tmp_bool) {
                spatial_reuse_supported = true;
            }
            if (spatial_reuse_path_obj->read_child(tmp_bool, "NonSRGOffsetValid") && tmp_bool) {
                spatial_reuse_supported = true;
            }
            if (spatial_reuse_path_obj->read_child(tmp_bitmap, "SRGBSSColorBitmap") &&
                !tmp_bitmap.empty()) {
                spatial_reuse_supported = true;
            }
            if (spatial_reuse_path_obj->read_child(tmp_bitmap, "SRGPartialBSSIDBitmap") &&
                !tmp_bitmap.empty()) {
                spatial_reuse_supported = true;
            }
            if (spatial_reuse_path_obj->read_child(tmp_bitmap, "NeighborBSSColorInUseBitmap") &&
                !tmp_bitmap.empty()) {
                spatial_reuse_supported = true;
            }

            if (spatial_reuse_supported) {
                LOG(INFO) << "Spatial Reuse support is true";
                wifi6_caps_ptr->spatial_reuse = 1;
            }
        }

        if (radio->read_child(s_val, "RadCapabilitiesHeMacStr")) {
            auto wifi6_pwhm_vec = beerocks::string_utils::str_split(s_val, ',');
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(), "TWT_REQ") !=
                wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->twt_requester = 1;
            }
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(), "TWT_RESP") !=
                wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->twt_responder = 1;
            }
        }

        wifi6_caps_ptr->dl_ofdma            = he_caps_ptr->dl_ofdm_capable;
        wifi6_caps_ptr->ul_ofdma            = he_caps_ptr->ul_ofdm_capable;
        wifi6_caps_ptr->ul_mu_mimo          = he_caps_ptr->ul_mu_mimo_and_ofdm_capable;
        wifi6_caps_ptr->he_support_160mhz   = he_caps_ptr->he_support_160mhz;
        wifi6_caps_ptr->he_support_80_80mhz = he_caps_ptr->he_support_80_80mhz;

        /*
         * 17.2.72 AP Wi-Fi 6 Capabilities TLV (EMR6)
         * The MCS NSS length shall be one of these values: 4, 8, or 12.
         * length = 4 (base) +4 if 160MHz, +4 if 80+80MHz supported.
         */
        wifi6_caps_ptr->mcs_nss_length =
            4 + (4 * !!he_caps_ptr->he_support_160mhz) + (4 * !!he_caps_ptr->he_support_80_80mhz);

        if (radio->read_child(s_val, "RadCapabilitiesHePhysStr")) {
            auto wifi6_pwhm_vec = beerocks::string_utils::str_split(s_val, ',');
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(),
                          "BEAMFORMEE_STS_LE_80MHZ") != wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->beamformee_sts_less_80mhz = 1;
            }
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(),
                          "BEAMFORMEE_STD_GT_80MHZ") != wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->beamformee_sts_greater_80mhz = 1;
            }
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(), "SU_BEAMFORMER") !=
                wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->su_beamformer = 1;
            }
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(), "SU_BEAMFORMEE") !=
                wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->su_beamformee = 1;
            }
            if (std::find(wifi6_pwhm_vec.begin(), wifi6_pwhm_vec.end(), "MU_BEAMFORMER") !=
                wifi6_pwhm_vec.end()) {
                wifi6_caps_ptr->mu_Beamformer_status = 1;
            }
        }
    }

    uint32_t max_bss;
    if (!radio->read_child(max_bss, "MaxSupportedSSIDs")) {
        max_bss = 0;
        // agent shall use legacy method counting current instances of WiFi.AccessPoint.[RadioReference == m_radio_path].
    }
    LOG(INFO) << "set radio_max_bss_supported for [" << m_radio_path << "] to " << max_bss;
    m_radio_info.radio_max_bss_supported = uint8_t(max_bss);

    if (m_radio_info.eht_supported) {
        update_eht_capabilities();
        update_max_mld_links();
    }

    read_qos_management_support();

    return true;
}

void base_wlan_hal_whm::remove_vap_info(int id)
{
    if (m_radio_info.available_vaps.find(id) == m_radio_info.available_vaps.end()) {
        return;
    }

    LOG(WARNING) << "Removed VAP " << m_radio_info.available_vaps[id].bss << " id (" << id << ") ";
    m_vapsExtInfo.erase(m_radio_info.available_vaps[id].bss);
    m_radio_info.available_vaps.erase(id);
}

void base_wlan_hal_whm::subscribe_to_scan_complete_events()
{

    auto event_handler        = std::make_shared<sAmbiorixEventHandler>();
    event_handler->event_type = AMX_CL_SCAN_COMPLETE_EVT;

    event_handler->callback_fn = [this](AmbiorixVariant &event_data) -> void {
        std::string notif_name;
        if (!event_data.read_child(notif_name, "notification") || notif_name.empty()) {
            LOG(DEBUG) << " Received Notification  without 'notification' param!";
            return;
        }
        if (notif_name != AMX_CL_SCAN_COMPLETE_EVT) {
            LOG(DEBUG) << " Received wrong Notification : " << notif_name
                       << " instead of: " << AMX_CL_SCAN_COMPLETE_EVT;
            return;
        }

        std::string result;
        if (!event_data.read_child(result, "Result")) {
            LOG(ERROR) << " received ScanComplete event without Result param!";
            return;
        }

        process_scan_complete_event(result);
    };

    std::string filter = "(path matches '" + m_radio_path +
                         "$')"
                         " && (notification == '" +
                         AMX_CL_SCAN_COMPLETE_EVT + "')";

    m_ambiorix_cl.subscribe_to_object_event(m_radio_path, event_handler, filter);
}

void base_wlan_hal_whm::populate_channels_max_tx_power()
{

    if (m_radio_path.empty()) {
        m_ambiorix_cl.resolve_path(wbapi_utils::search_path_radio_by_iface(m_radio_info.iface_name),
                                   m_radio_path);
    }
    auto radio = m_ambiorix_cl.get_object(m_radio_path);
    if (!radio) {
        LOG(ERROR) << " cannot fill channels max tx power, radio object missing ";
        return;
    }

    std::string s_val;
    if (radio->read_child(s_val, "PossibleChannels")) {
        auto channels_vec = beerocks::string_utils::str_split(s_val, ',');
        for (auto &chan_str : channels_vec) {
            uint16_t chanNum = beerocks::string_utils::stoi(chan_str);
            AmbiorixVariant result;
            AmbiorixVariant args(AMXC_VAR_ID_HTABLE);
            args.add_child("channel", chanNum);
            if (m_ambiorix_cl.call(m_radio_path, "getMaxTransmitPowerdBm", args, result)) {
                auto &channel_info   = m_radio_info.channels_list[chanNum];
                auto results_as_list = result.read_children<AmbiorixVariantListSmartPtr>();
                if (!results_as_list) {
                    LOG(ERROR) << "failed reading results!";
                }
                if (!(*results_as_list)[0].get(channel_info.tx_power_dbm)) {
                    LOG(ERROR) << "failed getting results!";
                }
            }
        }
    }
}

void base_wlan_hal_whm::update_station_path(const std::string &mac_addr, const std::string &path,
                                            const char *event)
{
    std::string lower_case_mac(mac_addr);
    std::transform(lower_case_mac.begin(), lower_case_mac.end(), lower_case_mac.begin(), ::tolower);

    LOG(DEBUG) << "update_station_path station: " << lower_case_mac << " event: " << event;

    auto sta_it = m_station_paths.find(lower_case_mac);
    if (sta_it == m_station_paths.end()) {
        m_station_paths.emplace(lower_case_mac, path);
    } else {
        //enforce the path
        sta_it->second = path;
    }
}

const std::string base_wlan_hal_whm::get_station_path(const std::string &mac_addr)
{
    std::string lower_case_mac(mac_addr);
    std::transform(lower_case_mac.begin(), lower_case_mac.end(), lower_case_mac.begin(), ::tolower);

    auto sta_it = m_station_paths.find(lower_case_mac);
    if (sta_it == m_station_paths.end()) {
        LOG(DEBUG) << "get_station_path unknown station: " << lower_case_mac;
        return {};
    }
    return sta_it->second;
}

void base_wlan_hal_whm::remove_station_path(const std::string &mac_addr, const std::string &path,
                                            const char *event)
{
    std::string lower_case_mac(mac_addr);
    std::transform(lower_case_mac.begin(), lower_case_mac.end(), lower_case_mac.begin(), ::tolower);

    auto sta_it = m_station_paths.find(lower_case_mac);
    if (sta_it != m_station_paths.end()) {
        if (sta_it->second != path) {
            LOG(DEBUG) << "Keeping current station path for " << lower_case_mac
                       << " while processing stale path " << path << " event: " << event;
            return;
        }

        // erase(iterator) because erase(key) can throw exceptions
        m_station_paths.erase(sta_it);

        LOG(DEBUG) << "remove_station_path station: " << lower_case_mac << " event: " << event;
        return;
    }
    LOG(DEBUG) << "remove_station_path unknown station: " << lower_case_mac << " event: " << event;
}

} // namespace whm
} // namespace bwl
