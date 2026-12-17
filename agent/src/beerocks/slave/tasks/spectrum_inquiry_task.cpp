/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "spectrum_inquiry_task.h"
#include "../afc_channel_preference.h"

#include <bcl/beerocks_string_utils.h>
#include <bcl/network/network_utils.h>
#include <beerocks/tlvf/beerocks_message_backhaul.h>
#include <easylogging++.h>

#include <backhaul_manager/backhaul_manager.h>

#include <algorithm>

namespace beerocks {
namespace {

/**
 * @brief Split a comma-separated PossibleChannels string into channel numbers.
 *
 * Empty tokens (for example from ",," or a trailing comma) are skipped.
 *
 * @param[in] possible_channels_str Comma-separated channel list, e.g. "5,21,37".
 * @param[out] channels Parsed channel numbers. Cleared first.
 * @return true if at least one channel was parsed, false otherwise.
 */
bool parse_possible_channels_list(const std::string &possible_channels_str,
                                  std::unordered_set<uint8_t> &channels)
{
    channels.clear();
    for (const auto &chan_str : beerocks::string_utils::str_split(possible_channels_str, ',')) {
        if (chan_str.empty()) {
            continue;
        }
        channels.insert(static_cast<uint8_t>(beerocks::string_utils::stoi(chan_str)));
    }
    return !channels.empty();
}

} // namespace

SpectrumInquiryTask::SpectrumInquiryTask(BackhaulManager &btl_ctx,
                                         ieee1905_1::CmduMessageTx &cmdu_tx)
    : Task(eTaskType::SPECTRUM_INQUIRY), m_btl_ctx(btl_ctx), m_cmdu_tx(cmdu_tx)
{
}

void SpectrumInquiryTask::work()
{
    std::vector<sMacAddr> radios_to_report;
    {
        auto db = AgentDB::get();
        const bool onboarded =
            db->statuses.ap_autoconfiguration_completed &&
            db->controller_info.bridge_mac != beerocks::net::network_utils::ZERO_MAC;
        if (onboarded == m_onboarded) {
            return;
        }
        m_onboarded = onboarded;
        if (!onboarded || db->afc_available_spectrum_request.empty() ||
            db->afc_available_spectrum_response.empty()) {
            return;
        }

        for (const auto &platform_data : db->afc_radio_platform_data) {
            if (platform_data.second.data_valid) {
                radios_to_report.push_back(platform_data.first);
            }
        }
    }

    // A (new) controller has no record of the last inquiry, so replay it (EasyMesh 8.2.5).
    // A Channel Preference Query may have overwritten channel_preferences in the meantime.
    LOG(INFO) << "Agent onboarded, re-sending the last Available Spectrum Inquiry";
    for (const auto &radio_mac : radios_to_report) {
        afc_channel_preference::build_inquiry_preferences(radio_mac);
    }
    create_available_spectrum_inquiry_message(radios_to_report);
}

bool SpectrumInquiryTask::handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                                      const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                                      std::shared_ptr<beerocks_header> beerocks_header)
{
    (void)cmdu_rx;
    (void)iface_index;
    (void)dst_mac;
    (void)src_mac;
    (void)fd;

    if (!beerocks_header || beerocks_header->action() != beerocks_message::ACTION_BACKHAUL) {
        return false;
    }

    if (beerocks_header->action_op() != beerocks_message::ACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION) {
        return false;
    }

    auto notification =
        beerocks_header->addClass<beerocks_message::cACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION>();
    if (!notification) {
        LOG(ERROR) << "addClass ACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION failed";
        return false;
    }

    return handle_afc_update_notification(*notification, beerocks_header->actionhdr()->radio_mac());
}

bool SpectrumInquiryTask::handle_afc_update_notification(
    beerocks_message::cACTION_BACKHAUL_AFC_UPDATE_NOTIFICATION &notification,
    const sMacAddr &radio_mac)
{
    LOG(INFO) << "AFC update notification received for radio " << radio_mac
              << ", preparing AVAILABLE_SPECTRUM_INQUIRY_MESSAGE";

    auto db = AgentDB::get();

    const auto inquiry_request  = notification.inquiry_request_str();
    const auto inquiry_response = notification.inquiry_response_str();

    if (inquiry_request.empty() || inquiry_response.empty()) {
        LOG(ERROR) << "AFC update notification missing inquiry request/response payload";
        return false;
    }

    db->afc_available_spectrum_request  = inquiry_request;
    db->afc_available_spectrum_response = inquiry_response;

    if (notification.grant_successful()) {
        db->afc_spectrum_update_completed = true;
        LOG(INFO) << "AFC spectrum update completed with successful grant";
    } else {
        db->afc_spectrum_update_completed = false;
        LOG(WARNING) << "AFC update received but grant is not successful; "
                        "optional inquiry Channel Preference TLVs will not be applied";
    }

    auto &radio_platform_data                 = db->afc_radio_platform_data[radio_mac];
    radio_platform_data.data_valid            = true;
    radio_platform_data.regulatory_applicable = notification.regulatory_applicable() != 0;
    radio_platform_data.possible_channels.clear();

    const auto possible_channels_str = notification.possible_channels_str();
    if (!possible_channels_str.empty()) {
        parse_possible_channels_list(possible_channels_str, radio_platform_data.possible_channels);
    }

    // EasyMesh 8.2.5 / 17.1.67: optional Channel Preference TLV in the inquiry uses
    // reason 0xD (change due to Available Spectrum Inquiry).
    afc_channel_preference::build_inquiry_preferences(radio_mac);

    if (!m_onboarded) {
        LOG(INFO) << "Agent is not onboarded yet, Available Spectrum Inquiry will be sent once "
                     "it is";
        return true;
    }

    return create_available_spectrum_inquiry_message({radio_mac});
}

bool SpectrumInquiryTask::create_available_spectrum_inquiry_message(
    const std::vector<sMacAddr> &radios)
{
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::AVAILABLE_SPECTRUM_INQUIRY_MESSAGE)) {
        LOG(ERROR) << "Failed to create AVAILABLE_SPECTRUM_INQUIRY_MESSAGE";
        return false;
    }

    if (!prepare_available_spectrum_inquiry_message(radios)) {
        LOG(ERROR) << "AVAILABLE_SPECTRUM_INQUIRY_MESSAGE filling has failed";
        return false;
    }

    LOG(INFO) << "Sending AVAILABLE_SPECTRUM_INQUIRY_MESSAGE to controller";

    auto db = AgentDB::get();
    if (db->controller_info.bridge_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(ERROR) << "Controller MAC unknown.";
        return false;
    }

    return m_btl_ctx.send_cmdu_to_broker(m_cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);
}

bool SpectrumInquiryTask::prepare_available_spectrum_inquiry_message(
    const std::vector<sMacAddr> &radios)
{
    // TLVs required by EasyMesh §17.1.67 / §17.2.104 / §17.2.105 (exactly one request + response).
    auto db = AgentDB::get();

    auto request_tlv = m_cmdu_tx.addClass<wfa_map::tlvAvailableSpectrumInquiryRequest>();
    if (!request_tlv) {
        LOG(ERROR) << "Failed to get tlvAvailableSpectrumInquiryRequest from CmduMessageTx";
        return false;
    }

    if (!add_available_spectrum_inquiry_request_tlv(request_tlv,
                                                    db->afc_available_spectrum_request)) {
        LOG(ERROR) << "Error filling AVAILABLE SPECTRUM INQUIRY REQUEST TLV";
        return false;
    }

    if (!add_available_spectrum_inquiry_response_tlv(m_cmdu_tx,
                                                     db->afc_available_spectrum_response)) {
        LOG(ERROR) << "Error filling AVAILABLE SPECTRUM INQUIRY RESPONSE TLV";
        return false;
    }

    if (!add_afc_channel_preference_tlvs(radios)) {
        LOG(ERROR) << "Error filling optional Channel Preference TLVs";
        return false;
    }

    return true;
}

bool SpectrumInquiryTask::add_available_spectrum_inquiry_request_tlv(
    const std::shared_ptr<wfa_map::tlvAvailableSpectrumInquiryRequest> &request_tlv,
    const std::string &request_data)
{
    if (request_data.empty()) {
        LOG(ERROR) << "Available Spectrum Inquiry request data is empty";
        return false;
    }

    if (!request_tlv->alloc_available_spectrum_inquiry_request_obj(request_data.size())) {
        LOG(ERROR) << "Failed to allocate Available Spectrum Inquiry request object, size="
                   << request_data.size()
                   << ", remaining_buffer=" << request_tlv->getBuffRemainingBytes();
        return false;
    }

    auto *request_obj = request_tlv->available_spectrum_inquiry_request_obj(0);
    if (!request_obj) {
        LOG(ERROR) << "Failed to get Available Spectrum Inquiry request object pointer";
        return false;
    }

    std::copy_n(request_data.data(), request_data.size(), request_obj);
    return true;
}

bool SpectrumInquiryTask::add_available_spectrum_inquiry_response_tlv(
    ieee1905_1::CmduMessageTx &cmdu_tx, const std::string &response_data)
{
    if (response_data.empty()) {
        LOG(ERROR) << "Available Spectrum Inquiry response data is empty";
        return false;
    }

    // The TLV is allocated inside the CMDU tx buffer, which is sized by
    // beerocks::message::MESSAGE_BUFFER_LENGTH. Check that the AFC response fits (TLV header,
    // payload and the trailing End Of Message TLV) before touching the CMDU, so an oversized
    // response is rejected cleanly instead of leaving a half-built TLV behind.
    const size_t required_bytes = cmdu_tx.getMessageLength() +
                                  wfa_map::tlvAvailableSpectrumInquiryResponse::get_initial_size() +
                                  response_data.size() + ieee1905_1::CmduMessage::kTlvHeaderLength;
    if (required_bytes > cmdu_tx.getMessageBuffLength()) {
        LOG(ERROR) << "Available Spectrum Inquiry response does not fit in the CMDU buffer, size="
                   << response_data.size() << ", required=" << required_bytes
                   << ", buffer=" << cmdu_tx.getMessageBuffLength();
        return false;
    }

    auto response_tlv = cmdu_tx.addClass<wfa_map::tlvAvailableSpectrumInquiryResponse>();
    if (!response_tlv) {
        LOG(ERROR) << "Failed to get tlvAvailableSpectrumInquiryResponse from CmduMessageTx";
        return false;
    }

    if (!response_tlv->alloc_available_spectrum_inquiry_response_obj(response_data.size())) {
        LOG(ERROR) << "Failed to allocate Available Spectrum Inquiry response object, size="
                   << response_data.size()
                   << ", remaining_buffer=" << response_tlv->getBuffRemainingBytes();
        return false;
    }

    auto *response_obj = response_tlv->available_spectrum_inquiry_response_obj(0);
    if (!response_obj) {
        LOG(ERROR) << "Failed to get Available Spectrum Inquiry response object pointer";
        return false;
    }

    std::copy_n(response_data.data(), response_data.size(), response_obj);
    return true;
}

bool SpectrumInquiryTask::add_afc_channel_preference_tlvs(const std::vector<sMacAddr> &radios)
{
    auto db        = AgentDB::get();
    bool added_tlv = false;
    for (const auto &radio_mac : radios) {
        const auto afc_state = db->afc_radio_states.find(radio_mac);
        if (afc_state == db->afc_radio_states.end() || afc_state->second.changed_channels.empty()) {
            LOG(INFO) << "No optional Channel Preference TLV for 6 GHz radio " << radio_mac
                      << " (no AFC channel delta)";
            continue;
        }

        if (!afc_channel_preference::add_channel_preference_tlv(m_cmdu_tx, radio_mac)) {
            LOG(ERROR) << "Failed to add Channel Preference TLV for radio " << radio_mac;
            return false;
        }
        added_tlv = true;
        LOG(INFO) << "Added optional Channel Preference TLV for 6 GHz radio " << radio_mac;
    }

    if (!added_tlv) {
        LOG(INFO) << "AVAILABLE_SPECTRUM_INQUIRY_MESSAGE has no optional Channel Preference TLV";
    }

    return true;
}

} // namespace beerocks
