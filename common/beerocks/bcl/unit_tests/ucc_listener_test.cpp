/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */

#include <bcl/beerocks_ucc_listener.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace {

using Params = std::unordered_map<std::string, std::string>;

class TestUccServer : public beerocks::UccServer {
public:
    using UccServer::notify_command_received;
    MOCK_METHOD(bool, send_reply, (int, const std::string &), (override));
};

class TestUccListener : public beerocks::beerocks_ucc_listener {
public:
    using beerocks_ucc_listener::beerocks_ucc_listener;
    MOCK_METHOD(std::string, fill_version_reply_string, (), (override));
    MOCK_METHOD(bool, send_cmdu_to_destination, (ieee1905_1::CmduMessageTx &, const std::string &),
                (override));
    MOCK_METHOD(bool, handle_start_wps_registration, (const std::string &, std::string &),
                (override));
    MOCK_METHOD(bool, handle_dev_get_param, (Params &, std::string &), (override));
    MOCK_METHOD(bool, handle_dev_set_rfeature, (const Params &, std::string &), (override));
    MOCK_METHOD(bool, handle_dev_exec_action, (const Params &, std::string &), (override));
    MOCK_METHOD(bool, handle_custom_command, (const Params &, std::string &), (override));
    MOCK_METHOD(bool, handle_dev_send_1905_internally, (const Params &, uint16_t), (override));
};

class UccListenerTest : public ::testing::Test {
protected:
    void run_command(const std::string &command, const std::string &expected_reply,
                     TestUccListener::DevSetConfigHandler handler)
    {
        ieee1905_1::CmduMessageTx cmdu(nullptr, 0);
        auto server = std::make_unique<testing::StrictMock<TestUccServer>>();
        auto &ucc   = *server;
        TestUccListener listener(cmdu, std::move(server));
        TestUccListener::CommandHandlers handlers;
        handlers.on_dev_set_config = std::move(handler);
        listener.set_handlers(handlers);

        testing::InSequence sequence;
        EXPECT_CALL(ucc, send_reply(1, "status,RUNNING")).WillOnce(testing::Return(true));
        EXPECT_CALL(ucc, send_reply(1, expected_reply)).WillOnce(testing::Return(true));
        ucc.notify_command_received(1, command);
    }
};

TEST_F(UccListenerTest, dev_set_config_reports_failure_without_description)
{
    run_command("dev_set_config,backhaul,eth", "status,ERROR,errorCode,Command failed",
                [](const Params &, std::string &) { return false; });
}

TEST_F(UccListenerTest, dev_set_config_preserves_validation_error)
{
    run_command("dev_set_config,backhaul,bad", "status,INVALID,errorCode,Invalid backhaul",
                [](const Params &, std::string &error) {
                    error = "Invalid backhaul";
                    return false;
                });
}

TEST_F(UccListenerTest, dev_set_config_stops_at_first_failed_bss)
{
    int calls = 0;
    run_command("dev_set_config,bss_info1,one,bss_info2,two,bss_info3,three",
                "status,ERROR,errorCode,Command failed",
                [&](const Params &, std::string &) { return ++calls != 2; });
    EXPECT_EQ(2, calls);
}

TEST_F(UccListenerTest, dev_set_config_completes_after_all_bss_succeed)
{
    int calls = 0;
    run_command("dev_set_config,bss_info1,one,bss_info2,two", "status,COMPLETE",
                [&](const Params &, std::string &) {
                    ++calls;
                    return true;
                });
    EXPECT_EQ(2, calls);
}

} // namespace
