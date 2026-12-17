/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "layer3_path_setup_task.h"
#include "../agent_db.h"
#include "../son_slave_thread.h"

#include <arpa/inet.h>
#include <easylogging++.h>
#include <iomanip>
#include <sstream>
#include <tlvf/ieee_1905_1/eMessageType.h>
#include <tlvf/ieee_1905_1/tlvUnknown.h>
#include <tlvf/wfa_map/tlvLayer3PathSetupRequest.h>
#include <tlvf/wfa_map/tlvLayer3PathSetupResponse.h>

namespace beerocks {

Layer3PathSetupTask::Layer3PathSetupTask(slave_thread &btl_ctx, ieee1905_1::CmduMessageTx &cmdu_tx)
    : Task(eTaskType::LAYER3_PATH_SETUP), m_btl_ctx(btl_ctx), m_cmdu_tx(cmdu_tx)
{
}

bool Layer3PathSetupTask::handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                                      const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                                      std::shared_ptr<beerocks_header> beerocks_header)
{
    if (cmdu_rx.getMessageType() != ieee1905_1::eMessageType::LAYER3_PATH_SETUP_REQUEST_MESSAGE) {
        return false;
    }

    // ========== REQUEST TLV - Parse tlvLayer3PathSetupRequest ==========
    const auto mid = cmdu_rx.getMessageId();
    LOG(ERROR) << "ash:Layer3PathReq mid=0x" << std::hex << mid << std::dec << " src=" << src_mac
               << " dst=" << dst_mac << " msg_len=" << cmdu_rx.getMessageLength()
               << " buff_len=" << cmdu_rx.getMessageBuffLength() << " expected_tlv=0x" << std::hex
               << int(wfa_map::eTlvTypeMap::TLV_SENSING_WITH_SUB_TLV_VALUES) << std::dec;

    /* Dump parsed TLVs — if request became tlvUnknown, type/len explain getClass failure. */
    {
        auto unknowns = cmdu_rx.getClassList<ieee1905_1::tlvUnknown>();
        LOG(ERROR) << "ash:Layer3PathReq tlvUnknown count=" << unknowns.size();
        for (const auto &u : unknowns) {
            if (!u) {
                continue;
            }
            LOG(ERROR) << "ash:Layer3PathReq unknown TLV type=0x" << std::hex << int(u->type())
                       << " length=" << std::dec << u->length();
        }
    }
    {
        const uint8_t *buf = cmdu_rx.getMessageBuff();
        const size_t len   = cmdu_rx.getMessageLength();
        std::ostringstream oss;
        oss << "ash:Layer3PathReq hex(";
        oss << len << "):";
        const size_t dump_n = len < 64 ? len : 64;
        for (size_t i = 0; i < dump_n; i++) {
            oss << " " << std::hex << std::setw(2) << std::setfill('0') << int(buf[i]);
        }
        if (len > dump_n) {
            oss << " ...";
        }
        LOG(ERROR) << oss.str();
    }

    auto tlv = cmdu_rx.getClass<wfa_map::tlvLayer3PathSetupRequest>();
    if (!tlv) {
        LOG(ERROR)
            << "Layer3PathSetup Request: getClass<tlvLayer3PathSetupRequest> failed"
            << " (CMDU type matched, but TLV class missing — see tlvUnknown/hex above;"
            << " also grep agent log for 'TLV type mismatch' / 'Not enough available space')";
        return true;
    }

    uint8_t add_path    = tlv->Layer3PathSetup().AddRemove;
    uint16_t port       = tlv->DestinationPort();
    const uint8_t *addr = tlv->DestinationAddress(0);
    char dest_ip[INET6_ADDRSTRLEN];
    if (!addr || !inet_ntop(AF_INET6, addr, dest_ip, sizeof(dest_ip))) {
        LOG(ERROR) << "Layer3PathSetup Request: invalid DestinationAddress";
        return true;
    }

    auto db = AgentDB::get();
    db->layer3_path_entries.push_back(
        AgentDB::sLayer3PathEntry{std::string(dest_ip), port, add_path});
    LOG(INFO) << "Layer3PathSetup Request: saved dest=" << dest_ip << " port=" << port
              << " add_path=" << (int)add_path;
    bool layer3_path_ok = false;
    if (auto *sensing = m_btl_ctx.get_agent_sensing()) {
        if (add_path) {
            layer3_path_ok = sensing->setup_layer3_path();
            if (!layer3_path_ok) {
                LOG(ERROR) << "Layer3PathSetup: agent_sensing::setup_layer3_path failed";
            } else {
                LOG(DEBUG) << "Layer3PathSetup: agent_sensing::setup_layer3_path success";
            }
        } else {
            layer3_path_ok = sensing->RemoveLayer3Path();
            if (!layer3_path_ok) {
                LOG(ERROR) << "Layer3PathSetup: agent_sensing::RemoveLayer3Path failed";
            } else {
                LOG(DEBUG) << "Layer3PathSetup: agent_sensing::RemoveLayer3Path success";
            }
        }
    } else {
        LOG(ERROR) << "Layer3PathSetup: agent_sensing is null";
    }

    // Send ACK for the Request
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "Layer3PathSetup Request: failed to create ACK_MESSAGE";
        return false;
    }
    LOG(DEBUG) << "Layer3PathSetup Request: sending ACK, mid=" << std::hex << mid;
    if (!m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx)) {
        LOG(ERROR) << "Layer3PathSetup Request: failed to send ACK";
        return false;
    }

    // ========== RESPONSE TLV - Build and send tlvLayer3PathSetupResponse ==========
    // Call AgentWiFiSensing with (destAddr, destPort)
    // AgentWiFiSensing returns (sourceAddr, sourcePort)
    // Send Layer3PathSetup Response message to Controller
    // setup_layer3_path() stores srcIp/srcPort on the last AgentDB::sLayer3PathEntry (agent_db.h)

    bool success            = layer3_path_ok;
    uint8_t source_addr[16] = {0};
    uint16_t source_port    = 0;

    if (success && add_path) {
        if (db->layer3_path_entries.empty()) {
            LOG(ERROR)
                << "Layer3PathSetup Response: no layer3_path_entries after setup_layer3_path";
            success = false;
        } else {
            const auto &path_entry = db->layer3_path_entries.back();
            source_port            = path_entry.source_port;
            if (inet_pton(AF_INET6, path_entry.source_addr.c_str(), source_addr) != 1) {
                LOG(ERROR) << "Layer3PathSetup Response: invalid source_addr from AgentDB: "
                           << path_entry.source_addr;
                success = false;
            }
        }
    }

    LOG(DEBUG) << "Layer3PathSetup Response: create LAYER3_PATH_SETUP_RESPONSE_MESSAGE";

    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::LAYER3_PATH_SETUP_RESPONSE_MESSAGE)) {
        LOG(ERROR) << "Layer3PathSetup: failed to create LAYER3_PATH_SETUP_RESPONSE_MESSAGE";
        return true;
    }
    auto resp_tlv = m_cmdu_tx.addClass<wfa_map::tlvLayer3PathSetupResponse>();
    if (!resp_tlv) {
        LOG(ERROR) << "Layer3PathSetup: addClass tlvLayer3PathSetupResponse failed";
        return true;
    }
    if (success) {
        resp_tlv->Layer3ServiceType() = 0; // Sensing
        resp_tlv->ResultCode()        = 0;
        resp_tlv->set_SourceAddress(source_addr, 16);
        resp_tlv->SourcePort() = source_port;
    } else {
        resp_tlv->Layer3ServiceType() = 0; // Sensing
        resp_tlv->ResultCode()        = 1;
    }
    if (!resp_tlv->finalize()) {
        LOG(ERROR) << "Layer3PathSetup: tlvLayer3PathSetupResponse finalize failed";
        return true;
    }
    LOG(DEBUG) << "ash :Layer3PathSetup Response: success LAYER3_PATH_SETUP_RESPONSE_MESSAGE";
    return m_btl_ctx.send_cmdu_to_controller({}, m_cmdu_tx);
}

} // namespace beerocks
