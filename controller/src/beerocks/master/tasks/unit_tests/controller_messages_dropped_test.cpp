/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */
#include "../../controller.h"

#include <ambiorix_mock.h>
#include <bcl/beerocks_event_loop_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/wfa_map/tlvClientAssociationEvent.h>
#include <tlvf/wfa_map/tlvClientCapabilityReport.h>
#include <tlvf/wfa_map/tlvClientInfo.h>

namespace {
using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;
using MessageType = ieee1905_1::eMessageType;
using DroppedMessage =
    beerocks::transport::messages::MessagesDroppedNotificationMessage::DroppedMessage;
using DropNotification = beerocks::btl::BrokerClient::MessagesDroppedNotification;

class BrokerClientMock : public beerocks::btl::BrokerClient {
public:
    MOCK_METHOD(bool, subscribe, (const std::set<ieee1905_1::eMessageType> &), (override));
    MOCK_METHOD(bool, subscribe, (const std::set<beerocks::transport::messages::Type> &),
                (override));
    MOCK_METHOD(bool, configure_interfaces, (const std::string &, const std::string &, bool, bool),
                (override));
    MOCK_METHOD(bool, configure_al_mac, (const sMacAddr &), (override));
    MOCK_METHOD(bool, configure_primary_vlan_id, (const uint16_t, bool), (override));
    MOCK_METHOD(bool, send_cmdu,
                (ieee1905_1::CmduMessageTx &, const sMacAddr &, const sMacAddr &, uint32_t,
                 beerocks::transport::messages::CmduTxMessage::InterfaceType),
                (override));
    MOCK_METHOD(bool, forward_cmdu,
                (ieee1905_1::CmduMessageRx &, const sMacAddr &, const sMacAddr &, uint32_t),
                (override));

    void receive(const sMacAddr &dst_mac, const sMacAddr &src_mac,
                 ieee1905_1::CmduMessageRx &cmdu_rx)
    {
        notify_cmdu_received(0, dst_mac, src_mac, cmdu_rx);
    }

    bool drop(const DropNotification &notification)
    {
        return notify_messages_dropped(notification);
    }
};
class BrokerFactoryMock : public beerocks::btl::BrokerClientFactory {
public:
    MOCK_METHOD(std::shared_ptr<beerocks::btl::BrokerClient>, create_instance, (), (override));
};
class UccServerMock : public beerocks::UccServer {
public:
    MOCK_METHOD(bool, send_reply, (int, const std::string &), (override));
};
class CmduServerMock : public beerocks::CmduServer {
public:
    MOCK_METHOD(bool, disconnect, (int), (override));
    MOCK_METHOD(bool, send_cmdu, (int, ieee1905_1::CmduMessageTx &), (override));
    MOCK_METHOD(bool, forward_cmdu,
                (int, uint32_t, const sMacAddr &, const sMacAddr &, ieee1905_1::CmduMessageRx &),
                (override));
    MOCK_METHOD(bool, set_client_name, (int, const std::string &), (override));
};
class TimerManagerMock : public beerocks::TimerManager {
public:
    MOCK_METHOD(int, add_timer,
                (const std::string &, std::chrono::milliseconds, std::chrono::milliseconds,
                 const beerocks::EventLoop::EventHandler &),
                (override));
    MOCK_METHOD(bool, remove_timer, (int &), (override));
};

class ControllerMessagesDroppedTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        logging.sLog.files_enabled = "false";
        logging.sLog.global_levels = "error,fatal,warning";
        logging.sLog.syslog_levels = "off";
        logger = std::make_unique<beerocks::logging>("controller-drop-test", logging.sLog);
        database =
            std::make_unique<son::db>(config, *logger, controller_mac,
                                      std::make_shared<NiceMock<beerocks::nbapi::AmbiorixMock>>());

        auto broker_client = std::make_shared<NiceMock<BrokerClientMock>>();
        broker             = broker_client.get();
        ON_CALL(*broker, subscribe(::testing::An<const std::set<MessageType> &>()))
            .WillByDefault(Return(true));
        ON_CALL(*broker,
                subscribe(::testing::An<const std::set<beerocks::transport::messages::Type> &>()))
            .WillByDefault(Return(true));
        ON_CALL(*broker, send_cmdu(_, _, _, _, _))
            .WillByDefault([this](ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &dst_mac,
                                  const sMacAddr &, uint32_t,
                                  beerocks::transport::messages::CmduTxMessage::InterfaceType) {
                sent.emplace_back(cmdu_tx.getMessageType(), dst_mac);
                return true;
            });

        auto broker_factory = std::make_unique<NiceMock<BrokerFactoryMock>>();
        EXPECT_CALL(*broker_factory, create_instance()).WillOnce(Return(broker_client));

        controller = std::make_unique<son::Controller>(
            *database, std::move(broker_factory), std::make_unique<NiceMock<UccServerMock>>(),
            std::make_unique<NiceMock<CmduServerMock>>(),
            std::make_shared<NiceMock<TimerManagerMock>>(),
            std::make_shared<NiceMock<beerocks::EventLoopMock>>());
        ASSERT_TRUE(controller->start());
    }

    // Number of messages with msg_type sent to dst_mac
    size_t sent_count(MessageType msg_type, const sMacAddr &dst_mac)
    {
        return std::count(sent.begin(), sent.end(), std::make_pair(msg_type, dst_mac));
    }

    // Deliver a Topology Notification in which the agent reports that the client joined or left
    void receive_client_event(bool joined = true)
    {
        ASSERT_TRUE(message.create(1, MessageType::TOPOLOGY_NOTIFICATION_MESSAGE));
        auto al_mac_tlv = message.addClass<ieee1905_1::tlvAlMacAddress>();
        ASSERT_NE(nullptr, al_mac_tlv);
        al_mac_tlv->mac()    = agent_mac;
        auto association_tlv = message.addClass<wfa_map::tlvClientAssociationEvent>();
        ASSERT_NE(nullptr, association_tlv);
        association_tlv->client_mac() = client_mac;
        association_tlv->bssid()      = bssid;
        association_tlv->association_event() =
            joined
                ? wfa_map::tlvClientAssociationEvent::eAssociationEvent::CLIENT_HAS_JOINED_THE_BSS
                : wfa_map::tlvClientAssociationEvent::eAssociationEvent::CLIENT_HAS_LEFT_THE_BSS;
        deliver();
    }

    // Deliver a Client Capability Report without capabilities for the client in report_bssid
    void receive_capability_report(const sMacAddr &report_bssid)
    {
        ASSERT_TRUE(message.create(2, MessageType::CLIENT_CAPABILITY_REPORT_MESSAGE));
        auto client_info_tlv = message.addClass<wfa_map::tlvClientInfo>();
        ASSERT_NE(nullptr, client_info_tlv);
        client_info_tlv->client_mac() = client_mac;
        client_info_tlv->bssid()      = report_bssid;
        auto report_tlv               = message.addClass<wfa_map::tlvClientCapabilityReport>();
        ASSERT_NE(nullptr, report_tlv);
        report_tlv->result_code() = wfa_map::tlvClientCapabilityReport::FAILURE;
        deliver();
    }

    void deliver()
    {
        ASSERT_TRUE(message.finalize());
        ieee1905_1::CmduMessageRx rx(buffer.data(), message.getMessageLength());
        ASSERT_TRUE(rx.parse());
        broker->receive(controller_mac, agent_mac, rx);
    }

    // Drop a Client Capability Report and return the number of Client Capability Queries sent
    size_t queries_after_dropped_report()
    {
        EXPECT_TRUE(
            broker->drop({{dropped(MessageType::CLIENT_CAPABILITY_REPORT_MESSAGE)}, false}));
        return sent_count(MessageType::CLIENT_CAPABILITY_QUERY_MESSAGE, agent_mac);
    }

    DroppedMessage dropped(MessageType msg_type)
    {
        DroppedMessage entry;
        entry.type.bits = {
            .internal = 0, .vendor_specific = 0, .reserved = 0, .type = uint32_t(msg_type)};
        entry.src = agent_mac;
        return entry;
    }

    const sMacAddr controller_mac = tlvf::mac_from_string("02:00:00:00:00:01");
    const sMacAddr agent_mac      = tlvf::mac_from_string("02:00:00:00:00:02");
    const sMacAddr client_mac     = tlvf::mac_from_string("02:00:00:00:00:03");
    const sMacAddr bssid          = tlvf::mac_from_string("02:00:00:00:00:04");
    beerocks::config_file::sConfigMaster logging{};
    son::db::sDbMasterConfig config{};
    std::unique_ptr<beerocks::logging> logger;
    std::unique_ptr<son::db> database;
    NiceMock<BrokerClientMock> *broker = nullptr;
    std::unique_ptr<son::Controller> controller;
    std::vector<std::pair<MessageType, sMacAddr>> sent;
    std::array<uint8_t, 4096> buffer{};
    ieee1905_1::CmduMessageTx message{buffer.data(), buffer.size()};
};

// cppcheck-suppress syntaxError
TEST_F(ControllerMessagesDroppedTest, dropped_topology_message_triggers_topology_query)
{
    EXPECT_TRUE(broker->drop({{dropped(MessageType::TOPOLOGY_NOTIFICATION_MESSAGE)}, false}));
    EXPECT_EQ(1U, sent_count(MessageType::TOPOLOGY_QUERY_MESSAGE, agent_mac));
}

TEST_F(ControllerMessagesDroppedTest, dropped_client_capability_report_resends_query)
{
    ASSERT_NE(nullptr, database->add_station(agent_mac, client_mac));
    ASSERT_NO_FATAL_FAILURE(receive_client_event());
    ASSERT_EQ(1U, sent_count(MessageType::CLIENT_CAPABILITY_QUERY_MESSAGE, agent_mac));

    EXPECT_EQ(2U, queries_after_dropped_report());
}

TEST_F(ControllerMessagesDroppedTest, answered_query_is_not_resent)
{
    ASSERT_NE(nullptr, database->add_station(agent_mac, client_mac));
    ASSERT_NO_FATAL_FAILURE(receive_client_event());

    // A report for another BSS is older, so the query stays
    ASSERT_NO_FATAL_FAILURE(receive_capability_report(controller_mac));
    EXPECT_EQ(2U, queries_after_dropped_report());

    ASSERT_NO_FATAL_FAILURE(receive_capability_report(bssid));
    EXPECT_EQ(2U, queries_after_dropped_report());
}

TEST_F(ControllerMessagesDroppedTest, query_for_client_that_left_is_not_resent)
{
    ASSERT_NE(nullptr, database->add_station(agent_mac, client_mac));
    ASSERT_NO_FATAL_FAILURE(receive_client_event());
    ASSERT_NO_FATAL_FAILURE(receive_client_event(false));

    EXPECT_EQ(1U, queries_after_dropped_report());
}

TEST_F(ControllerMessagesDroppedTest, dropped_periodic_response_or_vendor_message_is_ignored)
{
    EXPECT_TRUE(broker->drop({{dropped(MessageType::LINK_METRIC_RESPONSE_MESSAGE),
                               dropped(MessageType::HIGHER_LAYER_RESPONSE_MESSAGE),
                               dropped(MessageType::AP_METRICS_RESPONSE_MESSAGE),
                               dropped(MessageType::VENDOR_SPECIFIC_MESSAGE)},
                              false}));
    EXPECT_TRUE(sent.empty());
}

TEST_F(ControllerMessagesDroppedTest, other_dropped_message_closes_connection)
{
    EXPECT_FALSE(broker->drop({{dropped(MessageType::CHANNEL_SELECTION_RESPONSE_MESSAGE)}, false}));
}

TEST_F(ControllerMessagesDroppedTest, dropped_message_of_unlisted_type_closes_connection)
{
    EXPECT_FALSE(broker->drop(
        {{dropped(MessageType::TOPOLOGY_NOTIFICATION_MESSAGE)}, false, /* unlisted_type */ true}));
    EXPECT_EQ(0U, sent_count(MessageType::TOPOLOGY_QUERY_MESSAGE, agent_mac));
}

} // namespace
