/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */
#include "../../controller.h"
#include "../dpp_onboarding_task.h"
#include "../dpp_protocol_task.h"
#include "dpp_test_responder.h"

#include <bcl/beerocks_event_loop_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <tlvf/wfa_map/tlvDppBootstrappingUriNotification.h>
#include <tlvf/wfa_map/tlvProfile2ErrorCode.h>

namespace son {
class ControllerDppTestPeer {
public:
    /**
     * @brief Dispatch a 1905.1 CMDU into the controller's message handler.
     *
     * @param[in] controller Controller under test.
     * @param[in] source MAC address of the sender.
     * @param[in,out] message Parsed CMDU to handle.
     * @return true if the controller handled the message, false otherwise.
     */
    static bool dispatch(Controller &controller, const sMacAddr &source,
                         ieee1905_1::CmduMessageRx &message)
    {
        return controller.handle_cmdu_1905_1_message(0, source, message);
    }

    /**
     * @brief Check that the DPP protocol and onboarding tasks are created and running.
     *
     * @param[in] controller Controller under test.
     * @return true if both DPP tasks are wired and the protocol task is running.
     */
    static bool tasks_wired(Controller &controller)
    {
        return controller.m_dpp_protocol_task && controller.m_dpp_onboarding_task &&
               controller.m_dpp_onboarding_task_id >= 0 &&
               controller.m_task_pool.is_task_running(controller.m_dpp_protocol_task->id) &&
               controller.m_task_pool.is_task_running(controller.m_dpp_onboarding_task_id);
    }
};
} // namespace son

namespace {
using MessageType = ieee1905_1::eMessageType;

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

class ControllerDppTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        logging.sLog.files_enabled = "false";
        logging.sLog.global_levels = "error,fatal,warning";
        logging.sLog.syslog_levels = "off";
        logger = std::make_unique<beerocks::logging>("controller-dpp-test", logging.sLog);
        config.management_mode = BPL_MGMT_MODE_NOT_MULTIAP;
        database   = std::make_unique<son::db>(config, *logger, controller_mac, nullptr);
        controller = std::make_unique<son::Controller>(
            *database, std::make_unique<::testing::NiceMock<BrokerFactoryMock>>(),
            std::make_unique<::testing::NiceMock<UccServerMock>>(),
            std::make_unique<::testing::NiceMock<CmduServerMock>>(),
            std::make_shared<::testing::NiceMock<TimerManagerMock>>(),
            std::make_shared<::testing::NiceMock<beerocks::EventLoopMock>>());
        // URI Notification is only accepted from a connected Agent with DPP onboarding support.
        auto agent = database->m_agents.add(agent_mac);
        ASSERT_NE(nullptr, agent);
        agent->dpp_onboarding_support = true;
    }

    /**
     * @brief Dispatch the built message from the test Agent and check the handler result.
     *
     * @param[in] expected Expected handler return value.
     */
    void dispatch(bool expected) { dispatch_from(agent_mac, expected); }

    /**
     * @brief Finalize the built message, dispatch it from a given source and check the result.
     *
     * @param[in] source MAC address of the sender.
     * @param[in] expected Expected handler return value.
     */
    void dispatch_from(const sMacAddr &source, bool expected)
    {
        ASSERT_TRUE(message.finalize());
        ieee1905_1::CmduMessageRx rx(buffer.data(), message.getMessageLength());
        ASSERT_TRUE(rx.parse());
        EXPECT_EQ(expected, son::ControllerDppTestPeer::dispatch(*controller, source, rx));
    }

    /**
     * @brief Build a DPP Bootstrapping URI Notification message.
     *
     * @param[in] uri DPP URI to carry in the TLV.
     * @param[in] sta Enrollee (STA) MAC address.
     * @param[in] bssid BSSID on which the URI was received.
     */
    void notification(const std::string &uri, const sMacAddr &sta, const sMacAddr &bssid)
    {
        ASSERT_TRUE(message.create(7, MessageType::DPP_BOOTSTRAPPING_URI_NOTIFICATION_MESSAGE));
        auto tlv = message.addClass<wfa_map::tlvDppBootstrappingUriNotification>();
        ASSERT_NE(nullptr, tlv);
        tlv->backhaul_sta_address() = sta;
        tlv->bssid()                = bssid;
        tlv->ruid()                 = radio_mac;
        ASSERT_TRUE(tlv->set_dpp_uri(uri));
    }

    /**
     * @brief Create a DPP URI with a freshly generated bootstrap key.
     *
     * @param[in] with_mac Include the "M:" (MAC address) field in the URI.
     * @return DPP bootstrapping URI string.
     */
    std::string valid_uri(bool with_mac = true)
    {
        dpp_test::Responder responder;
        std::string key;
        const auto result = responder.init(key);
        EXPECT_TRUE(result);
        return std::string("DPP:") + (with_mac ? "M:020000000004;" : "") + "K:" + key + ";;";
    }

    const sMacAddr controller_mac = tlvf::mac_from_string("02:00:00:00:00:01");
    const sMacAddr agent_mac      = tlvf::mac_from_string("02:00:00:00:00:02");
    const sMacAddr radio_mac      = tlvf::mac_from_string("02:00:00:00:00:03");
    const sMacAddr uri_mac        = tlvf::mac_from_string("02:00:00:00:00:04");
    const sMacAddr bssid_mac      = tlvf::mac_from_string("02:00:00:00:00:05");
    const sMacAddr zero           = beerocks::net::network_utils::ZERO_MAC;
    beerocks::config_file::sConfigMaster logging{};
    son::db::sDbMasterConfig config{};
    std::unique_ptr<beerocks::logging> logger;
    std::unique_ptr<son::db> database;
    std::unique_ptr<son::Controller> controller;
    std::array<uint8_t, 4096> buffer{};
    ieee1905_1::CmduMessageTx message{buffer.data(), buffer.size()};
};

TEST_F(ControllerDppTest, ConstructorRegistersDppTasks)
{
    EXPECT_TRUE(son::ControllerDppTestPeer::tasks_wired(*controller));
    EXPECT_EQ(controller.get(), database->get_controller_ctx());
}

TEST_F(ControllerDppTest, DppTaskMessagesAreAcceptedByControllerDispatch)
{
    for (const auto type :
         {MessageType::CHIRP_NOTIFICATION_MESSAGE, MessageType::PROXIED_ENCAP_DPP_MESSAGE,
          MessageType::DIRECT_ENCAP_DPP_MESSAGE}) {
        ASSERT_TRUE(message.create(1, type));
        ASSERT_NO_FATAL_FAILURE(dispatch(true));
    }
}

TEST_F(ControllerDppTest, UriNotificationRejectsMissingEmptyAndMalformedUri)
{
    ASSERT_TRUE(message.create(7, MessageType::DPP_BOOTSTRAPPING_URI_NOTIFICATION_MESSAGE));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));
    ASSERT_NO_FATAL_FAILURE(notification("", agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));
    ASSERT_NO_FATAL_FAILURE(notification("DPP:K:not-a-key;;", agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));
    EXPECT_EQ(0U, database->get_dpp_bootstrap_info_count());
}

TEST_F(ControllerDppTest, UriNotificationRejectsMissingEnrolleeAddress)
{
    ASSERT_NO_FATAL_FAILURE(notification(valid_uri(false), zero, zero));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));
    EXPECT_EQ(0U, database->get_dpp_bootstrap_info_count());
}

TEST_F(ControllerDppTest, UriNotificationRejectsUntrustedSender)
{
    const auto uri     = valid_uri();
    const auto unknown = tlvf::mac_from_string("02:00:00:00:00:06");
    ASSERT_NO_FATAL_FAILURE(notification(uri, agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch_from(unknown, false));

    auto agent                    = database->m_agents.get(agent_mac);
    agent->dpp_onboarding_support = false;
    ASSERT_NO_FATAL_FAILURE(notification(uri, agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));

    agent->dpp_onboarding_support = true;
    agent->state                  = beerocks::STATE_DISCONNECTED;
    ASSERT_NO_FATAL_FAILURE(notification(uri, agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));
    EXPECT_EQ(0U, database->get_dpp_bootstrap_info_count());
}

// Agent created by M1 (STATE_DISCONNECTED) but not yet joined: URI is refused until it joins.
TEST_F(ControllerDppTest, UriNotificationAcceptedOnlyAfterAgentJoin)
{
    const auto uri = valid_uri();
    auto agent     = database->m_agents.get(agent_mac);
    ASSERT_NE(nullptr, agent);

    agent->state = beerocks::STATE_DISCONNECTED;
    ASSERT_NO_FATAL_FAILURE(notification(uri, agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch(false));
    EXPECT_EQ(0U, database->get_dpp_bootstrap_info_count());

    agent->state = beerocks::STATE_CONNECTED;
    ASSERT_NO_FATAL_FAILURE(notification(uri, agent_mac, bssid_mac));
    ASSERT_NO_FATAL_FAILURE(dispatch(true));
    EXPECT_EQ(1U, database->get_dpp_bootstrap_info_count());
}

class ControllerDppMacTest : public ControllerDppTest, public ::testing::WithParamInterface<int> {
};

TEST_P(ControllerDppMacTest, ImportsUriWithAddressPrecedenceAndDeduplicatesRetransmission)
{
    const int mode      = GetParam();
    const auto sta      = mode == 0 ? agent_mac : zero;
    const auto bssid    = mode < 2 ? bssid_mac : zero;
    const auto expected = mode == 0 ? agent_mac : (mode == 1 ? bssid_mac : uri_mac);
    const auto uri      = valid_uri();
    ASSERT_NO_FATAL_FAILURE(notification(uri, sta, bssid));
    ASSERT_NO_FATAL_FAILURE(dispatch(true));
    ASSERT_EQ(1U, database->get_dpp_bootstrap_info_count());
    const auto *info = database->get_dpp_bootstrap_info_by_mac(expected);
    ASSERT_NE(nullptr, info);
    EXPECT_EQ(expected, info->mac);
    EXPECT_EQ(radio_mac, info->ruid);
    EXPECT_EQ(bssid, info->bssid);
    EXPECT_EQ(0U, info->alias.find("auto-"));
    const auto fingerprint = database->calculate_dpp_bootstrap_map_fingerprint();
    ASSERT_NO_FATAL_FAILURE(notification(uri, sta, bssid));
    ASSERT_NO_FATAL_FAILURE(dispatch(true));
    EXPECT_EQ(1U, database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(fingerprint, database->calculate_dpp_bootstrap_map_fingerprint());
}

INSTANTIATE_TEST_SUITE_P(StaBssidUriFallback, ControllerDppMacTest, ::testing::Values(0, 1, 2));

TEST_F(ControllerDppTest, ErrorResponseWithAndWithoutReasonLeavesBootstrapStoreUnchanged)
{
    const auto fingerprint = database->calculate_dpp_bootstrap_map_fingerprint();
    ASSERT_TRUE(message.create(9, MessageType::ERROR_RESPONSE_MESSAGE));
    ASSERT_NO_FATAL_FAILURE(dispatch(true));
    ASSERT_TRUE(message.create(9, MessageType::ERROR_RESPONSE_MESSAGE));
    auto tlv = message.addClass<wfa_map::tlvProfile2ErrorCode>();
    ASSERT_NE(nullptr, tlv);
    tlv->reason_code() = wfa_map::tlvProfile2ErrorCode::eReasonCode::DPP_ONBOARDING_NOT_SUPPORTED;
    ASSERT_NO_FATAL_FAILURE(dispatch(true));
    EXPECT_EQ(fingerprint, database->calculate_dpp_bootstrap_map_fingerprint());
    EXPECT_TRUE(son::ControllerDppTestPeer::tasks_wired(*controller));
}
} // namespace
