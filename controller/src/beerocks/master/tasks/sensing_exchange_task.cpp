/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "sensing_exchange_task.h"
#include "../son_actions.h"

#include <easylogging++.h>
#include <tlvf/ieee_1905_1/eMessageType.h>
#include <tlvf/wfa_map/tlvSensingExchangeRequest.h>
#include <tlvf/wfa_map/tlvSensingExchangeResponse.h>
#include <algorithm>
#include <map>
#include <string>

using namespace beerocks;
using namespace son;

namespace {
constexpr uint8_t RESULT_EXCHANGE_CREATED           = 0;
constexpr uint8_t RESULT_EXCHANGE_TERMINATED        = 1;
constexpr uint8_t RESULT_LAYER3_PATH_DOES_NOT_EXIST = 2;
constexpr uint8_t RESULT_DEVICE_NOT_AVAILABLE       = 3;
constexpr uint8_t RESULT_REQUEST_DECLINED           = 4;
constexpr uint8_t RESULT_TIMEOUT                    = 5;

const char *result_code_to_dm_string(uint8_t result_code)
{
    switch (result_code) {
    case RESULT_EXCHANGE_CREATED:
        return "ExchangeCreated";
    case RESULT_EXCHANGE_TERMINATED:
        return "Error_ExchangeTerminated";
    case RESULT_LAYER3_PATH_DOES_NOT_EXIST:
        return "Error_Layer3PathDoesNotExist";
    case RESULT_DEVICE_NOT_AVAILABLE:
        return "Error_DeviceNotAvailable";
    case RESULT_REQUEST_DECLINED:
        return "Error_RequestDeclined";
    case RESULT_TIMEOUT:
        return "Error_Timeout";
    default:
        return "Error_RequestDeclined";
    }
}
}

sensing_exchange_task::sensing_exchange_task(db &database,
                                             ieee1905_1::CmduMessageTx &cmdu_tx,
                                             task_pool &tasks,
                                             uint32_t exchange_id,
                                             bool add_exchange,
                                             uint8_t exchange_type,
                                             uint16_t sensing_period,
                                             uint16_t sensing_bandwidth,
                                             uint16_t sensing_ntx,
                                             uint16_t sensing_nrx,
                                             uint32_t data_type_mask,
                                             uint8_t sensing_ltf_rep,
                                             bool measurements_requested,
                                             bool tx_mac_valid,
                                             bool rx_mac_valid,
                                             const sMacAddr &tx_mac,
                                             const sMacAddr &rx_mac,
                                             const sMacAddr &agent_mac,
                                             const std::string &task_name)
    : task(task_name)
    , m_database(database)
    , m_cmdu_tx(cmdu_tx)
    , m_tasks(tasks)
    , m_exchange_id(exchange_id)
    , m_add_exchange(add_exchange)
    , m_exchange_type(exchange_type)
    , m_sensing_period(sensing_period)
    , m_sensing_bandwidth(sensing_bandwidth)
    , m_sensing_ntx(sensing_ntx)
    , m_sensing_nrx(sensing_nrx)
    , m_data_type_mask(data_type_mask)
    , m_sensing_ltf_rep(sensing_ltf_rep)
    , m_measurements_requested(measurements_requested)
    , m_tx_mac_valid(tx_mac_valid)
    , m_rx_mac_valid(rx_mac_valid)
    , m_tx_mac(tx_mac)
    , m_rx_mac(rx_mac)
    , m_agent_mac(agent_mac)
{
}

void sensing_exchange_task::work()
{
    if (!send_sensing_exchange_request()) {
        finish();
        return;
    }

    finish();
}

bool sensing_exchange_task::send_sensing_exchange_request()
{
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::SENSING_EXCHANGE_REQUEST_MESSAGE)) {
        TASK_LOG(ERROR) << "Failed building SENSING_EXCHANGE_REQUEST_MESSAGE";
        return false;
    }

    auto tlvSensingExchangeRequest = m_cmdu_tx.addClass<wfa_map::tlvSensingExchangeRequest>();
    if (!tlvSensingExchangeRequest) {
        TASK_LOG(ERROR) << "addClass tlvSensingExchangeRequest failed";
        return false;
    }

    tlvSensingExchangeRequest->SensingExchangeID() = m_exchange_id;

    tlvSensingExchangeRequest->SensingExchangeRequestFlags().AddRemove =
        m_add_exchange ? 1 : 0;
    tlvSensingExchangeRequest->SensingExchangeRequestFlags().MeasurementsRequested =
        m_measurements_requested ? 1 : 0;
    tlvSensingExchangeRequest->SensingExchangeRequestFlags().reserved = 0;

    tlvSensingExchangeRequest->SensingExchangeType() = m_exchange_type;
    tlvSensingExchangeRequest->SensingPeriod()       = m_sensing_period;
    tlvSensingExchangeRequest->SensingBandwidth()    = m_sensing_bandwidth;
    tlvSensingExchangeRequest->SensingNTx()          = static_cast<uint8_t>(m_sensing_ntx);
    tlvSensingExchangeRequest->SensingNRx()          = static_cast<uint8_t>(m_sensing_nrx);
    tlvSensingExchangeRequest->SensingDataType()     = m_data_type_mask;
    tlvSensingExchangeRequest->TransmitterMacAddress() =
        m_tx_mac_valid ? m_tx_mac : sMacAddr{};
    tlvSensingExchangeRequest->ReceiverMacAddress() =
        m_rx_mac_valid ? m_rx_mac : sMacAddr{};
    tlvSensingExchangeRequest->SensingLTFRep() = m_sensing_ltf_rep;

    if (!tlvSensingExchangeRequest->finalize()) {
        TASK_LOG(ERROR) << "tlvSensingExchangeRequest finalize failed";
        return false;
    }

    sMacAddr dst = m_agent_mac;
    if (!son_actions::send_cmdu_to_agent(dst, m_cmdu_tx, m_database)) {
        TASK_LOG(ERROR) << "send_cmdu_to_agent failed";
        return false;
    }

    m_database.sensing_exchange_entries.push_back(
        db::sSensingExchangeEntry{m_agent_mac, m_exchange_id, m_add_exchange});
    TASK_LOG(INFO) << "pending sensing exchange tracked agent=" << m_agent_mac
                   << " exchange_id=" << m_exchange_id
                   << " add=" << int(m_add_exchange);

    TASK_LOG(INFO) << "Sensing Exchange Request sent successfully: mid=" << std::hex
                   << m_cmdu_tx.getMessageId()
                   << " exchange_id=" << std::dec << m_exchange_id
                   << " add=" << int(m_add_exchange)
                   << " type=" << int(m_exchange_type)
                   << " period(10TU)=" << m_sensing_period
                   << " bw(MHz)=" << m_sensing_bandwidth
                   << " ntx=" << m_sensing_ntx
                   << " nrx=" << m_sensing_nrx;

    return true;
}

bool sensing_exchange_task::handle_sensing_exchange_response(
    db &database,
    ieee1905_1::CmduMessageTx &cmdu_tx,
    const sMacAddr &src_mac,
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    const auto mid = cmdu_rx.getMessageId();

    auto tlv = cmdu_rx.getClass<wfa_map::tlvSensingExchangeResponse>();
    if (!tlv) {
        LOG(ERROR) << "getClass<tlvSensingExchangeResponse> failed";
        return false;
    }

    const uint32_t exchange_id = tlv->SensingExchangeID();
    const uint8_t result_code  = tlv->ResultCode();

    auto pending_it =
        std::find_if(database.sensing_exchange_entries.begin(),
                     database.sensing_exchange_entries.end(),
                     [&](const db::sSensingExchangeEntry &e) {
                         return e.agent_mac == src_mac && e.exchange_id == exchange_id;
                     });

    const bool unsolicited = (pending_it == database.sensing_exchange_entries.end());

    if (unsolicited) {
        // Unsolicited Sensing Exchange Response from agent
        LOG(INFO) << "unsolicited SensingExchange Response from agent=" << src_mac
                  << " SensingExchangeID=" << exchange_id << " ResultCode=" << int(result_code)
                  << " — raising DataElements SensingExchangeResponse!";

        const std::string device_path = database.get_agent_data_model_path(src_mac);
        auto ambiorix                 = database.get_ambiorix_obj();
        if (!ambiorix) {
            LOG(ERROR) << "SensingExchangeResponse!: no Ambiorix instance";
        } else if (device_path.empty()) {
            LOG(ERROR) << "SensingExchangeResponse!: empty Device DM path for " << src_mac;
        } else if (!ambiorix->send_event(device_path, "SensingExchangeResponse!",
                                         {{"ResultCode", result_code_to_dm_string(result_code)},
                                          {"SensingExchangeID", std::to_string(exchange_id)}})) {
            LOG(ERROR) << "SensingExchangeResponse!: send_event failed path=" << device_path;
        } else {
            LOG(INFO) << "SensingExchangeResponse! emitted on " << device_path
                      << " ResultCode=" << result_code_to_dm_string(result_code)
                      << " SensingExchangeID=" << exchange_id;
        }
    } else {
        LOG(INFO) << "solicited SensingExchange Response agent=" << src_mac
                  << " ExchangeID=" << exchange_id << " add=" << int(pending_it->add_exchange)
                  << " ResultCode=" << int(result_code);
        if (result_code == RESULT_EXCHANGE_CREATED) {
            LOG(INFO) << "Sensing Exchange created, ExchangeID=" << exchange_id;
        } else if (result_code == RESULT_LAYER3_PATH_DOES_NOT_EXIST) {
            LOG(WARNING) << "Sensing Exchange failed: Layer3Path does not exist, SensingExchangeID="
                         << exchange_id;
        } else if (result_code == RESULT_EXCHANGE_TERMINATED) {
            LOG(INFO) << "Sensing Exchange terminated, SensingExchangeID=" << exchange_id;
        } else {
            LOG(WARNING) << "Sensing Exchange failed, SensingExchangeID=" << exchange_id
                         << " ResultCode=" << int(result_code);
        }
        database.sensing_exchange_entries.erase(pending_it);
    }

    if (!cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "Exchange: Failed to create ACK for SENSING_EXCHANGE_RESPONSE_MESSAGE";
        return false;
    }

    return son_actions::send_cmdu_to_agent(src_mac, cmdu_tx, database);
}
