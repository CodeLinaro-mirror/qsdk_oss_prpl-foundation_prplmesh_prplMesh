/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

/**
 * Unit tests for bwl::dummy::slave_wlan_hal_dummy, created through the public factory
 * bwl::slave_wlan_hal_create(). The dummy HAL communicates through a FIFO in
 * BEEROCKS_TMP_PATH/<iface>/, which the tests feed directly. Only one slave dummy HAL is
 * alive at any time since the FIFO name is shared between slave HAL instances.
 */

#include <bwl/slave_wlan_hal.h>

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef BEEROCKS_TMP_PATH
#define BEEROCKS_TMP_PATH "/tmp"
#endif

namespace bwl {
namespace tests {

namespace {

class SlaveWlanHalDummyTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        // The dummy HAL only creates the per-interface directory, not its parent.
        mkdir(BEEROCKS_TMP_PATH, 0755);
        struct stat st;
        ASSERT_EQ(0, stat(BEEROCKS_TMP_PATH, &st)) << "BEEROCKS_TMP_PATH must exist";
        ASSERT_TRUE(S_ISDIR(st.st_mode));
    }

    std::shared_ptr<bwl::slave_wlan_hal> create(const bwl::hal_conf_t &conf = bwl::hal_conf_t())
    {
        return bwl::slave_wlan_hal_create("wlan_ut0",
                                          [this](bwl::base_wlan_hal::hal_event_ptr_t) {
                                              ++m_callback_count;
                                              return true;
                                          },
                                          conf);
    }

    int m_callback_count = 0;
};

} // namespace

TEST_F(SlaveWlanHalDummyTest, factory_creates_slave_hal)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);
    EXPECT_EQ(bwl::HALType::Slave, hal->get_type());
    EXPECT_EQ("wlan_ut0", hal->get_iface_name());
}

TEST_F(SlaveWlanHalDummyTest, dpp_functionality_is_not_supported)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);

    const uint8_t frame[] = {0xaa, 0xbb};
    EXPECT_FALSE(hal->init_dpp_relay());
    EXPECT_FALSE(hal->refresh_dpp_relay());
    EXPECT_FALSE(hal->dpp_send_frame(1, frame, sizeof(frame)));
    EXPECT_FALSE(hal->is_dpp_client_connected());
    hal->stop_dpp_relay();
    EXPECT_FALSE(hal->is_dpp_client_connected());
}

TEST_F(SlaveWlanHalDummyTest, hal_conf_dpp_flag_is_kept)
{
    bwl::hal_conf_t conf;
    conf.enable_dpp_onboarding = true;
    auto hal                   = create(conf);
    ASSERT_NE(nullptr, hal);
    EXPECT_TRUE(hal->get_hal_conf().enable_dpp_onboarding);
}

TEST_F(SlaveWlanHalDummyTest, event_fds_are_valid)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);
    EXPECT_GE(hal->get_int_events_fd(), 0);
    EXPECT_GE(hal->get_ext_events_fd(0), 0);
}

TEST_F(SlaveWlanHalDummyTest, simple_queries_succeed)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);
    EXPECT_TRUE(hal->ping());
    EXPECT_TRUE(hal->reassociate());
    EXPECT_FALSE(hal->process_nl_events());
    EXPECT_TRUE(hal->process_int_events());
    EXPECT_EQ(0, m_callback_count);
}

TEST_F(SlaveWlanHalDummyTest, empty_fifo_is_not_an_event)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);
    EXPECT_FALSE(hal->process_ext_events(hal->get_ext_events_fd(0)));
}

TEST_F(SlaveWlanHalDummyTest, fifo_event_line_is_processed)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);

    const int fd          = hal->get_ext_events_fd(0);
    const std::string msg = "EVENT SOME_OPCODE\n";
    ASSERT_EQ(static_cast<ssize_t>(msg.size()), write(fd, msg.c_str(), msg.size()));
    EXPECT_TRUE(hal->process_ext_events(fd));
}

TEST_F(SlaveWlanHalDummyTest, fifo_data_line_is_processed)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);

    const int fd          = hal->get_ext_events_fd(0);
    const std::string msg = "DATA SOME_OPCODE\n";
    ASSERT_EQ(static_cast<ssize_t>(msg.size()), write(fd, msg.c_str(), msg.size()));
    EXPECT_TRUE(hal->process_ext_events(fd));
}

TEST_F(SlaveWlanHalDummyTest, fifo_unsupported_type_is_tolerated)
{
    auto hal = create();
    ASSERT_NE(nullptr, hal);

    const int fd          = hal->get_ext_events_fd(0);
    const std::string msg = "BOGUS SOME_OPCODE\n";
    ASSERT_EQ(static_cast<ssize_t>(msg.size()), write(fd, msg.c_str(), msg.size()));
    EXPECT_TRUE(hal->process_ext_events(fd));
}

TEST_F(SlaveWlanHalDummyTest, hal_can_be_recreated)
{
    {
        auto hal = create();
        ASSERT_NE(nullptr, hal);
    }
    auto hal = create();
    ASSERT_NE(nullptr, hal);
    EXPECT_FALSE(hal->is_dpp_client_connected());
}

} // namespace tests
} // namespace bwl
