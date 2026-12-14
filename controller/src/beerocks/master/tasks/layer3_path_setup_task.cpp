/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "layer3_path_setup_task.h"
#include "../son_actions.h"

#include <arpa/inet.h>
#include <algorithm>
#include <bcl/network/network_utils.h>
#include <easylogging++.h>
#include <tlvf/ieee_1905_1/eMessageType.h>
#include <tlvf/wfa_map/tlvLayer3PathSetupRequest.h>
#include <tlvf/wfa_map/tlvLayer3PathSetupResponse.h>

using namespace beerocks;
using namespace net;
using namespace son;

layer3_path_setup_task::layer3_path_setup_task(db &database, ieee1905_1::CmduMessageTx &cmdu_tx,
                                         task_pool &tasks, const std::string &dest_ip,
                                         uint16_t dest_port, bool add_path,
                                         const sMacAddr &agent_mac,bool use_udp,
                                         const std::string &task_name)
    : task(task_name), m_database(database), m_cmdu_tx(cmdu_tx), m_tasks(tasks),
      m_dest_ip(dest_ip), m_dest_port(dest_port), m_add_path(add_path),  m_use_udp(use_udp),m_agent_mac(agent_mac)
{
    TASK_LOG(DEBUG) << "layer3_path_setup_task constructed";
}

void layer3_path_setup_task::work()
{
    TASK_LOG(DEBUG) << "layer3_path_setup_task work: send LAYER3_PATH_SETUP_REQUEST";

    uint8_t ipv6_bin[16];
    if (inet_pton(AF_INET6, m_dest_ip.c_str(), ipv6_bin) != 1) {
        TASK_LOG(ERROR) << "Invalid IPv6 address: " << m_dest_ip;
        finish();
        return;
    }

    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::LAYER3_PATH_SETUP_REQUEST_MESSAGE)) {
        TASK_LOG(ERROR) << "Failed building LAYER3_PATH_SETUP_REQUEST_MESSAGE";
        finish();
        return;
    }

    auto layer3_path_request_tlv = m_cmdu_tx.addClass<wfa_map::tlvLayer3PathSetupRequest>();
    if (!layer3_path_request_tlv) {
        TASK_LOG(ERROR) << "addClass tlvLayer3PathSetupRequest failed";
        finish();
        return;
    }

    layer3_path_request_tlv->Layer3PathSetup().AddRemove = m_add_path;
    layer3_path_request_tlv->Layer3PathSetup().reserved  = 0;
    layer3_path_request_tlv->Layer3ServiceType()         = 0; // Sensing
    layer3_path_request_tlv->TransportProtocol()         = m_use_udp ? 0 : 1; // 0: UDP/IPv6, 1: TCP/IPv6
    
    if (!layer3_path_request_tlv->set_DestinationAddress(ipv6_bin, 16)) {
        TASK_LOG(ERROR) << "set_DestinationAddress failed";
        finish();
        return;
    }
    layer3_path_request_tlv->DestinationPort() = m_dest_port;

    if (!layer3_path_request_tlv->finalize()) {
        TASK_LOG(ERROR) << "TLV finalize failed";
        finish();
        return;
    }

    if (!son_actions::send_cmdu_to_agent(m_agent_mac, m_cmdu_tx, m_database)) {
        TASK_LOG(ERROR) << "send_cmdu_to_agent failed";
        finish();
        return;
    }

    TASK_LOG(INFO) << "Layer3PathSetup Request sent, agent_mac=" << m_agent_mac
                   << " dest=" << m_dest_ip << " port=" << m_dest_port
                   << " add_path=" << m_add_path
		    << " protocol=" << (m_use_udp ? "UDP" : "TCP");
    m_database.layer3_path_entries.emplace_back();
    auto &entry       = m_database.layer3_path_entries.back();
    entry.dest_ip     = m_dest_ip;
    entry.dest_port   = m_dest_port;
    entry.add_path    = m_add_path;
    entry.agent_mac   = m_agent_mac;

    TASK_LOG(INFO) << "Layer3PathSetup Request sent success: stored db entry for agent_mac="
                   << entry.agent_mac << " dest=" << entry.dest_ip
                   << " port=" << entry.dest_port;
    finish();
}

bool layer3_path_setup_task::handle_layer3_path_setup_response(
    db &database, ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &src_mac,
    ieee1905_1::CmduMessageRx &cmdu_rx)
{
    const auto mid = cmdu_rx.getMessageId();
    LOG(INFO) << "ash :LAYER3_PATH_SETUP_RESPONSE from " << src_mac << ", mid=" << std::hex << mid;

    auto resp_tlv = cmdu_rx.getClass<wfa_map::tlvLayer3PathSetupResponse>();
    if (!resp_tlv) {
        LOG(ERROR) << "getClass<tlvLayer3PathSetupResponse> failed";
        return false;
    }

    const uint8_t err = resp_tlv->ResultCode();
    if (err == 0) {
        const uint8_t *src_addr = resp_tlv->SourceAddress(0);
        const uint16_t src_port = resp_tlv->SourcePort();
	 char src_addr_str[INET6_ADDRSTRLEN] = {0};
        if (!src_addr || !inet_ntop(AF_INET6, src_addr, src_addr_str, sizeof(src_addr_str))) {
            LOG(ERROR) << "ash :Layer3PathSetup Response success but SourceAddr is invalid";
        } else {
            auto entry_it =
                std::find_if(database.layer3_path_entries.rbegin(), database.layer3_path_entries.rend(),
                             [&](const db::sLayer3PathEntry &entry) {
                                 return entry.agent_mac == src_mac;
                             });
            if (entry_it == database.layer3_path_entries.rend()) {
                LOG(ERROR) << "ash :Layer3PathSetup Response: no layer3_path_entries for agent "
                           << src_mac;
            } else {
                auto &entry       = *entry_it;
                entry.source_addr = src_addr_str;
                entry.source_port = src_port;

                LOG(INFO) << "ash :Layer3PathSetup Response success, source_addr="
                          << entry.source_addr << " source_port=" << entry.source_port;

                const std::string device_dm_path = database.get_agent_data_model_path(src_mac);
                if (!device_dm_path.empty()) {
                    auto ambiorix_dm = database.get_ambiorix_obj();
                    if (ambiorix_dm) {
                        auto sync_layer3_path_count = [&](const char *reason) {
                            const uint32_t layer3_count =
                                ambiorix_dm->get_instance_index(
                                    device_dm_path + ".Layer3Path.[ServiceName == '%s'].",
                                    "Sensing")
                                    ? 1u
                                    : 0u;
                            if (!ambiorix_dm->set(device_dm_path, "Layer3PathNumberOfEntries",
                                                  layer3_count)) {
                                LOG(ERROR) << "Failed to set " << device_dm_path
                                           << ".Layer3PathNumberOfEntries=" << layer3_count;
                            }
                            uint32_t read_count = 0;
                            if (!ambiorix_dm->read_param(device_dm_path,
                                                         "Layer3PathNumberOfEntries",
                                                         &read_count)) {
                                LOG(ERROR) << "Failed to read " << device_dm_path
                                           << ".Layer3PathNumberOfEntries";
                                return;
                            }
                            LOG(INFO) << device_dm_path
                                      << ".Layer3PathNumberOfEntries=" << read_count
                                      << " (" << reason << ")";
                        };

                        /* Empty source (:: / port 0) → teardown of the Layer3Path instance. */
                        const bool empty_source =
                            (src_port == 0) || (std::string(src_addr_str) == "::") ||
                            (src_addr_str[0] == '\0');

                        // Layer3Path.{i} is created on Transport Capabilities parse.
                        uint32_t layer3_idx = ambiorix_dm->get_instance_index(
                            device_dm_path + ".Layer3Path.[ServiceName == '%s'].", "Sensing");

                        if (empty_source) {
                            if (!layer3_idx) {
                                LOG(WARNING) << "No Layer3Path with ServiceName=Sensing under "
                                             << device_dm_path << " to remove";
                            } else if (!ambiorix_dm->remove_instance(device_dm_path + ".Layer3Path",
                                                                     layer3_idx)) {
                                LOG(ERROR) << "Failed to remove " << device_dm_path
                                           << ".Layer3Path." << layer3_idx;
                            } else {
                                LOG(INFO) << "Removed " << device_dm_path << ".Layer3Path."
                                          << layer3_idx
                                          << " (empty source_addr=" << src_addr_str
                                          << " source_port=" << src_port << ")";
                            }
                            sync_layer3_path_count("Layer3Path removed");
                        } else {
                            if (!layer3_idx) {
                                const std::string added =
                                    ambiorix_dm->add_instance(device_dm_path + ".Layer3Path");
                                if (added.empty()) {
                                    LOG(ERROR) << "Failed to add Layer3Path under "
                                               << device_dm_path;
                                } else {
                                    ambiorix_dm->set(added, "Alias",
                                                     std::string("cpe_udp_over_ipv6"));
                                    ambiorix_dm->set(added, "ServiceName",
                                                     std::string("Sensing"));
                                    ambiorix_dm->set(added, "TransportProtocol",
                                                     std::string("UDPoverIPv6"));
                                    layer3_idx = static_cast<uint32_t>(
                                        db::get_dm_index_from_path(added).second);
                                    LOG(INFO) << "Added " << added
                                              << " for Layer3PathSetup Response";
                                }
                            }

                            if (!layer3_idx) {
                                LOG(WARNING) << "No Layer3Path with ServiceName=Sensing under "
                                             << device_dm_path;
                            } else {
                                const std::string layer3_path =
                                    device_dm_path + ".Layer3Path." + std::to_string(layer3_idx);
                                if (!ambiorix_dm->set(layer3_path, "DestinationAddress",
                                                      entry.dest_ip)) {
                                    LOG(ERROR) << "Failed to set " << layer3_path
                                               << ".DestinationAddress";
                                }
                                if (!ambiorix_dm->set(layer3_path, "DestinationPort",
                                                      static_cast<uint32_t>(entry.dest_port))) {
                                    LOG(ERROR) << "Failed to set " << layer3_path
                                               << ".DestinationPort";
                                }
                                if (!ambiorix_dm->set(layer3_path, "SourceAddress",
                                                      std::string(src_addr_str))) {
                                    LOG(ERROR) << "Failed to set " << layer3_path
                                               << ".SourceAddress";
                                }
                                if (!ambiorix_dm->set(layer3_path, "SourcePort",
                                                      std::to_string(src_port))) {
                                    LOG(ERROR) << "Failed to set " << layer3_path << ".SourcePort";
                                } else {
                                    LOG(INFO) << "DPPROOF: HIT DM updated path=" << layer3_path
                                              << " DestinationAddress=" << entry.dest_ip
                                              << " DestinationPort=" << entry.dest_port
                                              << " SourceAddress=" << src_addr_str
                                              << " SourcePort=" << src_port
                                              << " on local_bridge="
                                              << database.get_local_bridge_mac();
                                }
                            }
                            sync_layer3_path_count("Layer3Path setup");
                        }
                    }
                } else {
                    LOG(WARNING) << "SourceAddress/SourcePort not updated: no data model "
                                    "path for agent "
                                 << src_mac;
                }
            }
        }
    } else {
        LOG(WARNING) << "ash :Layer3PathSetup Response failed, ResultCode=" << static_cast<int>(err);
    }

    if (!cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "Failed to create ACK for LAYER3_PATH_SETUP_RESPONSE";
        return false;
    }
    LOG(INFO) << "ash :create ACK for LAYER3_PATH_SETUP_RESPONSE";
    return son_actions::send_cmdu_to_agent(src_mac, cmdu_tx, database);
}
