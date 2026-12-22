/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../layer3_path_setup_task.h"
#include "../task_pool.h"
#include "controller_task_son_actions_stub.h"
#include "db.h"

#include <ambiorix_dummy.h>
#include <bcl/beerocks_logging.h>
#include <beerocks/tlvf/beerocks_message.h>
#include <tlvf/wfa_map/tlvLayer3PathSetupRequest.h>
#include <tlvf/wfa_map/tlvLayer3PathSetupResponse.h>

#include <arpa/inet.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace {

class Layer3PathSetupTaskTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        reset_controller_task_send_stub();

        m_log_conf.files_enabled  = "false";
        m_log_conf.stdout_enabled = "true";
        m_logger = std::make_unique<beerocks::logging>("layer3_path_setup_task_test", m_log_conf);

        m_ambiorix = std::make_shared<beerocks::nbapi::AmbiorixDummy>();
        m_local    = tlvf::mac_from_string("11:22:33:44:55:66");
        m_agent    = tlvf::mac_from_string("aa:bb:cc:dd:ee:01");
        m_db       = std::make_unique<son::db>(m_conf, *m_logger, m_local, m_ambiorix);
        m_cmdu_tx  = std::make_unique<ieee1905_1::CmduMessageTx>(m_tx, sizeof(m_tx));
    }

    bool parse_tx(ieee1905_1::CmduMessageRx &rx)
    {
        // Production send finalizes the CMDU; work() only finalizes the TLV.
        if (!m_cmdu_tx->is_finalized() && !m_cmdu_tx->finalize()) {
            return false;
        }
        std::copy_n(m_tx, m_cmdu_tx->getMessageLength(), m_rx);
        return rx.parse();
    }

    bool build_response(uint16_t mid, uint8_t result, const std::string &src, uint16_t port,
                        ieee1905_1::CmduMessageRx &rx)
    {
        if (!m_cmdu_tx->create(mid, ieee1905_1::eMessageType::LAYER3_PATH_SETUP_RESPONSE_MESSAGE)) {
            return false;
        }
        auto tlv = m_cmdu_tx->addClass<wfa_map::tlvLayer3PathSetupResponse>();
        if (!tlv) {
            return false;
        }
        tlv->Layer3ServiceType() = 0;
        tlv->ResultCode()        = result;
        uint8_t addr[16]         = {};
        if (inet_pton(AF_INET6, src.c_str(), addr) != 1) {
            return false;
        }
        if (!tlv->set_SourceAddress(addr, sizeof(addr))) {
            return false;
        }
        tlv->SourcePort() = port;
        if (!tlv->finalize() || !m_cmdu_tx->finalize()) {
            return false;
        }
        return parse_tx(rx);
    }

    beerocks::config_file::SConfigLog m_log_conf{};
    son::db::sDbMasterConfig m_conf{};
    std::unique_ptr<beerocks::logging> m_logger;
    std::shared_ptr<beerocks::nbapi::Ambiorix> m_ambiorix;
    std::unique_ptr<son::db> m_db;
    std::unique_ptr<ieee1905_1::CmduMessageTx> m_cmdu_tx;
    son::task_pool m_tasks;
    sMacAddr m_local{};
    sMacAddr m_agent{};
    uint8_t m_tx[beerocks::message::MESSAGE_BUFFER_LENGTH]{};
    uint8_t m_rx[beerocks::message::MESSAGE_BUFFER_LENGTH]{};
};

TEST_F(Layer3PathSetupTaskTest, WorkSendsUdpAddRequestAndStoresDbEntry)
{
    son::layer3_path_setup_task task(*m_db, *m_cmdu_tx, m_tasks, "2001:db8::10", 4242, true,
                                     m_agent, true);
    task.execute();

    EXPECT_TRUE(task.is_done());
    EXPECT_EQ(1, g_send_count);
    EXPECT_EQ(m_agent, g_last_dest);
    EXPECT_EQ(ieee1905_1::eMessageType::LAYER3_PATH_SETUP_REQUEST_MESSAGE, g_last_type);

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(parse_tx(rx));
    auto tlv = rx.getClass<wfa_map::tlvLayer3PathSetupRequest>();
    ASSERT_NE(tlv, nullptr);
    EXPECT_EQ(1, tlv->Layer3PathSetup().AddRemove);
    EXPECT_EQ(0u, tlv->Layer3ServiceType());
    EXPECT_EQ(0u, tlv->TransportProtocol());
    EXPECT_EQ(4242u, tlv->DestinationPort());

    uint8_t expected[16] = {};
    ASSERT_EQ(1, inet_pton(AF_INET6, "2001:db8::10", expected));
    ASSERT_NE(tlv->DestinationAddress(), nullptr);
    EXPECT_EQ(0, std::memcmp(tlv->DestinationAddress(), expected, sizeof(expected)));

    ASSERT_EQ(1u, m_db->layer3_path_entries.size());
    EXPECT_EQ("2001:db8::10", m_db->layer3_path_entries.back().dest_ip);
    EXPECT_EQ(4242u, m_db->layer3_path_entries.back().dest_port);
    EXPECT_EQ(1u, m_db->layer3_path_entries.back().add_path);
    EXPECT_EQ(m_agent, m_db->layer3_path_entries.back().agent_mac);
}

TEST_F(Layer3PathSetupTaskTest, WorkSendsTcpRemoveRequest)
{
    son::layer3_path_setup_task task(*m_db, *m_cmdu_tx, m_tasks, "2001:db8::10", 4242, false,
                                     m_agent, false);
    task.execute();

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(parse_tx(rx));
    auto tlv = rx.getClass<wfa_map::tlvLayer3PathSetupRequest>();
    ASSERT_NE(tlv, nullptr);
    EXPECT_EQ(0, tlv->Layer3PathSetup().AddRemove);
    EXPECT_EQ(1u, tlv->TransportProtocol());
    ASSERT_EQ(1u, m_db->layer3_path_entries.size());
    EXPECT_EQ(0u, m_db->layer3_path_entries.back().add_path);
}

TEST_F(Layer3PathSetupTaskTest, WorkRejectsIpv4AndDoesNotSend)
{
    son::layer3_path_setup_task task(*m_db, *m_cmdu_tx, m_tasks, "192.168.1.10", 4242, true,
                                     m_agent, true);
    task.execute();

    EXPECT_TRUE(task.is_done());
    EXPECT_EQ(0, g_send_count);
    EXPECT_TRUE(m_db->layer3_path_entries.empty());
}

TEST_F(Layer3PathSetupTaskTest, WorkDoesNotStoreEntryIfSendFails)
{
    g_send_ok = false;
    son::layer3_path_setup_task task(*m_db, *m_cmdu_tx, m_tasks, "2001:db8::10", 4242, true,
                                     m_agent, true);
    task.execute();

    EXPECT_TRUE(task.is_done());
    EXPECT_EQ(1, g_send_count);
    EXPECT_TRUE(m_db->layer3_path_entries.empty());
}

TEST_F(Layer3PathSetupTaskTest, ResponseSuccessUpdatesLatestEntryAndSendsAck)
{
    son::db::sLayer3PathEntry first;
    first.dest_ip   = "2001:db8::10";
    first.dest_port = 1;
    first.agent_mac = m_agent;
    m_db->layer3_path_entries.push_back(first);

    son::db::sLayer3PathEntry second;
    second.dest_ip   = "2001:db8::20";
    second.dest_port = 2;
    second.agent_mac = m_agent;
    m_db->layer3_path_entries.push_back(second);

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(build_response(0x1234, 0, "2001:db8::99", 5555, rx));

    EXPECT_TRUE(son::layer3_path_setup_task::handle_layer3_path_setup_response(*m_db, *m_cmdu_tx,
                                                                               m_agent, rx));

    EXPECT_TRUE(m_db->layer3_path_entries.front().source_addr.empty());
    EXPECT_EQ("2001:db8::99", m_db->layer3_path_entries.back().source_addr);
    EXPECT_EQ(5555u, m_db->layer3_path_entries.back().source_port);
    EXPECT_EQ(1, g_send_count);
    EXPECT_EQ(ieee1905_1::eMessageType::ACK_MESSAGE, g_last_type);
    EXPECT_EQ(0x1234u, g_last_mid);
    EXPECT_EQ(m_agent, g_last_dest);
}

TEST_F(Layer3PathSetupTaskTest, ResponseFailureDoesNotUpdateSourceAndStillAcks)
{
    son::db::sLayer3PathEntry entry;
    entry.dest_ip   = "2001:db8::10";
    entry.dest_port = 4242;
    entry.agent_mac = m_agent;
    m_db->layer3_path_entries.push_back(entry);

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(build_response(9, 1, "2001:db8::99", 5555, rx));

    EXPECT_TRUE(son::layer3_path_setup_task::handle_layer3_path_setup_response(*m_db, *m_cmdu_tx,
                                                                               m_agent, rx));
    EXPECT_TRUE(m_db->layer3_path_entries.back().source_addr.empty());
    EXPECT_EQ(0u, m_db->layer3_path_entries.back().source_port);
    EXPECT_EQ(ieee1905_1::eMessageType::ACK_MESSAGE, g_last_type);
}

TEST_F(Layer3PathSetupTaskTest, ResponseMissingTlvReturnsFalse)
{
    ASSERT_TRUE(m_cmdu_tx->create(7, ieee1905_1::eMessageType::LAYER3_PATH_SETUP_RESPONSE_MESSAGE));
    ASSERT_TRUE(m_cmdu_tx->finalize());
    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(parse_tx(rx));

    EXPECT_FALSE(son::layer3_path_setup_task::handle_layer3_path_setup_response(*m_db, *m_cmdu_tx,
                                                                                m_agent, rx));
    EXPECT_EQ(0, g_send_count);
}

} // namespace
