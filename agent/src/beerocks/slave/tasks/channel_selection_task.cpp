/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "channel_selection_task.h"
#include "../afc_channel_preference.h"
#include "../agent_db.h"
#include "../backhaul_manager/backhaul_manager.h"
#include "../cac_status_database.h"
#include "../tlvf_utils.h"

#include <beerocks/tlvf/beerocks_message_1905_vs.h>
#include <beerocks/tlvf/beerocks_message_backhaul.h>
#include <tlvf/wfa_map/tlvChannelPreference.h>
#include <tlvf/wfa_map/tlvOperatingChannelReport.h>
#include <tlvf/wfa_map/tlvProfile2CacCompletionReport.h>
#include <tlvf/wfa_map/tlvProfile2CacStatusReport.h>
#include <tlvf/wfa_map/tlvRadioOperationRestriction.h>
#include <tlvf/wfa_map/tlvTransmitPowerLimit.h>

#include "task_messages.h"
#include <bcl/beerocks_utils.h>
#include <bcl/beerocks_wifi_channel.h>
#include <bcl/son/son_wireless_utils.h>

#define ZWDFS_FSM_MOVE_STATE(new_state)                                                            \
    ({                                                                                             \
        LOG(TRACE) << "CHANNEL_SELECTION ZWDFS FSM: " << m_zwdfs_states_string.at(m_zwdfs_state)   \
                   << " --> " << m_zwdfs_states_string.at(new_state);                              \
        m_zwdfs_state = new_state;                                                                 \
        zwdfs_fsm();                                                                               \
    })

namespace beerocks {

// Declaration for static class constants
constexpr int8_t ChannelSelectionTask::ZWDFS_FLOW_MAX_RETRIES;
constexpr int16_t ChannelSelectionTask::ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC;

constexpr std::chrono::milliseconds timeout_op_chan_rep_on_chan_sel(5500);
// see /documentation/images/plantuml/agent/channel_selection_request/channel_selection_request.svg
// for value justification (need to cover spatial reuse config procedure)

/**
 * @brief Returns the preference score of a given channel.
 * 
 * @param[in] channel_preferences Reference to the preference map.
 * @param[in] operating_class Channel's operating class.
 * @param[in] channel_number Channel's number.
 * 
 * @return Preference score of the given channel using the given preference map.
 */
uint8_t
get_preference_for_channel(const AgentDB::sRadio::channel_preferences_map &channel_preferences,
                           uint8_t operating_class, uint8_t channel_number)
{
    auto db = AgentDB::get();
    if (db->device_conf.certification_mode &&
        db->device_conf.certification_program != std::string("mapr6")) {
        /*
            If certification mode is enabled, then the channels falling under
            the operating classes range 125 to 130 needs to be given low priority
            since the controller may not block these in it's channel selection
            request, which can lead to the agent switching unintentionally to 
            one of these channels.

            Not for R6: this range includes operating classes 128 and 129, the
            only 5GHz 80MHz and 160MHz classes, so the agent would never select
            80MHz or 160MHz on 5GHz even when the controller requests it.
        */
        if (operating_class >= 125 && operating_class <= 130)
            return (uint8_t)beerocks::eChannelPreferenceRankingConsts::LOWEST;
    }
    // Check if channel present in operating class
    if (!son::wireless_utils::is_channel_in_operating_class(operating_class, channel_number)) {
        // Channel is not present in Operating Class, returning Non-Operable
        return (uint8_t)beerocks::eChannelPreferenceRankingConsts::NON_OPERABLE;
    }

    // Check if Operating Class is present in the preference map.
    if (std::find_if(channel_preferences.begin(), channel_preferences.end(),
                     [operating_class](
                         const AgentDB::sRadio::channel_preferences_map::const_reference &iter) {
                         return (iter.first.operating_class == operating_class);
                     }) == channel_preferences.end()) {
        // Preference is not present in the preference map, returning BEST.
        return (uint8_t)beerocks::eChannelPreferenceRankingConsts::BEST;
    }

    for (const auto &preference_iter : channel_preferences) {
        // Check if correct operating class
        if (preference_iter.first.operating_class != operating_class) {
            continue;
        }
        // Check if the preference's channel-list is empty.
        if (preference_iter.second.empty()) {
            // All channels in the operating class have the same preference.
            return preference_iter.first.flags.preference;
        }
        // Check if channel present in radio preference's channel-list.
        const auto channel_iter = preference_iter.second.find(channel_number);
        if (channel_iter == preference_iter.second.end()) {
            continue;
        }
        // Found the preference for the given channel.
        return preference_iter.first.flags.preference;
    }

    /**
     * If this is reached it means that even though the preference
     * contains the operating class, it does not contain the specific
     * channel in it's channel list.
     * This means that we need to assume that the channel has the
     * highest preference.
     */
    return (uint8_t)beerocks::eChannelPreferenceRankingConsts::BEST;
}

/**
 * @brief Returns the cumulative preference of a given channel.
 * A cumulative preference is calculated by adding the controller's preference and the radio's preference.
 * If either preference is Non-Operable, return Non-Operable.
 * 
 * @param[in] radio Pointer to the AgentDB's radio element.
 * @param[in] controller_preferences Reference to the controller's preference map.
 * @param[in] operating_class Channel's operating class.
 * @param[in] channel_number Channel's number.
 * 
 * @return Cumulative preference score of the given channel.
 */
uint8_t
get_cumulative_preference(const AgentDB::sRadio *radio,
                          const AgentDB::sRadio::channel_preferences_map &controller_preferences,
                          uint8_t operating_class, uint8_t channel_number)
{
    constexpr uint8_t NON_OPERABLE =
        (uint8_t)beerocks::eChannelPreferenceRankingConsts::NON_OPERABLE;
    if (operating_class == NON_OPERABLE) {
        // Skip invalid operating class
        return NON_OPERABLE;
    }

    // Get Controller's reported preference
    const auto controller_preference =
        get_preference_for_channel(controller_preferences, operating_class, channel_number);

    // Get Radio's reported preference
    const auto radio_preference =
        get_preference_for_channel(radio->channel_preferences, operating_class, channel_number);

    if (radio_preference == NON_OPERABLE || controller_preference == NON_OPERABLE) {
        return NON_OPERABLE;
    }
    return (radio_preference + controller_preference);
}

ChannelSelectionTask::ChannelSelectionTask(BackhaulManager &btl_ctx,
                                           ieee1905_1::CmduMessageTx &cmdu_tx)
    : Task(eTaskType::CHANNEL_SELECTION), m_btl_ctx(btl_ctx), m_cmdu_tx(cmdu_tx)
{
    // Initialize database members
    auto db                                   = AgentDB::get();
    db->statuses.zwdfs_cac_remaining_time_sec = 0;
}

void ChannelSelectionTask::work()
{
    if (zwdfs_in_process()) {
        zwdfs_fsm();
    }

    if (pending_operating_channel_report()) {
        send_operating_channel_report_if_ready();
    }
}

void ChannelSelectionTask::handle_event(uint8_t event_enum_value, const void *event_obj)
{
    switch (eEvent(event_enum_value)) {
    case AP_DISABLED: {
        if (!event_obj) {
            LOG(ERROR) << "Received AP_DISABLED event without interface";
            break;
        }

        auto specific_iface_ptr = reinterpret_cast<const std::string *>(event_obj);

        handle_ap_disabled_event(*specific_iface_ptr);

        break;
    }
    case AP_ENABLED: {
        if (!event_obj) {
            LOG(ERROR) << "Received AP_ENABLED event without interface";
            break;
        }

        auto specific_iface_ptr = reinterpret_cast<const std::string *>(event_obj);

        handle_ap_enable_event(*specific_iface_ptr);

        break;
    }

    default: {
        LOG(DEBUG) << "Message handler doesn't exists for event type " << event_enum_value;
        break;
    }
    }
}

void ChannelSelectionTask::handle_event(eTaskEvent event, std::shared_ptr<void> event_obj)
{
    if (!event_obj) {
        return;
    }
    if (event == eTaskEvent::SWITCH_CHANNEL_REQUEST_CANCELLED) {
        auto request = std::static_pointer_cast<const sSwitchChannelRequest>(event_obj);
        auto db      = AgentDB::get();
        auto radio   = db->radio(request->ifname);
        if (radio && radio->cac_termination.is_active() &&
            radio->cac_termination.request == request && !m_pending_preference.query_pending &&
            m_pending_preference.preference_ready.empty()) {
            // No refresh is in flight to consume the old CAC reporting flags.
            m_send_preference_report_after_cac_started_event    = false;
            m_send_preference_report_after_cac_completion_event = false;
        }
        return;
    }
    if (event != eTaskEvent::CHANNEL_PREFERENCE_REPORT_REQUEST) {
        return;
    }
    const auto &radio_mac = *std::static_pointer_cast<sMacAddr>(event_obj);
    auto db               = AgentDB::get();
    if (!db->get_radio_by_mac(radio_mac, AgentDB::eMacType::RADIO)) {
        LOG(ERROR) << "Cannot request channel preference report for unknown radio " << radio_mac;
        return;
    }
    request_channel_preference_refresh(radio_mac);
}

bool ChannelSelectionTask::handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                                       const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                                       std::shared_ptr<beerocks_header> beerocks_header)
{
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::CHANNEL_PREFERENCE_QUERY_MESSAGE: {
        handle_channel_preference_query(cmdu_rx, src_mac);
        break;
    }
    case ieee1905_1::eMessageType::CHANNEL_SELECTION_REQUEST_MESSAGE: {
        handle_channel_selection_request(cmdu_rx, src_mac);
        break;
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
    return true;
}

void ChannelSelectionTask::handle_channel_preference_query(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                           const sMacAddr &src_mac)
{
    const auto mid = cmdu_rx.getMessageId();

    LOG(DEBUG) << "Received CHANNEL_PREFERENCE_QUERY_MESSAGE from " << src_mac << " mid["
               << std::hex << mid << "]";

    // Clear previous request, if any
    m_pending_preference.preference_ready.clear();
    m_pending_preference.refresh_again.clear();
    m_pending_preference.mid           = mid;
    m_pending_preference.query_pending = true;

    auto db = AgentDB::get();

    for (const auto radio : db->get_radios_list()) {
        LOG(DEBUG) << "Sending ACTION_BACKHAUL_CHANNELS_LIST_REQUEST to radio "
                   << radio->front.iface_mac;

        m_pending_preference.preference_ready[radio->front.iface_mac] = false;

        if (!send_channels_list_request(radio->front.iface_mac)) {
            break;
        }
    }
}

bool ChannelSelectionTask::send_channels_list_request(const sMacAddr &radio_mac)
{
    auto request =
        message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_CHANNELS_LIST_REQUEST>(
            m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed to build CHANNELS_LIST_REQUEST message";
        return false;
    }

    auto agent_fd = m_btl_ctx.get_agent_fd();
    if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "socket to Agent not found";
        return false;
    }

    auto action_header         = message_com::get_beerocks_header(m_cmdu_tx)->actionhdr();
    action_header->radio_mac() = radio_mac;

    return m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);
}

bool ChannelSelectionTask::request_channel_preference_refresh(const sMacAddr &radio_mac)
{
    auto &preference_ready = m_pending_preference.preference_ready;

    auto it = preference_ready.find(radio_mac);
    if (it != preference_ready.end() && !it->second) {
        // The response in flight may predate this event, request again once it arrives.
        m_pending_preference.refresh_again.insert(radio_mac);
        return true;
    }
    const bool was_ready = (it != preference_ready.end());

    preference_ready[radio_mac] = false;

    if (send_channels_list_request(radio_mac)) {
        return true;
    }

    LOG(ERROR) << "Failed to request channels list for radio " << radio_mac;
    if (was_ready) {
        preference_ready[radio_mac] = true;
    } else {
        preference_ready.erase(radio_mac);
    }
    return false;
}

bool ChannelSelectionTask::handle_eht_operation_tlv(wfa_map::tlvEHTOperations &eht_ops_tlv)
{
    auto db     = AgentDB::get();
    bool status = false;

    for (auto radio_idx = 0; radio_idx < eht_ops_tlv.num_radio(); ++radio_idx) {
        auto eht_operations_radio = std::get<1>(eht_ops_tlv.radio_entries(radio_idx));

        auto radio = db->get_radio_by_mac(eht_operations_radio.ruid(), AgentDB::eMacType::RADIO);
        if (!radio) {
            LOG(ERROR) << "Radio not found: " << eht_operations_radio.ruid();
            continue;
        }

        const auto &radio_mac = eht_operations_radio.ruid();
        auto &radio_request   = m_pending_selection.requests[radio_mac];

        auto eht_operations_bss = std::get<1>(eht_operations_radio.bss_entries(0));

        radio_request.eht_operations_received =
            eht_operations_bss.flags().eht_operation_information_valid ||
            eht_operations_bss.flags().disabled_subchannel_valid;

        if (!radio_request.eht_operations_received) {
            continue;
        }

        LOG(DEBUG) << "EHT Operation params are received for radio : " << radio_mac;
        status = true;

        radio_request.eht_operation.bssid = eht_operations_bss.bssid();

        radio_request.eht_operation.eht_params.eht_operation_information_valid =
            eht_operations_bss.flags().eht_operation_information_valid;
        radio_request.eht_operation.eht_params.disabled_subchannel_valid =
            eht_operations_bss.flags().disabled_subchannel_valid;
        radio_request.eht_operation.eht_params.eht_default_pe_duration =
            eht_operations_bss.flags().eht_default_pe_duration;
        radio_request.eht_operation.eht_params.group_addressed_bu_indication_limit =
            eht_operations_bss.flags().group_addressed_bu_indication_limit;
        radio_request.eht_operation.eht_params.group_addressed_bu_indication_exponent =
            eht_operations_bss.flags().group_addressed_bu_indication_exponent;
        radio_request.eht_operation.eht_params.basic_eht_mcs_and_nss_set =
            eht_operations_bss.basic_eht_mcs_and_nss_set();
        radio_request.eht_operation.eht_params.control = eht_operations_bss.control();
        radio_request.eht_operation.eht_params.ccfs0   = eht_operations_bss.ccfs0();
        radio_request.eht_operation.eht_params.ccfs1   = eht_operations_bss.ccfs1();
        radio_request.eht_operation.eht_params.disabled_subchannel_bitmap =
            eht_operations_bss.disabled_subchannel_bitmap();
    }
    return status;
}

void ChannelSelectionTask::handle_channel_selection_request(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                            const sMacAddr &src_mac)
{
    const auto mid = cmdu_rx.getMessageId();

    LOG(DEBUG) << "Received CHANNEL_SELECTION_REQUEST for src_mac " << src_mac << " mid["
               << std::hex << mid << "]";
    if (m_pending_selection.mid) {
        LOG(ERROR) << "still handling previous CHANNEL_SELECTION_REQUEST from << " << src_mac
                   << " mid[" << std::hex << m_pending_selection.mid << "]";
        return;
    }
    // Clear previous request, if any.
    m_pending_selection.mid = mid;
    m_pending_selection.requests.clear();
    m_acs_list.clear();

    // Handle TX Power Limit TLV
    for (const auto &tx_power_limit_tlv : cmdu_rx.getClassList<wfa_map::tlvTransmitPowerLimit>()) {
        if (!handle_transmit_power_limit(tx_power_limit_tlv)) {
            LOG(ERROR) << "Failed to handle transmit power limit";
        }
    }

    auto db = AgentDB::get();

    // Handle EHT Operations TLV
    auto eht_ops_tlv = cmdu_rx.getClass<wfa_map::tlvEHTOperations>();
    if (!eht_ops_tlv) {
        LOG(DEBUG) << "Channel selection request message cmdu mid="
                   << " mid[" << std::hex << m_pending_selection.mid << "]"
                   << " does not contain EHT Operation TLV";
    } else {
        if (!handle_eht_operation_tlv(*eht_ops_tlv)) {
            LOG(ERROR) << "Failed to handle eht operations params";
        } else {
            LOG(DEBUG) << "Handled eht operation params";
        }
    }

    // Handle Controller's Channel Preference TLV
    for (const auto &channel_preference_tlv :
         cmdu_rx.getClassList<wfa_map::tlvChannelPreference>()) {

        const auto &radio_mac = channel_preference_tlv->radio_uid();
        auto &radio_request   = m_pending_selection.requests[radio_mac];

        if (!store_controller_preference(channel_preference_tlv)) {
            LOG(ERROR) << "Failed to store controller preference!";
            radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
                DECLINE_VIOLATES_MOST_RECENTLY_REPORTED_PREFERENCES;
            continue;
        }

        if (check_if_radio_used_by_backhaul(radio_mac)) {
            radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
                DECLINE_PREVENT_OPERATION_OF_BACKHAUL_LINK;
            continue;
        }

        if (!check_received_preferences_contain_violation(radio_mac)) {
            LOG(ERROR) << "Failed checking if received preferences contain violation!";
            radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
                DECLINE_VIOLATES_MOST_RECENTLY_REPORTED_PREFERENCES;
            continue;
        }
        if (db->device_conf.enable_auto_chansel_handling) {
            if (!build_acs_list(radio_mac, radio_request)) {
                LOG(ERROR) << "Failed to prepare ACS list";
                continue;
            }
        } else {
            if (!check_is_there_better_channel_than_current(radio_mac)) {
                LOG(ERROR) << "Failed checking if there is a better channel!";
                radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
                    DECLINE_VIOLATES_MOST_RECENTLY_REPORTED_PREFERENCES;
                continue;
            }
        }
    }

    // The target bandwidth is known only once the channel selection is done.
    if (!db->device_conf.enable_auto_chansel_handling) {
        for (auto &request_iter : m_pending_selection.requests) {
            check_disabled_subchannel_bitmap(request_iter.first, request_iter.second);
        }
    }

    // Check if controller is prplMesh.
    if (db->controller_info.prplmesh_controller) {
        // Controller is prplMesh, parse selection extension TLV.
        if (!handle_on_demand_selection_request_extension_tlv(cmdu_rx)) {
            // Failed to parse the VS TLV, no need to stop the
            // Channel-Selection flow since it is not mandatory.
            LOG(WARNING) << "Failed to parse tlvVsOnDemandChannelSelection!";
        }
    }

    // Handle Spatial Reuse Request TLV
    for (const auto &spatial_reuse_request_tlv :
         cmdu_rx.getClassList<wfa_map::tlvSpatialReuseRequest>()) {

        auto radio =
            db->get_radio_by_mac(spatial_reuse_request_tlv->radio_uid(), AgentDB::eMacType::RADIO);
        if (!radio) {
            LOG(ERROR) << "Radio not found: " << spatial_reuse_request_tlv->radio_uid();
            return;
        }

        auto wifi6_caps =
            reinterpret_cast<beerocks::net::sWIFI6Capabilities *>(&radio->wifi6_capability);
        if (!wifi6_caps->spatial_reuse) {
            LOG(WARNING) << "WiFi 6 capabilities does not support spatial reuse params for radio: "
                         << spatial_reuse_request_tlv->radio_uid();
        } else {
            if (!handle_spatial_reuse_tlv(*spatial_reuse_request_tlv)) {
                LOG(ERROR) << "Failed to handle spatial reuse request params";
            }
        }
    }

    // build and send channel response message
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::CHANNEL_SELECTION_RESPONSE_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type CHANNEL_SELECTION_RESPONSE_MESSAGE, has failed";
        return;
    }

    /**
     * Build Channel Selection Response TLVs, containing
     * Channel Selection Response TLV
     * Spatial Reuse Config Response TLV (if applicable)
     * EHT Operations TLV : not mentioned by EM R6.0 spec but checked by testbed during certification
     */
    for (const auto radio : db->get_radios_list()) {
        const auto &radio_mac    = radio->front.iface_mac;
        const auto &request_iter = m_pending_selection.requests.find(radio_mac);
        // Set the response code to DECLINE if, the request for the specific radio does not exist.
        // Otherwise set the response code to what we set in the given request.
        const auto response_code =
            ((request_iter == m_pending_selection.requests.end())
                 ? wfa_map::tlvChannelSelectionResponse::eResponseCode::ACCEPT
                 : request_iter->second.response_code);

        auto channel_selection_response_tlv =
            m_cmdu_tx.addClass<wfa_map::tlvChannelSelectionResponse>();
        if (!channel_selection_response_tlv) {
            LOG(ERROR) << "addClass ieee1905_1::tlvChannelSelectionResponse has failed";
            return;
        }
        channel_selection_response_tlv->radio_uid()     = radio_mac;
        channel_selection_response_tlv->response_code() = response_code;

        LOG(DEBUG) << "Radio " << radio_mac << " is returning "
                   << wfa_map::tlvChannelSelectionResponse::eResponseCode_str(response_code)
                   << " as a response!";

        if (request_iter == m_pending_selection.requests.end()) {
            continue;
        }
        m_pending_selection.requests[radio_mac].chan_sel_state = NO_CHANNEL_SWITCH;

        if (request_iter->second.spatial_reuse_request_received) {
            auto spatial_reuse_config_response_tlv =
                m_cmdu_tx.addClass<wfa_map::tlvSpatialReuseConfigResponse>();
            if (!spatial_reuse_config_response_tlv) {
                LOG(ERROR) << "addClass ieee1905_1::tlvSpatialReuseConfigResponse has failed";
                return;
            }
            auto wifi6_caps =
                reinterpret_cast<beerocks::net::sWIFI6Capabilities *>(&radio->wifi6_capability);
            spatial_reuse_config_response_tlv->radio_uid() = radio_mac;
            // Set the response code to ACCEPT if it is WiFi6 and it supports spatial reuse params
            if (wifi6_caps->spatial_reuse) {
                spatial_reuse_config_response_tlv->response_code() =
                    wfa_map::tlvSpatialReuseConfigResponse::ACCEPT;
            } else {
                LOG(WARNING) << "WiFi 6 capabilities does not support spatial reuse params";
                spatial_reuse_config_response_tlv->response_code() =
                    wfa_map::tlvSpatialReuseConfigResponse::DECLINE;
            }
        }

        add_eht_operations_tlv(m_cmdu_tx, radio_mac, request_iter->second.eht_operation, false);
    }

    // Send response back to the sender.
    LOG(DEBUG) << "Sending CHANNEL_SELECTION_RESPONSE mid[" << std::hex << m_pending_selection.mid
               << "] to broker ";
    if (!m_btl_ctx.send_cmdu_to_broker(m_cmdu_tx, src_mac, db->bridge.mac)) {
        LOG(ERROR) << "Failed to send CHANNEL_SELECTION_RESPONSE_MESSAGE back to controller";
    }

    // Handle pending Outgoing requests.
    for (auto &request_iter : m_pending_selection.requests) {
        auto &request         = request_iter.second;
        const auto &radio_mac = request_iter.first;
        auto radio            = db->get_radio_by_mac(radio_mac);

        if (!radio) {
            LOG(ERROR) << "Radio " << radio_mac << " does not exist on the db";
            continue;
        }

        if (db->device_conf.enable_auto_chansel_handling) {
            if (m_acs_list.find(radio_mac) != m_acs_list.end()) {
                if (!send_acs_list_to_platform(radio_mac)) {
                    LOG(ERROR) << "Failed to send ACS list";
                }
            }
            continue;
        }

        // Check if Channel-Switch is needed
        if (!request.channel_switch_needed && !request.power_switch_received &&
            !request.spatial_reuse_request_received && !request.eht_operations_received) {
            LOG(DEBUG) << "No Channel Switch needed for radio " << radio_mac;
            request.manually_send_operating_report = true;
            continue;
        }

        // Check if ZWDFS if ZWDFS is needed and On-Selection is enabled.
        // if it is needed & enabled set the selected channel and move
        // the ZWDFS-FSM to ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST.
        // If ZWDFS is not needed or is not enabled, perform a regular channel switch.
        // A request that needs no channel switch (e.g. one that was declined) can still
        // hold a selected channel, so it must not start ZWDFS.
        if (request.channel_switch_needed &&
            request.selected_channel.dfs_state == beerocks_message::eDfsState::USABLE) {
            // ZWDFS is needed
            bool zwdfs_enabled = m_zwdfs_ap_enabled && beerocks::utils::compare_zwdfs_flag(
                                                           db->device_conf.zwdfs_flag,
                                                           beerocks::eZWDFS_flags::ON_SELECTION);
            if (zwdfs_enabled) {
                m_selected_channel          = request.selected_channel;
                m_zwdfs_primary_radio_iface = radio->front.iface_name;
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST);
                // Channel switch is handled by the ZWDFS flow.
                continue;
            }
            LOG(INFO) << "ZWDFS is needed but disabled. performing a "
                         "regular Channel-Switch request";
        }
        // Perform a channel switch.
        if (!send_channel_switch_request(radio_mac, request)) {
            LOG(ERROR) << "Failed to send Channel-Switch request.";
        }
        request.chan_sel_state            = eRadioChanSwitchState::ACS_SENT;
        m_pending_selection.last_chan_sel = std::chrono::steady_clock::now();
    }

    auto it_req =
        std::find_if(m_pending_selection.requests.begin(), m_pending_selection.requests.end(),
                     [&](const std::pair<sMacAddr, sIncomingChannelSelectionRequest> &it) {
                         return it.second.chan_sel_state == eRadioChanSwitchState::ACS_SENT;
                     });
    if (it_req != m_pending_selection.requests.end()) {
        // we are waiting for 1 or more ACTION_BACKHAUL_HOSTAP_CSA_NOTIFICATION or ACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION
        return;
    }

    // all radios show NO_CHANNEL_SWITCH, it will send the OPERATING_CHANNEL_REPORT
    send_operating_channel_report_if_ready();
}

bool ChannelSelectionTask::handle_vendor_specific(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                  const sMacAddr &src_mac, int sd,
                                                  std::shared_ptr<beerocks_header> beerocks_header)
{
    if (!beerocks_header) {
        LOG(ERROR) << "beerocks_header is nullptr";
        return false;
    }

    // Since currently we handle only action_ops of action type "ACTION_BACKHAUL", use a single
    // switch-case on "ACTION_BACKHAUL" only.
    // Once the son_slave will be unified, need to replace the expected action to
    // "ACTION_AP_MANAGER". PPM-352.
    if (beerocks_header->action() != beerocks_message::ACTION_BACKHAUL) {
        return false;
    }

    switch (beerocks_header->action_op()) {
    case beerocks_message::ACTION_BACKHAUL_HOSTAP_CSA_NOTIFICATION: {
        handle_vs_csa_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_HOSTAP_CSA_ERROR_NOTIFICATION: {
        handle_vs_csa_error_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_HOSTAP_DFS_CAC_STARTED_NOTIFICATION: {
        handle_vs_cac_started_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION: {
        handle_vs_dfs_cac_completed_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION: {
        handle_vs_dfs_channel_available_notification(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_CHANNELS_LIST_RESPONSE: {
        handle_vs_channels_list_response(cmdu_rx, sd, beerocks_header);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE: {
        handle_vs_zwdfs_ant_channel_switch_response(cmdu_rx, sd, beerocks_header);
        break;
    }

    default: {
        // Message was not handled, therfore return false.
        return false;
    }
    }
    return true;
}

void ChannelSelectionTask::handle_vs_csa_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification =
        beerocks_header->addClass<beerocks_message::cACTION_BACKHAUL_HOSTAP_CSA_NOTIFICATION>();
    if (!notification) {
        LOG(ERROR) << "addClass cACTION_BACKHAUL_HOSTAP_CSA_NOTIFICATION failed";
        return;
    }

    auto db = AgentDB::get();
    auto radio =
        db->get_radio_by_mac(beerocks_header->actionhdr()->radio_mac(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }

    const auto &sender_iface_name = radio->front.iface_name;

    LOG(TRACE) << "received ACTION_BACKHAUL_HOSTAP_CSA_NOTIFICATION from " << sender_iface_name;

    const bool waiting = is_waiting_for_csa_notification(radio->front.iface_mac);
    const bool is_radar =
        (notification->cs_params().switch_reason == beerocks::CH_SWITCH_REASON_RADAR);

    if (!waiting && !is_radar) {
        send_operating_channel_report(radio->front.iface_mac); // unsolicited OCR
    }

    // send inner task message
    auto switch_channel_notification = std::make_shared<sSwitchChannelNotification>();
    if (!switch_channel_notification) {
        LOG(ERROR) << "unable to create switch-channel-notification message";
        return;
    }

    switch_channel_notification->ifname            = sender_iface_name;
    switch_channel_notification->ap_channel_switch = notification->cs_params();
    switch_channel_notification->switched          = true;
    m_btl_ctx.m_task_pool.send_event(eTaskEvent::SWITCH_CHANNEL_NOTIFICATION_EVENT,
                                     switch_channel_notification);

    // Refresh DFS state before reporting a radar switch. Marking the radio pending
    // without sending a request would make subsequent refreshes wait for a response
    // that can never arrive. Keep any refreshes already pending for other radios.
    if (!m_pending_preference.query_pending && !m_pending_selection.mid && is_radar &&
        request_channel_preference_refresh(radio->front.iface_mac)) {
        m_send_preference_report_after_csa_finished_event = true;
    }
    auto sender_radio = db->radio(sender_iface_name);
    if (!sender_radio) {
        return;
    }

    auto sub_band_dfs_enable = db->device_conf.front_radio.config[sender_iface_name].sub_band_dfs;

    bool zwdfs_on_radar, zwdfs_on_selection, pre_cac;
    utils::get_zwdfs_flags(db->device_conf.zwdfs_flag, zwdfs_on_radar, zwdfs_on_selection, pre_cac);

    if (zwdfs_on_radar || zwdfs_on_selection) {
        // Initiate Agent Managed ZWDFS flow.
        if (notification->cs_params().switch_reason == beerocks::CH_SWITCH_REASON_RADAR) {
            if (!zwdfs_on_radar) {
                LOG(INFO) << "ZWDFS On-Radar is not enabled";
                return;
            }
            if (!sub_band_dfs_enable && !sender_radio->front.zwdfs &&
                m_zwdfs_state != eZwdfsState::WAIT_FOR_ZWDFS_CAC_STARTED &&
                m_zwdfs_state != eZwdfsState::WAIT_FOR_ZWDFS_CAC_COMPLETED) {

                m_zwdfs_primary_radio_iface = sender_radio->front.iface_name;
                // Start ZWDFS flow
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::INIT_ZWDFS_FLOW);
                return;
            }
        } else if (zwdfs_in_process()) {
            // Channel switch reason != RADAR
            if (sender_iface_name == m_zwdfs_primary_radio_iface) {

                auto external_channel_switch =
                    (m_zwdfs_state != eZwdfsState::WAIT_FOR_PRIMARY_RADIO_CSA_NOTIFICATION);

                if (external_channel_switch) {
                    abort_zwdfs_flow(true);
                    return;
                } else {
                    // When clearing the next-best-channel - if CAC fails we try again on the next-next-best-channel.
                    // The general case expects the next channel to also be a DFS channel so we do not release the antenna just yet.
                    // In case the next-next-best-channel will be non-DFS, we need to make sure to release the antenna when flow completes.
                    if (m_zwdfs_ant_in_use) {
                        LOG(DEBUG) << "Release ZWDFS antenna in use";
                        ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
                    } else {
                        ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
                    }
                    return;
                }
            }
        }
    } else {
        LOG(INFO) << "ZWDFS is disabled";
    }
}

void ChannelSelectionTask::handle_vs_csa_error_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification =
        beerocks_header
            ->addClass<beerocks_message::cACTION_BACKHAUL_HOSTAP_CSA_ERROR_NOTIFICATION>();
    if (!notification) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION failed";
        return;
    }

    auto db = AgentDB::get();
    auto radio =
        db->get_radio_by_mac(beerocks_header->actionhdr()->radio_mac(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }

    const auto &sender_iface_name = radio->front.iface_name;

    LOG(TRACE) << "received ACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION from "
               << sender_iface_name;

    is_waiting_for_csa_notification(radio->front.iface_mac);
    // contrary to CSA_NOTIFICATION,
    // do not check retval and do not send unsolicited OPERATING_CHANNEL_REPORT

    // send inner task message
    auto switch_channel_notification = std::make_shared<sSwitchChannelNotification>();
    if (!switch_channel_notification) {
        LOG(ERROR) << "unable to create switch-channel-notification message";
        return;
    }

    switch_channel_notification->ifname            = sender_iface_name;
    switch_channel_notification->ap_channel_switch = notification->cs_params();
    switch_channel_notification->switched          = false;
    m_btl_ctx.m_task_pool.send_event(eTaskEvent::SWITCH_CHANNEL_NOTIFICATION_EVENT,
                                     switch_channel_notification);

    std::string which_radio;
    if (zwdfs_in_process()) {
        if (sender_iface_name == m_zwdfs_iface) {
            which_radio = "ZWDFS";
        } else if (sender_iface_name == m_zwdfs_primary_radio_iface) {
            which_radio = "Primary 5G";
        }
        LOG(DEBUG) << "Failed to switch channel on " << which_radio << " radio, "
                   << sender_iface_name << ". Reset ZWDFS flow !";

        if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
            LOG(WARNING) << "Too many retries to switch channel (" << int(ZWDFS_FLOW_MAX_RETRIES)
                         << "), aborting.";
            m_next_retry_time = std::chrono::steady_clock::now();
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            return;
        }

        // Retry restarting the ZWDFS flow
        ++m_retry_counter;
        LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/" << int(ZWDFS_FLOW_MAX_RETRIES)
                   << ")";
        m_next_retry_time = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::REQUEST_CHANNELS_LIST);
        return;
    }
}

void ChannelSelectionTask::abort_zwdfs_flow(bool external_channel_switch)
{
    if (!zwdfs_in_process()) {
        return;
    }

    if (external_channel_switch) {
        LOG(DEBUG) << "External channel switch detected - Abort ZWDFS in progress:"
                   << " state=" << m_zwdfs_states_string.at(m_zwdfs_state);
    }

    if (m_zwdfs_ant_in_use) {
        LOG(DEBUG) << "Release ZWDFS antenna in use";
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
    } else {
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
    }
}

void ChannelSelectionTask::handle_vs_cac_started_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification =
        beerocks_header
            ->addClass<beerocks_message::cACTION_BACKHAUL_HOSTAP_DFS_CAC_STARTED_NOTIFICATION>();
    if (!notification) {
        LOG(ERROR) << "addClass cACTION_BACKHAUL_HOSTAP_DFS_CAC_STARTED_NOTIFICATION failed";
        return;
    }

    auto db = AgentDB::get();
    auto radio =
        db->get_radio_by_mac(beerocks_header->actionhdr()->radio_mac(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }

    const auto &sender_iface_name = radio->front.iface_name;

    LOG(TRACE) << "received ACTION_BACKHAUL_HOSTAP_DFS_CAC_STARTED_NOTIFICATION from "
               << sender_iface_name;

    // send inner task message
    auto cac_started_notification = std::make_shared<sCacStartedNotification>();
    if (!cac_started_notification) {
        LOG(ERROR) << "unable to create cac-started-notification message";
        return;
    }
    cac_started_notification->ifname             = sender_iface_name;
    cac_started_notification->cac_started_params = notification->params();
    if (radio->cac_termination.is_active()) {
        if (radio->cac_termination.pending &&
            radio->cac_termination.request->matches_cac_started(*cac_started_notification)) {
            LOG(DEBUG) << "Ignoring CAC start while terminating CAC on " << sender_iface_name;
            return;
        }
        if (!radio->cac_termination.pending) {
            // A fresh driver CAC after restoration starts a new operation. Do not
            // revive the completion record of the previously cancelled request.
            if (radio->last_switch_channel_request == radio->cac_termination.request) {
                radio->last_switch_channel_request.reset();
            }
            radio->cac_termination = {};
        }
    }
    m_send_preference_report_after_cac_started_event = true;
    m_btl_ctx.m_task_pool.send_event(eTaskEvent::CAC_STARTED_NOTIFICATION,
                                     cac_started_notification);

    // CAC_STARTED event is received when moving to DFS usable channel.
    // If this event is received unexpectedly (because of external channel switch),
    // we should abort the current ZW-DFS flow.
    if (sender_iface_name == m_zwdfs_primary_radio_iface) {
        abort_zwdfs_flow();
        return;
    }

    if (m_zwdfs_state == eZwdfsState::WAIT_FOR_ZWDFS_CAC_STARTED) {
        // Set timeout for CAC-COMPLETED notification with the CAC duration received on this
        // this notification, multiplied in factor of 1.2.
        constexpr float CAC_DURATION_FACTOR = 1.2;
        auto cac_remaining_sec =
            uint16_t(notification->params().cac_duration_sec * CAC_DURATION_FACTOR);

        db->statuses.zwdfs_cac_remaining_time_sec = cac_remaining_sec;
        m_zwdfs_fsm_timeout =
            std::chrono::steady_clock::now() + std::chrono::seconds(cac_remaining_sec);
        radio->cac_completion_time = m_zwdfs_fsm_timeout;
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::WAIT_FOR_ZWDFS_CAC_COMPLETED);
    } else {
        LOG(WARNING) << "Received unexpected cACTION_BACKHAUL_HOSTAP_DFS_CAC_STARTED_NOTIFICATION:"
                     << " state=" << m_zwdfs_states_string.at(m_zwdfs_state);
    }
}

void ChannelSelectionTask::handle_vs_dfs_cac_completed_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification =
        beerocks_header
            ->addClass<beerocks_message::cACTION_BACKHAUL_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION>();
    if (!notification) {
        LOG(ERROR) << "addClass cACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION failed";
        return;
    }

    auto db = AgentDB::get();
    auto radio =
        db->get_radio_by_mac(beerocks_header->actionhdr()->radio_mac(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }

    const auto &sender_iface_name = radio->front.iface_name;
    const auto radio_mac          = radio->front.iface_mac;

    LOG(TRACE) << "received ACTION_BACKHAUL_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION from "
               << sender_iface_name << ", status=" << notification->params().success;

    // success == 1 means CAC completed normally, otherwise it was interrupted (e.g. due to radar)
    const bool cac_success = (notification->params().success == 1);

    // send inner task message
    auto cac_completed_notification = std::make_shared<sCacCompletedNotification>();
    if (!cac_completed_notification) {
        LOG(ERROR) << "unable to create cac-completed-notification message";
        return;
    }
    cac_completed_notification->ifname               = sender_iface_name;
    cac_completed_notification->cac_completed_params = notification->params();

    if (radio->cac_termination.is_active() &&
        radio->cac_termination.request->matches_cac_completed(*cac_completed_notification)) {
        LOG(DEBUG) << "Ignoring completion of terminated CAC on " << sender_iface_name;
        return;
    }

    m_btl_ctx.m_task_pool.send_event(eTaskEvent::CAC_COMPLETED_NOTIFICATION,
                                     cac_completed_notification);

    if (!radio->front.zwdfs && cac_success) {

        /**
         * CAC cleared channels in the driver but AgentDB still has old DFS state. Request fresh
         * channels list so the report is sent with correct data. A pending preference query
         * waits for this radio again, so its response carries the new state as well.
         */
        LOG(DEBUG) << "Requesting channels list after successful CAC on radio "
                   << tlvf::mac_to_string(radio_mac);
        if (request_channel_preference_refresh(radio_mac)) {
            m_send_preference_report_after_cac_completion_event = true;
        }
    } else if (!cac_success) {
        m_send_preference_report_after_cac_completion_event = true;
    }

    if (m_zwdfs_state == eZwdfsState::WAIT_FOR_ZWDFS_CAC_COMPLETED) {
        db->statuses.zwdfs_cac_remaining_time_sec = 0;
        if (notification->params().success != 1) {
            LOG(ERROR) << "CAC has failed! Trying next-best-channel";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::REQUEST_CHANNELS_LIST);
            return;
        }
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::SWITCH_CHANNEL_PRIMARY_RADIO);
    }
}

void ChannelSelectionTask::handle_vs_dfs_channel_available_notification(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification = beerocks_header->addClass<
        beerocks_message::cACTION_BACKHAUL_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION>();
    if (!notification) {
        LOG(ERROR) << "addClass cACTION_BACKHAUL_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION failed";
        return;
    }

    auto db = AgentDB::get();
    auto radio =
        db->get_radio_by_mac(beerocks_header->actionhdr()->radio_mac(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }

    const auto &sender_iface_name = radio->front.iface_name;
    const auto radio_mac          = radio->front.iface_mac;

    LOG(TRACE) << "received ACTION_BACKHAUL_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION from "
               << sender_iface_name << ", channel=" << int(notification->params().channel);

    if (radio->front.zwdfs) {
        return;
    }

    /**
     * NOP finished in the driver but AgentDB still has old DFS state. Request fresh channels
     * list so the report is sent with correct data. A pending preference query waits for this
     * radio again, so its response carries the new state as well.
     */
    LOG(DEBUG) << "Requesting channels list after DFS NOP finished on radio "
               << tlvf::mac_to_string(radio_mac);
    if (request_channel_preference_refresh(radio_mac)) {
        m_send_preference_report_after_dfs_nop_finished_event = true;
    }
}

void ChannelSelectionTask::handle_vs_channels_list_response(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    const auto &radio_mac = beerocks_header->actionhdr()->radio_mac();
    auto db               = AgentDB::get();
    auto radio            = db->get_radio_by_mac(radio_mac, AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }
    const auto &sender_iface_name = radio->front.iface_name;
    LOG(TRACE) << "received ACTION_APMANAGER_CHANNELS_LIST_RESPONSE from " << sender_iface_name;

    // Unsolicited reports have MID zero, but still own a pending refresh for this radio.
    bool is_there_a_pending_preference = m_pending_preference.preference_ready.count(radio_mac) > 0;
    if (m_zwdfs_state == eZwdfsState::WAIT_FOR_CHANNELS_LIST) {
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::CHOOSE_NEXT_BEST_CHANNEL);
    } else if (is_there_a_pending_preference || m_send_preference_report_after_cac_started_event ||
               m_send_preference_report_after_cac_completion_event ||
               m_send_preference_report_after_csa_finished_event ||
               m_send_preference_report_after_dfs_nop_finished_event) {

        const bool terminated_cac = radio->cac_termination.is_active() &&
                                    !m_pending_preference.query_pending &&
                                    !m_send_preference_report_after_csa_finished_event &&
                                    !m_send_preference_report_after_dfs_nop_finished_event;
        if (terminated_cac) {
            // Drop only this radio's automatic refresh. Keep Controller queries and
            // reports pending for other radios, including a response already ready.
            m_pending_preference.preference_ready.erase(radio_mac);
            m_pending_preference.refresh_again.erase(radio_mac);
            if (m_pending_preference.preference_ready.empty()) {
                m_send_preference_report_after_cac_started_event    = false;
                m_send_preference_report_after_cac_completion_event = false;
                return;
            }
        } else if (m_pending_preference.refresh_again.erase(radio_mac)) {
            LOG(DEBUG) << "Channels list of radio " << radio_mac
                       << " may predate the last refresh, requesting it again";
            if (send_channels_list_request(radio_mac)) {
                return;
            }
        }

        if (!terminated_cac) {
            m_pending_preference.preference_ready[radio_mac] = true;
        }

        // Once the preference report is done (All radios have responded)
        if (channel_preference_report_ready()) {

            // Need to send the preference report back to the controller
            if (!send_channel_preference_report()) {
                LOG(ERROR) << "Failed to send the CHANNEL_PREFERENCE_REPORT_MESSAGE!";
            }

            if (!terminated_cac && (m_send_preference_report_after_cac_completion_event ||
                                    m_send_preference_report_after_csa_finished_event)) {
                send_operating_channel_report(radio_mac);
            }

            // Clear the pending preference state.
            m_pending_preference.preference_ready.clear();
            m_pending_preference.refresh_again.clear();
            m_pending_preference.query_pending                    = false;
            m_pending_preference.mid                              = 0;
            m_send_preference_report_after_cac_started_event      = false;
            m_send_preference_report_after_cac_completion_event   = false;
            m_send_preference_report_after_csa_finished_event     = false;
            m_send_preference_report_after_dfs_nop_finished_event = false;
        }
    }
}

void ChannelSelectionTask::handle_vs_zwdfs_ant_channel_switch_response(
    ieee1905_1::CmduMessageRx &cmdu_rx, int fd, std::shared_ptr<beerocks_header> beerocks_header)
{
    auto notification = beerocks_header->addClass<
        beerocks_message::cACTION_BACKHAUL_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE>();
    if (!notification) {
        LOG(ERROR) << "addClass ACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE failed";
        return;
    }

    auto db = AgentDB::get();
    auto radio =
        db->get_radio_by_mac(beerocks_header->actionhdr()->radio_mac(), AgentDB::eMacType::RADIO);
    if (!radio) {
        return;
    }
    const auto &sender_iface_name = radio->front.iface_name;
    LOG(TRACE) << "received ACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE from "
               << sender_iface_name;

    if (m_zwdfs_state == eZwdfsState::WAIT_FOR_ZWDFS_SWITCH_ANT_OFF_RESPONSE) {
        if (notification->success()) {
            m_zwdfs_ant_in_use = false;
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            return;
        }

        LOG(ERROR) << "Failed to switch ZWDFS antenna off";

        if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
            LOG(WARNING) << "Release the antenna max retries(" << ZWDFS_FLOW_MAX_RETRIES
                         << ") is reached, aborting.";
            m_next_retry_time = std::chrono::steady_clock::now();
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            return;
        }

        // increase retry counter
        ++m_retry_counter;
        LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/" << int(ZWDFS_FLOW_MAX_RETRIES)
                   << ")";
        LOG(DEBUG) << "Retry release the antenna within " << ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC
                   << " milliseconds";
        m_next_retry_time = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
        // Retry to switch antenna off
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
        return;
    }

    // Get here after switching on the ZWDFS antenna.
    if (!notification->success()) {
        LOG(ERROR) << "Failed to switch ZWDFS antenna on and into channel";
        m_zwdfs_ant_in_use = true;

        if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
            LOG(ERROR) << "Too many retries switching ZWDFS antenna on and into channel ("
                       << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
            m_next_retry_time = std::chrono::steady_clock::now();
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
            return;
        }

        // Retry ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST
        ++m_retry_counter;
        LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/" << int(ZWDFS_FLOW_MAX_RETRIES)
                   << ")";
        m_next_retry_time = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST);
        return;
    }
}

void ChannelSelectionTask::handle_ap_disabled_event(const std::string &iface)
{
    LOG(TRACE) << "Received AP_DISABLED event for iface=" << iface;

    if ((iface != m_zwdfs_primary_radio_iface) && (iface != m_zwdfs_iface)) {
        return;
    }

    if (iface == m_zwdfs_iface) {
        LOG(DEBUG) << "Received AP_DISABLED event for the ZW-DFS interface";
        m_zwdfs_ap_enabled = false;
    }

    abort_zwdfs_flow();
}

void ChannelSelectionTask::handle_ap_enable_event(const std::string &iface)
{
    LOG(TRACE) << "Received AP_ENABLED event for iface=" << iface;

    if (!initialize_zwdfs_interface_name()) {
        LOG(WARNING) << "No ZWDFS radio interface has been found. "
                        "AP_ENABLED before ZWDFS has been initiated.";
        return;
    }

    if (iface == m_zwdfs_iface) {
        LOG(DEBUG) << "Received AP_ENABLED event for the ZW-DFS interface";
        m_zwdfs_ap_enabled = true;

        LOG_IF((m_zwdfs_state == ZWDFS_SWITCH_ANT_OFF_REQUEST), DEBUG)
            << "Resume ZW-DFS antenna release";
    }
}

bool ChannelSelectionTask::build_channel_preference_report(const sMacAddr &radio_mac)
{
    auto db    = AgentDB::get();
    auto radio = db->get_radio_by_mac(radio_mac, AgentDB::eMacType::RADIO);
    if (!radio) {
        return false;
    }
    const bool apply_afc_regulatory_restrictions =
        radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_6G &&
        afc_channel_preference::is_regulatory_applicable(radio);

    std::unordered_set<uint8_t> afc_allowed_channels;
    const bool use_dm_allowed_channels =
        apply_afc_regulatory_restrictions &&
        afc_channel_preference::read_possible_channels(radio, afc_allowed_channels);

    if (apply_afc_regulatory_restrictions) {
        LOG(INFO) << "Applying EasyMesh §8.1 AFC regulatory channel preferences for radio "
                  << radio_mac << " (StandardPower, AFC grant completed)";
        if (use_dm_allowed_channels) {
            LOG(INFO) << "Using " << afc_allowed_channels.size()
                      << " AFC-allowed channel(s) from PossibleChannels DM";
        }
    }

    auto get_preference_key =
        [&radio, apply_afc_regulatory_restrictions, &afc_allowed_channels, use_dm_allowed_channels](
            const uint8_t channel, const uint8_t operating_class,
            beerocks::eWiFiBandwidth operating_bandwidth) -> const AgentDB::sChannelPreference {
        // Channel is not supported.
        auto it_ch = radio->channels_list.find(channel);
        if (it_ch == radio->channels_list.end()) {
            if (use_dm_allowed_channels && afc_allowed_channels.count(channel) > 0) {
                return AgentDB::sChannelPreference(
                    operating_class, wfa_map::cPreferenceOperatingClasses::ePreference::PREFERRED1,
                    wfa_map::cPreferenceOperatingClasses::eReasonCode::UNSPECIFIED);
            }

            const auto reason_code =
                apply_afc_regulatory_restrictions &&
                        (!use_dm_allowed_channels || afc_allowed_channels.count(channel) == 0)
                    ? wfa_map::cPreferenceOperatingClasses::eReasonCode::
                          OPERATION_DISALLOWED_BY_REGULATORY_RESTRICTION
                    : wfa_map::cPreferenceOperatingClasses::eReasonCode::UNSPECIFIED;

            return AgentDB::sChannelPreference(
                operating_class, wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE,
                reason_code);
        }

        // Bandwidth of a channel is not supported.
        auto &supported_channel_info = it_ch->second;
        auto &supported_bw_list      = supported_channel_info.supported_bw_list;
        auto it_bw = std::find_if(supported_bw_list.begin(), supported_bw_list.end(),
                                  [&](const beerocks_message::sSupportedBandwidth &bw_info) {
                                      return bw_info.bandwidth == operating_bandwidth;
                                  });
        if (it_bw == supported_bw_list.end()) {
            return AgentDB::sChannelPreference(
                operating_class, wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE,
                wfa_map::cPreferenceOperatingClasses::eReasonCode::UNSPECIFIED);
        }

        if (supported_channel_info.dfs_state == beerocks_message::eDfsState::UNAVAILABLE) {
            return AgentDB::sChannelPreference(
                operating_class, wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE,
                wfa_map::cPreferenceOperatingClasses::eReasonCode::
                    OPERATION_DISALLOWED_DUE_TO_RADAR_DETECTION_ON_A_DFS_CHANNEL);
        }
        if (apply_afc_regulatory_restrictions) {
            const bool afc_allowed = use_dm_allowed_channels
                                         ? (afc_allowed_channels.count(channel) > 0)
                                         : (it_bw->multiap_preference > 0);
            if (!afc_allowed) {
                return AgentDB::sChannelPreference(
                    operating_class,
                    wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE,
                    wfa_map::cPreferenceOperatingClasses::eReasonCode::
                        OPERATION_DISALLOWED_BY_REGULATORY_RESTRICTION);
            }
        }

        auto reason_code = wfa_map::cPreferenceOperatingClasses::eReasonCode::UNSPECIFIED;

        if (supported_channel_info.dfs_state == beerocks_message::eDfsState::USABLE) {
            reason_code = wfa_map::cPreferenceOperatingClasses::eReasonCode::
                DFS_CHANNEL_STATE_UNKNOWN_CAC_HAS_NOT_RUN;
        } else if (supported_channel_info.dfs_state == beerocks_message::eDfsState::AVAILABLE) {
            reason_code = wfa_map::cPreferenceOperatingClasses::eReasonCode::
                IMMEDIATE_OPERATION_POSSIBLE_ON_A_DFS_CHANNEL_CAC_HAS_BEEN_RUN__CHANNEL_HAS_BEEN_CLEARED_FOR_USE;
        }

        // Channel is supported and has a valid preference.
        return AgentDB::sChannelPreference(
            operating_class,
            static_cast<wfa_map::cPreferenceOperatingClasses::ePreference>(
                it_bw->multiap_preference),
            reason_code);
    };

    // Received new preferences, clear old preferences
    radio->channel_preferences.clear();

    for (const auto &oper_class : son::wireless_utils::operating_classes_list) {
        const auto oper_class_num       = oper_class.first;
        const auto &oper_class_channels = oper_class.second.channels;
        const auto oper_class_bw_orig   = oper_class.second.band;
        auto oper_class_bw              = oper_class_bw_orig;

        if (radio->wifi_channel.get_freq_type() !=
            son::wireless_utils::which_freq_op_cls(oper_class_num)) {
            // Operating Class not part of the current radio, skip.
            continue;
        }

        for (auto channel_of_oper_class : oper_class_channels) {
            // intentionally distinguish 320M-1 and 320M-2
            // an "easy" way to make the 320M selection work under current design
            if (oper_class_bw_orig == eWiFiBandwidth::BANDWIDTH_320) {
                oper_class_bw = son::wireless_utils::get_bandwidth_from_channel_and_op_class(
                    channel_of_oper_class, oper_class_num);
            }

            // Channels that are wider than 20MHz (which can be referred to as
            // "super channel" or a "composite channel" in this context) need
            // to have their preference computed out of the 20MHz sub-channels
            // they consist of.
            std::unordered_set<uint8_t> sub_channels;
            if (!son::wireless_utils::get_subset_20MHz_channels(
                    channel_of_oper_class, oper_class_num, oper_class_bw_orig, sub_channels)) {
                LOG(ERROR) << "Failed to get subset of 20MHz channels for channel "
                           << int(channel_of_oper_class) << " in operating class "
                           << int(oper_class_num);
            }

            auto superchan_pref   = wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE;
            auto superchan_reason = wfa_map::cPreferenceOperatingClasses::eReasonCode::UNSPECIFIED;
            for (const auto sub_channel : sub_channels) {
                auto sub_channel_pref =
                    get_preference_key(sub_channel, oper_class_num, oper_class_bw);
                if (sub_channel_pref.flags.preference == 0) {
                    LOG(INFO) << "Channel #" << sub_channel << " in Class #" << oper_class_num
                              << " is non-operable";
                    superchan_pref =
                        wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE;
                    superchan_reason = sub_channel_pref.flags.reason_code;
                    break;
                } else if (superchan_pref < sub_channel_pref.flags.preference) {
                    // superchannel preference is computed as max(subchannel_preferences)
                    superchan_pref = static_cast<wfa_map::cPreferenceOperatingClasses::ePreference>(
                        sub_channel_pref.flags.preference);
                }
            }
            AgentDB::sChannelPreference preference_key(oper_class_num, superchan_pref,
                                                       superchan_reason);
            radio->channel_preferences[preference_key].insert(channel_of_oper_class);
        }
    }

    return true;
}

bool ChannelSelectionTask::channel_preference_report_ready()
{
    if (m_pending_preference.preference_ready.empty()) {
        return false;
    }
    for (const auto &preference_ready : m_pending_preference.preference_ready) {
        if (!preference_ready.second) {
            // Channel preference report is not ready yet.
            return false;
        }
    }
    // Channel preference report is ready on all radios.
    return true;
}

bool ChannelSelectionTask::send_channel_preference_report()
{

    LOG(INFO) << "Building CHANNEL_PREFERENCE_REPORT_MESSAGE"
              << " mid[" << std::hex << m_pending_preference.mid << "]";

    // build channel preference report with the same MID as the query
    auto cmdu_tx_header = m_cmdu_tx.create(
        m_pending_preference.mid, ieee1905_1::eMessageType::CHANNEL_PREFERENCE_REPORT_MESSAGE);

    if (!cmdu_tx_header) {
        LOG(ERROR) << "cmdu creation of type CHANNEL_PREFERENCE_REPORT_MESSAGE, has failed";
        return false;
    }

    auto db = AgentDB::get();

    // Every report covers all radios, even when only one radio triggered the refresh.
    // Keep the pending refresh set separate from the report's radio coverage.
    for (const auto radio : db->get_radios_list()) {
        if (!build_channel_preference_report(radio->front.iface_mac) ||
            !create_channel_preference_tlv(radio->front.iface_mac)) {
            LOG(ERROR) << "Failed to create Channel Preference TLV";
            return false;
        }
    }

    //create_radio_operation_restriction_tlv();

    // Need to send CAC TLVs only if Profile2 is supported //
    if (db->controller_info.profile_support >
        wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) {

        if (!create_cac_completion_report_tlv() || !create_cac_status_report_tlv()) {
            return false;
        }
    }

    if (db->controller_info.bridge_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(ERROR) << "Controller MAC unknown.";
        return false;
    }

    LOG(DEBUG) << "sending channel preference report to broker";
    return m_btl_ctx.send_cmdu_to_broker(m_cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);
}

bool ChannelSelectionTask::create_channel_preference_tlv(const sMacAddr &radio_mac)
{
    return afc_channel_preference::add_channel_preference_tlv(m_cmdu_tx, radio_mac);
}

bool ChannelSelectionTask::create_radio_operation_restriction_tlv(const sMacAddr &radio_mac)
{
    // This is a stub for PPM-2042
    // Need to fill the Radio Operation Restrictions TLV
    auto db    = AgentDB::get();
    auto radio = db->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
        return false;
    }

    return true;
}

bool ChannelSelectionTask::create_cac_completion_report_tlv()
{
    auto cac_completion_report_tlv = m_cmdu_tx.addClass<wfa_map::tlvProfile2CacCompletionReport>();
    if (!cac_completion_report_tlv) {
        LOG(ERROR) << "Failed to create CAC Completion Report TLV";
        return false;
    }

    CacStatusDatabase cac_status_database;
    auto db = AgentDB::get();

    for (const auto &pending_preference_iter : m_pending_preference.preference_ready) {
        const auto &radio_mac = pending_preference_iter.first;
        auto radio            = db->get_radio_by_mac(radio_mac);
        if (!radio) {
            LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
            return false;
        }

        if (!radio->last_switch_channel_request ||
            (radio->cac_termination.is_active() &&
             radio->last_switch_channel_request == radio->cac_termination.request)) {
            // A query can still report current preferences/status after cancellation,
            // but must not advertise completion of the terminated operation.
            continue;
        }

        if (!cac_status_database.add_cac_completion_report_tlv(radio, cac_completion_report_tlv)) {
            LOG(DEBUG) << "Failed to add CAC Completion Report TLV for " << radio->front.iface_mac;
            return false;
        }
    }

    return true;
}

bool ChannelSelectionTask::create_cac_status_report_tlv()
{
    auto cac_status_report_tlv = m_cmdu_tx.addClass<wfa_map::tlvProfile2CacStatusReport>();
    if (!cac_status_report_tlv) {
        LOG(ERROR) << "Failed to create CAC Status Report TLV";
        return false;
    }

    CacStatusDatabase cac_status_database;
    auto db = AgentDB::get();

    return cac_status_database.add_cac_status_report_tlv(db->get_radios_list(),
                                                         std::move(cac_status_report_tlv));
}

bool ChannelSelectionTask::handle_transmit_power_limit(
    const std::shared_ptr<wfa_map::tlvTransmitPowerLimit> tx_power_limit_tlv)
{
    const auto &radio_mac             = tx_power_limit_tlv->radio_uid();
    const auto new_tx_power_limit_dbm = tx_power_limit_tlv->transmit_power_limit_dbm();

    auto &radio_request = m_pending_selection.requests[radio_mac];

    auto radio = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
        return false;
    }

    LOG(DEBUG) << std::dec << "received tlvTransmitPowerLimit " << (int)new_tx_power_limit_dbm;
    /**
     * Currently it is assumed that if a new TX Power Limit was requested we need to send it to
     * the Agent without any additional validation.
     * 
     * In the outgoing request, set the channel & bandwidth to that of the current radio.
     */
    radio_request.outgoing_request.channel        = radio->wifi_channel.get_channel();
    radio_request.outgoing_request.center         = 0;
    radio_request.outgoing_request.bandwidth      = radio->wifi_channel.get_bandwidth();
    radio_request.outgoing_request.freq_type      = radio->wifi_channel.get_freq_type();
    radio_request.outgoing_request.tx_limit       = new_tx_power_limit_dbm;
    radio_request.outgoing_request.tx_limit_valid = true;
    radio_request.power_switch_received           = true;

    return true;
}

bool ChannelSelectionTask::store_controller_preference(
    const std::shared_ptr<wfa_map::tlvChannelPreference> channel_preference_tlv)
{
    const auto &radio_mac = channel_preference_tlv->radio_uid();
    auto radio            = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
        return false;
    }

    // Get & Clear the previous channel preferences.
    auto &controller_preferences = m_pending_selection.requests[radio_mac].controller_preferences;
    controller_preferences.clear();

    LOG(DEBUG) << "Parsing Controller's Channel Preference TLV for radio " << radio_mac << ":";

    for (int oc_idx = 0; oc_idx < channel_preference_tlv->operating_classes_list_length();
         oc_idx++) {
        auto operating_class_tuple = channel_preference_tlv->operating_classes_list(oc_idx);
        if (!std::get<0>(operating_class_tuple)) {
            LOG(ERROR) << "getting operating class entry has failed!";
            return false;
        }
        auto &op_class_channels    = std::get<1>(operating_class_tuple);
        const auto operating_class = op_class_channels.operating_class();
        const auto preference      = op_class_channels.flags().preference;
        const auto reason_code     = op_class_channels.flags().reason_code;

        auto channel_preference =
            AgentDB::sChannelPreference(operating_class, op_class_channels.flags());
        auto &channels_set = controller_preferences[channel_preference];

        std::stringstream ss;
        ss << "Operating class=" << +operating_class << ", preference=" << +preference
           << ", reason=" << +reason_code << ", channel_list={";

        for (int ch_idx = 0; ch_idx < op_class_channels.channel_list_length(); ch_idx++) {
            // Get channel
            auto channel_ptr = op_class_channels.channel_list(ch_idx);
            if (!channel_ptr) {
                LOG(ERROR) << "getting channel entry has failed!";
                return false;
            }
            auto channel = *channel_ptr;

            if (!son::wireless_utils::is_channel_in_operating_class(operating_class, channel)) {
                LOG(ERROR) << "Channel " << (int)channel << " invalid for operating class "
                           << (int)operating_class;
                return false;
            }

            ss << (ch_idx ? " " : "") << (int)channel;
            channels_set.insert(channel);
        }
        ss << "}";
        LOG(DEBUG) << ss.str();
    }

    return true;
}

bool ChannelSelectionTask::check_if_radio_used_by_backhaul(const sMacAddr &radio_mac)
{
    auto db = AgentDB::get();
    if (!(db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless)) {
        return false;
    }
    auto bh_radio = db->radio(db->backhaul.selected_iface_name);
    if (bh_radio == nullptr) {
        LOG(INFO) << "database reports wireless backhaul but backhaul radio not found";
        return false;
    }
    // The Radio UID is the radio's front interface MAC; back.iface_mac is the bSTA MAC.
    auto bh_ruid = bh_radio->front.iface_mac;
    if (bh_ruid != radio_mac) {
        return false;
    }
    LOG(DEBUG) << "Radio " << radio_mac << " used by Backhaul STA";
    return true;
}

bool ChannelSelectionTask::check_received_preferences_contain_violation(const sMacAddr &radio_mac)
{
    auto radio = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
        return false;
    }

    auto &radio_request              = m_pending_selection.requests[radio_mac];
    const auto &received_preferences = radio_request.controller_preferences;

    for (const auto &preference_iter : received_preferences) {
        const auto operating_class       = preference_iter.first.operating_class;
        const auto controller_preference = preference_iter.first.flags.preference;

        if (controller_preference == 0) {
            // Skip Operating-Class set that the controller report as Non-Operable.
            continue;
        }

        for (const auto channel : preference_iter.second) {
            const auto radio_preference =
                get_preference_for_channel(radio->channel_preferences, operating_class, channel);
            if (radio_preference == 0) {
                LOG(ERROR) << "[" << channel << "," << operating_class
                           << "] is non-operational on radio " << radio_mac;
                radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
                    DECLINE_VIOLATES_CURRENT_PREFERENCES;
                return true; // Returning true because we found a violation.
            }
        }
    }
    // No violations were found.
    return true;
}

bool ChannelSelectionTask::check_is_there_better_channel_than_current(const sMacAddr &radio_mac)
{
    auto radio = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
        return false;
    }

    auto &radio_request = m_pending_selection.requests[radio_mac];

    LOG(DEBUG) << "Current Channel is [" << radio->wifi_channel << "] Operating Class:"
               << (int)son::wireless_utils::get_operating_class_by_channel(radio->wifi_channel);

    /**
     * Find the best channel, and switch to it unless the radio already operates on it.
     * select_next_channel() scores the current channel as one of its candidates, with the
     * same scoring as the others, and on a same score and bandwidth keeps the current primary
     * channel. So the selected channel is never worse than the current one.
     */
    sSelectedChannel selected_channel =
        select_next_channel(radio_mac, radio_request.controller_preferences);
    if (selected_channel.channel == 0) {
        LOG(ERROR) << "Could not find a better channel!";
        radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
            DECLINE_VIOLATES_CURRENT_PREFERENCES;
        return false;
    }

    LOG(DEBUG) << "Next best channel " << (int)selected_channel.channel << "-"
               << (int)selected_channel.operating_class << " bandwidth: "
               << beerocks::utils::convert_bandwidth_to_string(
                      beerocks::eWiFiBandwidth(selected_channel.bw))
               << " has a preference score of " << (int)selected_channel.preference_score
               << " and a DFS state of " << (int)selected_channel.dfs_state << ".";

    const auto freq_type = son::wireless_utils::which_freq_op_cls(selected_channel.operating_class);
    const auto center_channel = son::wireless_utils::get_center_channel(
        selected_channel.channel, selected_channel.operating_class, selected_channel.bw);
    if (center_channel == 0) {
        LOG(ERROR) << "Failed to get center channel for " << (int)selected_channel.channel << "-"
                   << (int)selected_channel.operating_class;
        return false;
    }

    const auto center_freq = son::wireless_utils::channel_to_freq(center_channel, freq_type);
    if (center_freq == 0) {
        LOG(ERROR) << "Failed to get center frequency for " << (int)selected_channel.channel << "-"
                   << (int)selected_channel.operating_class;
        return false;
    }

    /* Technically only 2.4GHz 40MHz channels require this check. All channels
     * in 5GHz and 6GHz have non-ambiguous channel-bandwidth-center mappings.
     */
    const bool center_matches = (selected_channel.bw == beerocks::eWiFiBandwidth::BANDWIDTH_40)
                                    ? (radio->wifi_channel.get_center_frequency() == center_freq)
                                    : true;

    if (radio->wifi_channel.get_channel() == selected_channel.channel &&
        radio->wifi_channel.get_bandwidth() == selected_channel.bw && center_matches) {
        LOG(DEBUG) << "Already operating on channel: " << (int)selected_channel.channel
                   << " with bandwidth: "
                   << beerocks::utils::convert_bandwidth_to_string(
                          beerocks::eWiFiBandwidth(selected_channel.bw))
                   << ".";

        radio_request.channel_switch_needed = false;
        return true;
    }

    radio_request.selected_channel         = selected_channel;
    radio_request.outgoing_request.channel = selected_channel.channel;
    radio_request.outgoing_request.center  = center_channel;
    radio_request.outgoing_request.freq_type =
        son::wireless_utils::which_freq_op_cls(selected_channel.operating_class);
    radio_request.outgoing_request.bandwidth = selected_channel.bw;
    radio_request.channel_switch_needed      = true;

    return true;
}

void ChannelSelectionTask::check_disabled_subchannel_bitmap(
    const sMacAddr &radio_mac, sIncomingChannelSelectionRequest &radio_request)
{
    const auto &eht_params = radio_request.eht_operation.eht_params;
    if (!radio_request.eht_operations_received || !eht_params.disabled_subchannel_valid) {
        return;
    }

    auto radio = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(ERROR) << "Radio " << radio_mac << " does not exist on the db";
        return;
    }

    // The bitmap applies to the channel the radio operates on after this request.
    const bool switching         = radio_request.channel_switch_needed;
    const auto &outgoing_request = radio_request.outgoing_request;
    const uint8_t primary_channel =
        switching ? outgoing_request.channel : radio->wifi_channel.get_channel();
    const auto bandwidth =
        switching ? outgoing_request.bandwidth : radio->wifi_channel.get_bandwidth();
    const auto freq_type =
        switching ? outgoing_request.freq_type : radio->wifi_channel.get_freq_type();
    const auto bitmap = eht_params.disabled_subchannel_bitmap;
    if (son::wireless_utils::can_apply_disabled_subchannel_bitmap(bitmap, primary_channel,
                                                                  bandwidth, freq_type)) {
        return;
    }

    // The log stream has showbase set, so std::hex adds the 0x prefix.
    LOG(ERROR) << "Disabled subchannel bitmap " << std::hex << bitmap << std::dec
               << " cannot be applied to radio " << radio_mac << " operating on channel "
               << int(primary_channel) << " at "
               << beerocks::utils::convert_bandwidth_to_string(bandwidth);

    // Do not apply, echo or report the EHT Operations, nor switch channel: the radio applies
    // the channel and the puncturing together, or neither. Do so even if the request was
    // already declined for another reason, as such a request can still switch channel.
    radio_request.eht_operations_received = false;
    radio_request.eht_operation           = {};
    radio_request.channel_switch_needed   = false;

    // Keep the reason of a request that was already declined.
    if (radio_request.response_code !=
        wfa_map::tlvChannelSelectionResponse::eResponseCode::ACCEPT) {
        return;
    }

    // Decline the request for this radio.
    LOG(ERROR) << "Declining the channel selection request for radio " << radio_mac;
    radio_request.response_code = wfa_map::tlvChannelSelectionResponse::eResponseCode::
        DECLINE_VIOLATES_MOST_RECENTLY_REPORTED_PREFERENCES;
}

bool ChannelSelectionTask::handle_spatial_reuse_tlv(
    wfa_map::tlvSpatialReuseRequest &spatial_reuse_tlv)
{
    const auto &radio_mac = spatial_reuse_tlv.radio_uid();
    auto &radio_request   = m_pending_selection.requests[radio_mac];

    LOG(DEBUG) << "Spatial reuse params are received for radio : " << radio_mac;

    radio_request.spatial_reuse_request.bss_color = spatial_reuse_tlv.flags1().bss_color;
    radio_request.spatial_reuse_request.hesiga_spatial_reuse_value15_allowed =
        spatial_reuse_tlv.flags2().hesiga_spatial_reuse_value15_allowed;
    radio_request.spatial_reuse_request.srg_information_valid =
        spatial_reuse_tlv.flags2().srg_information_valid;
    radio_request.spatial_reuse_request.non_srg_offset_valid =
        spatial_reuse_tlv.flags2().non_srg_offset_valid;
    radio_request.spatial_reuse_request.psr_disallowed = spatial_reuse_tlv.flags2().psr_disallowed;
    radio_request.spatial_reuse_request.non_srg_obsspd_max_offset =
        spatial_reuse_tlv.non_srg_obsspd_max_offset();
    radio_request.spatial_reuse_request.srg_obsspd_min_offset =
        spatial_reuse_tlv.srg_obsspd_min_offset();
    radio_request.spatial_reuse_request.srg_obsspd_max_offset =
        spatial_reuse_tlv.srg_obsspd_max_offset();
    radio_request.spatial_reuse_request.srg_bss_color_bitmap =
        spatial_reuse_tlv.srg_bss_color_bitmap();
    radio_request.spatial_reuse_request.srg_partial_bssid_bitmap =
        spatial_reuse_tlv.srg_partial_bssid_bitmap();
    radio_request.spatial_reuse_request_received = true;

    LOG(DEBUG)
        << "Received BSS color params : " << radio_request.spatial_reuse_request.bss_color
        << " hesiga_spatial_reuse_value15_allowed : "
        << radio_request.spatial_reuse_request.hesiga_spatial_reuse_value15_allowed
        << " srg_information_valid : " << radio_request.spatial_reuse_request.srg_information_valid
        << " non_srg_offset_valid : " << radio_request.spatial_reuse_request.non_srg_offset_valid
        << " psr_disallowed : " << radio_request.spatial_reuse_request.psr_disallowed
        << " non_srg_obsspd_max_offset : "
        << radio_request.spatial_reuse_request.non_srg_obsspd_max_offset
        << " srg_obsspd_min_offset : " << radio_request.spatial_reuse_request.srg_obsspd_min_offset
        << " srg_obsspd_max_offset : " << radio_request.spatial_reuse_request.srg_obsspd_max_offset
        << " srg_bss_color_bitmap : " << radio_request.spatial_reuse_request.srg_bss_color_bitmap
        << " srg_partial_bssid_bitmap : "
        << radio_request.spatial_reuse_request.srg_partial_bssid_bitmap;

    return true;
}

ChannelSelectionTask::sSelectedChannel ChannelSelectionTask::select_next_channel(
    const sMacAddr &radio_mac,
    const AgentDB::sRadio::channel_preferences_map &controller_preferences)
{
    auto radio = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(DEBUG) << "Radio " << radio_mac << " does not exist on the db";
        return sSelectedChannel();
    }

    auto freq_type = radio->wifi_channel.get_freq_type();
    if (radio->wifi_channel.is_empty()) {
        LOG(WARNING) << "wifi channel is empty";
        freq_type = beerocks::FREQ_5G;
    } else {
        LOG(WARNING) << "freq_type: "
                     << beerocks::utils::convert_frequency_type_to_string(freq_type);
    }

    const auto current_primary = radio->wifi_channel.get_channel();

    const auto &radio_request        = m_pending_selection.requests[radio_mac];
    const auto &received_preferences = radio_request.controller_preferences;

    // The disabled subchannel bitmap of the request, if any. It applies to the selected channel,
    // and the primary channel cannot be disabled, so a channel it disables cannot be selected
    // as primary channel.
    const auto &eht_params = radio_request.eht_operation.eht_params;
    const uint16_t disabled_subchannel_bitmap =
        (radio_request.eht_operations_received && eht_params.disabled_subchannel_valid)
            ? eht_params.disabled_subchannel_bitmap
            : 0;

    // Check if the bitmap disables a 20MHz channel, given the 20MHz subchannels of the channel
    // it belongs to: bit 0 is the lowest subchannel.
    auto is_disabled_subchannel = [&](const std::vector<uint8_t> &subchannels, uint8_t subchannel) {
        const auto it = std::find(subchannels.begin(), subchannels.end(), subchannel);
        if (it == subchannels.end()) {
            return false;
        }
        const auto index = std::distance(subchannels.begin(), it);
        return index < 16 && (disabled_subchannel_bitmap & (1u << index));
    };

    // Rank of a primary channel, to choose between primary channels of a same preference
    // (and bandwidth): prefer keeping the current primary channel to avoid a needless primary
    // channel change, then a 6GHz Preferred Scanning Channel (PSC), which clients scan first.
    auto primary_channel_rank = [&](uint8_t primary) {
        if (primary == current_primary) {
            return 2;
        }
        if (son::wireless_utils::is_preferred_scanning_channel(primary, freq_type)) {
            return 1;
        }
        return 0;
    };

    auto find_best_beacon_channel =
        [&](const uint8_t channel, const beerocks::eWiFiBandwidth bandwidth,
            const uint8_t operating_class) -> std::pair<uint8_t, uint8_t> {
        const auto beacon_channels =
            son::wireless_utils::center_channel_to_beacon_channels(channel, bandwidth, freq_type);

        uint8_t best_bcn_pref     = 0;
        uint8_t best_bcn_chan     = 0;
        uint8_t best_bcn_op_class = 0;

        for (const auto beacon_channel : beacon_channels) {

            if (is_disabled_subchannel(beacon_channels, beacon_channel)) {
                LOG(DEBUG) << "Channel #" << int(beacon_channel)
                           << " is disabled by the disabled subchannel bitmap";
                continue;
            }

            // Get the 20Mhz operating class for the beacon channel
            const auto operating_class_20Mhz = son::wireless_utils::get_operating_class_by_channel(
                beerocks::WifiChannel(beacon_channel, freq_type, eWiFiBandwidth::BANDWIDTH_20));

            // Get the cumulative channel preference for the beacon channel.
            auto beacon_preference = get_cumulative_preference(
                radio, controller_preferences, operating_class_20Mhz, beacon_channel);
            if (beacon_preference == 0) {
                LOG(ERROR) << "Channel #" << beacon_channel << " in Class #"
                           << operating_class_20Mhz << " is non-operable";
            } else if (best_bcn_pref < beacon_preference ||
                       (best_bcn_pref == beacon_preference &&
                        primary_channel_rank(best_bcn_chan) <
                            primary_channel_rank(beacon_channel))) {
                // Set as the highest preference in the beacon channels, on a tie prefer
                // the higher ranked primary channel.
                best_bcn_pref     = beacon_preference;
                best_bcn_chan     = beacon_channel;
                best_bcn_op_class = operating_class_20Mhz;
            }
        }

        if (best_bcn_chan == 0) {
            // No operable beacon channel, let the caller fall back.
            return std::make_pair(uint8_t(0), uint8_t(0));
        }

        // Get the radio preference for the best beacon
        auto bcn_radio_pref = get_preference_for_channel(radio->channel_preferences,
                                                         best_bcn_op_class, best_bcn_chan);
        // Get the controller preference for the central channel
        auto bcn_controller_pref =
            get_preference_for_channel(controller_preferences, operating_class, channel);
        // Return the combination of the beacon's radio's preference with the primary's controller's preference.
        return std::make_pair(best_bcn_chan, (bcn_controller_pref + bcn_radio_pref));
    };

    sSelectedChannel best_channel = {};

    std::vector<std::pair<uint8_t, beerocks::eWiFiBandwidth>> op_class_bw_pairs;
    for (const auto &op_it : son::wireless_utils::operating_classes_list) {
        const auto op_class_num = op_it.first;
        const auto op_class_bw  = son::wireless_utils::get_bandwidth_from_op_class(op_class_num);
        const auto op_class_freq_type = son::wireless_utils::which_freq_op_cls(op_class_num);
        if (op_class_freq_type == freq_type) {
            if (freq_type == beerocks::FREQ_6G &&
                op_class_bw == beerocks::eWiFiBandwidth::BANDWIDTH_320) {
                constexpr auto bw1 = beerocks::eWiFiBandwidth::BANDWIDTH_320_1;
                constexpr auto bw2 = beerocks::eWiFiBandwidth::BANDWIDTH_320_2;
                op_class_bw_pairs.push_back({op_class_num, bw1});
                op_class_bw_pairs.push_back({op_class_num, bw2});
            } else {
                op_class_bw_pairs.push_back({op_class_num, op_class_bw});
            }
        }
    }

    // channels_list can still describe the previous grant. A frequency-range update carries the
    // new allowed set in AFC platform data before that list is refreshed, so consider it too.
    // Same gate as the preference report: 6 GHz Standard Power with a usable AFC grant.
    auto candidate_channels = radio->channels_list;
    std::unordered_set<uint8_t> afc_possible_channels;
    if (freq_type == beerocks::eFreqType::FREQ_6G &&
        afc_channel_preference::is_regulatory_applicable(radio) &&
        afc_channel_preference::read_possible_channels(radio, afc_possible_channels)) {
        AgentDB::sRadio::sChannelInfo channel_template{};
        for (const auto &existing : radio->channels_list) {
            if (!existing.second.supported_bw_list.empty()) {
                channel_template = existing.second;
                break;
            }
        }
        channel_template.dfs_state = beerocks_message::eDfsState::NOT_DFS;
        for (const auto channel : afc_possible_channels) {
            candidate_channels.emplace(channel, channel_template);
        }
    }

    for (const auto &channel_iter : candidate_channels) {
        const auto channel_number = channel_iter.first;
        const auto &channel_info  = channel_iter.second;

        if (channel_info.dfs_state == beerocks_message::eDfsState::UNAVAILABLE) {
            // Skipping UNAVAILABLE channels.
            continue;
        }

        std::unordered_set<beerocks::eWiFiBandwidth> supported_bws;
        for (auto &bw_info : channel_info.supported_bw_list) {
            const auto bw = bw_info.bandwidth;
            supported_bws.insert(bw);
        }

        for (const auto &op_class_bw_it : op_class_bw_pairs) {
            const auto operating_class = op_class_bw_it.first;
            const auto bandwidth       = op_class_bw_it.second;

            const bool bw_not_supported = (supported_bws.find(bandwidth) == supported_bws.end());
            if (bw_not_supported) {
                continue;
            }

            // The selected channel is always a 20MHz primary channel. Operating classes that
            // use center channels list the center channel instead, so look the preferences
            // up with that one.
            auto channel         = channel_number;
            auto opclass_channel = channel_number;
            if (son::wireless_utils::is_operating_class_using_central_channel(operating_class)) {
                opclass_channel = son::wireless_utils::get_center_channel(
                    channel_number, operating_class, bandwidth);
                if (!opclass_channel) {
                    LOG(WARNING) << "Couldn't find source channel " << channel_number
                                 << " for overlapping channels";
                    continue;
                }
            }

            const auto cumulative_preference = get_cumulative_preference(
                radio, received_preferences, operating_class, opclass_channel);
            if (cumulative_preference == 0) {
                // Either radio or controller preference is Non-Operable, skipping
                continue;
            }

            /** According to the MultiAP EasyMesh specifications R4 Appendix A.3.5
             * The Multi-AP Controller can indicate its preference for a specific primary channel
             * for a greater than 40 MHz (e.g., 80 MHz, 160 MHz) operation by including two
             * operating classes in the Channel Preference TLV, one for the larger bandwidth and 
             * one for the 20 MHz primary channel. For example, include opclass 128 with channel
             * numbers 58, 106, 122, 138, and 155 with preference values 1 (implying 42 is the
             * most preferred) and opclass 115 with channel numbers 36, 44, and 48 with
             * preferences 1 (implying 40 is the most preferred) to indicate to the Multi-AP
             * Agent that 80 MHz operation with channel number 40 as the Primary Channel is the
             * most preferred.
             *
             * This means that for bandwidths 80M & 160M we need to choose best beacon
             * channel according to 20M ranking. The same goes for 6GHz 40MHz (operating
             * class 132): it lists center channels too, so it does not tell the primary
             * channel either.
             * After we have found the best beacon we need to override the higher bandwidth's
             * preference score so that our higher bandwidth selected channel will be considered
             * the best primary channel.
             */
            //
            auto primary_preference = cumulative_preference;
            if (bandwidth >= eWiFiBandwidth::BANDWIDTH_80 ||
                son::wireless_utils::is_operating_class_using_central_channel(operating_class)) {
                LOG(INFO) << "[" << opclass_channel << "-" << operating_class << "("
                          << beerocks::utils::convert_bandwidth_to_string(bandwidth)
                          << ")] uses a beacon channel.";
                auto best_channel_pair =
                    find_best_beacon_channel(opclass_channel, bandwidth, operating_class);
                // Without an operable beacon channel (e.g. the controller marked the whole
                // 20MHz operating class non-operable to force a wider bandwidth), keep the
                // 20MHz channel this iteration started from.
                if (best_channel_pair.first != 0) {
                    channel            = best_channel_pair.first;
                    primary_preference = best_channel_pair.second;
                }
            }

            // Only select a channel that carries the bitmap in full, so that a request is
            // only declined when no candidate does.
            if (!son::wireless_utils::fits_disabled_subchannel_bitmap(
                    disabled_subchannel_bitmap, channel, bandwidth, freq_type)) {
                LOG(DEBUG) << "[" << int(channel) << "-" << int(operating_class) << "("
                           << beerocks::utils::convert_bandwidth_to_string(bandwidth)
                           << ")] does not satisfy disabled subchannel bitmap " << std::hex
                           << disabled_subchannel_bitmap << std::dec;
                continue;
            }

            LOG(INFO) << "[" << channel << "-" << operating_class << "("
                      << beerocks::utils::convert_bandwidth_to_string(bandwidth)
                      << ")] has a preference score of " << primary_preference;

            if (primary_preference < best_channel.preference_score) {
                // Found preference is lower then best, skip.
                continue;
            } else if (primary_preference == best_channel.preference_score) {
                // On a same preference, prefer a higher bandwidth.
                if (bandwidth < best_channel.bw) {
                    // Found bandwidth is lower than the best, skip.
                    continue;
                }
                // On a same preference and bandwidth, prefer the higher ranked primary channel.
                if (bandwidth == best_channel.bw &&
                    primary_channel_rank(channel) <= primary_channel_rank(best_channel.channel)) {
                    continue;
                }
            }

            LOG(INFO) << "[" << channel << "-" << operating_class << "("
                      << beerocks::utils::convert_bandwidth_to_string(bandwidth)
                      << ")] is the new Best-Channel";
            // Override selected channel
            best_channel.channel          = channel;
            best_channel.preference_score = primary_preference;
            best_channel.operating_class  = operating_class;
            best_channel.bw               = bandwidth;
            best_channel.dfs_state        = channel_info.dfs_state;
        }
    }

    if (best_channel.preference_score == 0) {
        LOG(ERROR) << "Could not find a suitable channel";
        return sSelectedChannel();
    }

    // Return our new selected channel.
    return best_channel;
}

bool ChannelSelectionTask::handle_on_demand_selection_request_extension_tlv(
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto beerocks_header = beerocks::message_com::parse_intel_vs_message(cmdu_rx);
    if (!beerocks_header) {
        LOG(ERROR) << "expecting beerocks_message::tlvVsOnDemandChannelSelection";
        return false;
    }

    auto on_demand_requests =
        beerocks_header->addClass<beerocks_message::tlvVsOnDemandChannelSelection>();
    if (!on_demand_requests) {
        LOG(ERROR) << "addClass beerocks_message::tlvVsOnDemandChannelSelection failed";
        return false;
    }

    const auto &radio_mac = on_demand_requests->radio_mac();
    const auto csa_count  = on_demand_requests->CSA_count();

    const auto pending_request_iter = m_pending_selection.requests.find(radio_mac);
    if (pending_request_iter == m_pending_selection.requests.end()) {
        LOG(ERROR) << "There is no pending Channel-Selection request that matches " << radio_mac;
        return false;
    }

    // Found the request
    auto &pending_request = pending_request_iter->second;

    LOG(INFO) << "Received an On-Demand Channel-Selection request with a CSA count of "
              << csa_count;

    // Force a channel switch
    if (pending_request.channel_switch_needed) {
        pending_request.outgoing_request.CSA_count = csa_count;
    }
    return true;
}

bool ChannelSelectionTask::send_channel_switch_request(
    const sMacAddr &radio_mac, const sIncomingChannelSelectionRequest &request)
{
    auto request_msg = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_HOSTAP_CHANNEL_SWITCH_ACS_START>(m_cmdu_tx);

    if (!request_msg) {
        LOG(ERROR) << "Failed to build message";
        return false;
    }

    request_msg->cs_params_valid() = request.channel_switch_needed;
    if (request.channel_switch_needed) {
        request_msg->cs_params().channel   = request.outgoing_request.channel;
        request_msg->cs_params().bandwidth = request.outgoing_request.bandwidth;
        request_msg->cs_params().csa_count = request.outgoing_request.CSA_count;

        if (request.outgoing_request.bandwidth >= beerocks::eWiFiBandwidth::BANDWIDTH_40) {

            // Because we want to switch to a bandwidth that is greater then 20Mhz,
            // We need to find the central frequancy and set it to the VHT param.
            const auto beacon_channel = request.outgoing_request.channel;
            const auto bandwidth      = request.outgoing_request.bandwidth;
            const auto freq_type      = request.outgoing_request.freq_type;
            request_msg->cs_params().vht_center_frequency =
                son::wireless_utils::get_vht_central_frequency(beacon_channel, bandwidth,
                                                               freq_type);

            if (request.outgoing_request.bandwidth == beerocks::eWiFiBandwidth::BANDWIDTH_40 &&
                request.outgoing_request.center != 0) {
                request_msg->cs_params().vht_center_frequency =
                    son::wireless_utils::channel_to_freq(request.outgoing_request.center,
                                                         request.outgoing_request.freq_type);
            }
        } else {
            request_msg->cs_params().vht_center_frequency = son::wireless_utils::channel_to_freq(
                request.outgoing_request.channel, request.outgoing_request.freq_type);
        }
    }

    request_msg->tx_limit()       = request.outgoing_request.tx_limit;
    request_msg->tx_limit_valid() = request.outgoing_request.tx_limit_valid;

    // Spatial reuse request params
    if (request.spatial_reuse_request_received) {
        request_msg->sr_params().bss_color = request.spatial_reuse_request.bss_color;
        request_msg->sr_params().hesiga_spatial_reuse_value15_allowed =
            request.spatial_reuse_request.hesiga_spatial_reuse_value15_allowed;
        request_msg->sr_params().srg_information_valid =
            request.spatial_reuse_request.srg_information_valid;
        request_msg->sr_params().non_srg_offset_valid =
            request.spatial_reuse_request.non_srg_offset_valid;
        request_msg->sr_params().psr_disallowed = request.spatial_reuse_request.psr_disallowed;
        request_msg->sr_params().non_srg_obsspd_max_offset =
            request.spatial_reuse_request.non_srg_obsspd_max_offset;
        request_msg->sr_params().srg_obsspd_min_offset =
            request.spatial_reuse_request.srg_obsspd_min_offset;
        request_msg->sr_params().srg_obsspd_max_offset =
            request.spatial_reuse_request.srg_obsspd_max_offset;
        request_msg->sr_params().srg_bss_color_bitmap =
            request.spatial_reuse_request.srg_bss_color_bitmap;
        request_msg->sr_params().srg_partial_bssid_bitmap =
            request.spatial_reuse_request.srg_partial_bssid_bitmap;
    }

    request_msg->spatial_reuse_valid() = request.spatial_reuse_request_received;

    // EHT Operation params
    if (request.eht_operations_received) {
        request_msg->eo_params().eht_operation_information_valid =
            request.eht_operation.eht_params.eht_operation_information_valid;
        request_msg->eo_params().disabled_subchannel_valid =
            request.eht_operation.eht_params.disabled_subchannel_valid;
        request_msg->eo_params().eht_default_pe_duration =
            request.eht_operation.eht_params.eht_default_pe_duration;
        request_msg->eo_params().group_addressed_bu_indication_limit =
            request.eht_operation.eht_params.group_addressed_bu_indication_limit;
        request_msg->eo_params().group_addressed_bu_indication_exponent =
            request.eht_operation.eht_params.group_addressed_bu_indication_exponent;
        request_msg->eo_params().basic_eht_mcs_and_nss_set =
            request.eht_operation.eht_params.basic_eht_mcs_and_nss_set;
        request_msg->eo_params().control = request.eht_operation.eht_params.control;
        request_msg->eo_params().ccfs0   = request.eht_operation.eht_params.ccfs0;
        request_msg->eo_params().ccfs1   = request.eht_operation.eht_params.ccfs1;
        request_msg->eo_params().disabled_subchannel_bitmap =
            request.eht_operation.eht_params.disabled_subchannel_bitmap;
    }

    request_msg->eht_operation_valid() = request.eht_operations_received;

    auto agent_fd = m_btl_ctx.get_agent_fd();
    if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "socket to Agent not found";
        return false;
    }

    auto action_header         = message_com::get_beerocks_header(m_cmdu_tx)->actionhdr();
    action_header->radio_mac() = radio_mac;

    LOG(DEBUG) << "Sending a CHANNEL_SWITCH request to radio " << radio_mac << " (band: "
               << beerocks::utils::convert_frequency_type_to_string(
                      request.outgoing_request.freq_type)
               << ") with the following paramenters:" << std::endl
               << "- Channel: " << request_msg->cs_params().channel << std::endl
               << "- Channel Switch Valid: " << (request_msg->cs_params_valid() ? "True" : "False")
               << std::endl
               << "- bandwidth: " << request_msg->cs_params().bandwidth << std::endl
               << "- CSA count: " << request_msg->cs_params().csa_count << std::endl
               << "- TX limit: " << (int)request_msg->tx_limit() << std::endl
               << "- TX limit valid: " << (request_msg->tx_limit_valid() ? "True" : "False")
               << std::endl
               << "- EHT Operations valid "
               << (request_msg->eht_operation_valid() ? "True" : "False");

    m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);
    return true;
}

bool ChannelSelectionTask::radio_scan_in_progress(eFreqType band)
{
    auto db = AgentDB::get();
    for (const auto radio : db->get_radios_list()) {
        if (!radio) {
            continue;
        }
        if (band != eFreqType::FREQ_UNKNOWN && radio->wifi_channel.get_freq_type() != band) {
            continue;
        }
        if (radio->statuses.channel_scan_in_progress) {
            return true;
        }
    }
    return false;
}

void ChannelSelectionTask::zwdfs_fsm()
{
    switch (m_zwdfs_state) {
    case eZwdfsState::NOT_RUNNING: {
        break;
    }
    case eZwdfsState::INIT_ZWDFS_FLOW: {
        m_retry_counter   = 0;
        m_next_retry_time = std::chrono::steady_clock::now();
        ZWDFS_FSM_MOVE_STATE(eZwdfsState::REQUEST_CHANNELS_LIST);
        break;
    }
    case eZwdfsState::REQUEST_CHANNELS_LIST: {

        // Wait between retries if needed
        if (std::chrono::steady_clock::now() < m_next_retry_time) {
            break;
        }

        // Block the begining of the flow if background scan is running on one of the radios.
        // 2.4G because it is forbidden to switch zwdfs antenna during scan.
        // 5G because we don't want the ZWDFS flow will switch channel on the primary 5G radio
        // while it is during a background scan.
        if (radio_scan_in_progress()) {
            break;
        }

        auto request = message_com::create_vs_message<
            beerocks_message::cACTION_BACKHAUL_CHANNELS_LIST_REQUEST>(m_cmdu_tx);
        if (!request) {
            LOG(ERROR) << "Failed to build message";
            break;
        }

        auto agent_fd = m_btl_ctx.get_agent_fd();
        if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
            LOG(DEBUG) << "socket to Agent not found";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        // Filling the radio mac. This is temporary the task will be moved to the agent (PPM-1680).
        auto db    = AgentDB::get();
        auto radio = db->radio(m_zwdfs_primary_radio_iface);
        if (!radio) {
            break;
        }
        auto action_header         = message_com::get_beerocks_header(m_cmdu_tx)->actionhdr();
        action_header->radio_mac() = radio->front.iface_mac;

        m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);

        constexpr uint8_t CHANNELS_LIST_RESPONSE_TIMEOUT_SEC = 3;

        m_zwdfs_fsm_timeout = std::chrono::steady_clock::now() +
                              std::chrono::seconds(CHANNELS_LIST_RESPONSE_TIMEOUT_SEC);

        ZWDFS_FSM_MOVE_STATE(eZwdfsState::WAIT_FOR_CHANNELS_LIST);
        break;
    }
    case eZwdfsState::WAIT_FOR_CHANNELS_LIST: {
        if (std::chrono::steady_clock::now() > m_zwdfs_fsm_timeout) {
            LOG(ERROR) << "Reached timeout waiting for channels list response";

            if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
                LOG(ERROR) << "Too many retries getting channels list response("
                           << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
                m_next_retry_time = std::chrono::steady_clock::now();
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
                break;
            }

            // Retry getting channels list response
            ++m_retry_counter;
            LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/"
                       << int(ZWDFS_FLOW_MAX_RETRIES) << ")";
            m_next_retry_time = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::REQUEST_CHANNELS_LIST);
            break;
        }
        break;
    }
    case eZwdfsState::CHOOSE_NEXT_BEST_CHANNEL: {
        m_selected_channel = select_best_usable_channel(m_zwdfs_primary_radio_iface);
        if (m_selected_channel.channel == 0) {
            LOG(ERROR) << "Error occurred on second best channel selection";
            if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
                LOG(ERROR) << "Too many retries when selecting best usable channel ("
                           << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
                m_next_retry_time = std::chrono::steady_clock::now();
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
                break;
            }

            // Retry REQUEST_CHANNELS_LIST
            ++m_retry_counter;
            LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/"
                       << int(ZWDFS_FLOW_MAX_RETRIES) << ")";
            m_next_retry_time = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::REQUEST_CHANNELS_LIST);
            break;
        }

        auto db = AgentDB::get();

        auto radio = db->radio(m_zwdfs_primary_radio_iface);
        if (!radio) {
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        // If there is a channel with better rank, but did not pass the ranking threshold, print
        // information about it.
        int32_t current_channel_rank = -1;
        for (const auto &channel_bw_info :
             radio->channels_list.at(radio->wifi_channel.get_channel()).supported_bw_list) {
            if (channel_bw_info.bandwidth == radio->wifi_channel.get_bandwidth()) {
                current_channel_rank = channel_bw_info.rank;
            }
        }

        // If current channel has invalid rank.
        if (current_channel_rank == -1) {
            LOG(DEBUG) << "Current channel rank not found! Ignoring rank_threshold_limit="
                       << db->device_conf.best_channel_rank_threshold
                       << " switching to the selected channel";
        } else if ((m_selected_channel.rank < current_channel_rank) &&
                   (uint32_t(current_channel_rank - m_selected_channel.rank) <
                    db->device_conf.best_channel_rank_threshold)) {
            // If current channel has valid rank and selected channel doesn't meet the threshold requirement,
            // no need to switch-channel
            LOG(INFO) << "Channel " << m_selected_channel.channel
                      << " with bw=" << m_selected_channel.bw
                      << " and dfs_state=" << m_selected_channel.dfs_state
                      << " has better rank than current channel, but did not pass the ranking "
                         "threshold="
                      << db->device_conf.best_channel_rank_threshold
                      << ", Current channel is selected.";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        // If current channel is the best channel - no need to switch-channel
        if (m_selected_channel.channel == radio->wifi_channel.get_channel() &&
            m_selected_channel.bw == radio->wifi_channel.get_bandwidth()) {
            LOG(DEBUG) << "Failsafe is already second best channel, abort ZWDFS flow";
            if (m_zwdfs_ant_in_use) {
                LOG(DEBUG) << "Release ZWDFS antenna in use";
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
            } else {
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            }
            break;
        }

        LOG(DEBUG) << "Selected Channel=" << m_selected_channel.channel << " dfs_state=" << [&]() {
            if (m_selected_channel.dfs_state == beerocks_message::eDfsState::NOT_DFS) {
                return "NOT_DFS";
            } else if (m_selected_channel.dfs_state == beerocks_message::eDfsState::AVAILABLE) {
                return "AVAILABLE";
            } else if (m_selected_channel.dfs_state == beerocks_message::eDfsState::USABLE) {
                return "USABLE";
            }
            return "Unknown_State";
        }();

        // If the second best channel is not a DFS or Available, we can skip ZWDFS CAC, and
        // switch the channel immediately on the primary 5G radio.
        if (m_selected_channel.dfs_state == beerocks_message::eDfsState::NOT_DFS ||
            m_selected_channel.dfs_state == beerocks_message::eDfsState::AVAILABLE) {
            LOG(WARNING) << "Better failsafe channel has been found, skip ZWDFS CAC, and switch "
                            "primary 5G radio immediately";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::SWITCH_CHANNEL_PRIMARY_RADIO);
            break;
        }

        ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST);
        break;
    }
    case eZwdfsState::ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST: {

        // Wait between retries if needed
        if (std::chrono::steady_clock::now() < m_next_retry_time) {
            break;
        }

        // Stop ZWDFS flow from doing CAC if a background scan has started before we switch the
        // ZWDFS antenna. Since at the time when the background scan will be over, the selected
        // channel might not be relevant anymore, the FSM will start over and jum to the initial
        // state which query the updated channel info from the AP.
        if (!m_zwdfs_ap_enabled) {
            LOG(ERROR) << "ZW-DFS antenna interface is down. Unable to switch to DFS channel "
                          "using ZW-DFS. Aborting flow.";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        auto radio = AgentDB::get()->radio(m_zwdfs_primary_radio_iface);
        if (!radio) {
            break;
        }

        auto freq_type = radio->wifi_channel.get_freq_type();
        if (radio->wifi_channel.get_freq_type() != beerocks::eFreqType::FREQ_5G) {
            LOG(ERROR) << "On ZWDFS request the frequency "
                       << beerocks::utils::convert_frequency_type_to_string(freq_type)
                       << " must be 5G";
        }

        if (radio_scan_in_progress(radio->wifi_channel.get_freq_type())) {
            LOG(INFO) << "Pause ZWDFS flow until background scan is finished";
            break;
        }

        auto agent_fd = m_btl_ctx.get_agent_fd();
        if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
            LOG(DEBUG) << "socket to Agent not found";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        auto request = message_com::create_vs_message<
            beerocks_message::cACTION_BACKHAUL_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST>(m_cmdu_tx);
        if (!request) {
            LOG(ERROR) << "Failed to build message";
            break;
        }

        request->ant_switch_on() = true;
        request->channel()       = m_selected_channel.channel;
        request->bandwidth()     = m_selected_channel.bw;

        auto center_channel = son::wireless_utils::channels_table_5g.at(request->channel())
                                  .at(request->bandwidth())
                                  .center_channel;

        request->center_frequency() =
            son::wireless_utils::channel_to_freq(center_channel, beerocks::eFreqType::FREQ_5G);

        LOG(DEBUG) << "Sending ZWDFS_ANT_CHANNEL_SWITCH_REQUEST on, channel="
                   << m_selected_channel.channel << ", bw="
                   << beerocks::utils::convert_bandwidth_to_string(m_selected_channel.bw);

        m_zwdfs_ant_in_use = true;
        m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);

        constexpr uint8_t CAC_STARTED_TIMEOUT_SEC = 10;
        m_zwdfs_fsm_timeout =
            std::chrono::steady_clock::now() + std::chrono::seconds(CAC_STARTED_TIMEOUT_SEC);

        ZWDFS_FSM_MOVE_STATE(eZwdfsState::WAIT_FOR_ZWDFS_CAC_STARTED);
        break;
    }
    case eZwdfsState::WAIT_FOR_ZWDFS_CAC_STARTED: {
        if (std::chrono::steady_clock::now() > m_zwdfs_fsm_timeout) {
            LOG(ERROR) << "Reached timeout waiting for CAC-STARTED notification!";

            if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
                LOG(ERROR) << "Too many retries waiting for CAC-STARTED ("
                           << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
                m_next_retry_time = std::chrono::steady_clock::now();
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
                break;
            }

            // Retry ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST
            ++m_retry_counter;
            LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/"
                       << int(ZWDFS_FLOW_MAX_RETRIES) << ")";
            m_next_retry_time = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST);
            break;
        }
        break;
    }
    case eZwdfsState::WAIT_FOR_ZWDFS_CAC_COMPLETED: {
        if (std::chrono::steady_clock::now() > m_zwdfs_fsm_timeout) {
            LOG(ERROR) << "Reached timeout waiting for CAC-COMPLETED notification!";

            if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
                LOG(ERROR) << "Too many retries waiting for CAC_COMPLETED ("
                           << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
                m_next_retry_time = std::chrono::steady_clock::now();
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
                break;
            }

            // Retry ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST
            ++m_retry_counter;
            LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/"
                       << int(ZWDFS_FLOW_MAX_RETRIES) << ")";
            m_next_retry_time = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_SET_CHANNEL_REQUEST);
            break;
        }
        auto db = AgentDB::get();

        auto cac_remaining_sec = std::chrono::duration_cast<std::chrono::seconds>(
                                     m_zwdfs_fsm_timeout - std::chrono::steady_clock::now())
                                     .count();
        db->statuses.zwdfs_cac_remaining_time_sec = cac_remaining_sec;

        break;
    }
    case eZwdfsState::SWITCH_CHANNEL_PRIMARY_RADIO: {

        // Wait between retries if needed
        if (std::chrono::steady_clock::now() < m_next_retry_time) {
            break;
        }

        // Filling the radio mac. This is temporary the task will be moved to the agent (PPM-1680).
        auto db    = AgentDB::get();
        auto radio = db->radio(m_zwdfs_primary_radio_iface);
        if (!radio) {
            break;
        }

        auto freq_type = radio->wifi_channel.get_freq_type();
        if (freq_type != beerocks::eFreqType::FREQ_5G) {
            LOG(ERROR) << "On ZWDFS the frequency "
                       << beerocks::utils::convert_frequency_type_to_string(freq_type)
                       << " must be 5G";
        }

        auto request = message_com::create_vs_message<
            beerocks_message::cACTION_BACKHAUL_HOSTAP_CHANNEL_SWITCH_ACS_START>(m_cmdu_tx);
        if (!request) {
            LOG(ERROR) << "Failed to build message";
            break;
        }

        request->cs_params_valid()     = true;
        request->cs_params().channel   = m_selected_channel.channel;
        request->cs_params().bandwidth = m_selected_channel.bw;

        // At this point the selected channel is validated to be the the channels table, so
        // using '.at()' is safe.
        auto center_channel = son::wireless_utils::channels_table_5g.at(m_selected_channel.channel)
                                  .at(m_selected_channel.bw)
                                  .center_channel;

        request->cs_params().vht_center_frequency =
            son::wireless_utils::channel_to_freq(center_channel, beerocks::eFreqType::FREQ_5G);

        auto agent_fd = m_btl_ctx.get_agent_fd();
        if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
            LOG(DEBUG) << "socket to Agent not found";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
            break;
        }

        auto action_header         = message_com::get_beerocks_header(m_cmdu_tx)->actionhdr();
        action_header->radio_mac() = radio->front.iface_mac;

        m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);

        constexpr uint8_t SWITCH_CHANNEL_PRIMARY_RADIO_TIMEOUT_SEC = 3;
        m_zwdfs_fsm_timeout = std::chrono::steady_clock::now() +
                              std::chrono::seconds(SWITCH_CHANNEL_PRIMARY_RADIO_TIMEOUT_SEC);

        ZWDFS_FSM_MOVE_STATE(eZwdfsState::WAIT_FOR_PRIMARY_RADIO_CSA_NOTIFICATION);
        break;
    }
    case eZwdfsState::WAIT_FOR_PRIMARY_RADIO_CSA_NOTIFICATION: {
        if (std::chrono::steady_clock::now() > m_zwdfs_fsm_timeout) {
            LOG(ERROR) << "Reached timeout waiting for PRIMARY_RADIO_CSA notification!";
            if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
                LOG(ERROR) << "Too many retries waiting for PRIMARY_RADIO_CSA_NOTIFICATION ("
                           << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
                m_next_retry_time = std::chrono::steady_clock::now();
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
                break;
            }

            // Retry SWITCH_CHANNEL_PRIMARY_RADIO
            ++m_retry_counter;
            LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/"
                       << int(ZWDFS_FLOW_MAX_RETRIES) << ")";
            m_next_retry_time = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::SWITCH_CHANNEL_PRIMARY_RADIO);
            break;
        }
        break;
    }
    case eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST: {

        // Wait between retries if needed
        if (std::chrono::steady_clock::now() < m_next_retry_time) {
            break;
        }

        // The task is always started in switch-antenna off state to release
        // the antenna on startup in case of recovery from a crash of the agent,
        // but we must not touch the antenna at all if the feature is not enabled
        // in configuration - not to interfere in case external daemon manages
        // the feature.
        // Skip this case if the feature is disabled and move directly to not-running.
        auto db = AgentDB::get();
        if (!utils::compare_zwdfs_flag(db->device_conf.zwdfs_flag, beerocks::eZWDFS_flags::ALL)) {
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        // Block switching back 2.4G antenna if its radio is during background scan.
        if (radio_scan_in_progress(eFreqType::FREQ_24G)) {
            break;
        }

        // Block switching back 2.4G antenna while the ZW-DFS interface is down.
        if (!m_zwdfs_ap_enabled) {
            break;
        }

        LOG(DEBUG) << "Sending ZWDFS antenna switch off request";
        auto agent_fd = m_btl_ctx.get_agent_fd();
        if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
            LOG(DEBUG) << "socket to Agent not found";
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
            break;
        }

        auto request = message_com::create_vs_message<
            beerocks_message::cACTION_BACKHAUL_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST>(m_cmdu_tx);
        if (!request) {
            LOG(ERROR) << "Failed to build message";
            break;
        }

        request->ant_switch_on() = false;

        m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);

        constexpr uint8_t ZWDFS_SWITCH_ANT_OFF_RESPONSE_SEC = 3;

        m_zwdfs_fsm_timeout = std::chrono::steady_clock::now() +
                              std::chrono::seconds(ZWDFS_SWITCH_ANT_OFF_RESPONSE_SEC);

        ZWDFS_FSM_MOVE_STATE(eZwdfsState::WAIT_FOR_ZWDFS_SWITCH_ANT_OFF_RESPONSE);
        break;
    }
    case eZwdfsState::WAIT_FOR_ZWDFS_SWITCH_ANT_OFF_RESPONSE: {
        if (std::chrono::steady_clock::now() > m_zwdfs_fsm_timeout) {
            LOG(ERROR) << "Reached timeout waiting for ZWDFS_SWITCH_ANT_OFF response!";

            if (m_retry_counter >= ZWDFS_FLOW_MAX_RETRIES) {
                LOG(ERROR) << "Too many retries switching off zwdfs antenna ("
                           << int(ZWDFS_FLOW_MAX_RETRIES) << "), aborting.";
                m_next_retry_time = std::chrono::steady_clock::now();
                ZWDFS_FSM_MOVE_STATE(eZwdfsState::NOT_RUNNING);
                break;
            }

            // Retry ZWDFS_SWITCH_ANT_OFF_REQUEST
            ++m_retry_counter;
            LOG(DEBUG) << "zw-dfs flow retry (" << m_retry_counter << "/"
                       << int(ZWDFS_FLOW_MAX_RETRIES) << ")";
            m_next_retry_time = std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(ZWDFS_FLOW_DELAY_BETWEEN_RETRIES_MSEC);
            ZWDFS_FSM_MOVE_STATE(eZwdfsState::ZWDFS_SWITCH_ANT_OFF_REQUEST);
            break;
        }
        break;
    }
    default:
        break;
    }
}

ChannelSelectionTask::sSelectedChannel
ChannelSelectionTask::select_best_usable_channel(const std::string &front_radio_iface)
{
    auto db = AgentDB::get();

    sSelectedChannel selected_channel = {};

    auto radio = db->radio(front_radio_iface);
    if (!radio) {
        return sSelectedChannel();
    }

    int32_t best_rank = -1;

    // Initialize the best channel to the current channel, and add the ranking threshold
    // so only channel that has a better rank than the current channel (with threshold),
    // could be selected.
    for (const auto &channel_bw_info :
         radio->channels_list.at(radio->wifi_channel.get_channel()).supported_bw_list) {
        if (channel_bw_info.bandwidth == radio->wifi_channel.get_bandwidth()) {
            best_rank                = channel_bw_info.rank;
            selected_channel.channel = radio->wifi_channel.get_channel();
            selected_channel.bw      = channel_bw_info.bandwidth;
            selected_channel.dfs_state =
                radio->channels_list.at(radio->wifi_channel.get_channel()).dfs_state;
            selected_channel.rank = channel_bw_info.rank;
            break;
        }
    }

    if (best_rank == -1) {
        LOG(DEBUG) << "Current channel rank not found! Setting `current rank` as worst rank "
                      "and searching for any other channel";
        best_rank = INT32_MAX;
    }

    for (const auto &channel_info_pair : radio->channels_list) {
        uint8_t channel = channel_info_pair.first;
        auto dfs_state  = channel_info_pair.second.dfs_state;
        if (dfs_state == beerocks_message::eDfsState::UNAVAILABLE) {
            continue;
        }
        for (const auto &supported_bw : channel_info_pair.second.supported_bw_list) {

            if (supported_bw.rank == -1) {
                continue;
            }

            // Low rank is better.
            if (supported_bw.rank > best_rank) {
                continue;
            }

            // Prefer higher bandwidth with a same ranking.
            if (supported_bw.rank == best_rank && supported_bw.bandwidth < selected_channel.bw) {
                continue;
            }

            bool update_best_channel = false;

            auto filter_channel_bw_with_unavailable_overlapping_channel = [&]() {
                auto overlapping_beacon_channels =
                    son::wireless_utils::get_overlapping_5g_beacon_channels(channel,
                                                                            supported_bw.bandwidth);

                // Ignore if one of beacon channels is unavailable.
                for (const auto overlap_ch : overlapping_beacon_channels) {
                    auto overlap_channel_info_it = radio->channels_list.find(overlap_ch);
                    if (overlap_channel_info_it == radio->channels_list.end()) {
                        LOG(ERROR)
                            << "Channel " << channel << " supprots bw="
                            << beerocks::utils::convert_bandwidth_to_string(supported_bw.bandwidth)
                            << " but beacon channel=" << int(overlap_ch) << " is not supported!";

                        return false;
                    }

                    auto overlapping_channel_dfs_state = overlap_channel_info_it->second.dfs_state;
                    if (overlapping_channel_dfs_state == beerocks_message::eDfsState::UNAVAILABLE) {
                        return true;
                    }

                    // If get here the switch to the channel is possible. Need to update the dfs
                    // to the worst according to that order:
                    static const std::map<beerocks_message::eDfsState, uint8_t> dfs_state_order = {
                        {beerocks_message::eDfsState::NOT_DFS, 0},
                        {beerocks_message::eDfsState::AVAILABLE, 1},
                        {beerocks_message::eDfsState::USABLE, 2},
                    };

                    if (dfs_state_order.at(overlapping_channel_dfs_state) >
                        dfs_state_order.at(dfs_state)) {
                        dfs_state = overlapping_channel_dfs_state;
                    }
                }
                update_best_channel = true;
                return true;
            };

            switch (supported_bw.bandwidth) {
            case beerocks::BANDWIDTH_20: {
                update_best_channel = true;
                break;
            }
            case beerocks::BANDWIDTH_40:
            case beerocks::BANDWIDTH_80:
            case beerocks::BANDWIDTH_160: {
                // The function updates 'update_best_channel' value.
                if (!filter_channel_bw_with_unavailable_overlapping_channel()) {
                    return sSelectedChannel();
                }
                break;
            }
            default:
                break;
            }

            if (!update_best_channel) {
                continue;
            }

            best_rank                  = supported_bw.rank;
            selected_channel.channel   = channel;
            selected_channel.bw        = supported_bw.bandwidth;
            selected_channel.dfs_state = dfs_state;
            selected_channel.rank      = best_rank;
        }
    }

    return selected_channel;
}

bool ChannelSelectionTask::initialize_zwdfs_interface_name()
{
    if (!m_zwdfs_iface.empty()) {
        return true;
    }

    auto db = AgentDB::get();

    const auto &configured_radios_list = db->device_conf.front_radio.config;

    for (const auto &radio_conf_pair : configured_radios_list) {
        auto &radio_iface_name = radio_conf_pair.first;

        auto radio = db->radio(radio_iface_name);
        if (!radio) {
            continue;
        }

        if (radio->front.zwdfs) {
            m_zwdfs_iface = radio->front.iface_name;
            return true;
        }
    }
    return false;
}

bool ChannelSelectionTask::is_waiting_for_csa_notification(const sMacAddr radio_mac)
{
    auto req_it = m_pending_selection.requests.find(radio_mac);
    if (req_it != m_pending_selection.requests.end() &&
        req_it->second.chan_sel_state == eRadioChanSwitchState::ACS_SENT) {

        // channel selection task was waiting for an CSA notification;
        // regardless if it is a CSA_ERROR or CSA_NOTIFICATION, move the state variable towards
        // the end of channel selection logic
        // operating channel report will contain 'previous channel' if CSA_ERROR and 'new channel' if CSA_NOTIFICATION
        req_it->second.chan_sel_state = eRadioChanSwitchState::CSA_NOTIF_RECEIVED;
        if (pending_operating_channel_report()) {
            send_operating_channel_report_if_ready();
        }
        return true;
    }
    return false;
}

void ChannelSelectionTask::send_operating_channel_report_if_ready()
{
    if (!m_pending_selection.mid) {
        return;
    }
    std::size_t count_ready = std::count_if(
        m_pending_selection.requests.begin(), m_pending_selection.requests.end(),
        [&](const std::pair<sMacAddr, sIncomingChannelSelectionRequest> &it) {
            return (it.second.chan_sel_state == eRadioChanSwitchState::CSA_NOTIF_RECEIVED) ||
                   (it.second.chan_sel_state == eRadioChanSwitchState::NO_CHANNEL_SWITCH);
        });

    bool ready   = (count_ready == m_pending_selection.requests.size());
    bool timeout = std::chrono::steady_clock::now() >
                   m_pending_selection.last_chan_sel + timeout_op_chan_rep_on_chan_sel;

    if (!ready && !timeout) {
        return;
    }

    send_operating_channel_report(beerocks::net::network_utils::ZERO_MAC);

    // reset context
    m_pending_selection.mid = 0;
    for (auto &it : m_pending_selection.requests) {
        it.second.chan_sel_state = eRadioChanSwitchState::INVALID;
    }
}

bool ChannelSelectionTask::send_operating_channel_report(const sMacAddr &radio_mac)
{
    auto db = AgentDB::get();

    // build and send operating channel report message
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::OPERATING_CHANNEL_REPORT_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type OPERATING_CHANNEL_REPORT_MESSAGE, has failed";
        return false;
    }

    std::vector<sMacAddr> radio_list;
    if (radio_mac == beerocks::net::network_utils::ZERO_MAC) {
        for (const auto radio : db->get_radios_list()) {
            radio_list.push_back(radio->front.iface_mac);
        }
        LOG(DEBUG) << "OPERATING_CHANNEL_REPORT message mid[" << std::hex << m_pending_selection.mid
                   << "]";
    } else {
        LOG(DEBUG) << "unsolicited OPERATING_CHANNEL_REPORT message";
        radio_list.push_back(radio_mac);
    }

    for (auto radio : radio_list) {
        if (!tlvf_utils::create_operating_channel_report(m_cmdu_tx, radio)) {
            LOG(ERROR) << "Failed adding Operating Channel Report TLV";
            return false;
        }

        if (m_pending_selection.requests.find(radio) != m_pending_selection.requests.end()) {
            add_eht_operations_tlv(m_cmdu_tx, radio,
                                   m_pending_selection.requests[radio].eht_operation, true);
        }
    }

    if (db->controller_info.bridge_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(ERROR) << "Controller MAC unknown.";
        return false;
    }

    return m_btl_ctx.send_cmdu_to_broker(m_cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);
}

bool ChannelSelectionTask::build_acs_list(const sMacAddr &radio_mac,
                                          const sIncomingChannelSelectionRequest &radio_request)
{
    auto radio = AgentDB::get()->get_radio_by_mac(radio_mac);
    if (!radio) {
        LOG(ERROR) << "Radio " << radio_mac << " does not exist on the db";
        return false;
    }

    auto &acs_list = m_acs_list[radio_mac];

    for (const auto &preference : radio_request.controller_preferences) {
        const auto &operating_class_info          = preference.first;
        const auto &operating_class_channels_list = preference.second;
        auto opclass                              = operating_class_info.operating_class;

        if (operating_class_info.flags.preference == 0) {
            if (operating_class_channels_list.empty()) {
                auto opclass_it = son::wireless_utils::operating_classes_list.find(opclass);
                if (opclass_it == son::wireless_utils::operating_classes_list.end()) {
                    return false;
                }
                std::copy(opclass_it->second.channels.begin(), opclass_it->second.channels.end(),
                          std::back_inserter(acs_list[opclass]));
            } else {
                std::copy(operating_class_channels_list.begin(),
                          operating_class_channels_list.end(),
                          std::back_inserter(acs_list[opclass]));
            }
        }
    }

    return true;
}

bool ChannelSelectionTask::send_acs_list_to_platform(const sMacAddr &radio_mac)
{
    auto acs_list_it = m_acs_list.find(radio_mac);
    if (acs_list_it == m_acs_list.end()) {
        LOG(ERROR) << "No ACS list for radio " << radio_mac;
        return false;
    }
    const auto &acs_list = acs_list_it->second;
    if (acs_list.empty()) {
        LOG(INFO) << "Empty ACS list";
    }

    auto request =
        message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_PLATFORM_ACS>(m_cmdu_tx);
    if (!request) {
        LOG(ERROR) << "Failed to build message";
        return false;
    }

    auto acs_params = request->create_acs_params();
    if (!acs_params) {
        LOG(ERROR) << "Failed to create ACS params";
        return false;
    }

    for (auto p = std::make_pair(acs_list.begin(), 0); p.first != acs_list.end();
         ++p.first, ++p.second) {
        auto exclude_list = acs_params->create_acs_list();
        if (!exclude_list) {
            LOG(ERROR) << "Failed to create exclude list";
            return false;
        }

        if (!exclude_list->alloc_exclude_channels(p.first->second.size())) {
            LOG(ERROR) << "Failed to allocate exclude list";
            return false;
        }

        if (!acs_params->add_acs_list(exclude_list)) {
            LOG(ERROR) << "Failed to add exclude list";
            return false;
        }

        auto operating_class_list_entry_tuple = acs_params->acs_list(p.second);
        if (!std::get<0>(operating_class_list_entry_tuple)) {
            LOG(ERROR) << "Failed to get ACS list";
            return false;
        }

        auto &operating_class_list_entry = std::get<1>(operating_class_list_entry_tuple);

        operating_class_list_entry.opclass() = p.first->first;

        for (size_t i = 0; i < p.first->second.size(); ++i) {
            *operating_class_list_entry.exclude_channels(i) = p.first->second.at(i);
        }
    }

    if (!request->add_acs_params(acs_params)) {
        LOG(ERROR) << "Failed to add ACS params";
        return false;
    }

    auto agent_fd = m_btl_ctx.get_agent_fd();
    if (agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Socket to Agent not found";
        return false;
    }

    auto action_header         = message_com::get_beerocks_header(m_cmdu_tx)->actionhdr();
    action_header->radio_mac() = radio_mac;

    m_btl_ctx.send_cmdu(agent_fd, m_cmdu_tx);
    return true;
}

bool ChannelSelectionTask::add_eht_operations_tlv(ieee1905_1::CmduMessageTx &cmdu_tx,
                                                  const sMacAddr &ruid,
                                                  sEhtOperParams &request_info, bool clear_config)
{
    if (!request_info.eht_params.eht_operation_information_valid &&
        !request_info.eht_params.disabled_subchannel_valid) {
        LOG(INFO) << "EHT Operations TLV not needed";
        return true;
    }
    auto eht_operation_tlv = cmdu_tx.addClass<wfa_map::tlvEHTOperations>();
    if (!eht_operation_tlv) {
        LOG(ERROR) << "addClass wfa_map::tlvEHTOperations has failed";
        return false;
    }

    auto eht_operations_radio = eht_operation_tlv->create_radio_entries();
    if (!eht_operations_radio) {
        LOG(ERROR) << "Failed creating eht_operations_radio";
        return false;
    }
    eht_operations_radio->ruid() = ruid;

    LOG(DEBUG) << "Adding BSS " << request_info.bssid << " to radio " << ruid;

    auto eht_operations_bss = eht_operations_radio->create_bss_entries();
    if (!eht_operations_bss) {
        LOG(ERROR) << "Failed creating eht_operations_bss";
        return false;
    }

    eht_operations_bss->bssid() = request_info.bssid;
    eht_operations_bss->flags().eht_operation_information_valid =
        request_info.eht_params.eht_operation_information_valid;
    eht_operations_bss->flags().disabled_subchannel_valid =
        request_info.eht_params.disabled_subchannel_valid;
    eht_operations_bss->disabled_subchannel_bitmap() =
        request_info.eht_params.disabled_subchannel_bitmap;

    if (!eht_operations_radio->add_bss_entries(std::move(eht_operations_bss))) {
        LOG(ERROR) << "Failed adding BSS entry in eht operation TLV for bssid "
                   << request_info.bssid;
        return false;
    }
    if (!eht_operation_tlv->add_radio_entries(std::move(eht_operations_radio))) {
        LOG(ERROR) << "Failed adding Radio entry in eht operation TLV for mac " << ruid;
        return false;
    }

    /**
     * only add EHTOperations TLV to Channel Selection Response and Operating Channel Report
     * if EHTOperations TLV was present in Channel Selection Request
     * the last packet where we want to add the TLV should call with clear_config(true)
     * subsequent calls to the function will not add the TLV to the cmdu_tx
     */
    if (clear_config) {
        request_info.bssid                                      = net::network_utils::ZERO_MAC;
        request_info.eht_params.eht_operation_information_valid = false;
        request_info.eht_params.disabled_subchannel_valid       = false;
    }
    return true;
}

} // namespace beerocks
