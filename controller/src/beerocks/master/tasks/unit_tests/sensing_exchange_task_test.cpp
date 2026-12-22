/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../sensing_exchange_task.h"
#include "../task_pool.h"
#include "controller_task_son_actions_stub.h"
#include "db.h"

#include <ambiorix_dummy.h>
#include <bcl/beerocks_logging.h>
#include <beerocks/tlvf/beerocks_message.h>
#include <tlvf/wfa_map/tlvSensingExchangeRequest.h>
#include <tlvf/wfa_map/tlvSensingExchangeResponse.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>

namespace {

class SensingExchangeTaskTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        reset_controller_task_send_stub();

        m_log_conf.files_enabled  = "false";
        m_log_conf.stdout_enabled = "true";
        m_logger = std::make_unique<beerocks::logging>("sensing_exchange_task_test", m_log_conf);

        m_ambiorix = std::make_shared<beerocks::nbapi::AmbiorixDummy>();
        m_local    = tlvf::mac_from_string("11:22:33:44:55:66");
        m_agent    = tlvf::mac_from_string("aa:bb:cc:dd:ee:01");
        m_tx_mac   = tlvf::mac_from_string("aa:bb:cc:dd:ee:11");
        m_rx_mac   = tlvf::mac_from_string("aa:bb:cc:dd:ee:22");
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

    bool build_response(uint16_t mid, uint32_t exchange_id, uint8_t result,
                        ieee1905_1::CmduMessageRx &rx)
    {
        if (!m_cmdu_tx->create(mid, ieee1905_1::eMessageType::SENSING_EXCHANGE_RESPONSE_MESSAGE)) {
            return false;
        }
        auto tlv = m_cmdu_tx->addClass<wfa_map::tlvSensingExchangeResponse>();
        if (!tlv) {
            return false;
        }
        tlv->SensingExchangeID() = exchange_id;
        tlv->ResultCode()        = result;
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
    sMacAddr m_tx_mac{};
    sMacAddr m_rx_mac{};
    uint8_t m_tx[beerocks::message::MESSAGE_BUFFER_LENGTH]{};
    uint8_t m_rx[beerocks::message::MESSAGE_BUFFER_LENGTH]{};
};

TEST_F(SensingExchangeTaskTest, WorkSendsAddRequestAndTracksPendingEntry)
{
    son::sensing_exchange_task task(*m_db, *m_cmdu_tx, m_tasks, 42, true, 1, 10, 80, 2, 2,
                                    0xAC9A9680, 4, true, true, true, m_tx_mac, m_rx_mac, m_agent);
    task.execute();

    EXPECT_TRUE(task.is_done());
    EXPECT_EQ(1, g_send_count);
    EXPECT_EQ(m_agent, g_last_dest);
    EXPECT_EQ(ieee1905_1::eMessageType::SENSING_EXCHANGE_REQUEST_MESSAGE, g_last_type);

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(parse_tx(rx));
    auto tlv = rx.getClass<wfa_map::tlvSensingExchangeRequest>();
    ASSERT_NE(tlv, nullptr);
    EXPECT_EQ(42u, tlv->SensingExchangeID());
    EXPECT_EQ(1, tlv->SensingExchangeRequestFlags().AddRemove);
    EXPECT_EQ(1, tlv->SensingExchangeRequestFlags().MeasurementsRequested);
    EXPECT_EQ(1u, tlv->SensingExchangeType());
    EXPECT_EQ(10u, tlv->SensingPeriod());
    EXPECT_EQ(80u, tlv->SensingBandwidth());
    EXPECT_EQ(2u, tlv->SensingNTx());
    EXPECT_EQ(2u, tlv->SensingNRx());
    EXPECT_EQ(0xAC9A9680u, tlv->SensingDataType());
    EXPECT_EQ(m_tx_mac, tlv->TransmitterMacAddress());
    EXPECT_EQ(m_rx_mac, tlv->ReceiverMacAddress());
    EXPECT_EQ(4u, tlv->SensingLTFRep());

    ASSERT_EQ(1u, m_db->sensing_exchange_entries.size());
    EXPECT_EQ(m_agent, m_db->sensing_exchange_entries.front().agent_mac);
    EXPECT_EQ(42u, m_db->sensing_exchange_entries.front().exchange_id);
    EXPECT_TRUE(m_db->sensing_exchange_entries.front().add_exchange);
}

TEST_F(SensingExchangeTaskTest, WorkSendsRemoveRequestWithZeroMacsWhenInvalid)
{
    son::sensing_exchange_task task(*m_db, *m_cmdu_tx, m_tasks, 7, false, 1, 10, 80, 2, 2,
                                    0xAC9A9680, 4, false, false, false, m_tx_mac, m_rx_mac,
                                    m_agent);
    task.execute();

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(parse_tx(rx));
    auto tlv = rx.getClass<wfa_map::tlvSensingExchangeRequest>();
    ASSERT_NE(tlv, nullptr);
    EXPECT_EQ(0, tlv->SensingExchangeRequestFlags().AddRemove);
    EXPECT_EQ(0, tlv->SensingExchangeRequestFlags().MeasurementsRequested);
    EXPECT_EQ(sMacAddr{}, tlv->TransmitterMacAddress());
    EXPECT_EQ(sMacAddr{}, tlv->ReceiverMacAddress());

    ASSERT_EQ(1u, m_db->sensing_exchange_entries.size());
    EXPECT_FALSE(m_db->sensing_exchange_entries.front().add_exchange);
}

TEST_F(SensingExchangeTaskTest, WorkDoesNotTrackEntryIfSendFails)
{
    g_send_ok = false;
    son::sensing_exchange_task task(*m_db, *m_cmdu_tx, m_tasks, 42, true, 1, 10, 80, 2, 2,
                                    0xAC9A9680, 4, true, true, true, m_tx_mac, m_rx_mac, m_agent);
    task.execute();

    EXPECT_TRUE(task.is_done());
    EXPECT_EQ(1, g_send_count);
    EXPECT_TRUE(m_db->sensing_exchange_entries.empty());
}

TEST_F(SensingExchangeTaskTest, SolicitedSuccessResponseClearsPendingAndSendsAck)
{
    m_db->sensing_exchange_entries.push_back({m_agent, 42, true});

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(build_response(0x2222, 42, 0, rx));

    EXPECT_TRUE(son::sensing_exchange_task::handle_sensing_exchange_response(*m_db, *m_cmdu_tx,
                                                                             m_agent, rx));
    EXPECT_TRUE(m_db->sensing_exchange_entries.empty());
    EXPECT_EQ(1, g_send_count);
    EXPECT_EQ(ieee1905_1::eMessageType::ACK_MESSAGE, g_last_type);
    EXPECT_EQ(0x2222u, g_last_mid);
    EXPECT_EQ(m_agent, g_last_dest);
}

TEST_F(SensingExchangeTaskTest, SolicitedFailureStillClearsMatchingPendingEntry)
{
    m_db->sensing_exchange_entries.push_back({m_agent, 42, true});
    m_db->sensing_exchange_entries.push_back({m_agent, 43, true});

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(build_response(3, 42, 2, rx));

    EXPECT_TRUE(son::sensing_exchange_task::handle_sensing_exchange_response(*m_db, *m_cmdu_tx,
                                                                             m_agent, rx));
    ASSERT_EQ(1u, m_db->sensing_exchange_entries.size());
    EXPECT_EQ(43u, m_db->sensing_exchange_entries.front().exchange_id);
    EXPECT_EQ(ieee1905_1::eMessageType::ACK_MESSAGE, g_last_type);
}

TEST_F(SensingExchangeTaskTest, UnsolicitedResponseDoesNotTouchPendingAndSendsAck)
{
    m_db->sensing_exchange_entries.push_back({m_agent, 42, true});

    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(build_response(8, 99, 0, rx));

    EXPECT_TRUE(son::sensing_exchange_task::handle_sensing_exchange_response(*m_db, *m_cmdu_tx,
                                                                             m_agent, rx));
    ASSERT_EQ(1u, m_db->sensing_exchange_entries.size());
    EXPECT_EQ(42u, m_db->sensing_exchange_entries.front().exchange_id);
    EXPECT_EQ(ieee1905_1::eMessageType::ACK_MESSAGE, g_last_type);
}

TEST_F(SensingExchangeTaskTest, ResponseMissingTlvReturnsFalse)
{
    ASSERT_TRUE(m_cmdu_tx->create(7, ieee1905_1::eMessageType::SENSING_EXCHANGE_RESPONSE_MESSAGE));
    ASSERT_TRUE(m_cmdu_tx->finalize());
    ieee1905_1::CmduMessageRx rx(m_rx, sizeof(m_rx));
    ASSERT_TRUE(parse_tx(rx));

    EXPECT_FALSE(son::sensing_exchange_task::handle_sensing_exchange_response(*m_db, *m_cmdu_tx,
                                                                              m_agent, rx));
    EXPECT_EQ(0, g_send_count);
}

} // namespace
