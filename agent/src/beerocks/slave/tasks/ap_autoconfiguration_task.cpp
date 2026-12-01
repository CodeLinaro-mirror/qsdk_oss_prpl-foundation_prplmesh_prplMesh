/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ap_autoconfiguration_task.h"
#include "link_metrics_collection_task.h"
#include "service_prioritization_task.h"
#include "traffic_separation_task.h"

#include "../agent_db.h"
#include "../son_slave_thread.h"
#include "../tlvf_utils.h"
#include "multi_vendor.h"
#include <bcl/beerocks_config_file.h>

#include <bcl/beerocks_utils.h>
#include <bcl/beerocks_version.h>
#include <bcl/beerocks_wifi_channel.h>
#include <bcl/network/network_utils.h>
#include <mapf/common/utils.h>

#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <beerocks/tlvf/beerocks_message_control.h>
#include <beerocks/tlvf/beerocks_message_monitor.h>
#include <beerocks/tlvf/beerocks_message_platform.h>

#include <tlvf/WSC/m1.h>
#include <tlvf/airties/eAirtiesTLVId.h>
#include <tlvf/airties/tlvAirtiesMsgType.h>
#include <tlvf/airties/tlvAirtiesRadioCapability.h>
#include <tlvf/airties/tlvAirtiesServiceStatus.h>
#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/ieee_1905_1/tlvAutoconfigFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSearchedRole.h>
#include <tlvf/ieee_1905_1/tlvSupportedFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSupportedRole.h>
#include <tlvf/wfa_map/tlvAgentApMldConfiguration.h>
#include <tlvf/wfa_map/tlvApRadioIdentifier.h>
#include <tlvf/wfa_map/tlvBackhaulStaMldConfiguration.h>
#include <tlvf/wfa_map/tlvBssAdvancedConfiguration.h>
#include <tlvf/wfa_map/tlvChannelScanReportingPolicy.h>
#include <tlvf/wfa_map/tlvControllerCapability.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvProfile2ApRadioAdvancedCapabilities.h>
#include <tlvf/wfa_map/tlvProfile2Default802dotQSettings.h>
#include <tlvf/wfa_map/tlvProfile2MultiApProfile.h>
#include <tlvf/wfa_map/tlvProfile2TrafficSeparationPolicy.h>
#include <tlvf/wfa_map/tlvProfile2UnsuccessfulAssociationPolicy.h>
#include <tlvf/wfa_map/tlvQoSManagementPolicy.h>
#include <tlvf/wfa_map/tlvRsnParametersConfiguration.h>
#include <tlvf/wfa_map/tlvSearchedService.h>
#include <tlvf/wfa_map/tlvSteeringPolicy.h>
#include <tlvf/wfa_map/tlvSupportedService.h>

#include <beerocks/tlvf/beerocks_message_control.h>

#include <bpl/bpl_board.h>
#include <bpl/bpl_cfg.h>

#include <algorithm>
#include <functional>
#include <sstream>

#include <easylogging++.h>

#include <sstream>

using namespace beerocks;
using namespace net;
using namespace multi_vendor;

namespace {
bool is_wired_backhaul_candidate(const std::string &iface_name)
{
    auto db = AgentDB::get();
    return std::any_of(db->ethernet.wan_candidates.begin(), db->ethernet.wan_candidates.end(),
                       [&](const AgentDB::sEthernetPort &candidate) {
                           return candidate.iface_name == iface_name;
                       });
}

bool is_lan_ethernet_iface(const std::string &iface_name)
{
    auto db = AgentDB::get();
    return std::any_of(db->ethernet.lan.begin(), db->ethernet.lan.end(),
                       [&](const AgentDB::sEthernetPort &lan_iface) {
                           return lan_iface.iface_name == iface_name;
                       });
}

void update_traffic_separation_policy_state(AgentDB::SafeDB &db, bool policy_tlv_present)
{
    // An absent TLV does not replace the current policy.
    if (policy_tlv_present) {
        db->traffic_separation.is_enabled = !db->traffic_separation.ssid_vid_mapping.empty();
    }

    if (db->traffic_separation.is_enabled) {
        return;
    }

    // An explicit empty TS policy is authoritative over default settings and
    // backhaul Primary VLAN telemetry until a non-empty policy is received.
    db->traffic_separation.primary_vlan_id = net::UNCONFIGURED_VLAN_ID;
    db->traffic_separation.default_pcp     = 0;
    db->traffic_separation.secondary_vlans_ids.clear();
}

bool is_valid_op_std(const std::string &radio_iface,
                     const airties::tlvAirtiesRadioCapability::sStandards &op_std)
{
    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(ERROR) << "Radio of iface " << radio_iface << " does not exist on the db";
        return false;
    }

    if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_24G) {
        if (op_std.s_80211a || op_std.s_80211ac) {
            LOG(ERROR) << "Invalid operating standards for freq type "
                       << beerocks::utils::convert_frequency_type_to_string(
                              radio->wifi_channel.get_freq_type());
            return false;
        }
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_5G) {
        if (op_std.s_80211b || op_std.s_80211g) {
            LOG(ERROR) << "Invalid operating standards for freq type "
                       << beerocks::utils::convert_frequency_type_to_string(
                              radio->wifi_channel.get_freq_type());
            return false;
        }
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_6G) {
        if (!(op_std.s_80211be || op_std.s_80211ax)) {
            LOG(ERROR) << "Invalid operating standards for freq type "
                       << beerocks::utils::convert_frequency_type_to_string(
                              radio->wifi_channel.get_freq_type());
            return false;
        }
    } else {
        LOG(ERROR) << "unsupported freq type"
                   << beerocks::utils::convert_frequency_type_to_string(
                          radio->wifi_channel.get_freq_type())
                   << ", iface=" << radio_iface;
        return false;
    }

    return true;
}

template <typename BssConfig>
bool is_bss_config_matching(const beerocks::AgentDB::sRadio::sFront::sBssid &local_bss,
                            const BssConfig &requested_bss)
{
    // TODO: bss_index matching (PPM-3625)

    // If both sides have vap_label, use it for matching.
    if (!local_bss.vap_label.empty() && !requested_bss.m2_config.vap_label.empty()) {
        return local_bss.vap_label == requested_bss.m2_config.vap_label;
    }

    // Fall back to vap_type matching
    const bool is_vap_type_applicable = (local_bss.vap_type != eVapType::OTHER) &&
                                        (requested_bss.m2_config.vap_type != eVapType::OTHER);

    // Match condition:
    // - vap_types are the same, except for both being OTHER
    const bool vap_type_matches =
        is_vap_type_applicable && (local_bss.vap_type == requested_bss.m2_config.vap_type);

    return vap_type_matches;
}

template <typename BssConfig>
bool is_bss_config_similar(const AgentDB::sRadio::sFront::sBssid &local_bss,
                           const BssConfig &requested_bss)
{
    LOG(TRACE) << "is_bss_config_similar for ssid=" << requested_bss.payload_config.ssid;
    // TODO: Need to expand the comparison to create a stricter match (PPM-2296)
    constexpr int minimal_similarity = 1;
    int matching_fields              = 0;

    const auto bss_type = requested_bss.payload_config.bss_type;

    // SSID
    if (local_bss.ssid == requested_bss.payload_config.ssid) {
        ++matching_fields;
    }

    // BSS Type
    const bool is_teardown =
        static_cast<bool>(bss_type & WSC::eWscVendorExtSubelementBssType::TEARDOWN);
    const bool is_backhaul_bss =
        static_cast<bool>(bss_type & WSC::eWscVendorExtSubelementBssType::BACKHAUL_BSS);
    const bool is_fronthaul_bss =
        static_cast<bool>(bss_type & WSC::eWscVendorExtSubelementBssType::FRONTHAUL_BSS);

    if (!is_teardown) {
        const bool local_exclusive     = local_bss.backhaul_bss != local_bss.fronthaul_bss;
        const bool requested_exclusive = is_backhaul_bss != is_fronthaul_bss;

        if (local_exclusive && requested_exclusive && (local_bss.backhaul_bss != is_backhaul_bss)) {
            return false;
        }
    }

    if (local_bss.active && !is_teardown) {
        ++matching_fields;
    }
    if (local_bss.backhaul_bss && is_backhaul_bss) {
        ++matching_fields;
    }
    if (local_bss.fronthaul_bss && is_fronthaul_bss) {
        ++matching_fields;
    }
    if (local_bss.hidden_ssid == requested_bss.m2_config.hidden_ssid) {
        ++matching_fields;
    }

    return matching_fields >= minimal_similarity;
}

template <typename BssConfig>
bool is_bss_reconfiguration_required(const AgentDB::sRadio::sFront::sBssid &local_bss,
                                     const BssConfig &requested_bss)
{
    const auto &payload   = requested_bss.payload_config;
    const auto &m2_config = requested_bss.m2_config;

    // SSID
    if (local_bss.ssid != payload.ssid) {
        LOG(DEBUG) << "SSID needs reconfiguration: " << local_bss.ssid << " != " << payload.ssid;
        return true;
    }

    const auto bss_type = payload.bss_type;

    const bool is_teardown =
        static_cast<bool>(bss_type & WSC::eWscVendorExtSubelementBssType::TEARDOWN);
    const bool is_backhaul_bss =
        static_cast<bool>(bss_type & WSC::eWscVendorExtSubelementBssType::BACKHAUL_BSS);
    const bool is_fronthaul_bss =
        static_cast<bool>(bss_type & WSC::eWscVendorExtSubelementBssType::FRONTHAUL_BSS);

    if (local_bss.active && is_teardown) {
        return true;
    }
    if (local_bss.backhaul_bss && !is_backhaul_bss) {
        return true;
    }
    if (local_bss.fronthaul_bss && !is_fronthaul_bss) {
        return true;
    }
    if (local_bss.hidden_ssid != m2_config.hidden_ssid) {
        return true;
    }

    // TODO: fix is_bss_reconfiguration_required always return true (PPM-3828)
    return true;
}

static inline std::string dump_bssid_compact(const beerocks::AgentDB::sRadio::sFront::sBssid &cfg)
{
    std::ostringstream out;
    out << "bssid{"
        << "mac=" << cfg.mac << " ssid=" << cfg.ssid << " vap=" << cfg.vap_type
        << " label=" << cfg.vap_label << " fh=" << cfg.fronthaul_bss << " bh=" << cfg.backhaul_bss
        << " hidden=" << cfg.hidden_ssid << "}";
    return out.str();
}

template <typename BssConfig> static inline std::string dump_bssconfig_compact(const BssConfig &cfg)
{
    std::ostringstream out;

    const auto &p  = cfg.payload_config;
    const auto &m2 = cfg.m2_config;

    out << "bss{"
        << "bssid=" << p.bssid << " ssid=" << p.ssid << " vap=" << m2.vap_type
        << " label=" << m2.vap_label << " auth=" << eWscAuth_str(p.auth_type)
        << " encr=" << eWscEncr_str(p.encr_type) << " key=" << p.network_key
        << " hidden=" << m2.hidden_ssid << " type="
        << eWscVendorExtSubelementBssType_str(
               static_cast<WSC::eWscVendorExtSubelementBssType>(p.bss_type))
        << "}";
    return out.str();
}

} // namespace

static constexpr uint8_t AUTOCONFIG_DISCOVERY_TIMEOUT_SECONDS    = 3;
static constexpr uint8_t MAX_WIRED_CONTROLLER_DISCOVERY_ATTEMPTS = 20;
#define HANDLE_THIRD_PARTY_ENABLE "1"
#define VENDOR_RADIO_CFG 0x05

#define FSM_MOVE_STATE(radio_iface, new_state)                                                     \
    ({                                                                                             \
        LOG(TRACE) << "AP_AUTOCONFIGURATION " << radio_iface                                       \
                   << " FSM: " << fsm_state_to_string(m_radios_conf_params[radio_iface].state)     \
                   << " --> " << fsm_state_to_string(new_state);                                   \
        m_radios_conf_params[radio_iface].state = new_state;                                       \
    })

const std::string ApAutoConfigurationTask::fsm_state_to_string(eState status)
{
    switch (status) {
    case eState::UNCONFIGURED:
        return "UNCONFIGURED";
    case eState::CONTROLLER_DISCOVERY:
        return "CONTROLLER_DISCOVERY";
    case eState::WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE:
        return "WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE";
    case eState::SEND_AP_AUTOCONFIGURATION_WSC_M1:
        return "SEND_AP_AUTOCONFIGURATION_WSC_M1";
    case eState::WAIT_AP_AUTOCONFIGURATION_WSC_M2:
        return "WAIT_AP_AUTOCONFIGURATION_WSC_M2";
    case eState::WAIT_AP_CONFIGURATION_COMPLETE:
        return "WAIT_AP_CONFIGURATION_COMPLETE";
    case eState::CONFIGURED:
        return "CONFIGURED";
    case eState::SKIPPED:
        return "SKIPPED";
    default:
        LOG(ERROR) << "state argument doesn't have an enum";
        break;
    }
    return std::string();
}

ApAutoConfigurationTask::ApAutoConfigurationTask(slave_thread &btl_ctx,
                                                 ieee1905_1::CmduMessageTx &cmdu_tx)
    : Task(eTaskType::AP_AUTOCONFIGURATION), m_btl_ctx(btl_ctx), m_cmdu_tx(cmdu_tx)
{
}

void ApAutoConfigurationTask::work()
{
    if (!m_task_is_active) {
        return;
    }

    uint8_t configured_aps_count = 0;
    for (auto &radios_conf_param_kv : m_radios_conf_params) {
        const auto &radio_iface = radios_conf_param_kv.first;
        auto &conf_params       = radios_conf_param_kv.second;
        switch (conf_params.state) {
        case eState::UNCONFIGURED: {
            break;
        }
        case eState::CONTROLLER_DISCOVERY: {
            auto db = AgentDB::get();

            auto radio = db->radio(radio_iface);
            if (!radio) {
                continue;
            }

            // If another radio with same band already finished the discovery phase, we can skip
            // directly to next phase (AP_CONFIGURATION).
            if (m_discovery_status[radio->wifi_channel.get_freq_type()].completed) {
                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
            }

            // If another radio with same band already have sent the
            // AP_AUTOCONFIGURATION_SEARCH_MESSAGE, we can skip and let it handle it.
            if (m_discovery_status[radio->wifi_channel.get_freq_type()].msg_sent) {
                continue;
            }

            if (send_ap_autoconfiguration_search_message(radio_iface)) {
                m_discovery_status[radio->wifi_channel.get_freq_type()].msg_sent = true;
            }

            if (m_discovery_status[radio->wifi_channel.get_freq_type()].skipped) {
                FSM_MOVE_STATE(radio_iface, eState::SKIPPED);
                break;
            }

            conf_params.timeout = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(AUTOCONFIG_DISCOVERY_TIMEOUT_SECONDS);

            FSM_MOVE_STATE(radio_iface, eState::WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE);
            break;
        }
        case eState::WAIT_FOR_CONTROLLER_DISCOVERY_COMPLETE: {
            auto db    = AgentDB::get();
            auto radio = db->radio(radio_iface);
            if (!radio) {
                continue;
            }

            auto &discovery_status = m_discovery_status[radio->wifi_channel.get_freq_type()];

            if (discovery_status.completed) {
                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
                break;
            }

            if (std::chrono::steady_clock::now() > conf_params.timeout) {
                // Wired backhaul selection only proves that a usable bridge port exists.
                // If controller discovery keeps timing out, the wired path is not valid and
                // BackhaulManager should restart without selecting wired again.
                if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
                    discovery_status.failed_attempts++;

                    if (discovery_status.failed_attempts >=
                            MAX_WIRED_CONTROLLER_DISCOVERY_ATTEMPTS &&
                        !discovery_status.wired_onboarding_failed_notified) {
                        discovery_status.wired_onboarding_failed_notified = true;
                        m_btl_ctx.send_event(slave_thread::eEvent::WIRED_ONBOARDING_FAILED);
                    }
                }

                FSM_MOVE_STATE(radio_iface, eState::CONTROLLER_DISCOVERY);
                discovery_status.msg_sent = false;
            }
            break;
        }
        case eState::SEND_AP_AUTOCONFIGURATION_WSC_M1: {
            send_ap_autoconfiguration_wsc_m1_message(radio_iface);
            conf_params.timeout =
                std::chrono::steady_clock::now() +
                std::chrono::seconds(beerocks::ieee1905_1_consts::AUTOCONFIG_M2_TIMEOUT_SECONDS);
            FSM_MOVE_STATE(radio_iface, eState::WAIT_AP_AUTOCONFIGURATION_WSC_M2);
            break;
        }
        case eState::WAIT_AP_AUTOCONFIGURATION_WSC_M2: {
            if (std::chrono::steady_clock::now() > conf_params.timeout) {

                // About to retry M1 after a timeout: the initial early
                // capability report already went out on discovery, so this
                // covers only actual retries, not the first M1 send.
                auto db = AgentDB::get();
                if (db->controller_info.early_ap_capability && !db->statuses.first_m2_received) {
                    LOG(DEBUG) << "M1 retry timeout for " << radio_iface
                               << ", resending early AP capability report";
                    m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_EARLY_AP_CAPABILITY);
                }

                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
            }
            break;
        }
        case eState::WAIT_AP_CONFIGURATION_COMPLETE: {
            configuration_complete_wait_action(radio_iface);
            break;
        }
        case eState::CONFIGURED: {
            if (conf_params.pending_renew) {
                conf_params.pending_renew = false;
                FSM_MOVE_STATE(radio_iface, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
            } else {
                configured_aps_count++;
            }
            break;
        }
        case eState::SKIPPED: {
            configured_aps_count++;
            break;
        }
        default:
            break;
        }
    }

    // Update status on the database.
    auto db = AgentDB::get();
    if (configured_aps_count > 0 && configured_aps_count == m_radios_conf_params.size()) {
        db->statuses.ap_autoconfiguration_completed = true;
        db->statuses.controller_connected           = true;
        m_task_is_active                            = false;
        LOG(DEBUG) << "Link to the controller is established";

        // Trigger TS once per completed autoconfiguration cycle.
        // Per-radio triggering causes repeated full reconciliation while radios are still settling.
        LOG(DEBUG) << "Trigger traffic separation after all radios are configured";
        m_btl_ctx.task_pool_try_send_event(eTaskType::TRAFFIC_SEPARATION,
                                           TrafficSeparationTask::eEvent::TS_APPLY);

        // Send pre-associated sta notification request to all radio
        for (const auto &radios_conf_param_kv : m_radios_conf_params) {
            const auto &radio_iface = radios_conf_param_kv.first;
            if (radios_conf_param_kv.second.state == eState::SKIPPED) {
                LOG(ERROR) << "Skipping send_ap_connected_sta_notifications_request for "
                           << radio_iface;
                continue;
            }
            if (!send_ap_connected_sta_notifications_request(radio_iface)) {
                LOG(ERROR) << "send_ap_connected_sta_notifications_request failed for "
                           << radio_iface;
                continue;
            }
            LOG(DEBUG) << "Pre-associated station notification request send done for radio iface "
                       << radio_iface;
        }
    }
}

void ApAutoConfigurationTask::handle_event(uint8_t event_enum_value, const void *event_obj)
{
    switch (eEvent(event_enum_value)) {
    case INIT_TASK: {
        auto db = AgentDB::get();

        db->statuses.ap_autoconfiguration_completed = false;
        db->statuses.controller_connected           = false;
        db->statuses.first_m2_received              = false;

        // Reset the discovery statuses.
        for (auto &discovery_status : m_discovery_status) {
            discovery_status.second = {};
        }
        m_task_is_active = false;
        break;
    }
    case START_AP_AUTOCONFIGURATION: {
        std::string bridge_iface_name;
        {
            auto db = AgentDB::get();
            for (const auto radio : db->get_radios_list()) {
                if (!radio) {
                    continue;
                }

                if (event_obj) {
                    auto specific_iface_ptr = reinterpret_cast<const std::string *>(event_obj);
                    if (*specific_iface_ptr != radio->front.iface_name) {
                        continue;
                    }
                }

                LOG(DEBUG) << "starting discovery sequence on radio_iface="
                           << radio->front.iface_name;
                FSM_MOVE_STATE(radio->front.iface_name, eState::CONTROLLER_DISCOVERY);
                m_task_is_active = true;
            }
            bridge_iface_name = db->bridge.iface_name;
        }

        /* Workaround: Send Gratuitous ARP to get autoconfig response
           from Controller which is available after hops greater than 1.
        */
        std::string str_iface_ip;
        std::string str_iface_mac;
        int arp_socket   = -1;
        int count        = 5;
        sMacAddr dst_mac = {.oct = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

        /* Get the IP address and MAC Address of the bridge */
        if (!network_utils::linux_iface_get_ip(bridge_iface_name, str_iface_ip)) {
            LOG(ERROR) << "Failed reading '" << bridge_iface_name << "' IP!";
            return;
        }
        if (!network_utils::linux_iface_get_mac(bridge_iface_name, str_iface_mac)) {
            LOG(ERROR) << "Failed reading '" << bridge_iface_name << "' MAC!";
            return;
        }
        /* Send Gratuitous ARP*/
        LOG(DEBUG) << "Sending Gratuitous ARP from "
                   << " Bridge: " << bridge_iface_name << " IP: " << str_iface_ip
                   << " Src MAC: " << str_iface_mac << " Dst MAC: " << tlvf::mac_to_string(dst_mac)
                   << " Count: " << count;

        network_utils::arp_send(bridge_iface_name, str_iface_ip, str_iface_ip, dst_mac,
                                tlvf::mac_from_string(str_iface_mac), count, arp_socket);
        // Call work() to not waste time, and send_ap_autoconfiguration_search_message immediately.
        work();
        break;
    }
    default: {
        LOG(DEBUG) << "Message handler doesn't exists for event type " << event_enum_value;
        break;
    }
    }
}

bool ApAutoConfigurationTask::handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                                          const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                                          std::shared_ptr<beerocks_header> beerocks_header)
{
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE: {
        handle_ap_autoconfiguration_response(cmdu_rx, iface_index, src_mac);
        return true;
    }
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE: {
        handle_ap_autoconfiguration_wsc(cmdu_rx);
        return true;
    }
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RENEW_MESSAGE: {
        handle_ap_autoconfiguration_wsc_renew(cmdu_rx);
        return true;
    }
    case ieee1905_1::eMessageType::BSTA_MLD_CONFIGURATION_REQUEST_MESSAGE: {
        handle_bsta_mld_configuration_request(cmdu_rx);
        return true;
    }
    case ieee1905_1::eMessageType::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE: {
        handle_multi_ap_policy_config_request(cmdu_rx);
        return true;
    }
    case ieee1905_1::eMessageType::AP_MLD_CONFIGURATION_REQUEST_MESSAGE: {
        return handle_ap_mld_configuration_request(cmdu_rx);
    }
    case ieee1905_1::eMessageType::BSS_CONFIGURATION_EXTENDED_REQUEST_MESSAGE: {
        return handle_bss_configuration_extended_request(cmdu_rx);
    }
    case ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE: {
        // Internally, the 'handle_vendor_specific' might not really handle
        // the CMDU, thus we need to return the real return value and not 'true'.
        return handle_vendor_specific(cmdu_rx, src_mac, fd, beerocks_header);
    }
    default: {
        // Message was not handled, therefore return false.
        return false;
    }
    }
}

const ApAutoConfigurationTask::sBssConfig *
ApAutoConfigurationTask::find_applied_bss_config(const std::vector<sBssConfig> &configs,
                                                 const sMacAddr &bssid, uint8_t bss_index)
{
    // Same matching as handle_rsn_parameters_configuration_tlv() and
    // handle_bss_advanced_configuration_tlv(), so the reported BSS is the one the Request was
    // applied on.
    auto it = std::find_if(configs.begin(), configs.end(), [&](const sBssConfig &config) {
        return (bssid != net::network_utils::ZERO_MAC && bssid == config.payload_config.bssid) ||
               (config.m2_config.bss_index != 0 && config.m2_config.bss_index == bss_index);
    });
    return it == configs.end() ? nullptr : &(*it);
}

bool ApAutoConfigurationTask::add_rsn_parameters_configuration_report(
    wfa_map::tlvRsnParametersConfiguration &requested, ieee1905_1::CmduMessageTx &report_tx)
{
    auto report = report_tx.addClass<wfa_map::tlvRsnParametersConfiguration>();
    if (!report) {
        LOG(ERROR) << "Failed adding RSN Parameters Configuration TLV";
        return false;
    }

    const auto wild_mac = tlvf::mac_from_string(network_utils::WILD_MAC_STRING);

    for (uint8_t r = 0; r < requested.num_radio(); ++r) {
        auto radio_tuple = requested.radios(r);
        if (!std::get<0>(radio_tuple)) {
            LOG(ERROR) << "Malformed RSN Parameters Configuration TLV";
            return false;
        }
        auto &requested_radio = std::get<1>(radio_tuple);

        std::string radio_iface;
        beerocks::eFreqType freq_type = beerocks::eFreqType::FREQ_UNKNOWN;
        {
            auto db    = AgentDB::get();
            auto radio = db->get_radio_by_mac(requested_radio.ruid(), AgentDB::eMacType::RADIO);
            if (!radio) {
                LOG(WARNING) << "RSN Parameters Configuration: unknown radio "
                             << requested_radio.ruid();
                continue;
            }
            radio_iface = radio->front.iface_name;
            freq_type   = radio->wifi_channel.get_freq_type();
        }
        const auto &applied = m_applied_bss_configs[radio_iface];

        auto report_radio = report->create_radios();
        if (!report_radio) {
            return false;
        }
        report_radio->ruid() = requested_radio.ruid();

        for (uint8_t b = 0; b < requested_radio.num_bss(); ++b) {
            auto bss_tuple = requested_radio.bsss(b);
            if (!std::get<0>(bss_tuple)) {
                LOG(ERROR) << "Malformed RSN Parameters Configuration TLV";
                return false;
            }
            auto &requested_bss = std::get<1>(bss_tuple);

            auto config = find_applied_bss_config(applied, requested_bss.bssid(),
                                                  requested_bss.bss_index());
            if (!config) {
                LOG(WARNING) << "RSN Parameters Configuration: no BSS matches BSSID "
                             << requested_bss.bssid()
                             << " BSS index=" << int(requested_bss.bss_index());
                continue;
            }

            // The Security IEs can only be generated for the RSN modes the Agent knows. The
            // fallback security mode selected for unrecognized IEs has none, the BSS is then left
            // out of the Report, which tells the Controller its RSN Parameters were not applied.
            if (config->additional_auth == son::wireless_utils::eAdditionalAuth::NONE) {
                LOG(WARNING) << "RSN Parameters Configuration: BSS index="
                             << int(config->m2_config.bss_index)
                             << " does not operate with an RSN mode, not reported";
                continue;
            }
            auto security_ies =
                son::wireless_utils::get_rsn_security_ies(config->additional_auth, freq_type);
            if (security_ies.empty()) {
                LOG(ERROR) << "No Security IEs for RSN mode " << int(config->additional_auth)
                           << " on band " << freq_type;
                return false;
            }

            auto report_bss = report_radio->create_bsss();
            if (!report_bss) {
                return false;
            }
            report_bss->bssid()     = config->payload_config.bssid == wild_mac
                                          ? net::network_utils::ZERO_MAC
                                          : config->payload_config.bssid;
            report_bss->bss_index() = config->m2_config.bss_index;
            if (!report_bss->set_security_ies(security_ies.data(), security_ies.size())) {
                LOG(ERROR) << "set_security_ies failed";
                return false;
            }
            if (!report_radio->add_bsss(report_bss)) {
                return false;
            }
        }
        if (!report->add_radios(report_radio)) {
            return false;
        }
    }
    return true;
}

bool ApAutoConfigurationTask::add_bss_advanced_configuration_report(
    wfa_map::tlvBssAdvancedConfiguration &requested, ieee1905_1::CmduMessageTx &report_tx)
{
    auto report = report_tx.addClass<wfa_map::tlvBssAdvancedConfiguration>();
    if (!report) {
        LOG(ERROR) << "Failed adding BSS Advanced Configuration TLV";
        return false;
    }

    const auto wild_mac = tlvf::mac_from_string(network_utils::WILD_MAC_STRING);

    for (uint8_t r = 0; r < requested.num_radio(); ++r) {
        auto radio_tuple = requested.radios(r);
        if (!std::get<0>(radio_tuple)) {
            LOG(ERROR) << "Malformed BSS Advanced Configuration TLV";
            return false;
        }
        auto &requested_radio = std::get<1>(radio_tuple);

        std::string radio_iface;
        {
            auto db    = AgentDB::get();
            auto radio = db->get_radio_by_mac(requested_radio.ruid(), AgentDB::eMacType::RADIO);
            if (!radio) {
                LOG(WARNING) << "BSS Advanced Configuration: unknown radio "
                             << requested_radio.ruid();
                continue;
            }
            radio_iface = radio->front.iface_name;
        }
        const auto &applied = m_applied_bss_configs[radio_iface];

        auto report_radio = report->create_radios();
        if (!report_radio) {
            return false;
        }
        report_radio->ruid() = requested_radio.ruid();

        for (uint8_t b = 0; b < requested_radio.num_bss(); ++b) {
            auto bss_tuple = requested_radio.bsss(b);
            if (!std::get<0>(bss_tuple)) {
                LOG(ERROR) << "Malformed BSS Advanced Configuration TLV";
                return false;
            }
            auto &requested_bss = std::get<1>(bss_tuple);

            auto config = find_applied_bss_config(applied, requested_bss.bssid(),
                                                  requested_bss.bss_index());
            if (!config) {
                LOG(WARNING) << "BSS Advanced Configuration: no BSS matches BSSID "
                             << requested_bss.bssid()
                             << " BSS index=" << int(requested_bss.bss_index());
                continue;
            }

            auto report_bss = report_radio->create_bsss();
            if (!report_bss) {
                return false;
            }
            report_bss->bssid()     = config->payload_config.bssid == wild_mac
                                          ? net::network_utils::ZERO_MAC
                                          : config->payload_config.bssid;
            report_bss->bss_index() = config->m2_config.bss_index;
            report_bss->bss_infos().ssid_advertisement =
                config->m2_config.hidden_ssid == WSC::eWscVendorExtHiddenSsid::ENABLED ? 0 : 1;
            if (!report_radio->add_bsss(std::move(report_bss))) {
                return false;
            }
        }
        if (!report->add_radios(std::move(report_radio))) {
            return false;
        }
    }
    return true;
}

bool ApAutoConfigurationTask::apply_bss_extended_configuration(
    ieee1905_1::CmduMessageRx &cmdu_rx,
    const std::shared_ptr<wfa_map::tlvRsnParametersConfiguration> &requested_rsn,
    const std::shared_ptr<wfa_map::tlvBssAdvancedConfiguration> &requested_advanced)
{
    // Radios listed in the Request
    std::vector<sMacAddr> ruids;
    auto add_ruid = [&ruids](const sMacAddr &ruid) {
        if (std::find(ruids.begin(), ruids.end(), ruid) == ruids.end()) {
            ruids.push_back(ruid);
        }
    };
    if (requested_rsn) {
        for (uint8_t r = 0; r < requested_rsn->num_radio(); ++r) {
            auto radio_tuple = requested_rsn->radios(r);
            if (!std::get<0>(radio_tuple)) {
                LOG(ERROR) << "Malformed RSN Parameters Configuration TLV";
                return false;
            }
            add_ruid(std::get<1>(radio_tuple).ruid());
        }
    }
    if (requested_advanced) {
        for (uint8_t r = 0; r < requested_advanced->num_radio(); ++r) {
            auto radio_tuple = requested_advanced->radios(r);
            if (!std::get<0>(radio_tuple)) {
                LOG(ERROR) << "Malformed BSS Advanced Configuration TLV";
                return false;
            }
            add_ruid(std::get<1>(radio_tuple).ruid());
        }
    }

    // Apply the Request on top of the configuration applied on each radio, through the same
    // steps as an M2 (EasyMesh R6 sections 7.1.2 and 7.1.3).
    for (const auto &ruid : ruids) {
        std::string radio_iface;
        beerocks::eFreqType freq_type = beerocks::eFreqType::FREQ_UNKNOWN;
        {
            auto db    = AgentDB::get();
            auto radio = db->get_radio_by_mac(ruid, AgentDB::eMacType::RADIO);
            if (!radio) {
                LOG(WARNING) << "BSS Configuration Extended Request: unknown radio " << ruid;
                continue;
            }
            radio_iface = radio->front.iface_name;
            freq_type   = radio->wifi_channel.get_freq_type();
        }

        auto applied_it = m_applied_bss_configs.find(radio_iface);
        if (applied_it == m_applied_bss_configs.end()) {
            LOG(WARNING) << "BSS Configuration Extended Request: radio " << ruid
                         << " has not been configured by an M2 yet";
            continue;
        }
        auto bss_infos = applied_it->second;

        if (!handle_rsn_parameters_configuration_tlv(cmdu_rx, bss_infos, ruid, freq_type)) {
            LOG(ERROR) << "handle_rsn_parameters_configuration_tlv has failed!";
            return false;
        }

        if (!handle_bss_advanced_configuration_tlv(cmdu_rx, bss_infos, ruid)) {
            LOG(ERROR) << "handle_bss_advanced_configuration_tlv has failed!";
            return false;
        }

        handle_bss_reconfiguration(radio_iface, bss_infos);
        if (bss_infos.empty()) {
            LOG(INFO) << "Reconfiguration is not needed";
            continue;
        }

        if (!populate_mld_id_in_bss_infos(radio_iface, bss_infos) ||
            !populate_mld_id_in_bss_infos(radio_iface, m_applied_bss_configs[radio_iface])) {
            LOG(ERROR) << "populate_mld_id_in_bss_infos has failed!";
            return false;
        }

        send_ap_bss_configuration_message(radio_iface, bss_infos);
    }

    // EasyMesh R6.1 §7.1.2 / §17.2.105: push the raw RSN Parameters (RSN Overriding) Security IEs
    // to the live BSS(es) so pWHM applies them to hostapd. This is in addition to the ModeEnabled
    // applied via the M2 reconfiguration path above. One UPDATE_RSN_OVERRIDE request is dispatched
    // to the AP manager per (RUID, BSSID); an empty Security IEs blob is a valid CLEAR request.
    if (requested_rsn) {
        auto db = AgentDB::get();
        for (uint8_t r = 0; r < requested_rsn->num_radio(); ++r) {
            auto radio_tuple = requested_rsn->radios(r);
            if (!std::get<0>(radio_tuple)) {
                continue;
            }
            auto &rsn_radio     = std::get<1>(radio_tuple);
            const sMacAddr ruid = rsn_radio.ruid();
            auto radio          = db->get_radio_by_mac(ruid, AgentDB::eMacType::RADIO);
            if (!radio) {
                continue;
            }
            const std::string radio_iface = radio->front.iface_name;

            for (uint8_t b = 0; b < rsn_radio.num_bss(); ++b) {
                auto bss_tuple = rsn_radio.bsss(b);
                if (!std::get<0>(bss_tuple)) {
                    continue;
                }
                auto &rsn_bss = std::get<1>(bss_tuple);

                // Resolve the target BSSID: prefer the explicit BSSID, fall back to the
                // 1-based BSS_Index slot into the radio's VAP list.
                sMacAddr target_bssid = rsn_bss.bssid();
                if (target_bssid == net::network_utils::ZERO_MAC && rsn_bss.bss_index() != 0 &&
                    static_cast<size_t>(rsn_bss.bss_index() - 1) < radio->front.bssids.size()) {
                    target_bssid = radio->front.bssids[rsn_bss.bss_index() - 1].mac;
                }
                if (target_bssid == net::network_utils::ZERO_MAC) {
                    continue;
                }

                auto req = message_com::create_vs_message<
                    beerocks_message::cACTION_APMANAGER_UPDATE_RSN_OVERRIDE_REQUEST>(m_cmdu_tx);
                if (!req) {
                    LOG(ERROR) << "Failed building cACTION_APMANAGER_UPDATE_RSN_OVERRIDE_REQUEST";
                    continue;
                }
                req->bssid()                = target_bssid;
                const uint16_t ies_len      = rsn_bss.security_ies_length();
                const uint8_t *ies_ptr      = rsn_bss.security_ies();
                if (ies_ptr != nullptr && ies_len > 0) {
                    if (!req->set_security_ies(ies_ptr, ies_len)) {
                        LOG(ERROR) << "Failed setting security_ies for RSN Override request";
                        continue;
                    }
                }
                // else: empty security_ies == CLEAR request (handled downstream).

                auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
                if (ap_manager_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
                    LOG(ERROR) << "No ap_manager fd for radio " << radio_iface
                               << ", skipping RSN Override push";
                    continue;
                }
                LOG(DEBUG) << "Dispatching UPDATE_RSN_OVERRIDE_REQUEST ruid=" << ruid
                           << " bssid=" << target_bssid << " security_ies_len=" << ies_len
                           << (ies_len == 0 ? " (CLEAR)" : "");
                m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
            }
        }
    }

    return true;
}

bool ApAutoConfigurationTask::handle_bss_configuration_extended_request(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    const auto mid = cmdu_rx.getMessageId();

    // EasyMesh R6 section 5.3.10.1: respond with an ACK within one second.
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE) ||
        !m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx)) {
        LOG(ERROR) << "Failed sending ACK for BSS Configuration Extended Request";
        return false;
    }

    auto requested_rsn      = cmdu_rx.getClass<wfa_map::tlvRsnParametersConfiguration>();
    auto requested_advanced = cmdu_rx.getClass<wfa_map::tlvBssAdvancedConfiguration>();
    if (!requested_rsn && !requested_advanced) {
        LOG(WARNING) << "BSS Configuration Extended Request has no TLV to handle";
        return true;
    }

    if (!apply_bss_extended_configuration(cmdu_rx, requested_rsn, requested_advanced)) {
        return false;
    }

    // EasyMesh R6 section 5.3.10.1: the Report includes the TLVs the Request included, with the
    // settings applied on the listed BSSs.
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::BSS_CONFIGURATION_EXTENDED_REPORT_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type BSS_CONFIGURATION_EXTENDED_REPORT_MESSAGE, has "
                      "failed";
        return false;
    }

    if (requested_rsn && !add_rsn_parameters_configuration_report(*requested_rsn, m_cmdu_tx)) {
        LOG(ERROR) << "Failed building RSN Parameters Configuration TLV of the report";
        return false;
    }

    if (requested_advanced &&
        !add_bss_advanced_configuration_report(*requested_advanced, m_cmdu_tx)) {
        LOG(ERROR) << "Failed building BSS Advanced Configuration TLV of the report";
        return false;
    }

    return m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
}

bool ApAutoConfigurationTask::handle_ap_mld_configuration_request(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto db        = AgentDB::get();
    const auto mid = cmdu_rx.getMessageId();
    LOG(DEBUG) << "Received AP_MLD_CONFIGURATION_REQUEST_MESSAGE, mid=" << std::hex << int(mid);

    // Send ACK_MESSAGE back to the controller
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type ACK_MESSAGE, has failed";
        return false;
    }
    LOG(DEBUG) << "Sending ACK message to the originator, mid=" << std::hex << mid;
    if (!m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx)) {
        LOG(ERROR) << "Failed sending ACK message to controller, mid=" << std::hex << mid
                   << std::dec;
        return false;
    }

    // Handle Agent AP MLD Configuration TLV for reconfig
    // Empty radio_iface indicates this is for AP MLD Configuration Request (not WSC M2)
    const std::string empty_radio_iface;
    if (!handle_agent_ap_mld_configuration_tlv(cmdu_rx, empty_radio_iface)) {
        LOG(ERROR) << "handle_agent_ap_mld_configuration_tlv has failed!";
        return false;
    }

    // Send AP MLD Configuration as Reconfig Flow True
    for (auto radio : db->get_radios_list()) {
        for (auto &ap_mld_request : m_ap_mld_requests_infos[radio->front.iface_name]) {
            send_ap_mld_configuration(radio->front.iface_name, ap_mld_request.first,
                                      std::get<0>(ap_mld_request.second),
                                      std::get<1>(ap_mld_request.second), true);
        }
    }

    // EasyMesh R6 section 7.4: apply the RSN Parameters Configuration TLV and/or BSS Advanced
    // Configuration TLV received in the Request, and report them in the Response.
    auto requested_rsn      = cmdu_rx.getClass<wfa_map::tlvRsnParametersConfiguration>();
    auto requested_advanced = cmdu_rx.getClass<wfa_map::tlvBssAdvancedConfiguration>();
    if ((requested_rsn || requested_advanced) &&
        !apply_bss_extended_configuration(cmdu_rx, requested_rsn, requested_advanced)) {
        LOG(ERROR) << "Failed applying the BSS configuration of the AP MLD Configuration Request";
        return false;
    }

    // Send AP MLD Configuration Response Message
    return send_ap_mld_configuration_response_message(requested_rsn, requested_advanced);
}

bool ApAutoConfigurationTask::handle_vendor_specific(
    ieee1905_1::CmduMessageRx &cmdu_rx, const sMacAddr &src_mac, int sd,
    std::shared_ptr<beerocks_header> beerocks_header)
{
    if (!beerocks_header) {
        LOG(ERROR) << "beerocks_header is nullptr";
        return false;
    }

    switch (beerocks_header->action_op()) {
    case beerocks_message::ACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE: {
        handle_vs_wifi_credentials_update_response(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION: {
        handle_vs_ap_enabled_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION: {
        handle_vs_vaps_list_update_notification(cmdu_rx, sd, beerocks_header);
        break;
    }

    default: {
        // Message was not handled, therefore return false.
        return false;
    }
    }
    return true;
}

void ApAutoConfigurationTask::configuration_complete_wait_action(const std::string &radio_iface)
{
    auto &radio_conf_params = m_radios_conf_params[radio_iface];
#if !USE_PRPLMESH_WHM
    // counting BSSes that are actually active is a faux-pas for whm; see PPM-2531 for discussion
    // if after onboarding the agent is not operating correctly, debug by reading the datamodel

    // num_of_bss_available updates on ACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE handler
    if (!radio_conf_params.num_of_bss_available) {
        return;
    }

    // Ap AutoConf starts to be applied once radio is up, i.e at least one BSS is enabled
    // So no need to require for all BBSs to be enabled, (or even timeouting here)
    // to follow up with auto conf completion
    if (radio_conf_params.enabled_bssids.size() < 1) {

        // Wait until WAIT_AP_ENABLED_TIMEOUT_SECONDS timeout is expired.
        // If expired and we did not receive AP_ENABLE on the radios BSSs, assume it was already
        // configured, and the AP_ENABLE will never come.
        // The timer is set on "handle_vs_wifi_credentials_update_response()""
        if (std::chrono::steady_clock::now() < radio_conf_params.timeout) {
            return;
        }
    }
#endif

    LOG(INFO) << "num_of_bss_available " << radio_conf_params.num_of_bss_available
              << " enabled_bssids " << radio_conf_params.enabled_bssids.size() << " radio_iface "
              << radio_iface;

    // Arbitrary value
    constexpr uint8_t WAIT_IFACES_INSIDE_THE_BRIDGE_TIMEOUT_SECONDS = 30;

    if (!radio_conf_params.sent_vaps_list_update) {
        if (!send_ap_bss_info_update_request(radio_iface)) {
            LOG(ERROR) << "send_ap_bss_info_update_request has failed";
            return;
        } else {
            LOG(INFO) << "send ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST " << radio_iface;
        }
        radio_conf_params.sent_vaps_list_update = true;

        radio_conf_params.timeout =
            std::chrono::steady_clock::now() +
            std::chrono::seconds(WAIT_IFACES_INSIDE_THE_BRIDGE_TIMEOUT_SECONDS);
    }

    if (!radio_conf_params.received_vaps_list_update) {
        return;
    }
    LOG(INFO) << "received_vaps_list_update is true";

#if !USE_PRPLMESH_WHM

    // Check if all reported interfaces are in the bridge
    auto db               = AgentDB::get();
    auto ifaces_in_bridge = network_utils::linux_get_iface_list_from_bridge(db->bridge.iface_name);

    auto radio = db->radio(radio_iface);
    if (!radio) {
        return;
    }
    for (const auto &bssid : radio->front.bssids) {

        if (bssid.iface_name.empty()) {
            continue;
        }

        if (!bssid.active) {
            LOG(INFO) << "skip bssid " << bssid.iface_name << " since it is disabled";
            continue;
        }
        auto found = std::find(ifaces_in_bridge.begin(), ifaces_in_bridge.end(), bssid.iface_name);

        // Return if not all bssids are in the bridge, and print error.
        if (found == ifaces_in_bridge.end()) {
            auto host_bridge = network_utils::linux_iface_get_host_bridge(bssid.iface_name);
            if (!host_bridge.empty()) {
                // skip secondary bss, already belonging to different bridge
                continue;
            }
            if (std::chrono::steady_clock::now() > radio_conf_params.timeout) {
                auto timeout_sec =
                    std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::steady_clock::now() - radio_conf_params.timeout +
                        std::chrono::seconds(WAIT_IFACES_INSIDE_THE_BRIDGE_TIMEOUT_SECONDS))
                        .count();
                LOG_EVERY_N(10, ERROR)
                    << "Some of or all " << radio_iface << " BSSIDs are not in the bridge after "
                    << timeout_sec << " seconds after AP configuration!";
            }
            return;
        }
    }
    /* these checks do not make any sense when using bwl::whm;
    if after onboarding the agent is not operating correctly,
    debug by reading the datamodel */
#endif

    FSM_MOVE_STATE(radio_iface, eState::CONFIGURED);

    LOG(TRACE) << "Finished configuration on " << radio_iface;

    return;
}

bool ApAutoConfigurationTask::send_ap_mld_configuration_response_message(
    const std::shared_ptr<wfa_map::tlvRsnParametersConfiguration> &requested_rsn,
    const std::shared_ptr<wfa_map::tlvBssAdvancedConfiguration> &requested_advanced)
{
    // Send AP MLD Configuration Response Message
    auto cmdu_tx_header =
        m_cmdu_tx.create(0, ieee1905_1::eMessageType::AP_MLD_CONFIGURATION_RESPONSE_MESSAGE);

    if (!cmdu_tx_header) {
        LOG(ERROR) << "cmdu creation of type AP_MLD_CONFIGURATION_RESPONSE_MESSAGE, has failed";
        return false;
    }

    if (!slave_thread::add_agent_ap_mld_configuration_tlv(m_cmdu_tx)) {
        LOG(ERROR) << "Failed to add Agent AP MLD Configuration TLV";
        return false;
    }

    if (!slave_thread::add_eht_operations_tlv(m_cmdu_tx)) {
        LOG(ERROR) << "Failed to add EHT Operations TLV";
        return false;
    }

    // EasyMesh R6 section 7.4: include one RSN Parameters Configuration TLV and/or one BSS
    // Advanced Configuration TLV if the Request contained it.
    if (requested_rsn && !add_rsn_parameters_configuration_report(*requested_rsn, m_cmdu_tx)) {
        LOG(ERROR) << "Failed to add RSN Parameters Configuration TLV";
        return false;
    }

    if (requested_advanced &&
        !add_bss_advanced_configuration_report(*requested_advanced, m_cmdu_tx)) {
        LOG(ERROR) << "Failed to add BSS Advanced Configuration TLV";
        return false;
    }

    LOG(DEBUG) << "Sending AP_MLD_CONFIGURATION_RESPONSE_MESSAGE message";
    m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);

    return true;
}

bool ApAutoConfigurationTask::send_ap_autoconfiguration_search_message(
    const std::string &radio_iface)
{
    auto db = AgentDB::get();

    auto numberOfSupportedService = 2;
    if (db->device_conf.local_controller) {
        numberOfSupportedService += 2;
    }
    if (db->device_conf.certification_mode) {
        // The R4 QCA WFA controller won't answer Autoconfig Searches that specify EM_AP_AGENT as a supported service. See PPM-3287.
        numberOfSupportedService = 1;
    }

    ieee1905_1::tlvAutoconfigFreqBand::eValue freq_band =
        ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_2_4_GHZ;
    /*
     * TODO
     * this is a workaround, need to find a better way to know each slave's band
     */
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(DEBUG) << "Radio of iface " << radio_iface << " does not exist on the db";
        return false;
    }
    if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_24G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_2_4_GHZ;
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_5G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_5_GHZ;
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_6G) {
        if (db->device_conf.certification_mode &&
            db->device_conf.certification_program != std::string("mapr6")) {
            LOG(INFO) << "Certification mode: skipping AP-Autoconfiguration Search on 6GHz iface: "
                      << radio_iface;
            m_discovery_status[beerocks::eFreqType::FREQ_6G].skipped = true;
            return false;
        }
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_6_GHZ;
    } else {
        LOG(ERROR) << "unsupported freq_type=" << int(radio->wifi_channel.get_freq_type())
                   << ", iface=" << radio_iface;
        return false;
    }

    auto create_autoconfig_search = [&]() -> bool {
        auto cmdu_header =
            m_cmdu_tx.create(0, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_SEARCH_MESSAGE);
        if (!cmdu_header) {
            LOG(ERROR) << "cmdu creation of type AP_AUTOCONFIGURATION_SEARCH_MESSAGE, has failed";
            return false;
        }

        auto tlvAlMacAddress = m_cmdu_tx.addClass<ieee1905_1::tlvAlMacAddress>();
        if (!tlvAlMacAddress) {
            LOG(ERROR) << "addClass ieee1905_1::tlvAlMacAddress failed";
            return false;
        }
        tlvAlMacAddress->mac() = db->bridge.mac;

        auto tlvSearchedRole = m_cmdu_tx.addClass<ieee1905_1::tlvSearchedRole>();
        if (!tlvSearchedRole) {
            LOG(ERROR) << "addClass ieee1905_1::tlvSearchedRole failed";
            return false;
        }
        tlvSearchedRole->value() = ieee1905_1::tlvSearchedRole::REGISTRAR;

        auto tlvAutoconfigFreqBand = m_cmdu_tx.addClass<ieee1905_1::tlvAutoconfigFreqBand>();
        if (!tlvAutoconfigFreqBand) {
            LOG(ERROR) << "addClass ieee1905_1::tlvAutoconfigFreqBand failed";
            return false;
        }
        tlvAutoconfigFreqBand->value() = freq_band;

        auto tlvSupportedService = m_cmdu_tx.addClass<wfa_map::tlvSupportedService>();
        if (!tlvSupportedService) {
            LOG(ERROR) << "addClass wfa_map::tlvSupportedService failed";
            return false;
        }
        if (!tlvSupportedService->alloc_supported_service_list(numberOfSupportedService)) {
            LOG(ERROR) << "alloc_supported_service_list failed";
            return false;
        }
        for (int serviceID = 0; serviceID < tlvSupportedService->supported_service_list_length();
             serviceID++) {
            auto supportedServiceTuple = tlvSupportedService->supported_service_list(serviceID);
            if (!std::get<0>(supportedServiceTuple)) {
                LOG(ERROR) << "Invalid tlvSupportedService";
                return false;
            }
            if (serviceID == 0) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_AGENT;
            } else if (serviceID == 1) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::EM_AP_AGENT;
            } else if (serviceID == 2) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_CONTROLLER;
            } else if (serviceID == 3) {
                std::get<1>(supportedServiceTuple) =
                    wfa_map::tlvSupportedService::eSupportedService::EM_AP_CONTROLLER;
            }
        }

        auto tlvSearchedService = m_cmdu_tx.addClass<wfa_map::tlvSearchedService>();
        if (!tlvSearchedService) {
            LOG(ERROR) << "addClass wfa_map::tlvSearchedService failed";
            return false;
        }
        if (!tlvSearchedService->alloc_searched_service_list()) {
            LOG(ERROR) << "alloc_searched_service_list failed";
            return false;
        }
        auto searchedServiceTuple = tlvSearchedService->searched_service_list(0);
        if (!std::get<0>(searchedServiceTuple)) {
            LOG(ERROR) << "Failed accessing searched_service_list";
            return false;
        }
        std::get<1>(searchedServiceTuple) =
            wfa_map::tlvSearchedService::eSearchedService::MULTI_AP_CONTROLLER;

        // Add prplMesh handshake in a vendor specific TLV.
        // If the controller is prplMesh, it will reply to the autoconfig search with
        // handshake response.
        auto request =
            message_com::add_vs_tlv<beerocks_message::cACTION_CONTROL_SLAVE_HANDSHAKE_REQUEST>(
                m_cmdu_tx);
        if (!request) {
            LOG(ERROR) << "Failed adding cACTION_CONTROL_SLAVE_HANDSHAKE_REQUEST";
            return false;
        }
        auto beerocks_header                      = message_com::get_beerocks_header(m_cmdu_tx);
        beerocks_header->actionhdr()->direction() = beerocks::BEEROCKS_DIRECTION_CONTROLLER;

        // The add_vs_tlv method invokes the handler to add Vendor specific TLVs to the
        // WSC search message.
        if (!multi_vendor::tlvf_handler::add_vs_tlv(
                m_cmdu_tx, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_SEARCH_MESSAGE)) {
            LOG(ERROR) << "Failed adding few TLVs in AP Search Message";
        }
        return true;
    };

    if (!create_autoconfig_search()) {
        LOG(ERROR) << "Failed creating search message";
        return false;
    }

    const bool include_profile_tlv =
        (db->device_conf.multi_ap_profile >
         wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) ||
        db->device_conf.is_multiap_profile_1_as_of_r4;

    // We no longer send duplicate Autoconfig Search messages.
    // The presence of the Multi-AP Profile TLV now depends on Agent’s own configured profile:
    // - For R1 Agents (profile <= 1), the TLV is omitted to stay compatible with R1 controllers.
    // - For R2+ Agents (profile >= 2), the TLV is included to advertise full capability.
    if (include_profile_tlv) {
        auto tlvProfile2MultiApProfile = m_cmdu_tx.addClass<wfa_map::tlvProfile2MultiApProfile>();
        if (!tlvProfile2MultiApProfile) {
            LOG(ERROR) << "addClass wfa_map::tlvProfile2MultiApProfile failed";
            return false;
        }
        tlvProfile2MultiApProfile->profile() = db->device_conf.multi_ap_profile;
    }

    LOG(DEBUG) << "sending autoconfig search message, bridge_mac=" << db->bridge.mac
               << " multi_ap_profile=" << db->device_conf.multi_ap_profile
               << (include_profile_tlv ? " with Profile TLV" : " without Profile TLV");
    return m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
}

bool ApAutoConfigurationTask::send_ap_autoconfiguration_wsc_m1_message(
    const std::string &radio_iface)
{
    LOG(DEBUG) << "Sending AP_AUTOCONFIGURATION_WSC_MESSAGE with M1 " << radio_iface;
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE)) {
        LOG(ERROR) << "Failed creating AP_AUTOCONFIGURATION_WSC_MESSAGE";
        return false;
    }

    // Platform board metadata can enter WBAPI; fetch it before locking AgentDB.
    bpl::sBoardInfo board_info;
    bpl::get_board_info(board_info);

    bool prplmesh_controller;
    {
        auto db    = AgentDB::get();
        auto radio = db->radio(radio_iface);
        if (!radio) {
            return false;
        }

        if (!tlvf_utils::add_ap_radio_basic_capabilities(m_cmdu_tx, radio->front.iface_mac)) {
            LOG(ERROR) << "Failed adding AP Radio Basic Capabilities TLV";
            return false;
        }

        if (!add_wsc_m1_tlv(radio_iface, board_info)) {
            LOG(ERROR) << "Failed adding WSC M1 TLV";
            return false;
        }

        // If the Multi-AP Agent onboards to a Multi-AP Controller that implements Profile-1, the
        // Multi-AP Agent shall set the Byte Counter Units field to 0x00 (bytes) and report the
        // values of the BytesSent and BytesReceived fields in the Associated STA Traffic Stats TLV
        // in bytes. Section 9.1 of the spec.
        db->device_conf.byte_counter_units =
            wfa_map::tlvProfile2ApCapability::eByteCounterUnits::BYTES;

        if (db->controller_info.profile_support >=
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_2) {
            /* One Profile-2 AP Capability TLV */
            auto profile2_ap_capability_tlv =
                m_cmdu_tx.addClass<wfa_map::tlvProfile2ApCapability>();
            if (!profile2_ap_capability_tlv) {
                LOG(ERROR) << "addClass wfa_map::tlvProfile2ApCapability failed";
                return false;
            }

            // If a Multi-AP Agent that implements Profile-2 sends a Profile-2 AP Capability TLV
            // shall set the Byte Counter Units field to 0x01 (KiB (kibibytes)). Section 9.1 of
            // the spec.
            db->device_conf.byte_counter_units =
                wfa_map::tlvProfile2ApCapability::eByteCounterUnits::KIBIBYTES;
            profile2_ap_capability_tlv->capabilities_bit_field().byte_counter_units =
                db->device_conf.byte_counter_units;

            // Calculate max total number of VLANs which can be configured on the Agent, and
            // save it on on the AgentDB.
            db->traffic_separation.max_number_of_vlans_ids =
                db->get_radios_list().size() * eBeeRocksIfaceIds::IFACE_TOTAL_VAPS;

            profile2_ap_capability_tlv->max_total_number_of_vids() =
                db->traffic_separation.max_number_of_vlans_ids;

            /* One AP Radio Advanced Capabilities TLV */
            auto ap_radio_advanced_capabilities_tlv =
                m_cmdu_tx.addClass<wfa_map::tlvProfile2ApRadioAdvancedCapabilities>();
            if (!ap_radio_advanced_capabilities_tlv) {
                LOG(ERROR) << "addClass wfa_map::tlvProfile2ApRadioAdvancedCapabilities failed";
                return false;
            }

            ap_radio_advanced_capabilities_tlv->radio_uid() = radio->front.iface_mac;

            // Currently Set the flag as we don't support traffic separation.
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities().combined_front_back =
                radio->front.hybrid_mode_supported;
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities()
                .combined_profile1_and_profile2 = 0;
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities().mscs =
                radio->mscs_supported;
            ap_radio_advanced_capabilities_tlv->advanced_radio_capabilities().scs =
                radio->scs_supported;

            // TODO: Fill in the missing fields (related to R4 specification, PPM-2327).
        }

        prplmesh_controller = db->controller_info.prplmesh_controller;
        if (prplmesh_controller) {
            auto notification = message_com::add_vs_tlv<
                beerocks_message::cACTION_CONTROL_SLAVE_JOINED_NOTIFICATION>(m_cmdu_tx);

            if (!notification) {
                LOG(ERROR) << "Failed building cACTION_CONTROL_SLAVE_JOINED_NOTIFICATION!";
                return false;
            }

            // Version
            string_utils::copy_string(notification->slave_version(message::VERSION_LENGTH),
                                      beerocks::version::get_module_version(),
                                      message::VERSION_LENGTH);

            // Platform Configuration
            auto &config = m_btl_ctx.get_agent_conf();
            notification->low_pass_filter_on() =
                config.radios.at(radio_iface).backhaul_wireless_iface_filter_low;
            notification->enable_repeater_mode() =
                config.radios.at(radio_iface).enable_repeater_mode;

            // Backhaul Params
            bool wireless_bh_manager =
                db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless &&
                radio->back.iface_name == db->backhaul.selected_iface_name;

            std::string first_radio_iface;
            auto first_radio_it = db->get_radios_list().begin();
            if (first_radio_it != db->get_radios_list().end()) {
                first_radio_iface = (*first_radio_it)->front.iface_name;
            }
            bool wired_bh_manager =
                db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired &&
                first_radio_iface == radio_iface;

            if (db->device_conf.local_gw) {
                if (radio_iface == first_radio_iface) {
                    notification->backhaul_params().is_backhaul_manager = true;
                }
            } else {
                notification->backhaul_params().is_backhaul_manager =
                    wireless_bh_manager || wired_bh_manager;
            }

            if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless) {
                auto wireless_bh_radio = db->radio(db->backhaul.selected_iface_name);
                notification->backhaul_params().backhaul_mac = wireless_bh_radio->back.iface_mac;
                notification->backhaul_params().backhaul_channel =
                    wireless_bh_radio->wifi_channel.get_channel();
                notification->backhaul_params().backhaul_iface_type =
                    eIfaceType::IFACE_TYPE_WIFI_INTEL;
            } else if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
                notification->backhaul_params().backhaul_mac     = db->ethernet.wan.mac;
                notification->backhaul_params().backhaul_channel = 0;
                notification->backhaul_params().backhaul_iface_type =
                    eIfaceType::IFACE_TYPE_ETHERNET;
            } else { // Local GW
                notification->backhaul_params().backhaul_mac     = {};
                notification->backhaul_params().backhaul_channel = 0;
                notification->backhaul_params().backhaul_iface_type =
                    eIfaceType::IFACE_TYPE_GW_BRIDGE;
            }

            notification->backhaul_params().backhaul_bssid = db->backhaul.backhaul_bssid;
            notification->backhaul_params().backhaul_is_wireless =
                db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless;

            // Read the IP addresses of the bridge interface
            network_utils::iface_info bridge_info;
            if (beerocks::net::network_utils::get_iface_info(bridge_info, db->bridge.iface_name) !=
                0) {
                LOG(ERROR) << "Failed reading addresses for: " << db->bridge.iface_name;
                return false;
            }
            notification->backhaul_params().bridge_ipv4 =
                network_utils::ipv4_from_string(bridge_info.ip);
            notification->backhaul_params().backhaul_ipv4 =
                notification->backhaul_params().bridge_ipv4;

            // Platform Settings
            notification->platform_settings().local_master = db->device_conf.local_controller;

            // Wlan Settings
            notification->wlan_settings().band_enabled =
                db->device_conf.front_radio.config.at(radio_iface).band_enabled;
            notification->wlan_settings().channel =
                db->device_conf.front_radio.config.at(radio_iface).configured_channel;
            // Hostap Params
            string_utils::copy_string(notification->hostap().iface_name,
                                      radio->front.iface_name.c_str(),
                                      beerocks::message::IFACE_NAME_LENGTH);
            notification->hostap().iface_mac      = radio->front.iface_mac;
            notification->hostap().ant_num        = radio->number_of_antennas;
            notification->hostap().tx_power       = radio->tx_power_dB;
            notification->hostap().frequency_band = radio->wifi_channel.get_freq_type();
            notification->hostap().max_bandwidth  = radio->max_supported_bw;
            notification->hostap().ht_supported   = radio->ht_supported;
            notification->hostap().ht_capability  = radio->ht_capability;
            std::copy_n(radio->ht_mcs_set.begin(), beerocks::message::HT_MCS_SET_SIZE,
                        notification->hostap().ht_mcs_set);
            notification->hostap().vht_supported    = radio->vht_supported;
            notification->hostap().vht_capability   = radio->vht_capability;
            notification->hostap().he_supported     = radio->he_supported;
            notification->hostap().he_capability    = radio->he_capability;
            notification->hostap().wifi6_capability = radio->wifi6_capability;

            notification->hostap().ant_gain = config.radios.at(radio_iface).hostap_ant_gain;

            // Channel Selection Params
            notification->cs_params().channel   = radio->wifi_channel.get_channel();
            notification->cs_params().bandwidth = radio->wifi_channel.get_bandwidth();
            notification->cs_params().channel_ext_above_primary =
                radio->wifi_channel.get_ext_above_primary();
            if (radio->wifi_channel.get_freq_type() == eFreqType::FREQ_6G &&
                radio->wifi_channel.get_bandwidth() == eWiFiBandwidth::BANDWIDTH_160) {
                notification->cs_params().vht_center_frequency =
                    radio->wifi_channel.get_center_frequency_2();
            } else {
                notification->cs_params().vht_center_frequency =
                    radio->wifi_channel.get_center_frequency();
            }
            notification->cs_params().tx_power = radio->tx_power_dB;
        }
    } // Vendor handlers can enter WBAPI; release AgentDB first.

    // The add_vs_tlv method invokes the handler to add Vendor specific TLVs to the
    // AP_AUTOCONFIGURATION_WSC_MESSAGE.
    if (!multi_vendor::tlvf_handler::add_vs_tlv(
            m_cmdu_tx, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_WSC_MESSAGE)) {
        LOG(ERROR) << "Failed adding few TLVs in AP_AUTOCONFIGURATION_WSC_MESSAGE";
    }
    if (!prplmesh_controller) {
        LOG(INFO) << "Configured as non-prplMesh, not sending SLAVE_JOINED_NOTIFICATION";
    }
    m_btl_ctx.send_cmdu_to_controller(radio_iface, m_cmdu_tx);
    LOG(DEBUG) << "sending WSC M1 Size=" << m_cmdu_tx.getMessageLength();
    return true;
}

bool ApAutoConfigurationTask::add_wsc_m1_tlv(const std::string &radio_iface,
                                             const bpl::sBoardInfo &board_info)
{
    auto tlv = m_cmdu_tx.addClass<ieee1905_1::tlvWsc>();
    if (tlv == nullptr) {
        LOG(ERROR) << "Error creating tlvWsc";
        return false;
    }

    // Allocate maximum allowed length for the payload, so it can accommodate variable length
    // data inside the internal TLV list.
    // On finalize(), the buffer is shrunk back to its real size.
    size_t payload_length =
        tlv->getBuffRemainingBytes() - ieee1905_1::tlvEndOfMessage::get_initial_size();
    tlv->alloc_payload(payload_length);

    WSC::m1::config cfg;
    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(ERROR) << "Cannot find radio for " << radio_iface;
        return false;
    }

    auto &radio_conf_params = m_radios_conf_params[radio_iface];

    cfg.msg_type = WSC::eWscMessageType::WSC_MSG_TYPE_M1;
    cfg.mac      = db->bridge.mac;

    radio_conf_params.dh = std::make_unique<mapf::encryption::diffie_hellman>();

    std::copy(radio_conf_params.dh->nonce(),
              radio_conf_params.dh->nonce() + radio_conf_params.dh->nonce_length(),
              cfg.enrollee_nonce);
    copy_pubkey(*radio_conf_params.dh, cfg.pub_key);
    cfg.auth_type_flags =
        WSC::eWscAuth(WSC::eWscAuth::WSC_AUTH_OPEN | WSC::eWscAuth::WSC_AUTH_WPA2PSK |
                      WSC::eWscAuth::WSC_AUTH_SAE | WSC::eWscAuth::WSC_AUTH_SAE_AKM24);
    cfg.encr_type_flags = uint16_t(WSC::eWscEncr::WSC_ENCR_AES) |
                          uint16_t(WSC::eWscEncr::WSC_ENCR_TKIP) |
                          uint16_t(WSC::eWscEncr::WSC_ENCR_NONE);

    cfg.manufacturer        = board_info.manufacturer;
    cfg.model_name          = board_info.manufacturer_model;
    cfg.serial_number       = board_info.serial_number;
    cfg.model_number        = board_info.model_number;
    cfg.primary_dev_type_id = WSC::WSC_DEV_NETWORK_INFRA_AP;
    cfg.device_name         = "prplmesh-agent";
    switch (radio->wifi_channel.get_freq_type()) {
    case beerocks::FREQ_24G:
        cfg.bands = WSC::WSC_RF_BAND_2GHZ;
        break;
    case beerocks::FREQ_5G:
        cfg.bands = WSC::WSC_RF_BAND_5GHZ;
        break;
    case beerocks::FREQ_24G_5G:
        cfg.bands = WSC::WSC_RF_BAND_2GHZ_5GHZ;
        break;
    case beerocks::FREQ_6G:
        cfg.bands = WSC::WSC_RF_BAND_6GHZ;
        break;
    default:
        LOG(ERROR) << "The frequency type of " << radio_iface
                   << " must be 2.4GHz, 5GHz or 6GHz. Frequency:"
                   << beerocks::utils::convert_frequency_type_to_string(
                          radio->wifi_channel.get_freq_type());
        return false;
    }
    auto attributes = WSC::m1::create(*tlv, cfg);
    if (!attributes)
        return false;

    // Authentication support - store swapped M1 for later M1 || M2* authentication
    // This is the content of M1, without the type and length.
    if (radio_conf_params.m1_auth_buf) {
        delete[] radio_conf_params.m1_auth_buf;
    }
    radio_conf_params.m1_auth_buf_len = attributes->len();
    radio_conf_params.m1_auth_buf     = new uint8_t[radio_conf_params.m1_auth_buf_len];
    std::copy_n(attributes->buffer(), radio_conf_params.m1_auth_buf_len,
                radio_conf_params.m1_auth_buf);
    return true;
}

void ApAutoConfigurationTask::handle_ap_autoconfiguration_response(
    ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index, const sMacAddr &src_mac)
{
    auto db = AgentDB::get();
    /*
     * Local agent with prpl controller - src_mac and bridge_mac have to be same
     * Local agent with non-prpl controller - src_mac and bridge_mac can be different
     * as the vendor controller can be sending AP response from vendor specific controller MAC,
     * hence this check can be skipped.
     */
    if (db->device_conf.local_controller && !db->device_conf.local_non_prplmesh_controller &&
        src_mac != db->bridge.mac) {
        LOG(ERROR) << "[Multiple Controllers Detected] This agent has a local controller with mac="
                   << db->bridge.mac << " but response came from src_mac=" << src_mac
                   << ", ignoring";
        return;
    }
    if (db->controller_info.bridge_mac != network_utils::ZERO_MAC &&
        src_mac != db->controller_info.bridge_mac) {
        LOG(ERROR) << "[Multiple Controllers Detected] current controller_bridge_mac="
                   << db->controller_info.bridge_mac
                   << " but response came from src_mac=" << src_mac << ", ignoring";
        return;
    }

    auto tlvSupportedRole = cmdu_rx.getClass<ieee1905_1::tlvSupportedRole>();
    if (!tlvSupportedRole) {
        LOG(ERROR) << "getClass tlvSupportedRole failed";
        return;
    }

    if (tlvSupportedRole->value() != ieee1905_1::tlvSupportedRole::REGISTRAR) {
        LOG(ERROR) << "invalid tlvSupportedRole value";
        return;
    }

    auto tlvSupportedFreqBand = cmdu_rx.getClass<ieee1905_1::tlvSupportedFreqBand>();
    if (!tlvSupportedFreqBand) {
        LOG(ERROR) << "getClass tlvSupportedFreqBand failed";
        return;
    }

    std::string band_name;
    beerocks::eFreqType freq_type = beerocks::eFreqType::FREQ_UNKNOWN;
    switch (tlvSupportedFreqBand->value()) {
    case ieee1905_1::tlvSupportedFreqBand::BAND_2_4G:
        band_name = "2.4GHz";
        freq_type = beerocks::eFreqType::FREQ_24G;
        break;
    case ieee1905_1::tlvSupportedFreqBand::BAND_5G:
        band_name = "5GHz";
        freq_type = beerocks::eFreqType::FREQ_5G;
        break;
    case ieee1905_1::tlvSupportedFreqBand::BAND_6G:
        band_name = "6GHz";
        freq_type = beerocks::eFreqType::FREQ_6G;
        break;
    case ieee1905_1::tlvSupportedFreqBand::BAND_60G:
        LOG(DEBUG) << "received autoconfiguration response for 60GHz band, unsupported";
        return;
    default:
        LOG(ERROR) << "invalid tlvSupportedFreqBand value";
        return;
    }

    // We are sending the search message multiple times to support diffrent Profiles Controllers.
    // As a result we might get several responses. If we already completed the discovery return
    // right away to prevent redundant processing and log printing.
    auto discovery_status_it = m_discovery_status.find(freq_type);
    if (discovery_status_it != m_discovery_status.end() && discovery_status_it->second.completed) {
        return;
    }

    LOG(DEBUG) << "received ap_autoconfiguration response for " << band_name << " band";

    // Set prplmesh_controller to false by default. If "SLAVE_HANDSHAKE_RESPONSE" is received, mark
    // it to 'true'.
    bool prplmesh_controller = false;

    auto beerocks_header = message_com::parse_intel_vs_message(cmdu_rx);
    if (beerocks_header &&
        beerocks_header->action_op() == beerocks_message::ACTION_CONTROL_SLAVE_HANDSHAKE_RESPONSE) {
        // Mark controller as prplMesh.
        LOG(DEBUG) << "prplMesh controller: received ACTION_CONTROL_SLAVE_HANDSHAKE_RESPONSE from "
                   << src_mac;
        prplmesh_controller = true;
    } else {
        LOG(DEBUG) << "Not prplMesh controller " << src_mac;
    }

    auto tlvProfile2MultiApProfile = cmdu_rx.getClass<wfa_map::tlvProfile2MultiApProfile>();
    if (tlvProfile2MultiApProfile) {
        db->controller_info.profile_support = tlvProfile2MultiApProfile->profile();
        if (db->controller_info.profile_support ==
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) {
            db->controller_info.profile_support =
                wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1_AS_OF_R4;
        }
    }

    auto controller_capability_tlv = cmdu_rx.getClass<wfa_map::tlvControllerCapability>();
    if (controller_capability_tlv) {
        if (controller_capability_tlv->flags().early_ap_capability) {
            db->controller_info.early_ap_capability = true;
        }
    }

    auto tlvSupportedService = cmdu_rx.getClass<wfa_map::tlvSupportedService>();
    if (!tlvSupportedService) {
        LOG(ERROR) << "getClass tlvSupportedService failed";
        return;
    }
    bool controller_found          = false;
    bool multi_ap_controller_found = false;
    for (int i = 0; i < tlvSupportedService->supported_service_list_length(); i++) {
        auto supportedServiceTuple = tlvSupportedService->supported_service_list(i);
        if (!std::get<0>(supportedServiceTuple)) {
            LOG(ERROR) << "Invalid tlvSupportedService";
            return;
        }
        if (std::get<1>(supportedServiceTuple) ==
            wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_CONTROLLER) {
            multi_ap_controller_found = true;
        }
        if (std::get<1>(supportedServiceTuple) ==
            wfa_map::tlvSupportedService::eSupportedService::EM_AP_CONTROLLER) {
            db->em_ap_controller_found = true;
        }
    }
    if (db->em_handle_third_party == HANDLE_THIRD_PARTY_ENABLE) {

        if (multi_ap_controller_found && (db->em_ap_controller_found)) {
            controller_found = true;
        } else {
            LOG(DEBUG) << "Detected third party vendor controller. Ignore the message.";
        }
    } else {
        controller_found = multi_ap_controller_found;
    }

    if (!controller_found) {
        LOG(WARNING)
            << "Invalid tlvSupportedService - supported service is not MULTI_AP_CONTROLLER";
        return;
    }

    if (iface_index != 0) {
        const auto iface_name = beerocks::net::network_utils::linux_get_iface_name(iface_index);
        const bool wired_backhaul_candidate = is_wired_backhaul_candidate(iface_name);

        // A wired AP-Autoconfiguration Response is enough to prove controller reachability on
        // that port. Enforce the configured candidate policy here before the generic
        // CONTROLLER_DISCOVERED event can make the agent appear connected through a non-candidate
        // Ethernet path. Wireless/local-bus responses are intentionally left to the normal flow.
        if (!wired_backhaul_candidate && is_lan_ethernet_iface(iface_name)) {
            LOG(WARNING) << "Ignoring AP-Autoconfiguration Response from controller on "
                            "non-candidate wired interface "
                         << iface_name << " (iface_index=" << iface_index << ")";
            return;
        }

        if (wired_backhaul_candidate) {
            LOG(DEBUG) << "Controller discovery response received on wired candidate " << iface_name
                       << " (iface_index=" << iface_index << "). Notifying BackhaulManager.";
            m_btl_ctx.send_event(slave_thread::eEvent::WIRED_CONTROLLER_DETECTED, iface_index);
        }
    }

    m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_DISCOVERED);

    // Mark discovery status completed on band mentioned on the response and fill AgentDB fields.
    db->controller_info.prplmesh_controller           = prplmesh_controller;
    db->controller_info.bridge_mac                    = src_mac;
    auto &discovery_status                            = m_discovery_status[freq_type];
    discovery_status.completed                        = true;
    discovery_status.failed_attempts                  = 0;
    discovery_status.wired_onboarding_failed_notified = false;
    LOG(DEBUG) << "controller_discovered on " << band_name
               << " band, controller bridge_mac=" << src_mac
               << ", prplmesh_controller=" << prplmesh_controller;

    // Send Early AP Capability
    if (db->controller_info.early_ap_capability &&
        !db->controller_info.early_ap_capability_report_sent) {
        db->controller_info.early_ap_capability_report_sent = true;
        m_btl_ctx.send_event(slave_thread::eEvent::CONTROLLER_EARLY_AP_CAPABILITY);
    }

    // Update the AP Manager with the Multi-AP Controller Profile
    m_btl_ctx.m_radio_managers.do_on_each_radio_manager(
        [&](slave_thread::sManagedRadio &radio_manager,
            const std::string &fronthaul_iface) -> bool {
            auto msg = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE>(m_cmdu_tx);
            if (!msg) {
                LOG(ERROR)
                    << "Failed building cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE message!";
                return false;
            }
            msg->profile() = db->controller_info.profile_support;
            m_btl_ctx.send_cmdu(radio_manager.ap_manager_fd, m_cmdu_tx);
            return true;
        });
}

void ApAutoConfigurationTask::handle_ap_autoconfiguration_wsc(ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto ruid = cmdu_rx.getClass<wfa_map::tlvApRadioIdentifier>();
    if (!ruid) {
        LOG(INFO) << "tlvApRadioIdentifier is part of M2 CMDU sent by the controller, Ignore M1 "
                     "CMDU sent by the agent";
        return;
    }

    std::string radio_iface_name;
    sMacAddr radio_iface_mac;
    eFreqType radio_freq_type;
    bool em_ap_controller_found = false;
    {
        auto db    = AgentDB::get();
        auto radio = db->get_radio_by_mac(ruid->radio_uid(), AgentDB::eMacType::RADIO);
        if (!radio) {
            LOG(ERROR) << "Failed to find ruid " << ruid->radio_uid() << " in the Agent";
            return;
        }

        radio_iface_name       = radio->front.iface_name;
        radio_iface_mac        = radio->front.iface_mac;
        radio_freq_type        = radio->wifi_channel.get_freq_type();
        em_ap_controller_found = db->em_ap_controller_found;

        // M2 received: controller already made its capability-dependent
        // decisions, stop retrying the early capability report.
        db->statuses.first_m2_received = true;
    }
    LOG(DEBUG) << "Received AP_AUTOCONFIGURATION_WSC_MESSAGE for iface " << radio_iface_name;

    if (em_ap_controller_found) {
        LOG(DEBUG) << "EM+ controller is found. Check for Service Status";
        if (!airties_vs_ap_autoconfiguration_wsc_parse_service_status(cmdu_rx, radio_iface_name)) {
            LOG(INFO) << "Service Status is not found in Vendor Specific TLV";
        }
    }

    std::vector<WSC::m2> m2_list;
    std::shared_ptr<WSC::m8> m8 = nullptr;
    for (auto tlv : cmdu_rx.getClassList<ieee1905_1::tlvWsc>()) {
        std::shared_ptr<WSC::m2> m2 = nullptr;
        // Manually check the TLV subtype (M2 or M8) to apply the adequate parsing
        WSC::WscAttrList::wsc_header *tlv_header =
            reinterpret_cast<WSC::WscAttrList::wsc_header *>(tlv->payload());
        if (tlv_header == nullptr) {
            LOG(ERROR) << "Can't extract WSC header";
            continue;
        }
        if (tlv_header->msg_type_value == WSC::eWscMessageType::WSC_MSG_TYPE_M2) {
            m2 = WSC::m2::parse(*tlv);
        } else if (!m8) {
            m8 = WSC::m8::parse(*tlv);
        } else {
            LOG(INFO) << "Not a valid Registration Protocol messages - Ignoring WSC CMDU";
        }
        if (!m2) {
            LOG(INFO) << "Not a valid M2 - Ignoring WSC CMDU";
            continue;
        }
        m2_list.push_back(*m2);
    }
    if (m2_list.empty()) {
        LOG(ERROR) << "No M2s present";
        return;
    }

    std::unordered_set<std::string> misconfigured_ssids;
    const bool ts_policy_tlv_present =
        static_cast<bool>(cmdu_rx.getClass<wfa_map::tlvProfile2TrafficSeparationPolicy>());
    {
        auto db = AgentDB::get();

        // Keep the complete TS policy update atomic with respect to backhaul VLAN telemetry.
        if (!handle_profile2_default_802dotq_settings_tlv(cmdu_rx)) {
            LOG(ERROR) << "handle_profile2_default_802dotq_settings_tlv has failed!";
            return;
        }

        // tlvProfile2TrafficSeparationPolicy is not mandatory.
        if (!ts_policy_tlv_present) {
            LOG(INFO) << "tlvProfile2TrafficSeparationPolicy not found";
        } else if (!handle_profile2_traffic_separation_policy_tlv(cmdu_rx, misconfigured_ssids)) {
            LOG(ERROR) << "handle_profile2_traffic_separation_policy_tlv has failed!";
            return;
        }
        update_traffic_separation_policy_state(db, ts_policy_tlv_present);
    }

    std::vector<sBssConfig> bss_infos;
    if (!handle_wsc_m2_tlv(cmdu_rx, radio_iface_name, m2_list, bss_infos, misconfigured_ssids)) {
        LOG(ERROR) << "handle_wsc_m2_tlv has failed!";
        return;
    }

    sBStaConfig bsta_info;
    if (m8 && !handle_wsc_m8_tlv(radio_iface_name, m8, bsta_info)) {
        LOG(ERROR) << "handle_wsc_m8_tlv has failed!";
        return;
    }

    // MLD
    if (!handle_bsta_mld_configuration_tlv(cmdu_rx, ruid->radio_uid())) {
        LOG(ERROR) << "handle_bsta_mld_configuration_tlv has failed!";
        return;
    }

    // Send bSTA MLD requests before sending BSS configuration
    for (auto &bsta_mld_request : bsta_mld_requests_infos) {
        send_bsta_mld_configuration(bsta_mld_request.first, bsta_mld_request.second.first,
                                    bsta_mld_request.second.second);
    }
    bsta_mld_requests_infos.clear();

    // Auto-configuration should start from clean state
    m_ap_mld_requests_infos.clear();
    if (!handle_agent_ap_mld_configuration_tlv(cmdu_rx, radio_iface_name)) {
        LOG(ERROR) << "handle_agent_ap_mld_configuration_tlv has failed!";
        return;
    }

    // RSN
    if (!handle_rsn_parameters_configuration_tlv(cmdu_rx, bss_infos, ruid->radio_uid(),
                                                 radio_freq_type)) {
        LOG(ERROR) << "handle_rsn_parameters_configuration_tlv has failed!";
        return;
    }

    if (!handle_bss_advanced_configuration_tlv(cmdu_rx, bss_infos, ruid->radio_uid())) {
        LOG(ERROR) << "handle_bss_advanced_configuration_tlv has failed!";
        return;
    }

    handle_bss_reconfiguration(radio_iface_name, bss_infos);
    if (!bss_infos.empty()) {
        // Get new credentials
        std::vector<WSC::EncryptedSettingsPayload::config> new_credentials;
        new_credentials.reserve(bss_infos.size());
        for (const auto &info : bss_infos) {
            new_credentials.push_back(info.payload_config);
        }

        // Update the BSS credentials if a backhaul link for this radio already exists
        // or add a new one otherwise.
        bool early_ap_capability = false;
        {
            auto db = AgentDB::get();
            auto it =
                find_if(db->backhaul.backhaul_links.begin(), db->backhaul.backhaul_links.end(),
                        [&](const AgentDB::sBackhaul::sBackhaulLink &c) {
                            return c.iface_name == radio_iface_name;
                        });
            if (it != db->backhaul.backhaul_links.end()) {
                LOG(DEBUG) << "Updating credentials for backhaul interface with type="
                           << int(it->connection_type) << ", iface_name=" << it->iface_name
                           << ", iface_mac=" << it->iface_mac;
                it->credentials = std::move(new_credentials);
            } else {
                LOG(DEBUG) << "Storing backhaul credentials for new interface: " << radio_iface_name
                           << ", iface_mac=" << radio_iface_mac;
                db->backhaul.backhaul_links.emplace_back(
                    AgentDB::sBackhaul::eConnectionType::Wireless, radio_iface_name,
                    radio_iface_mac, new_credentials);
            }
            early_ap_capability = db->controller_info.early_ap_capability;
        }

        if (m8) {
            send_bsta_configuration(radio_iface_mac, bsta_info);
        } else if (early_ap_capability) {
            send_enable_disable_endpoint(radio_iface_mac, false);
        }

        // Populate mld_id in bss_infos and in the configuration recorded for the radio
        if (!populate_mld_id_in_bss_infos(radio_iface_name, bss_infos) ||
            !populate_mld_id_in_bss_infos(radio_iface_name,
                                          m_applied_bss_configs[radio_iface_name])) {
            LOG(ERROR) << "populate_mld_id_in_bss_infos has failed!";
            return;
        }

        send_ap_bss_configuration_message(radio_iface_name, bss_infos);
    } else {
        LOG(INFO) << "Reconfiguration is not needed";
    }

    if (!handle_ap_autoconfiguration_wsc_vs_extension_tlv(cmdu_rx, radio_iface_name)) {
        LOG(ERROR) << "handle_ap_autoconfiguration_wsc_vs_extension_tlv has failed";
        return;
    }

    // Apply MLD mode updates for this radio. This operation updates only the
    // MLD mode associated with the corresponding SSIDs; it does not perform
    // any MLD unit or link-level configuration changes. MLDUnit is already
    // handled in send_ap_bss_configuration_message API

    for (const auto &ap_mld_request : m_ap_mld_requests_infos[radio_iface_name]) {
        LOG(DEBUG) << "handle_ap_autoconfiguration_wsc:invoking send_ap_mld_mode";
        send_ap_mld_mode(radio_iface_name, ap_mld_request.first,
                         std::get<1>(ap_mld_request.second));
    }

    // Initialize for next state
    auto &radio_conf_params = m_radios_conf_params[radio_iface_name];

    radio_conf_params.num_of_bss_available = 0;
    radio_conf_params.enabled_bssids.clear();
    radio_conf_params.sent_vaps_list_update     = false;
    radio_conf_params.received_vaps_list_update = false;

    FSM_MOVE_STATE(radio_iface_name, eState::WAIT_AP_CONFIGURATION_COMPLETE);
    return;
}

void ApAutoConfigurationTask::handle_ap_autoconfiguration_wsc_renew(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    LOG(INFO) << "received autoconfig renew message";

    if (!m_btl_ctx.link_to_controller()) {
        LOG(INFO) << "No link to Multi-AP Controller, ignoring renew.";
        return;
    }

    auto tlvAlMac = cmdu_rx.getClass<ieee1905_1::tlvAlMacAddress>();
    if (!tlvAlMac) {
        LOG(ERROR) << "tlvAlMac missing - ignoring autconfig renew message";
        return;
    }

    const auto &src_mac = tlvAlMac->mac();
    LOG(DEBUG) << "AP-Autoconfiguration Renew Message from Controller " << src_mac;
    auto db = AgentDB::get();
    if (src_mac != db->controller_info.bridge_mac) {
        LOG(ERROR) << "[Multiple Controllers Detected] Ignoring AP-Autoconfiguration Renew Message "
                      "from an unknown Controller: "
                   << src_mac;
        return;
    }

    auto tlvSupportedRole = cmdu_rx.getClass<ieee1905_1::tlvSupportedRole>();
    if (!tlvSupportedRole) {
        LOG(ERROR) << "tlvSupportedRole missing - ignoring autconfig renew message";
        return;
    }

    LOG(DEBUG) << "tlvSupportedRole->value()=" << int(tlvSupportedRole->value());
    if (tlvSupportedRole->value() != ieee1905_1::tlvSupportedRole::REGISTRAR) {
        LOG(ERROR) << "invalid tlvSupportedRole value, supporting only REGISTRAR controllers";
        return;
    }

    // Not reading tlvSupportedFreqBand since the Multi-AP Specification Version 2.0 section 7.1
    // defines that should reply with AP-Autoconfiguration WSC message "for each of its radios,
    // irrespective of the value specified in the SupportedFreqBand TLV.
    auto tlvSupportedFreqBand = cmdu_rx.getClass<ieee1905_1::tlvSupportedFreqBand>();
    if (!tlvSupportedFreqBand) {
        LOG(ERROR) << "tlvSupportedFreqBand missing - ignoring autoconfig renew message";
        return;
    }

    for (const auto radio : db->get_radios_list()) {
        if (!radio) {
            return;
        }

        auto &radio_conf_params = m_radios_conf_params[radio->front.iface_name];
        const bool renew_already_in_progress =
            (radio_conf_params.state == eState::SEND_AP_AUTOCONFIGURATION_WSC_M1) ||
            (radio_conf_params.state == eState::WAIT_AP_AUTOCONFIGURATION_WSC_M2) ||
            (radio_conf_params.state == eState::WAIT_AP_CONFIGURATION_COMPLETE);
        if (renew_already_in_progress) {
            LOG(DEBUG) << "Delay renew on " << radio->front.iface_name << " while state is "
                       << fsm_state_to_string(radio_conf_params.state);
            radio_conf_params.pending_renew = true;
            continue;
        }

        m_task_is_active = true;

        // Refresh VAP info to ensure accurate BSS configuration matching
        if (!send_ap_bss_info_update_request(radio->front.iface_name)) {
            LOG(WARNING) << "send_ap_bss_info_update_request has failed for "
                         << radio->front.iface_name;
        }

        FSM_MOVE_STATE(radio->front.iface_name, eState::SEND_AP_AUTOCONFIGURATION_WSC_M1);
    }
}

void ApAutoConfigurationTask::handle_bsta_mld_configuration_request(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    LOG(INFO) << "Received BSTA_MLD_CONFIGURATION_REQUEST_MESSAGE";

    if (!handle_bsta_mld_configuration_tlv(cmdu_rx, net::network_utils::ZERO_MAC)) {
        LOG(ERROR) << "handle_bsta_mld_configuration_tlv has failed!";
        return;
    }

    // Send BSTA_MLD_CONFIGURATION_RESPONSE_MESSAGE
    send_bsta_mld_configuration_response_message();
    return;
}

void ApAutoConfigurationTask::handle_multi_ap_policy_config_request(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto mid = cmdu_rx.getMessageId();
    LOG(DEBUG) << "Received MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE, mid=" << std::hex << int(mid);

    // send ACK_MESSAGE back to the controller
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type ACK_MESSAGE, has failed";
        return;
    }
    LOG(DEBUG) << "Sending ACK message to the originator, mid=" << std::hex << mid;
    m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);

    /** Traffic Separation Policy **/
    const bool default_8021q_tlv_present =
        static_cast<bool>(cmdu_rx.getClass<wfa_map::tlvProfile2Default802dotQSettings>());

    std::unordered_set<std::string> misconfigured_ssids;
    // tlvProfile2TrafficSeparationPolicy is not mandatory. Preserve the current TS policy when
    // this TLV is absent, because Multi-AP Policy messages may be received per-radio.
    const bool ts_policy_tlv_present =
        static_cast<bool>(cmdu_rx.getClass<wfa_map::tlvProfile2TrafficSeparationPolicy>());
    {
        auto db = AgentDB::get();

        // Keep the complete TS policy update atomic with respect to backhaul VLAN telemetry.
        if (!handle_profile2_default_802dotq_settings_tlv(cmdu_rx)) {
            LOG(ERROR) << "handle_profile2_default_802dotq_settings_tlv has failed!";
            return;
        }

        if (!ts_policy_tlv_present) {
            LOG(INFO)
                << "tlvProfile2TrafficSeparationPolicy not found; preserving current TS policy";
        } else if (!handle_profile2_traffic_separation_policy_tlv(cmdu_rx, misconfigured_ssids)) {
            LOG(ERROR) << "handle_profile2_traffic_separation_policy_tlv has failed!";
            return;
        }

        update_traffic_separation_policy_state(db, ts_policy_tlv_present);
    }

    std::vector<std::pair<wfa_map::tlvProfile2ErrorCode::eReasonCode, sMacAddr>> bss_errors;
    if (!misconfigured_ssids.empty()) {
        bss_errors.push_back({wfa_map::tlvProfile2ErrorCode::eReasonCode::
                                  NUMBER_OF_UNIQUE_VLAN_ID_EXCEEDS_MAXIMUM_SUPPORTED,
                              sMacAddr()});
    }

    if (bss_errors.size()) {
        if (!send_error_response_message(bss_errors)) {
            LOG(ERROR) << "send_error_response_message has failed";
            return;
        }
        return;
    }

    if (default_8021q_tlv_present || ts_policy_tlv_present) {
        LOG(DEBUG) << "Evaluate traffic separation on Multi-AP TS policy update";
        m_btl_ctx.task_pool_try_send_event(eTaskType::TRAFFIC_SEPARATION,
                                           TrafficSeparationTask::eEvent::TS_POLICY_UPDATE);
    }

    /** Steering Policy **/
    auto db                  = AgentDB::get();
    auto steering_policy_tlv = cmdu_rx.getClass<wfa_map::tlvSteeringPolicy>();
    if (steering_policy_tlv) {
        //BTM Steering Disallowed list
        std::unordered_set<sMacAddr> new_disallowed_stas;
        for (size_t i = 0; i < steering_policy_tlv->btm_steering_disallowed_sta_list_length();
             i++) {
            auto tuple = steering_policy_tlv->btm_steering_disallowed_sta_list(i);
            if (!std::get<0>(tuple)) {
                LOG(ERROR) << "Failed to get btm_steering_disallowed_sta[" << i
                           << "] from TLV_STEERING_POLICY";
                return;
            }
            new_disallowed_stas.insert(std::get<1>(tuple));
        }
        db->steering_policy.btm_steering_disallowed = std::move(new_disallowed_stas);
    }

    auto qos_management_policy_tlv = cmdu_rx.getClass<wfa_map::tlvQoSManagementPolicy>();
    if (qos_management_policy_tlv) {
        for (auto radio : db->get_radios_list()) {
            auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio->front.iface_name);
            if (ap_manager_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
                LOG(ERROR) << "Invalid AP manager fd for radio " << radio->front.iface_name;
                continue;
            }

            auto request = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST>(m_cmdu_tx);
            if (!request) {
                LOG(ERROR) << "Failed building QoS management policy request";
                return;
            }
            (void)request;

            auto qos_policy_out = m_cmdu_tx.addClass<wfa_map::tlvQoSManagementPolicy>();
            if (!qos_policy_out) {
                LOG(ERROR) << "Failed adding QoS management policy TLV";
                return;
            }

            if (!qos_policy_out->alloc_mscs_disallowed_sta_list(
                    qos_management_policy_tlv->mscs_disallowed_sta_length())) {
                LOG(ERROR) << "Failed allocating MSCS disallowed STA list";
                return;
            }
            for (size_t i = 0; i < qos_management_policy_tlv->mscs_disallowed_sta_length(); ++i) {
                auto in_tuple  = qos_management_policy_tlv->mscs_disallowed_sta_list(i);
                auto out_tuple = qos_policy_out->mscs_disallowed_sta_list(i);
                if (!std::get<0>(in_tuple) || !std::get<0>(out_tuple)) {
                    LOG(ERROR) << "Failed copying MSCS disallowed STA at index " << i;
                    return;
                }
                std::get<1>(out_tuple) = std::get<1>(in_tuple);
            }

            if (!qos_policy_out->alloc_scs_disallowed_sta_list(
                    qos_management_policy_tlv->scs_disallowed_sta_length())) {
                LOG(ERROR) << "Failed allocating SCS disallowed STA list";
                return;
            }
            for (size_t i = 0; i < qos_management_policy_tlv->scs_disallowed_sta_length(); ++i) {
                auto in_tuple  = qos_management_policy_tlv->scs_disallowed_sta_list(i);
                auto out_tuple = qos_policy_out->scs_disallowed_sta_list(i);
                if (!std::get<0>(in_tuple) || !std::get<0>(out_tuple)) {
                    LOG(ERROR) << "Failed copying SCS disallowed STA at index " << i;
                    return;
                }
                std::get<1>(out_tuple) = std::get<1>(in_tuple);
            }

            m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
        }
    }

    /** Link Metrics Policy **/
    auto metric_reporting_policy_tlv = cmdu_rx.getClass<wfa_map::tlvMetricReportingPolicy>();
    if (metric_reporting_policy_tlv) {
        for (size_t i = 0; i < metric_reporting_policy_tlv->metrics_reporting_conf_list_length();
             i++) {
            auto tuple = metric_reporting_policy_tlv->metrics_reporting_conf_list(i);
            if (!std::get<0>(tuple)) {
                LOG(ERROR) << "Failed to get metrics_reporting_conf[" << i
                           << "] from TLV_METRIC_REPORTING_POLICY";
                return;
            }

            auto metrics_reporting_conf = std::get<1>(tuple);

            auto radio =
                db->get_radio_by_mac(metrics_reporting_conf.radio_uid, AgentDB::eMacType::RADIO);
            if (!radio) {
                LOG(ERROR) << "RUID not found " << metrics_reporting_conf.radio_uid;
                continue;
            }

            radio->ap_metrics_reporting_policy = metrics_reporting_conf.policy;

            auto monitor_fd = m_btl_ctx.get_monitor_fd(radio->front.iface_name);

            /**
             * The Agent forwards the request message again "as is" to the monitor thread.
             */
            if (monitor_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
                LOG(ERROR) << "monitor_socket is null";
                return;
            }

            if (!m_btl_ctx.forward_cmdu_to_uds(monitor_fd, cmdu_rx)) {
                LOG(ERROR) << "Failed to forward message to monitor";
                return;
            }
        }

        /**
         * The AP Metrics Reporting Interval field indicates if periodic AP metrics reporting is
         * to be enabled, and if so the cadence.
         */
        db->link_metrics_policy.reporting_interval_sec =
            metric_reporting_policy_tlv->metrics_reporting_interval_sec();

        /**
         * Notify the link metrics collection task that the metric reporting policy has been
         * updated. It will start or update a timer for periodic reporting if necessary.
         */
        m_btl_ctx.task_pool_send_event(
            eTaskType::LINK_METRICS_COLLECTION,
            LinkMetricsCollectionTask::eEvent::METRIC_REPORTING_POLICY_UPDATED);
    }

    /** Channel Scan Policy **/
    auto channel_scan_reporting_policy = cmdu_rx.getClass<wfa_map::tlvChannelScanReportingPolicy>();
    if (channel_scan_reporting_policy) {
        db->link_metrics_policy.report_independent_channel_scans =
            (channel_scan_reporting_policy->report_independent_channel_scans() ==
             channel_scan_reporting_policy->REPORT_INDEPENDENT_CHANNEL_SCANS);
    }

    /** Unsuccessful Association Policy **/
    const auto unsuccessful_association_policy_tlv =
        cmdu_rx.getClass<wfa_map::tlvProfile2UnsuccessfulAssociationPolicy>();
    if (unsuccessful_association_policy_tlv) {
        // Set enable/disable
        db->link_metrics_policy.report_unsuccessful_associations =
            unsuccessful_association_policy_tlv->report_unsuccessful_associations().report;

        // Set reporting rate
        db->link_metrics_policy.failed_associations_maximum_reporting_rate =
            unsuccessful_association_policy_tlv->maximum_reporting_rate();

        // Reset internal counters
        db->link_metrics_policy.number_of_reports_in_last_minute = 0;
        db->link_metrics_policy.failed_association_last_reporting_time_point =
            std::chrono::steady_clock::time_point::min();

        LOG(DEBUG) << "Unsuccessful Association Policy tlv found, mid: " << mid
                   << "\n Report: " << db->link_metrics_policy.report_unsuccessful_associations
                   << "; maximum reporting rate: "
                   << db->link_metrics_policy.failed_associations_maximum_reporting_rate;
    }

    return;
}

bool ApAutoConfigurationTask::handle_profile2_default_802dotq_settings_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto db = AgentDB::get();

    auto dot1q_settings = cmdu_rx.getClass<wfa_map::tlvProfile2Default802dotQSettings>();
    // tlvProfile2Default802dotQSettings is not mandatory.
    if (!dot1q_settings) {
        LOG(INFO) << "No tlvProfile2Default802dotQSettings";
        return true;
    }

    LOG(DEBUG) << "Primary VLAN ID: " << dot1q_settings->primary_vlan_id()
               << ", PCP: " << dot1q_settings->default_pcp();

    db->traffic_separation.primary_vlan_id = dot1q_settings->primary_vlan_id();
    db->traffic_separation.default_pcp     = dot1q_settings->default_pcp();

    for (auto radio : db->get_radios_list()) {
        auto pvid_set_request = message_com::create_vs_message<
            beerocks_message::cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST>(m_cmdu_tx);
        if (!pvid_set_request) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        pvid_set_request->primary_vlan_id() = dot1q_settings->primary_vlan_id();

        // Send ACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST.
        auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio->front.iface_name);
        m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
    }

    return true;
}

bool ApAutoConfigurationTask::handle_profile2_traffic_separation_policy_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, std::unordered_set<std::string> &misconfigured_ssids)
{
    auto traffic_seperation_policy =
        cmdu_rx.getClass<wfa_map::tlvProfile2TrafficSeparationPolicy>();

    if (!traffic_seperation_policy) {
        LOG(ERROR) << "tlvProfile2TrafficSeparationPolicy not found!";
        return false;
    }

    auto db = AgentDB::get();

    std::unordered_map<std::string, uint16_t> tmp_ssid_vid_mapping;
    for (int i = 0; i < traffic_seperation_policy->ssids_vlan_id_list_length(); i++) {
        auto ssid_vid_tuple = traffic_seperation_policy->ssids_vlan_id_list(i);
        if (!std::get<0>(ssid_vid_tuple)) {
            LOG(ERROR) << "Failed to get ssid_vid mapping, idx=" << i;
            return false;
        }
        auto &ssid_vid_mapping = std::get<1>(ssid_vid_tuple);

        tmp_ssid_vid_mapping[ssid_vid_mapping.ssid_name_str()] = ssid_vid_mapping.vlan_id();
        LOG(DEBUG) << "SSID: " << ssid_vid_mapping.ssid_name_str()
                   << ", VID: " << ssid_vid_mapping.vlan_id();
    }

    // Overwriting the whole container instead of pushing one by one, since we need to remove
    // old configuration from previous configurations messages.
    db->traffic_separation.ssid_vid_mapping = tmp_ssid_vid_mapping;

    // Erase excessive secondary VIDs.
    if (db->traffic_separation.ssid_vid_mapping.size() >
        db->traffic_separation.max_number_of_vlans_ids) {

        for (auto it = std::next(db->traffic_separation.ssid_vid_mapping.begin(),
                                 db->traffic_separation.max_number_of_vlans_ids);
             it != db->traffic_separation.ssid_vid_mapping.end();) {

            auto &ssid = it->first;
            misconfigured_ssids.insert(ssid);
            it = db->traffic_separation.ssid_vid_mapping.erase(it);
        }
    }

    // Rebuild secondary VLAN IDs from the effective SSID->VID map.
    db->traffic_separation.secondary_vlans_ids.clear();
    for (const auto &ssid_vid_pair : db->traffic_separation.ssid_vid_mapping) {
        auto vlan_id = ssid_vid_pair.second;
        if (vlan_id != db->traffic_separation.primary_vlan_id) {
            db->traffic_separation.secondary_vlans_ids.insert(vlan_id);
        }
    }

    return true;
}

bool ApAutoConfigurationTask::handle_wsc_m2_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, const std::string &radio_iface,
    const std::vector<WSC::m2> &m2_list, std::vector<sBssConfig> &infos,
    std::unordered_set<std::string> &misconfigured_ssids)
{
    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    std::vector<std::pair<wfa_map::tlvProfile2ErrorCode::eReasonCode, sMacAddr>> bss_errors;
    for (auto m2 : m2_list) {
        LOG(DEBUG) << "M2 Parse " << m2.manufacturer()
                   << " Controller configuration (WSC M2 Encrypted Settings)";
        uint8_t authkey[32];
        uint8_t keywrapkey[16];
        LOG(DEBUG) << "M2 Parse: calculate keys";
        if (!ap_autoconfiguration_wsc_calculate_keys(radio->front.iface_name, m2.public_key(),
                                                     m2.public_key_length(), m2.registrar_nonce(),
                                                     authkey, keywrapkey))
            return false;

        if (!ap_autoconfiguration_wsc_authenticate(radio->front.iface_name, m2, authkey,
                                                   reinterpret_cast<uint8_t *>(m2.authenticator())))
            return false;

        sBssConfig info;
        info.m2_config.bss_index = m2.bss_index();
        if (!ap_autoconfiguration_wsc_parse_encrypted_settings(m2.encrypted_settings(), authkey,
                                                               keywrapkey, info.payload_config)) {
            LOG(ERROR) << "Invalid Encrypted Settings, skip it";
            return false;
        }

        // --- M2 Vendor Extension Attributes ---
        info.m2_config.vap_type = m2.vap_type();
        if (info.m2_config.vap_type == eVapType::OTHER) {
            LOG(INFO) << "VAP type not found or not set in Vendor Extension";
        }

        info.m2_config.vap_label = m2.vap_label();
        if (info.m2_config.vap_label.empty()) {
            LOG(INFO) << "VAP label not found or not set in Vendor Extension";
        }

        info.m2_config.hidden_ssid = m2.hidden_ssid();

        // EM_AP_CONTROLLER specific Vendor Extension Attributes
        if (db->em_ap_controller_found) {
            LOG(DEBUG) << "EM+ controller is found. Check for Hidden SSID parameters";

            if (!airties_vs_ap_autoconfiguration_wsc_parse_radio_operational_mode_config(
                    radio->front.iface_name, m2)) {
                LOG(INFO) << "Radio Operational Mode Config not found in Vendor Extension";
            }
        }
        // --- End of Vendor Extension Attributes ---

        bool bSTA =
            bool(info.payload_config.bss_type & WSC::eWscVendorExtSubelementBssType::BACKHAUL_STA);
        bool fBSS =
            bool(info.payload_config.bss_type & WSC::eWscVendorExtSubelementBssType::FRONTHAUL_BSS);
        bool bBSS =
            bool(info.payload_config.bss_type & WSC::eWscVendorExtSubelementBssType::BACKHAUL_BSS);
        bool bBSS_p1_disallowed =
            bool(info.payload_config.bss_type &
                 WSC::eWscVendorExtSubelementBssType::PROFILE1_BACKHAUL_STA_ASSOCIATION_DISALLOWED);
        bool bBSS_p2_disallowed =
            bool(info.payload_config.bss_type &
                 WSC::eWscVendorExtSubelementBssType::PROFILE2_BACKHAUL_STA_ASSOCIATION_DISALLOWED);
        bool teardown =
            bool(info.payload_config.bss_type & WSC::eWscVendorExtSubelementBssType::TEARDOWN);

        std::stringstream ss;
        ss << "Parsed M2 info: " << std::endl;
        ss << "bssid: " << info.payload_config.bssid << std::endl;
        ss << "ssid: " << info.payload_config.ssid << std::endl;
        ss << "fBSS: " << fBSS << std::endl;
        ss << "bBSS: " << bBSS << std::endl;
        ss << "teardown: " << teardown << std::endl;
        ss << "hidden_ssid: " << info.m2_config.hidden_ssid << std::endl;
        ss << "vap_type " << info.m2_config.vap_type << std::endl;
        ss << "vap_label " << info.m2_config.vap_label << std::endl;
        if (bBSS) {
            ss << "profile1_backhaul_sta_association_disallowed: " << bBSS_p1_disallowed;
            ss << "profile2_backhaul_sta_association_disallowed: " << bBSS_p2_disallowed;
        }

        LOG(DEBUG) << m2.manufacturer() << " " << ss.str();

        if (teardown) {
            LOG(DEBUG) << "BSSID: " << info.payload_config.bssid << " is flagged for teardown!";
            infos.push_back(info);
            continue;
        }

        // TODO - revisit this in the future
        // In practice, some controllers simply send an empty config data when asked for tear down,
        // so tear down the radio if the SSID is empty.
        if (info.payload_config.ssid.empty()) {
            LOG(INFO) << "Empty config data, tear down radio";
            info.payload_config.bss_type = WSC::eWscVendorExtSubelementBssType::TEARDOWN;
            infos.push_back(info);
            continue;
        }

        // BACKHAUL_STA bit is not expected to be set
        if (bSTA) {
            LOG(WARNING) << "Unexpected backhaul STA bit";
        }

        if (misconfigured_ssids.find(info.payload_config.ssid) != misconfigured_ssids.end()) {
            LOG(WARNING) << "Controller configured VLANs more than maximum supported";
            bss_errors.push_back({wfa_map::tlvProfile2ErrorCode::eReasonCode::
                                      NUMBER_OF_UNIQUE_VLAN_ID_EXCEEDS_MAXIMUM_SUPPORTED,
                                  info.payload_config.bssid});

            // Multi-AP standard requires to tear down any misconfigured BSS.
            info.payload_config.bss_type = WSC::eWscVendorExtSubelementBssType::TEARDOWN;
        } else if (fBSS && bBSS && !radio->front.hybrid_mode_supported) {
            LOG(WARNING) << "Controller configured hybrid mode, but it is not supported!";
            bss_errors.push_back(
                {wfa_map::tlvProfile2ErrorCode::eReasonCode::
                     TRAFFIC_SEPARATION_ON_COMBINED_FRONTHAUL_AND_PROFILE1_BACKHAUL_UNSUPPORTED,
                 info.payload_config.bssid});

            // Multi-AP standard requires to tear down any misconfigured BSS.
            info.payload_config.bss_type = WSC::eWscVendorExtSubelementBssType::TEARDOWN;
        } else if (db->controller_info.profile_support !=
                       wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1 &&
                   bBSS && !bBSS_p1_disallowed && !bBSS_p2_disallowed) {

            LOG(WARNING) << "Controller configured Backhaul BSS for combined Profile1 and "
                         << "Profile2, but it is not supported!";
            /**
             * We currently do not support bBSS with both profile 1/2 disallow flags set to false
             * (Combined Profile bBSS mode).
             *
             * When we are configured in a way we don't support, we should tear down the BSS, and
             * send an error response on that BSS.
             *
             * Currently R2 certified controllers (Mediatek/Marvel) have a bug (PPM-1389) that ends
             * up sending M2 with both profile 1/2 disallow flags set to false although we report
             * combined_profile1_and_profile2 = 0 in ap_radio_advanced_capabilities_tlv.
             *
             * To deal with it, we use db->device_conf.unsupported_profile_disallow_policy enum
             * originated in the beerocks_agent.conf to resolve the conflict with predefined
             * value.
             *
             * Related PPM-1389 and PPM-3472
             */
            bool resolved_disallow_profile1 = bBSS_p1_disallowed;
            bool resolved_disallow_profile2 = bBSS_p2_disallowed;
            if (!net::resolve_profile_disallow_flags(
                    resolved_disallow_profile1, resolved_disallow_profile2,
                    db->device_conf.unsupported_profile_disallow_policy)) {
                LOG(WARNING) << "Sending error and Tearing down BSS that controller configured to "
                             << info.payload_config.ssid;
                bss_errors.push_back(
                    {wfa_map::tlvProfile2ErrorCode::eReasonCode::
                         TRAFFIC_SEPARATION_ON_COMBINED_PROFILE1_BACKHAUL_AND_PROFILE2_BACKHAUL_UNSUPPORTED,
                     info.payload_config.bssid});

                // Multi-AP standard requires to tear down any misconfigured BSS.
                info.payload_config.bss_type = WSC::eWscVendorExtSubelementBssType::TEARDOWN;
                continue;
            }

            if (resolved_disallow_profile1) {
                info.payload_config.bss_type |= WSC::eWscVendorExtSubelementBssType::
                    PROFILE1_BACKHAUL_STA_ASSOCIATION_DISALLOWED;
            } else if (resolved_disallow_profile2) {
                info.payload_config.bss_type |= WSC::eWscVendorExtSubelementBssType::
                    PROFILE2_BACKHAUL_STA_ASSOCIATION_DISALLOWED;
            }
            LOG(DEBUG) << "Override unsupported profile-disallow flags by policy "
                       << unsupported_profile_disallow_policy_to_string(
                              db->device_conf.unsupported_profile_disallow_policy);
        }

        infos.push_back(info);
    }

    LOG(INFO) << "Finished M2 parsing with " << infos.size() << " vaps and " << bss_errors.size()
              << " errors.";

    if (bss_errors.size()) {
        if (!send_error_response_message(bss_errors)) {
            LOG(ERROR) << "send_error_response_message has failed";
            return false;
        }
    }

    return true;
}

bool ApAutoConfigurationTask::handle_wsc_m8_tlv(const std::string &radio_iface,
                                                std::shared_ptr<WSC::m8> m8, sBStaConfig &info)
{
    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(ERROR) << "Radio of iface " << radio_iface << " does not exist on the db";
        return false;
    }

    uint8_t authkey[32];
    uint8_t keywrapkey[16];
    LOG(DEBUG) << "M8 Parse: calculate keys";
    if (!ap_autoconfiguration_wsc_calculate_keys(radio->front.iface_name, m8->public_key(),
                                                 m8->public_key_length(), m8->registrar_nonce(),
                                                 authkey, keywrapkey))
        return false;

    if (!ap_autoconfiguration_wsc_authenticate(radio->front.iface_name, *m8, authkey,
                                               reinterpret_cast<uint8_t *>(m8->authenticator())))
        return false;

    if (!ap_autoconfiguration_wsc_parse_encrypted_settings(m8->encrypted_settings(), authkey,
                                                           keywrapkey, info.payload_config)) {
        LOG(ERROR) << "Invalid Encrypted Settings, skipping it";
        return false;
    }

    if (!(info.payload_config.bss_type & WSC::eWscVendorExtSubelementBssType::BACKHAUL_STA)) {
        LOG(ERROR) << "Invalid Encrypted Settings, not a bSTA one, skipping it";
        return false;
    }

    std::stringstream ss;
    ss << "Parsed bSTA info: " << std::endl;
    ss << "bssid: " << info.payload_config.bssid << std::endl;
    ss << "ssid: " << info.payload_config.ssid << std::endl;
    LOG(INFO) << ss.str();

    LOG(INFO) << "Finished M8 parsing";

    return true;
}

bool ApAutoConfigurationTask::send_ap_mld_configuration(const std::string &radio_iface,
                                                        const std::string &ssid, int8_t mld_unit,
                                                        uint8_t mld_mode, bool reconfigure)
{
    auto request =
        message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_MLD_UPDATE_REQUEST>(
            m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message cACTION_APMANAGER_MLD_UPDATE_REQUEST!";
        return false;
    }

    request->set_ssid(ssid);
    request->mld_unit()    = mld_unit;
    request->mld_mode()    = mld_mode;
    request->reconfigure() = reconfigure;
    LOG(DEBUG) << "Send ACTION_APMANAGER_MLD_UPDATE_REQUEST (iface: " << radio_iface
               << ", ssid: " << ssid << ", mld_unit: " << mld_unit;
    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    if (!m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx)) {
        LOG(ERROR) << "Can't send ACTION_APMANAGER_MLD_UPDATE_REQUEST";
        return false;
    }
    return true;
}

bool ApAutoConfigurationTask::send_ap_mld_mode(const std::string &radio_iface, std::string ssid,
                                               uint8_t mld_mode)
{
    auto request =
        message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST>(
            m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST!";
        return false;
    }

    request->set_ssid(ssid);
    request->mld_mode() = mld_mode;
    LOG(DEBUG) << "Send ACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST (iface: " << radio_iface
               << ", ssid: " << ssid;
    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    if (!m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx)) {
        LOG(ERROR) << "Can't send ACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST";
        return false;
    }
    return true;
}

bool ApAutoConfigurationTask::handle_agent_ap_mld_configuration_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, const std::string &radio_iface)
{
    auto agent_ap_mld_configuration(cmdu_rx.getClass<wfa_map::tlvAgentApMldConfiguration>());
    if (!agent_ap_mld_configuration) {
        LOG(DEBUG) << "No tlvAgentAPConfiguration TLV received";
        return true;
    }

    auto db(AgentDB::get());
    const auto previous_ap_mld_configurations = std::move(db->ap_mld_configurations);
    db->ap_mld_configurations.clear();
    const auto reconfigured_radio = radio_iface.empty() ? nullptr : db->radio(radio_iface);
    const auto reconfigured_ruid =
        reconfigured_radio ? reconfigured_radio->front.iface_mac : net::network_utils::ZERO_MAC;

    const auto prev_ap_mld_requests = m_ap_mld_requests_infos;
    m_ap_mld_requests_infos.clear();

    for (uint8_t ap_mld_it = 0; ap_mld_it < agent_ap_mld_configuration->num_ap_mld(); ++ap_mld_it) {

        std::tuple<bool, wfa_map::cApMld &> ap_mld_tuple(
            agent_ap_mld_configuration->ap_mld(ap_mld_it));
        if (!std::get<0>(ap_mld_tuple)) {
            LOG(ERROR) << "Couldn't get AP MLD from tlvAgentApMldConfiguration";
            return false;
        }
        wfa_map::cApMld &ap_mld = std::get<1>(ap_mld_tuple);

        std::string ssid(ap_mld.ssid_str());
        if (ssid.empty()) {
            LOG(ERROR) << "SSID is empty in tlvAgentApMldConfiguration";
            return false;
        }

        // Insert new MLD Config
        db->ap_mld_configurations.push_back(AgentDB::sAPMLDConfiguration());
        AgentDB::sAPMLDConfiguration &current_ap_mld_conf = db->ap_mld_configurations.back();
        current_ap_mld_conf.mld_config.mld_ssid           = ssid;

        // Find new MLD Unit
        if (current_ap_mld_conf.mld_config.mld_unit == DISABLED_MLDUNIT) {
            int8_t mld_unit = find_available_ap_mld_unit();
            if (mld_unit != DISABLED_MLDUNIT) {
                current_ap_mld_conf.mld_config.mld_unit = mld_unit;
                LOG(DEBUG) << "MLD Unit " << mld_unit << " has been assigned to AP MLD " << ssid;
            }
        }

        beerocks::eMLOModes mld_mode = beerocks::MLO_MODE_NONE;
        if (ap_mld.modes().str) {
            mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_STR);
        }
        if (ap_mld.modes().nstr) {
            mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_NSTR);
        }
        if (ap_mld.modes().emlsr) {
            mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_EMLSR);
        }
        if (ap_mld.modes().emlmr) {
            mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_EMLMR);
        }

        current_ap_mld_conf.mld_config.mld_mode = mld_mode;

        current_ap_mld_conf.affiliated_aps.clear();
        std::ostringstream radio_list_ss;
        bool duplicate_link_ignored = false;
        for (uint8_t affiliated_ap_it = 0; affiliated_ap_it < ap_mld.num_affiliated_ap();
             ++affiliated_ap_it) {
            std::tuple<bool, wfa_map::cAffiliatedAp &> affiliated_ap_tuple(
                ap_mld.affiliated_ap(affiliated_ap_it));
            if (!std::get<0>(affiliated_ap_tuple)) {
                LOG(ERROR) << "Couldn't get Affiliated AP from APMLD SSID : " << ssid;
                return false;
            }

            AgentDB::sAPMLDConfiguration::sAffiliatedAP affiliated_conf;
            affiliated_conf.ruid = std::get<1>(affiliated_ap_tuple).ruid();

            // Validate RUID is not empty
            if (affiliated_conf.ruid == net::network_utils::ZERO_MAC) {
                LOG(ERROR) << "Empty RUID received for Affiliated AP in APMLD SSID: " << ssid;
                continue;
            }

            // A radio has one BSS per SSID, so it can be a link of only one AP MLD per SSID.
            auto radio = db->get_radio_by_mac(affiliated_conf.ruid, AgentDB::eMacType::RADIO);
            if (radio) {
                const auto radio_requests = m_ap_mld_requests_infos.find(radio->front.iface_name);
                if (radio_requests != m_ap_mld_requests_infos.end() &&
                    radio_requests->second.count(ssid)) {
                    LOG(WARNING) << "Ignoring duplicate AP MLD link of radio "
                                 << radio->front.iface_name << " for SSID " << ssid;
                    duplicate_link_ignored = true;
                    continue;
                }
            }

            current_ap_mld_conf.affiliated_aps.push_back(affiliated_conf);
            radio_list_ss << " " << tlvf::mac_to_string(affiliated_conf.ruid);

            // Push AP MLD Configuration per radio_iface
            if (!radio) {
                LOG(ERROR) << "RUID not found: " << affiliated_conf.ruid;
                continue;
            }

            const std::string rad_iface = radio->front.iface_name;
            m_ap_mld_requests_infos[rad_iface][current_ap_mld_conf.mld_config.mld_ssid] = {
                current_ap_mld_conf.mld_config.mld_unit, current_ap_mld_conf.mld_config.mld_mode};
        }

        if (duplicate_link_ignored && current_ap_mld_conf.affiliated_aps.empty()) {
            LOG(WARNING) << "Ignoring AP MLD configuration for SSID " << ssid
                         << ": all its links belong to another AP MLD";
            db->ap_mld_configurations.pop_back();
            continue;
        }

        // Each M2 clears the current radio until its fresh VAP notification.
        // Other radios retain confirmed data only for an unchanged MLD. An
        // explicit MLD reconfiguration has no radio context and retains nothing.
        // AP MLDs may share an SSID on different radios, so match a link too.
        const auto previous = std::find_if(
            previous_ap_mld_configurations.begin(), previous_ap_mld_configurations.end(),
            [&current_ap_mld_conf](const AgentDB::sAPMLDConfiguration &config) {
                const auto &links = current_ap_mld_conf.affiliated_aps;
                return config.mld_config.mld_ssid == current_ap_mld_conf.mld_config.mld_ssid &&
                       !links.empty() &&
                       std::any_of(config.affiliated_aps.begin(), config.affiliated_aps.end(),
                                   [&links](const AgentDB::sAPMLDConfiguration::sAffiliatedAP &ap) {
                                       return ap.ruid == links.front().ruid;
                                   });
            });
        if (previous != previous_ap_mld_configurations.end()) {
            current_ap_mld_conf.retain_unchanged_links(*previous, reconfigured_ruid);
        }

        LOG(DEBUG) << "Storing MLD configuration for AP MLD " << ssid
                   << ": [MLD_Unit=" << current_ap_mld_conf.mld_config.mld_unit
                   << ", MLD_Mode=" << std::hex << current_ap_mld_conf.mld_config.mld_mode
                   << "] radio list :" << radio_list_ss.str();
    }

    // Update mld_id to DISABLED_MLDUNIT for missing links
    // Lambda to process missing MLD links for a given radio interface
    auto process_missing_mld_links = [&](const std::string &iface_name) {
        auto prev_iface_it = prev_ap_mld_requests.find(iface_name);
        if (prev_iface_it == prev_ap_mld_requests.end()) {
            return;
        }
        for (const auto &prev_ap_mld : prev_iface_it->second) {
            const auto &ssid = prev_ap_mld.first;

            // Check if current MLD exists in new requests for this interface
            auto new_iface_it = m_ap_mld_requests_infos.find(iface_name);
            if (new_iface_it == m_ap_mld_requests_infos.end() ||
                new_iface_it->second.find(ssid) == new_iface_it->second.end()) {
                // SSID not found in new configuration, disable it, radio_iface.empty refers to Reconfig flow
                send_ap_mld_configuration(iface_name, ssid, DISABLED_MLDUNIT,
                                          beerocks::MLO_MODE_NONE, radio_iface.empty());
            }
        }
    };

    // Process all radios for missing mld links
    for (auto radio : db->get_radios_list()) {
        process_missing_mld_links(radio->front.iface_name);
    }

    return true;
}

bool ApAutoConfigurationTask::send_bsta_mld_configuration_response_message()
{
    auto cmdu_tx_header =
        m_cmdu_tx.create(0, ieee1905_1::eMessageType::BSTA_MLD_CONFIGURATION_RESPONSE_MESSAGE);

    if (!cmdu_tx_header) {
        LOG(ERROR) << "cmdu creation of type BSTA_MLD_CONFIGURATION_RESPONSE_MESSAGE, has failed";
        return false;
    }

    if (!slave_thread::add_backhaul_sta_mld_configuration_tlv(m_cmdu_tx)) {
        LOG(ERROR) << "Failed to add Backhaul STA MLD Configuration TLV";
        return false;
    }

    LOG(DEBUG) << "Sending BSTA_MLD_CONFIGURATION_RESPONSE_MESSAGE message";
    m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);

    return true;
}

bool ApAutoConfigurationTask::send_bsta_configuration(const sMacAddr &radio_mac,
                                                      const sBStaConfig &info)
{
    auto request = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST>(m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message ACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST!";
        return false;
    }
    auto backhaul_manager_cmdu_client = m_btl_ctx.get_backhaul_manager_cmdu_client();
    if (!backhaul_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get backhaul manager cmdu client";
        return false;
    }

    request->radio_mac() = radio_mac;

    std::stringstream ss;
    auto bSta_credentials = request->create_wifi_credentials();
    if (!bSta_credentials) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    ss << "bSTA: " << info.payload_config.bssid << std::endl;

    bSta_credentials->bssid_attr().data = info.payload_config.bssid;
    bSta_credentials->bss_type()        = info.payload_config.bss_type;

    ss << "- SSID: " << info.payload_config.ssid << std::endl
       << "- Key: " << info.payload_config.network_key << std::endl
       << "- Auth: " << std::hex << int(info.payload_config.auth_type) << std::endl
       << "- Encr: " << std::hex << int(info.payload_config.encr_type) << std::endl;

    bSta_credentials->set_ssid(info.payload_config.ssid);
    bSta_credentials->set_network_key(info.payload_config.network_key);
    bSta_credentials->authentication_type_attr().data = info.payload_config.auth_type;
    bSta_credentials->encryption_type_attr().data     = info.payload_config.encr_type;
    request->add_wifi_credentials(std::move(bSta_credentials));

    LOG(INFO) << "Sending bSTA configuration: " << std::endl << ss.str();

    LOG(INFO) << "Sending ACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST to BH manager";
    return backhaul_manager_cmdu_client->send_cmdu(m_cmdu_tx);
}

bool ApAutoConfigurationTask::send_bsta_mld_configuration(const sMacAddr &ruid, int8_t mld_unit,
                                                          uint8_t mld_mode, bool initialization)
{
    // Save temporarily bSTA MLD configuration to send it later
    if (initialization) {
        bsta_mld_requests_infos[ruid] = {mld_unit, mld_mode};
        return true;
    }

    auto request =
        message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_MLD_UPDATE_REQUEST>(
            m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message cACTION_BACKHAUL_MLD_UPDATE_REQUEST!";
        return false;
    }
    auto backhaul_manager_cmdu_client = m_btl_ctx.get_backhaul_manager_cmdu_client();
    if (!backhaul_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get backhaul manager cmdu client";
        return false;
    }
    request->radio_mac() = ruid;
    request->mld_unit()  = mld_unit;
    request->mld_mode()  = mld_mode;

    if (!backhaul_manager_cmdu_client->send_cmdu(m_cmdu_tx)) {
        LOG(ERROR) << "Can't send ACTION_BACKHAUL_MLD_UPDATE_REQUEST";
        return false;
    }
    return true;
}

int8_t ApAutoConfigurationTask::find_available_bsta_mld_unit()
{
    // bSTA MLD can only be one, so MLD unit is always 0
    return 0;
}

bool ApAutoConfigurationTask::handle_bsta_mld_configuration_tlv(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                                const sMacAddr &ruid)
{
    auto db(AgentDB::get());
    auto bsta_mld_configuration(cmdu_rx.getClass<wfa_map::tlvBackhaulStaMldConfiguration>());
    if (!bsta_mld_configuration) {
        db->bsta_mld_configuration.reset();
        LOG(DEBUG) << "No tlvBackhaulStaMldConfiguration TLV received, Setting MLDUNit to -1";
        send_bsta_mld_configuration(ruid, DISABLED_MLDUNIT,
                                    static_cast<uint8_t>(beerocks::MLO_MODE_NONE));
        return true;
    }

    // Store current bSTA MLD requests info for comparison
    auto curr_bsta_mld_infos = bsta_mld_requests_infos;

    // ruid will be ZERO_MAC for bSTA MLD Configuration Request Message handling
    if (ruid == net::network_utils::ZERO_MAC) {
        bsta_mld_requests_infos.clear();
    } else {
        bsta_mld_requests_infos.erase(ruid);
    }

    if (!db->bsta_mld_configuration) {
        db->bsta_mld_configuration = std::make_unique<AgentDB::sBStaMLDConfiguration>();
    }

    // Find new MLD Unit
    if (db->bsta_mld_configuration->mld_config.mld_unit == DISABLED_MLDUNIT) {
        int8_t mld_unit = find_available_bsta_mld_unit();
        if (mld_unit != DISABLED_MLDUNIT) {
            db->bsta_mld_configuration->mld_config.mld_unit = mld_unit;
            LOG(DEBUG) << "MLD Unit " << mld_unit << " has been assigned to bSTA MLD";
        }
    }

    beerocks::eMLOModes mld_mode = beerocks::MLO_MODE_NONE;
    if (bsta_mld_configuration->modes().str) {
        mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_STR);
    }
    if (bsta_mld_configuration->modes().nstr) {
        mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_NSTR);
    }
    if (bsta_mld_configuration->modes().emlsr) {
        mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_EMLSR);
    }
    if (bsta_mld_configuration->modes().emlmr) {
        mld_mode = beerocks::eMLOModes(mld_mode | beerocks::MLO_MODE_EMLMR);
    }

    db->bsta_mld_configuration->mld_config.mld_mode = mld_mode;

    // If no MLO configuration, set -1 for MLDUnit
    if (db->bsta_mld_configuration->mld_config.mld_mode == beerocks::MLO_MODE_NONE) {
        LOG(DEBUG) << "All MLO modes are disabled, "
                   << "send ACTION_BACKHAUL_MLD_UPDATE_REQUEST to BH manager with -1";
        return send_bsta_mld_configuration(ruid, DISABLED_MLDUNIT,
                                           static_cast<uint8_t>(beerocks::MLO_MODE_NONE));
    }

    std::ostringstream radio_list_ss;
    for (uint8_t affiliated_bsta_it = 0;
         affiliated_bsta_it < bsta_mld_configuration->num_affiliated_bsta(); ++affiliated_bsta_it) {
        std::tuple<bool, wfa_map::cAffiliatedBhSta &> affiliated_bsta_tuple(
            bsta_mld_configuration->affiliated_bsta(affiliated_bsta_it));
        if (!std::get<0>(affiliated_bsta_tuple)) {
            LOG(ERROR) << "Couldn't get Affiliated bSTA from bSTA MLD";
            return false;
        }

        wfa_map::cAffiliatedBhSta &affiliated_bsta = std::get<1>(affiliated_bsta_tuple);
        const sMacAddr in_ruid                     = affiliated_bsta.ruid();

        // operator[] will insert a default entry if in_ruid is not present
        AgentDB::sBStaMLDConfiguration::sAffiliatedBSta &affiliated_entry =
            db->bsta_mld_configuration->affiliated_bstas[in_ruid];
        const bool valid = affiliated_bsta.affiliated_bsta_mac_addr_valid().is_valid;
        const sMacAddr in_affiliated_bsta_mac =
            valid ? affiliated_bsta.affiliated_bsta_mac_addr() : net::network_utils::ZERO_MAC;

        if (valid) {
            affiliated_entry.mac_addr = in_affiliated_bsta_mac;
        } else if (affiliated_entry.mac_addr == net::network_utils::ZERO_MAC) {
            affiliated_entry.mac_addr = in_affiliated_bsta_mac;
        }

        affiliated_entry.bssid = net::network_utils::ZERO_MAC;
        radio_list_ss << " " << tlvf::mac_to_string(in_ruid);

        // Push bSTA MLD Configuration per ruid
        bsta_mld_requests_infos[in_ruid] = {
            db->bsta_mld_configuration->mld_config.mld_unit,
            static_cast<uint8_t>(db->bsta_mld_configuration->mld_config.mld_mode)};
    }

    LOG(DEBUG) << "Storing MLD configuration for bSTA MLD"
               << ": [MLD_Unit=" << db->bsta_mld_configuration->mld_config.mld_unit
               << ", MLD_Mode=" << std::hex << db->bsta_mld_configuration->mld_config.mld_mode
               << "] radio list :" << radio_list_ss.str();

    // Update mld_unit to DISABLED_MLDUNIT for missing links
    // Lambda to process missing MLD links for a given ruid
    auto process_missing_mld_links = [&](const sMacAddr &bsta_ruid) {
        // Find the specific radio in curr_bsta_mld_infos
        auto it = curr_bsta_mld_infos.find(bsta_ruid);

        // If found in old config but not in new config, disable it
        if (it != curr_bsta_mld_infos.end() &&
            bsta_mld_requests_infos.find(bsta_ruid) == bsta_mld_requests_infos.end()) {
            db->bsta_mld_configuration->affiliated_bstas.erase(bsta_ruid);
            send_bsta_mld_configuration(bsta_ruid, DISABLED_MLDUNIT,
                                        static_cast<uint8_t>(beerocks::MLO_MODE_NONE));
        }
    };

    // Process all radios or specific radio based on ruid
    if (ruid == net::network_utils::ZERO_MAC) {
        for (auto radio : db->get_radios_list()) {
            process_missing_mld_links(radio->front.iface_mac);
        }
    } else {
        process_missing_mld_links(ruid);
    }

    return true;
}

bool ApAutoConfigurationTask::send_enable_disable_endpoint(const sMacAddr &radio_mac,
                                                           const bool enable)
{
    auto request = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT>(m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message ACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT!";
        return false;
    }
    auto backhaul_manager_cmdu_client = m_btl_ctx.get_backhaul_manager_cmdu_client();
    if (!backhaul_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get backhaul manager cmdu client";
        return false;
    }

    request->radio_mac() = radio_mac;
    request->enable()    = enable;

    LOG(INFO) << "Sending ACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT to BH manager";
    return backhaul_manager_cmdu_client->send_cmdu(m_cmdu_tx);
}

bool ApAutoConfigurationTask::handle_rsn_parameters_configuration_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, std::vector<sBssConfig> &infos, const sMacAddr &ruid,
    beerocks::eFreqType freq_type)
{
    // The Agent may select another security mode (EasyMesh 6.1 5.3.10.1), the BSS Configuration
    // Extended Report tells the Controller about it.
    // Never leave RSN without override mode, as that results in an open BSS.
    auto fall_back_from_rsn = [freq_type](sBssConfig &info, const char *reason) {
        info.payload_config.auth_type =
            freq_type == beerocks::eFreqType::FREQ_6G
                ? WSC::eWscAuth::WSC_AUTH_SAE
                : WSC::eWscAuth(WSC::eWscAuth::WSC_AUTH_SAE | WSC::eWscAuth::WSC_AUTH_WPA2PSK);
        info.additional_auth = son::wireless_utils::eAdditionalAuth::NONE;
        LOG(WARNING) << reason << " for BSS index " << info.m2_config.bss_index
                     << ", falling back to auth type " << int(info.payload_config.auth_type);
    };

    // An M2 with Authentication Type RSN (0x0200) relies on the RSN Parameters Configuration TLV
    // for the RSN mode. A BSS that TLV does not list has no mode to apply.
    auto fall_back_unlisted_rsn_bss = [&]() {
        for (auto &info : infos) {
            if (info.payload_config.auth_type == WSC::eWscAuth::WSC_AUTH_RSN &&
                info.additional_auth == son::wireless_utils::eAdditionalAuth::NONE) {
                fall_back_from_rsn(info, "Authentication type RSN without RSN Parameters");
            }
        }
    };

    LOG(DEBUG) << "Handling RSN parameters configuration";
    auto rsn_parameters_configuration(cmdu_rx.getClass<wfa_map::tlvRsnParametersConfiguration>());
    if (!rsn_parameters_configuration) {
        LOG(DEBUG) << "No tlvRsnParametersConfiguration TLV received";
        fall_back_unlisted_rsn_bss();
        return true;
    }

    for (auto radio_idx = 0; radio_idx < rsn_parameters_configuration->num_radio(); ++radio_idx) {
        auto rsn_parameters_radio = std::get<1>(rsn_parameters_configuration->radios(radio_idx));
        if (rsn_parameters_radio.ruid() != ruid) {
            LOG(DEBUG) << "Discarding wrong radio ruid: " << ruid;
            continue;
        }

        for (auto bss_idx = 0; bss_idx < rsn_parameters_radio.num_bss(); ++bss_idx) {
            auto rsn_parameters_bss = std::get<1>(rsn_parameters_radio.bsss(bss_idx));
            for (auto &info : infos) {
                // Match BSS by BSSID or by BSS index (if BSSID is not set)
                if ((rsn_parameters_bss.bssid() != beerocks::net::network_utils::ZERO_MAC &&
                     rsn_parameters_bss.bssid() == info.payload_config.bssid) ||
                    (info.m2_config.bss_index != 0 &&
                     info.m2_config.bss_index == rsn_parameters_bss.bss_index())) {
                    LOG(DEBUG) << "Handling RSN for BSS with index " << info.m2_config.bss_index;

                    auto additional_auth = son::wireless_utils::parse_rsn_security_ies(
                        rsn_parameters_bss.security_ies(),
                        rsn_parameters_bss.security_ies_length(), freq_type);
                    if (additional_auth == son::wireless_utils::eAdditionalAuth::NONE) {
                        fall_back_from_rsn(info, "Unrecognized security IEs");
                        continue;
                    }
                    LOG(DEBUG) << "RSN mode " << int(additional_auth) << " detected on band "
                               << freq_type;
                    info.payload_config.auth_type = WSC::eWscAuth::WSC_AUTH_RSN;
                    info.additional_auth          = additional_auth;
                }
            }
        }
    }

    fall_back_unlisted_rsn_bss();

    return true;
}

bool ApAutoConfigurationTask::handle_bss_advanced_configuration_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, std::vector<sBssConfig> &configs, const sMacAddr &ruid)
{
    auto bss_advanced_configuration(cmdu_rx.getClass<wfa_map::tlvBssAdvancedConfiguration>());
    if (!bss_advanced_configuration) {
        LOG(DEBUG) << "No tlvBssAdvancedConfiguration TLV received";
        return true;
    }

    LOG(DEBUG) << "Handling BSS advanced configuration for ruid: " << ruid;

    for (auto radio_idx = 0; radio_idx < bss_advanced_configuration->num_radio(); ++radio_idx) {
        auto bss_advanced_radio = std::get<1>(bss_advanced_configuration->radios(radio_idx));
        if (bss_advanced_radio.ruid() != ruid) {
            LOG(WARNING) << "Discarding wrong radio ruid: " << ruid;
            continue;
        }

        for (auto bss_idx = 0; bss_idx < bss_advanced_radio.num_bss(); ++bss_idx) {
            auto bss_advanced_bss = std::get<1>(bss_advanced_radio.bsss(bss_idx));
            for (auto &config : configs) {

                // Try to match BSS by BSSID or by BSS index (if BSSID is not set)
                if ((bss_advanced_bss.bssid() != beerocks::net::network_utils::ZERO_MAC &&
                     bss_advanced_bss.bssid() == config.payload_config.bssid) ||
                    (config.m2_config.bss_index != 0 &&
                     config.m2_config.bss_index == bss_advanced_bss.bss_index())) {
                    if (config.m2_config.hidden_ssid != WSC::eWscVendorExtHiddenSsid::UNSET) {
                        LOG(WARNING) << "BSS " << config.payload_config.bssid << " / "
                                     << config.m2_config.bss_index << " was already configured";
                    }
                    config.m2_config.hidden_ssid = bss_advanced_bss.bss_infos().ssid_advertisement
                                                       ? WSC::eWscVendorExtHiddenSsid::DISABLED
                                                       : WSC::eWscVendorExtHiddenSsid::ENABLED;
                    LOG(DEBUG) << "BSS " << config.payload_config.bssid << " / "
                               << config.m2_config.bss_index
                               << " hidden_ssid: " << config.m2_config.hidden_ssid;
                }
            }
        }
    }

    return true;
}

void ApAutoConfigurationTask::handle_vs_wifi_credentials_update_response(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto response =
        beerocks_header
            ->addClass<beerocks_message::cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE>();
    if (!response) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE failed";
        return;
    }

    auto radio_iface        = m_btl_ctx.m_radio_managers.get_radio_iface_from_fd(fd);
    auto &radio_conf_params = m_radios_conf_params[radio_iface];

    // This response is only relevant after entering WAIT_AP_CONFIGURATION_COMPLETE.
    // Ignore it in earlier phases to avoid interfering with the M1 retry flow.
    if (radio_conf_params.state != eState::WAIT_AP_CONFIGURATION_COMPLETE) {
        LOG(DEBUG) << "Ignoring WIFI_CREDENTIALS_UPDATE_RESPONSE for " << radio_iface
                   << " in state " << fsm_state_to_string(radio_conf_params.state);
        return;
    }

    radio_conf_params.num_of_bss_available = response->number_of_bss_available();

    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        return;
    }

    LOG(TRACE) << "received ACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE from "
               << radio->front.iface_name;

    // This value have an arbitrary value based on observation on real platform behavior.
    constexpr uint8_t WAIT_AP_ENABLED_TIMEOUT_SECONDS = 20;
    radio_conf_params.timeout =
        std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_AP_ENABLED_TIMEOUT_SECONDS);
}

void ApAutoConfigurationTask::handle_vs_ap_enabled_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification_in =
        beerocks_header
            ->addClass<beerocks_message::cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION>();
    if (!notification_in) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION failed";
        return;
    }

    auto radio_iface = m_btl_ctx.m_radio_managers.get_radio_iface_from_fd(fd);

    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        return;
    }

    LOG(INFO) << "received ACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION "
              << notification_in->vap_info().iface_name;

    const auto &vap_info = notification_in->vap_info();
    auto bssid           = std::find_if(radio->front.bssids.begin(), radio->front.bssids.end(),
                              [&vap_info](const beerocks::AgentDB::sRadio::sFront::sBssid &bssid) {
                                  return bssid.mac == vap_info.mac;
                              });
    if (bssid == radio->front.bssids.end()) {
        LOG(ERROR) << "Radio does not contain BSSID: " << vap_info.mac;
        return;
    }

    // Save the previous bBSS/disallow state before overwriting this DB entry.
    // After the update we compare old vs new values to detect a real backhaul
    // policy transition and retrigger exact-WDS TS only when it actually changed.
    const bool was_backhaul_bss      = bssid->backhaul_bss;
    const bool disallow_profile1_was = bssid->backhaul_bss_disallow_profile1_agent_association;
    const bool disallow_profile2_was = bssid->backhaul_bss_disallow_profile2_agent_association;

    // Update VAP info (BSSID) in the AgentDB
    bssid->ssid          = vap_info.ssid;
    bssid->fronthaul_bss = vap_info.fronthaul_vap;
    bssid->backhaul_bss  = vap_info.backhaul_vap;
    if (vap_info.backhaul_vap) {
        bssid->backhaul_bss_disallow_profile1_agent_association =
            vap_info.profile1_backhaul_sta_association_disallowed;
        bssid->backhaul_bss_disallow_profile2_agent_association =
            vap_info.profile2_backhaul_sta_association_disallowed;
    }

    bssid->link_id   = vap_info.link_id;
    bssid->apmld_mac = vap_info.ap_mld_mac;

    if (update_ap_mld_link(db->ap_mld_configurations, vap_info.ssid, radio->front.iface_mac,
                           vap_info.mac, vap_info.link_id, vap_info.ap_mld_mac)) {
        LOG(DEBUG) << "Affiliated AP updated for SSID: " << vap_info.ssid
                   << ", ruid: " << radio->front.iface_mac << ", bssid: " << vap_info.mac
                   << ", link_id: " << int(vap_info.link_id)
                   << ", AP MLD MAC: " << vap_info.ap_mld_mac;
    }

    auto notification_out = message_com::create_vs_message<
        beerocks_message::cACTION_CONTROL_HOSTAP_AP_ENABLED_NOTIFICATION>(m_cmdu_tx);
    if (!notification_out) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    notification_out->vap_id()   = notification_in->vap_id();
    notification_out->vap_info() = notification_in->vap_info();
    m_btl_ctx.send_cmdu_to_controller(radio->front.iface_name, m_cmdu_tx);

    // Restore the active bit here as well because AP_ENABLED can arrive before
    // the next VAP list refresh and the TS full rebuild relies on the current
    // DB view.
    auto &radio_conf_params = m_radios_conf_params[radio_iface];
    radio_conf_params.enabled_bssids.insert(bssid->mac);
    bssid->active  = true;
    bssid->enabled = true;

    const bool backhaul_role_removed = was_backhaul_bss && !vap_info.backhaul_vap;
    if (backhaul_role_removed) {
        for (const auto &client_kv : radio->associated_clients) {
            const auto &client = client_kv.second;
            if (client.bssid != bssid->mac || client.wds_iface_name.empty()) {
                continue;
            }

            LOG(DEBUG) << "Trigger traffic separation on AP_ENABLED role change for WDS iface="
                       << client.wds_iface_name << ", bss=" << vap_info.iface_name;
            m_btl_ctx.task_pool_try_send_event(eTaskType::TRAFFIC_SEPARATION,
                                               TrafficSeparationTask::eEvent::TS_CLEAR_WDS_IFACE,
                                               client.wds_iface_name.c_str());
            m_btl_ctx.task_pool_try_send_event(
                eTaskType::SERVICE_PRIORITIZATION,
                ServicePrioritizationTask::eEvent::QOS_CLEAR_WDS_IFACE,
                client.wds_iface_name.c_str());
        }
    }

    const bool disallow_changed =
        was_backhaul_bss && vap_info.backhaul_vap &&
        (disallow_profile1_was != bssid->backhaul_bss_disallow_profile1_agent_association ||
         disallow_profile2_was != bssid->backhaul_bss_disallow_profile2_agent_association);
    if (disallow_changed) {
        for (const auto &client_kv : radio->associated_clients) {
            const auto &client = client_kv.second;
            if (client.bssid != bssid->mac || client.wds_iface_name.empty()) {
                continue;
            }

            LOG(DEBUG) << "Trigger traffic separation on AP_ENABLED disallow change "
                          "for WDS iface="
                       << client.wds_iface_name << ", bss=" << vap_info.iface_name;
            m_btl_ctx.task_pool_try_send_event(eTaskType::TRAFFIC_SEPARATION,
                                               TrafficSeparationTask::eEvent::TS_CLEAR_WDS_IFACE,
                                               client.wds_iface_name.c_str());
            m_btl_ctx.task_pool_try_send_event(
                eTaskType::SERVICE_PRIORITIZATION,
                ServicePrioritizationTask::eEvent::QOS_CLEAR_WDS_IFACE,
                client.wds_iface_name.c_str());
            m_btl_ctx.task_pool_try_send_event(eTaskType::TRAFFIC_SEPARATION,
                                               TrafficSeparationTask::eEvent::TS_NEW_WDS_IFACE,
                                               client.wds_iface_name.c_str());
            m_btl_ctx.task_pool_try_send_event(eTaskType::SERVICE_PRIORITIZATION,
                                               ServicePrioritizationTask::eEvent::QOS_NEW_WDS_IFACE,
                                               client.wds_iface_name.c_str());
        }
    }

    if (backhaul_role_removed || disallow_changed) {
        m_btl_ctx.update_mlo_wds_ifaces(bssid->mac, "AP_ENABLED", disallow_changed);
    }

    if (vap_info.fronthaul_vap && !vap_info.backhaul_vap && vap_info.iface_name[0] != '\0') {
        LOG(DEBUG) << "Trigger traffic separation on AP_ENABLED for pure FH iface="
                   << vap_info.iface_name;
        m_btl_ctx.task_pool_try_send_event(eTaskType::TRAFFIC_SEPARATION,
                                           TrafficSeparationTask::eEvent::TS_NEW_FH_IFACE,
                                           vap_info.iface_name);
    }
}

void ApAutoConfigurationTask::handle_vs_vaps_list_update_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification_in =
        beerocks_header
            ->addClass<beerocks_message::cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION>();
    if (!notification_in) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION failed";
        return;
    }

    auto radio_iface = m_btl_ctx.m_radio_managers.get_radio_iface_from_fd(fd);
    auto db          = AgentDB::get();
    auto radio       = db->radio(radio_iface);
    if (!radio) {
        return;
    }

    const auto &fronthaul_iface = radio->front.iface_name;

    auto &radio_conf_params = m_radios_conf_params[radio_iface];
    LOG(INFO) << "received ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION "
              << fronthaul_iface << " waiting for it? " << radio_conf_params.sent_vaps_list_update;

    m_btl_ctx.update_vaps_info(fronthaul_iface, notification_in->params().vaps);
    m_btl_ctx.update_vaps_type(fronthaul_iface, notification_in->vap_type_list().vap_types);

    auto notification_out = message_com::create_vs_message<
        beerocks_message::cACTION_CONTROL_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION>(m_cmdu_tx);
    if (!notification_out) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    notification_out->params() = notification_in->params();
    LOG(TRACE) << "handle ACTION_CONTROL_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION " << fronthaul_iface;
    m_btl_ctx.send_cmdu_to_controller(fronthaul_iface, m_cmdu_tx);

    // This probably changed the "AP Operational BSS" list in topology, so send a notification
    auto bh_topo_notif_cmd = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_TOPOLOGY_NOTIFICATION_COMMAND>(m_cmdu_tx);
    if (!bh_topo_notif_cmd) {
        LOG(ERROR) << "Failed building message cACTION_BACKHAUL_TOPOLOGY_NOTIFICATION_COMMAND";
        return;
    }

    auto backhaul_manager_cmdu_client = m_btl_ctx.get_backhaul_manager_cmdu_client();
    if (!backhaul_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get backhaul manager cmdu client";
        return;
    }

    LOG(DEBUG) << "Sending ACTION_BACKHAUL_TOPOLOGY_NOTIFICATION_COMMAND to BH manager";
    backhaul_manager_cmdu_client->send_cmdu(m_cmdu_tx);

    radio_conf_params.received_vaps_list_update = true;

    radio_conf_params.num_of_bss_available =
        std::count_if(radio->front.bssids.begin(), radio->front.bssids.end(),
                      [](beerocks::AgentDB::sRadio::sFront::sBssid b) {
                          return b.mac != net::network_utils::ZERO_MAC;
                      });
}

bool ApAutoConfigurationTask::
    airties_vs_ap_autoconfiguration_wsc_parse_radio_operational_mode_config(
        const std::string &radio_iface, const WSC::m2 &m2)
{
    for (auto &vendor_ext_attr : m2.getAttrList<WSC::cWscAttrVendorExtension>()) {
        if ((WSC::eWscVendorId::WSC_VENDOR_ID_AIRTIES_1 != vendor_ext_attr->vendor_id_0()) ||
            (WSC::eWscVendorId::WSC_VENDOR_ID_AIRTIES_2 != vendor_ext_attr->vendor_id_1()) ||
            (WSC::eWscVendorId::WSC_VENDOR_ID_AIRTIES_3 != vendor_ext_attr->vendor_id_2())) {
            continue;
        }

        LOG(INFO) << "Vendor OUI: " << vendor_ext_attr->vendor_id_0()
                  << vendor_ext_attr->vendor_id_1() << vendor_ext_attr->vendor_id_2()
                  << "is received";
        auto vendor_data = vendor_ext_attr->vendor_data();

        if (vendor_data[0] == VENDOR_RADIO_CFG) {
            auto request = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_RADIO_MODE_CONFIG_REQUEST>(m_cmdu_tx);
            if (!request) {
                LOG(ERROR) << "Failed building message!";
                return false;
            }

            std::copy_n(&vendor_data[1], sizeof(uint8_t),
                        reinterpret_cast<uint8_t *>(&request->operating_standards()));

            if (!is_valid_op_std(radio_iface, request->operating_standards())) {
                return false;
            }

            auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
            m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
            return true;
        }
    }

    return false;
}

bool ApAutoConfigurationTask::ap_autoconfiguration_wsc_calculate_keys(
    const std::string &fronthaul_iface, const uint8_t *remote_pubkey, size_t remote_pubkey_length,
    const uint8_t *nonce, uint8_t authkey[32], uint8_t keywrapkey[16])
{
    const auto &radio_conf_params = m_radios_conf_params[fronthaul_iface];
    if (!radio_conf_params.dh) {
        LOG(ERROR) << "diffie hellman member not initialized";
        return false;
    }

    if (!remote_pubkey || remote_pubkey_length == 0 ||
        remote_pubkey_length > WSC::eWscLengths::WSC_PUBLIC_KEY_LENGTH) {
        LOG(ERROR) << "Invalid WSC public key length " << remote_pubkey_length;
        return false;
    }

    auto db = AgentDB::get();
    // WSC DH public keys are 1536-bit integers, so prplMesh emits them as a 192-byte,
    // left-padded value. Some controllers encode the same integer with leading zeroes
    // trimmed and set the Public Key attribute length accordingly (for example 191).
    // Use the exact encoded key length for DH conversion, but leave the parsed WSC
    // message unchanged: the global Authenticator is calculated over the original
    // wire-format M2/M8, where changing the attribute length or padding would break
    // authentication.
    mapf::encryption::wps_calculate_keys(*radio_conf_params.dh, remote_pubkey, remote_pubkey_length,
                                         radio_conf_params.dh->nonce(), db->bridge.mac.oct, nonce,
                                         authkey, keywrapkey);

    return true;
}

bool ApAutoConfigurationTask::ap_autoconfiguration_wsc_authenticate(
    const std::string &fronthaul_iface, WSC::WscAttrList &wsc, uint8_t authkey[32],
    uint8_t authenticator[WSC::WSC_AUTHENTICATOR_LENGTH])
{
    const auto &radio_conf_params = m_radios_conf_params[fronthaul_iface];
    if (!radio_conf_params.m1_auth_buf) {
        LOG(ERROR) << "Invalid M1";
        return false;
    }

    // This is the content of M1 and M2/M8, without the type and length.
    uint8_t buf[radio_conf_params.m1_auth_buf_len + wsc.getMessageLength() -
                WSC::cWscAttrAuthenticator::get_initial_size()];
    auto next = std::copy_n(radio_conf_params.m1_auth_buf, radio_conf_params.m1_auth_buf_len, buf);
    wsc.swap(); // swap to get network byte order
    std::copy_n(wsc.getMessageBuff(),
                wsc.getMessageLength() - WSC::cWscAttrAuthenticator::get_initial_size(), next);
    wsc.swap(); // swap back

    uint8_t kwa[WSC::WSC_AUTHENTICATOR_LENGTH];
    // Add KWA which is the 1st 64 bits of HMAC of config_data using AuthKey
    if (!mapf::encryption::kwa_compute(authkey, buf, sizeof(buf), kwa)) {
        LOG(ERROR) << "kwa_compute failure";
        return false;
    }

    if (!std::equal(kwa, kwa + sizeof(kwa), authenticator)) {
        LOG(ERROR) << "WSC Global authentication failed";
        LOG(DEBUG) << "authenticator: "
                   << utils::dump_buffer(authenticator, WSC::WSC_AUTHENTICATOR_LENGTH);
        LOG(DEBUG) << "calculated:    " << utils::dump_buffer(kwa, WSC::WSC_AUTHENTICATOR_LENGTH);
        LOG(DEBUG) << "authenticator key: " << utils::dump_buffer(authkey, 32);
        LOG(DEBUG) << "authenticator buf:" << std::endl << utils::dump_buffer(buf, sizeof(buf));
        return false;
    }

    LOG(DEBUG) << "WSC Global authentication success";
    return true;
}

bool ApAutoConfigurationTask::ap_autoconfiguration_wsc_parse_encrypted_settings(
    WSC::cWscAttrEncryptedSettings encrypted_settings, uint8_t authkey[32], uint8_t keywrapkey[16],
    WSC::EncryptedSettingsPayload::config &payload_config)
{
    uint8_t *iv     = reinterpret_cast<uint8_t *>(encrypted_settings.iv());
    auto ciphertext = reinterpret_cast<uint8_t *>(encrypted_settings.encrypted_settings());
    int cipherlen   = encrypted_settings.encrypted_settings_length();
    // leave room for up to 16 bytes internal padding length - see aes_decrypt()
    int datalen = cipherlen + 16;
    uint8_t decrypted[datalen];

    // LOG(DEBUG) << "WSC Message received encrypted settings with length " << cipherlen;

    LOG(DEBUG) << "WSC Message Parse: aes decrypt";
    if (!mapf::encryption::aes_decrypt(keywrapkey, iv, ciphertext, cipherlen, decrypted, datalen)) {
        LOG(ERROR) << "aes decrypt failure";
        return false;
    }

    LOG(DEBUG) << "WSC Message Parse: parse config_data, len = " << datalen;
    // LOG(DEBUG) << "decrypted config_data buffer: " << std::endl
    //            << utils::dump_buffer(decrypted, datalen);

    // Parsing failure means that the config data is invalid,
    // in which case it is unclear what we should do.
    // In practice, some controllers simply send an empty config data
    // when the radio should be tore down, so let the caller handle this
    // by returning true with a warning for now.
    auto config_data = WSC::EncryptedSettingsPayload::parse(decrypted, datalen);
    if (!config_data) {
        LOG(WARNING) << "Invalid config data, skip it";
        return true;
    }

    // get length of config_data for KWA authentication
    size_t len = config_data->getMessageLength();
    // Protect against M2|M8 buffer overflow attacks
    if (len > size_t(datalen)) {
        LOG(ERROR) << "invalid config data length";
        return false;
    }
    // Update VAP configuration
    payload_config.auth_type   = config_data->auth_type();
    payload_config.encr_type   = config_data->encr_type();
    payload_config.bssid       = config_data->bssid();
    payload_config.network_key = config_data->network_key();
    payload_config.ssid        = config_data->ssid();
    payload_config.bss_type    = config_data->bss_type();

    // Get the Key Wrap Authenticator data
    auto kwa_data = config_data->key_wrap_authenticator();
    if (!kwa_data) {
        LOG(ERROR) << "No KeyWrapAuthenticator in config_data";
        return false;
    }

    // The keywrap authenticator is part of the config_data (last member of the
    // config_data to be precise).
    // However, since we need to calculate it over the part of config_data without the keywrap
    // authenticator, substruct it's size from the computation length
    size_t config_data_len_for_kwa = len - config_data->key_wrap_authenticator_size();

    // Swap to network byte order for KWA HMAC calculation
    // from this point config data is not readable!
    config_data->swap();
    uint8_t kwa[WSC::WSC_AUTHENTICATOR_LENGTH];
    // Compute KWA based on decrypted settings
    if (!mapf::encryption::kwa_compute(authkey, decrypted, config_data_len_for_kwa, kwa)) {
        LOG(ERROR) << "kwa compute";
        return false;
    }

    if (!std::equal(kwa, kwa + sizeof(kwa), kwa_data)) {
        LOG(ERROR) << "WSC KWA (Key Wrap Auth) failure";
        return false;
    }
    LOG(DEBUG) << "KWA (Key Wrap Auth) success";

    return true;
}

bool ApAutoConfigurationTask::send_error_response_message(
    const std::vector<std::pair<wfa_map::tlvProfile2ErrorCode::eReasonCode, sMacAddr>> &bss_errors)
{
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::ERROR_RESPONSE_MESSAGE)) {
        LOG(ERROR) << "cmdu creation has failed";
        return false;
    }

    LOG(INFO) << "Sending ERROR_RESPONSE_MESSAGE to the controller on:";
    for (const auto &bss_error : bss_errors) {
        auto &reason = bss_error.first;
        auto &bssid  = bss_error.second;
        LOG(INFO) << "reason : " << reason << ", bssid: " << bssid;

        auto profile2_error_code_tlv = m_cmdu_tx.addClass<wfa_map::tlvProfile2ErrorCode>();
        if (!profile2_error_code_tlv) {
            LOG(ERROR) << "addClass has failed";
            return false;
        }

        profile2_error_code_tlv->reason_code() = reason;
        profile2_error_code_tlv->set_bssid(bssid);

        m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
    }
    return true;
}

bool ApAutoConfigurationTask::handle_bss_reconfiguration(
    const std::string &radio_iface, std::vector<sBssConfig> &requested_bss_list)
{
    auto radio = AgentDB::get()->radio(radio_iface);
    if (!radio) {
        LOG(ERROR) << "Radio not found " << radio_iface;
        return false;
    }
    using sBssid = beerocks::AgentDB::sRadio::sFront::sBssid;

    // Local device BSS configs list (only active)
    std::vector<sBssid> local_bss_list;
    std::copy_if(radio->front.bssids.begin(), radio->front.bssids.end(),
                 std::back_inserter(local_bss_list), [](const sBssid &b) { return b.active; });

    // Helper list to handle unmatched bss
    auto unmatched_requested_bss = requested_bss_list;

    // The array of BSS configs that will be used for local reconfiguration
    std::vector<sBssConfig> reconfig_bss_list;
    reconfig_bss_list.reserve(local_bss_list.size());

    // Matched BSS configs that do not need local reconfiguration
    std::vector<sBssConfig> unchanged_bss_list;

    // Track which locals were matched (by index).
    std::vector<bool> local_matched(local_bss_list.size(), false);

    // Consume first requested config that matches `pred(local, req)`.
    // If matched: pin bssid/vap_type, optionally push to reconfig list, erase from unmatched list.
    auto consume_first_match =
        [&](size_t local_idx, const char *phase_name,
            const std::function<bool(const sBssid &, const sBssConfig &)> &pred) {
            if (local_idx >= local_bss_list.size()) {
                return false;
            }

            const auto &local_bss = local_bss_list[local_idx];

            auto it = std::find_if(unmatched_requested_bss.begin(), unmatched_requested_bss.end(),
                                   [&](const sBssConfig &req) { return pred(local_bss, req); });

            if (it == unmatched_requested_bss.end()) {
                return false;
            }

            LOG(TRACE) << "Matched (" << phase_name << "): local=" << local_bss.mac
                       << " -> ssid=" << it->payload_config.ssid;

            local_matched[local_idx] = true;

            // Controller does not send BSSID -> pin to existing local BSSID.
            it->payload_config.bssid = local_bss.mac;

            // Controller can't reconfigure local VAP type/label -> keep local.
            it->m2_config.vap_type  = local_bss.vap_type;
            it->m2_config.vap_label = local_bss.vap_label;

            if (is_bss_reconfiguration_required(local_bss, *it)) {
                LOG(DEBUG) << "BSS " << local_bss.mac << " needs reconfiguration.";
                reconfig_bss_list.emplace_back(std::move(*it));
            } else {
                LOG(DEBUG) << "BSS " << local_bss.mac << " does not need reconfiguration.";
                unchanged_bss_list.emplace_back(std::move(*it));
            }

            unmatched_requested_bss.erase(it);
            return true;
        };

    // -------------------------------------------
    // Pass 1: STRICT matching only
    // -------------------------------------------
    for (size_t i = 0; i < local_bss_list.size(); ++i) {
        consume_first_match(i, "STRICT",
                            std::function<bool(const sBssid &, const sBssConfig &)>(
                                [&](const sBssid &l, const sBssConfig &r) {
                                    return is_bss_config_matching(l, r);
                                }));
    }

    // -------------------------------------------
    // Pass 2: SIMILARITY fallback only
    // -------------------------------------------
    for (size_t i = 0; i < local_bss_list.size(); ++i) {
        if (local_matched[i]) {
            continue;
        }

        consume_first_match(
            i, "SIMILAR",
            std::function<bool(const sBssid &, const sBssConfig &)>(
                [&](const sBssid &l, const sBssConfig &r) { return is_bss_config_similar(l, r); }));
    }

    // ------------------------------------------------------
    // Teardown for locals not mentioned in M2 (still unmatched)
    // ------------------------------------------------------
    for (size_t i = 0; i < local_bss_list.size(); ++i) {
        const auto &local_bss = local_bss_list[i];
        if (!local_bss.active || local_matched[i]) {
            continue;
        }
        sBssConfig teardown_bss;
        teardown_bss.payload_config.bssid    = local_bss.mac;
        teardown_bss.m2_config.vap_type      = local_bss.vap_type;
        teardown_bss.m2_config.vap_label     = local_bss.vap_label;
        teardown_bss.payload_config.bss_type = WSC::eWscVendorExtSubelementBssType::TEARDOWN;

        reconfig_bss_list.emplace_back(std::move(teardown_bss));
    }

    // ----------------------------------------------------------
    // Reuse teardowned / Create new VAPs for remaining unmatched requested BSSs
    // ----------------------------------------------------------
    for (auto &remaining_bss : unmatched_requested_bss) {

        // Reuse an existing TEARDOWN slot ONLY when requested vap_type is OTHER.
        if (remaining_bss.m2_config.vap_type == eVapType::OTHER) {

            // Find if there are any BSSs that are pending for teardown
            auto iter = std::find_if(
                reconfig_bss_list.begin(), reconfig_bss_list.end(), [](const sBssConfig &info) {
                    return (info.payload_config.bss_type &
                            WSC::eWscVendorExtSubelementBssType::TEARDOWN) != 0;
                });

            if (iter != reconfig_bss_list.end()) {
                // Override BSS parameters (reuse existing BSSID, keep existing vap_type from teardown)
                LOG(DEBUG) << "BSS " << iter->payload_config.bssid
                           << " will be reconfigured instead of being torn down (vap_type OTHER).";

                iter->payload_config.ssid        = remaining_bss.payload_config.ssid;
                iter->payload_config.auth_type   = remaining_bss.payload_config.auth_type;
                iter->payload_config.encr_type   = remaining_bss.payload_config.encr_type;
                iter->payload_config.network_key = remaining_bss.payload_config.network_key;
                iter->payload_config.bss_type    = remaining_bss.payload_config.bss_type;
                iter->m2_config.hidden_ssid      = remaining_bss.m2_config.hidden_ssid;
                iter->m2_config.bss_index        = remaining_bss.m2_config.bss_index;
                iter->additional_auth            = remaining_bss.additional_auth;
                iter->mld_id                     = remaining_bss.mld_id;

                continue;
            }
        }

        // Create new VAP (existing behavior)
        if (reconfig_bss_list.size() <= radio->front.radio_max_bss) {

            // mark wild bssid
            tlvf::mac_from_string(remaining_bss.payload_config.bssid.oct,
                                  network_utils::WILD_MAC_STRING);

            reconfig_bss_list.emplace_back(std::move(remaining_bss));

            LOG(DEBUG) << "SSID " << reconfig_bss_list.back().payload_config.ssid
                       << " will be used to create new VAP";
        } else {
            LOG(ERROR) << "Maximum number of VAPs reached. Can't create new VAP for SSID="
                       << remaining_bss.payload_config.ssid;
        }
    }

    // ------------------ DUMP BSS CONFIGS ------------------
    LOG(DEBUG) << "bss_reconf{"
               << "radio=" << radio_iface << " local_active=" << local_bss_list.size()
               << " requested=" << requested_bss_list.size() << " new=" << reconfig_bss_list.size()
               << "}";

    for (const auto &bss : local_bss_list) {
        LOG(DEBUG) << "local " << dump_bssid_compact(bss);
    }

    for (const auto &cfg : requested_bss_list) {
        LOG(DEBUG) << "req   " << dump_bssconfig_compact(cfg);
    }

    for (const auto &cfg : reconfig_bss_list) {
        LOG(DEBUG) << "new   " << dump_bssconfig_compact(cfg);
    }
    // ------------------ END LOGGING ------------------

    // Record the configuration the radio is set up with, torn down BSSs excluded.
    auto &applied_bss_list = m_applied_bss_configs[radio_iface];
    applied_bss_list       = std::move(unchanged_bss_list);
    std::copy_if(reconfig_bss_list.begin(), reconfig_bss_list.end(),
                 std::back_inserter(applied_bss_list), [](const sBssConfig &cfg) {
                     return (cfg.payload_config.bss_type &
                             WSC::eWscVendorExtSubelementBssType::TEARDOWN) == 0;
                 });

    requested_bss_list = std::move(reconfig_bss_list);

    return true;
}

bool ApAutoConfigurationTask::send_ap_bss_configuration_message(
    const std::string &radio_iface, const std::vector<sBssConfig> &infos)
{
    auto request = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST>(m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    auto db = AgentDB::get();
    request->set_bridge_ifname(db->bridge.iface_name);

    std::stringstream ss;
    for (const auto &info : infos) {
        auto c = request->create_wifi_credentials();
        if (!c) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        ss << "VAP: " << info.payload_config.bssid << std::endl
           << "- BSS type: " << std::hex << int(info.payload_config.bss_type) << std::endl;

        c->bssid_attr().data = info.payload_config.bssid;
        c->bss_type()        = info.payload_config.bss_type;

        if ((info.payload_config.bss_type & WSC::eWscVendorExtSubelementBssType::TEARDOWN) != 0) {
            ss << "- - BSS flagged for teardown." << std::endl;
            // BSS needs teardown, can skip setting the rest of the values.
            c->set_ssid("");
            c->set_network_key("");
            c->authentication_type_attr().data = WSC::eWscAuth::WSC_AUTH_INVALID;
            c->encryption_type_attr().data     = WSC::eWscEncr::WSC_ENCR_INVALID;
            request->add_wifi_credentials(c);
            continue;
        }

        ss << "- SSID: " << info.payload_config.ssid << std::endl
           << "- Key: " << info.payload_config.network_key << std::endl
           << "- Auth: " << std::hex << int(info.payload_config.auth_type) << std::endl
           << "- Encr: " << std::hex << int(info.payload_config.encr_type) << std::endl
           << "- Hidden_SSID: " << info.m2_config.hidden_ssid << std::endl;

        c->set_ssid(info.payload_config.ssid);
        c->set_network_key(info.payload_config.network_key);
        c->authentication_type_attr().data = info.payload_config.auth_type;
        c->encryption_type_attr().data     = info.payload_config.encr_type;
        c->mld_id()                        = info.mld_id;
        c->hidden_ssid()                   = info.m2_config.hidden_ssid;
        c->bss_index()                     = info.m2_config.bss_index;
        c->additional_auth() =
            static_cast<son::wireless_utils::eAdditionalAuth>(info.additional_auth);
        c->vap_type() = info.m2_config.vap_type;
        c->set_vap_label(info.m2_config.vap_label);
        request->add_wifi_credentials(c);
    }
    LOG(INFO) << "Sending reconfiguration: " << std::endl << ss.str();

    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
    return true;
}

bool ApAutoConfigurationTask::send_ap_bss_info_update_request(const std::string &radio_iface)
{
    // request the current vap list from ap_manager
    auto request = message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST>(m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed building cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST message!";
        return false;
    }
    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
    return true;
}

bool ApAutoConfigurationTask::send_ap_connected_sta_notifications_request(
    const std::string &radio_iface)
{
    // request the current vap list from ap_manager
    auto client_notifications_request = message_com::create_vs_message<
        beerocks_message::
            cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST>(m_cmdu_tx);
    if (!client_notifications_request) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }
    auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
    m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
    return true;
}

bool ApAutoConfigurationTask::airties_vs_ap_autoconfiguration_wsc_parse_service_status(
    ieee1905_1::CmduMessageRx &cmdu_rx, const std::string &radio_iface)
{
    if (!cmdu_rx.getMessageLength()) {
        LOG(ERROR) << "cmdu is not initialized";
        return false;
    }

    auto tlv = cmdu_rx.getClass<ieee1905_1::tlvVendorSpecific>();
    if (!tlv) {
        LOG(ERROR) << "Error creating tlvVendorSpecific";
        return false;
    }

    if (tlv->vendor_oui() != airties::tlvAirtiesMsgType::airtiesVendorOUI::OUI_AIRTIES) {
        LOG(ERROR) << "Mismatch OUI!";
        return false;
    }

    auto vendor_tlv =
        std::make_shared<airties::tlvAirtiesServiceStatus>(tlv->payload(), tlv->payload_length());
    if (!vendor_tlv) {
        LOG(ERROR) << "Error creating tlvAirtiesServiceStatus";
        return false;
    }

    vendor_tlv->class_swap(); // swap to get network byte order
    if (vendor_tlv->tlv_id() != static_cast<int>(airties::eAirtiesTlVId::AIRTIES_SERVICE_STATUS)) {
        LOG(ERROR) << "Mismatch tlv_id!";
        return false;
    }

    auto radio_state = (static_cast<int>(vendor_tlv->payload().reason) == 1 ? false : true);
    vendor_tlv->class_swap(); // swap back

    auto change_radio_state = [this](bool enable, const std::string &radio_iface) -> bool {
        if (enable) {
            auto request = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_RADIO_ENABLE_REQUEST>(m_cmdu_tx);
            if (!request) {
                LOG(ERROR) << "Failed building cACTION_APMANAGER_RADIO_ENABLE_REQUEST message!";
                return false;
            }
        } else {
            auto request = message_com::create_vs_message<
                beerocks_message::cACTION_APMANAGER_RADIO_DISABLE_REQUEST>(m_cmdu_tx);
            if (!request) {
                LOG(ERROR) << "Failed building cACTION_APMANAGER_RADIO_DISABLE_REQUEST message!";
                return false;
            }
        }
        auto ap_manager_fd = m_btl_ctx.get_ap_manager_fd(radio_iface);
        m_btl_ctx.send_cmdu(ap_manager_fd, m_cmdu_tx);
        return true;
    };

    if (!change_radio_state(radio_state, radio_iface)) {
        LOG(ERROR) << "Error changing radio state!";
        return false;
    }

    return true;
}

bool ApAutoConfigurationTask::handle_ap_autoconfiguration_wsc_vs_extension_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx, const std::string &radio_iface)
{
    auto beerocks_header = message_com::parse_intel_vs_message(cmdu_rx);
    if (!beerocks_header) {
        LOG(INFO) << "No MaxLinear Controller join response";
        return true;
    }

    LOG(INFO) << "MaxLinear Controller join response";
    LOG(DEBUG) << "ACTION_CONTROL_SLAVE_JOINED_RESPONSE " << radio_iface;

    if (beerocks_header->action_op() != beerocks_message::ACTION_CONTROL_SLAVE_JOINED_RESPONSE) {
        LOG(ERROR) << "Unexpected Intel action op " << beerocks_header->action_op();
        return false;
    }

    auto joined_response =
        beerocks_header->addClass<beerocks_message::cACTION_CONTROL_SLAVE_JOINED_RESPONSE>();
    if (joined_response == nullptr) {
        LOG(ERROR) << "addClass cACTION_CONTROL_SLAVE_JOINED_RESPONSE failed";
        return false;
    }

    // Check for rejection
    // The controller may temporarily reject the vendor-specific slave join.
    // Although the WSC/M2 exchange has completed, this must not be treated
    // as a successful join. Let the M1 retry mechanism trigger the next M1 attempt.
    if (joined_response->err_code() == beerocks::JOIN_RESP_REJECT) {
        LOG(WARNING) << "Slave join rejected by controller for radio " << radio_iface;
        return false;
    }

    std::string controller_version(joined_response->master_version(message::VERSION_LENGTH));

    LOG(DEBUG) << "Version (Controller/Agent): " << controller_version << "/"
               << beerocks::version::get_module_version();
    auto agent_version_s = version::version_from_string(beerocks::version::get_module_version());
    auto controller_version_s = version::version_from_string(controller_version);

    // check for mismatch
    if (controller_version_s.major != agent_version_s.major ||
        controller_version_s.minor != agent_version_s.minor ||
        controller_version_s.build_number != agent_version_s.build_number) {
        LOG(WARNING) << "controller_version != agent_version";
        LOG(WARNING) << "Version (Controller/Agent): " << controller_version << "/"
                     << beerocks::version::get_module_version();
    }

    // check if fatal mismatch
    if (joined_response->err_code() == beerocks::JOIN_RESP_VERSION_MISMATCH) {
        LOG(ERROR) << "Mismatch version! slave_version=" << beerocks::version::get_module_version()
                   << " controller_version=" << controller_version;
        LOG(DEBUG) << "goto STATE_STOPPED";
        m_btl_ctx.fsm_stop();
        return false;
    }
    if (joined_response->err_code() == beerocks::JOIN_RESP_SSID_MISMATCH) {
        LOG(ERROR) << "Mismatch SSID!";
        LOG(DEBUG) << "goto STATE_STOPPED";
        m_btl_ctx.fsm_stop();
        return false;
    }

    if (!send_platform_version_notification(radio_iface, controller_version)) {
        LOG(ERROR) << "send_platform_version_notification failed";
        return false;
    }

    if (!send_monitor_son_config(radio_iface, joined_response->config())) {
        LOG(ERROR) << "send_monitor_son_config failed";
        return false;
    }

    return true;
}

bool ApAutoConfigurationTask::send_platform_version_notification(
    const std::string &radio_iface, const std::string &controller_version)
{
    // Send Controller version + Agent version to platform manager
    auto notification = message_com::create_vs_message<
        beerocks_message::cACTION_PLATFORM_MASTER_SLAVE_VERSIONS_NOTIFICATION>(m_cmdu_tx);
    if (!notification) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }
    string_utils::copy_string(notification->versions().master_version, controller_version.c_str(),
                              sizeof(beerocks_message::sVersions::master_version));
    string_utils::copy_string(notification->versions().slave_version,
                              beerocks::version::get_module_version(),
                              sizeof(beerocks_message::sVersions::slave_version));

    auto platform_manager_cmdu_client = m_btl_ctx.get_platform_manager_cmdu_client();
    if (!platform_manager_cmdu_client) {
        LOG(ERROR) << "Failed to get platform manager cmdu client";
        return false;
    }
    platform_manager_cmdu_client->send_cmdu(m_cmdu_tx);

    LOG(DEBUG) << "send ACTION_PLATFORM_MASTER_SLAVE_VERSIONS_NOTIFICATION " << radio_iface;
    return true;
}

bool ApAutoConfigurationTask::send_monitor_son_config(
    const std::string &radio_iface, const beerocks_message::sSonConfig &son_config)
{
    LOG(INFO) << "sending ACTION_MONITOR_SON_CONFIG_UPDATE " << radio_iface;

    auto update =
        message_com::create_vs_message<beerocks_message::cACTION_MONITOR_SON_CONFIG_UPDATE>(
            m_cmdu_tx);
    if (!update) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    update->config() = son_config;

    auto monitor_fd = m_btl_ctx.get_monitor_fd(radio_iface);
    m_btl_ctx.send_cmdu(monitor_fd, m_cmdu_tx);

    LOG(DEBUG) << "SON_CONFIG_UPDATE " << radio_iface << ":" << std::endl
               << "monitor_total_ch_load_notification_th_hi_percent="
               << son_config.monitor_total_ch_load_notification_lo_th_percent << std::endl
               << "monitor_total_ch_load_notification_th_lo_percent="
               << son_config.monitor_total_ch_load_notification_hi_th_percent << std::endl
               << "monitor_total_ch_load_notification_delta_th_percent="
               << son_config.monitor_total_ch_load_notification_delta_th_percent << std::endl
               << "monitor_min_active_clients=" << son_config.monitor_min_active_clients
               << std::endl
               << "monitor_active_client_th=" << son_config.monitor_active_client_th << std::endl
               << "monitor_client_load_notification_delta_th_percent="
               << son_config.monitor_client_load_notification_delta_th_percent << std::endl
               << "monitor_rx_rssi_notification_threshold_dbm="
               << son_config.monitor_rx_rssi_notification_threshold_dbm << std::endl
               << "monitor_rx_rssi_notification_delta_db="
               << son_config.monitor_rx_rssi_notification_delta_db << std::endl
               << "monitor_ap_idle_threshold_B=" << son_config.monitor_ap_idle_threshold_B
               << std::endl
               << "monitor_ap_active_threshold_B=" << son_config.monitor_ap_active_threshold_B
               << std::endl
               << "monitor_ap_idle_stable_time_sec=" << son_config.monitor_ap_idle_stable_time_sec
               << std::endl
               << "monitor_disable_initiative_arp=" << son_config.monitor_disable_initiative_arp
               << std::endl;

    return true;
}

int8_t ApAutoConfigurationTask::find_available_ap_mld_unit()
{
    auto db = AgentDB::get();

    std::unordered_set<int8_t> used_mld_units;
    for (const auto &ap_mld_conf : db->ap_mld_configurations) {
        used_mld_units.insert(ap_mld_conf.mld_config.mld_unit);
    }

    for (int8_t mld_unit = 0; mld_unit < db->max_mlds; ++mld_unit) {
        if (used_mld_units.find(mld_unit) == used_mld_units.end()) {
            LOG(DEBUG) << "Available MLD unit: " << mld_unit;
            return mld_unit;
        }
    }

    LOG(DEBUG) << "No available MLD unit found, returning DISABLED_MLDUNIT";
    return DISABLED_MLDUNIT;
}

bool ApAutoConfigurationTask::populate_mld_id_in_bss_infos(const std::string &radio_iface,
                                                           std::vector<sBssConfig> &bss_infos)
{
    auto radio_it = m_ap_mld_requests_infos.find(radio_iface);
    if (radio_it == m_ap_mld_requests_infos.end()) {
        LOG(DEBUG) << "No MLD configuration found for radio interface: " << radio_iface;
        return true;
    }

    const auto &ssid_mld_map = radio_it->second;
    for (auto &bss_info : bss_infos) {
        const std::string &ssid = bss_info.payload_config.ssid;
        auto ssid_it            = ssid_mld_map.find(ssid);
        if (ssid_it != ssid_mld_map.end()) {
            int8_t mld_unit = std::get<0>(ssid_it->second);
            bss_info.mld_id = mld_unit;
        } else {
            bss_info.mld_id = DISABLED_MLDUNIT;
        }
    }

    return true;
}
