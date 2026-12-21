/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

/**
 * Unit tests for the DPP-related additions of bwl::slave_wlan_hal and for the internal event
 * queue of bwl::base_wlan_hal that carries the DPP events (Dpp_Client_Connected,
 * Dpp_Client_Disconnected, Dpp_Frame_Received, Dpp_Chirp_Received).
 *
 * The tests use a small test HAL derived from slave_wlan_hal, so no hardware, socket or
 * platform backend is required.
 */

#include <bwl/base_wlan_hal.h>
#include <bwl/slave_wlan_hal.h>

#include <gtest/gtest.h>

#include <list>
#include <memory>
#include <string>
#include <vector>

namespace bwl {
namespace tests {

namespace {

/**
 * Minimal concrete slave HAL. All pure virtual methods of base_wlan_hal are stubbed, the DPP
 * virtual methods of slave_wlan_hal are intentionally NOT overridden so that the default
 * implementations are exercised.
 */
class TestSlaveHal : public bwl::slave_wlan_hal {
public:
    using Event = bwl::slave_wlan_hal::Event;

    explicit TestSlaveHal(bwl::base_wlan_hal::hal_event_cb_t cb,
                          const bwl::hal_conf_t &conf = bwl::hal_conf_t())
        : bwl::base_wlan_hal(bwl::HALType::Slave, "test0", bwl::IfaceType::Intel, cb, conf)
    {
    }

    /** Push an event into the internal event queue (as a real HAL would do from its parsers). */
    bool push(Event event, std::shared_ptr<void> data = std::shared_ptr<void>())
    {
        return event_queue_push(static_cast<int>(event), data);
    }

    // base_wlan_hal pure virtuals
    bwl::HALState attach(bool = false) override { return bwl::HALState::Operational; }
    bool detach() override { return true; }
    bool refresh_radio_info() override { return true; }
    bool ping() override { return true; }
    bool reassociate() override { return true; }
    bool refresh_vaps_info(int = beerocks::IFACE_RADIO_ID) override { return true; }
    bool get_vap_status(const std::list<son::wireless_utils::sBssInfoConf> &) override
    {
        return true;
    }
    bool update_mld_status(const std::list<son::wireless_utils::sBssInfoConf> &) override
    {
        return true;
    }
    bool process_ext_events(int = 0) override { return true; }
    bool process_nl_events() override { return true; }
    bool get_channel_utilization(uint8_t &) override { return true; }
    std::string get_radio_mac() override { return std::string(); }
    sMacAddr get_bsta_mld_mac() override { return sMacAddr(); }
    sMacAddr get_ap_mld_mac() override { return sMacAddr(); }

protected:
    bool set(const std::string &, const std::string &, int) override { return true; }
};

/** Fixture recording every event delivered to the HAL callback. */
class SlaveWlanHalTest : public ::testing::Test {
protected:
    std::unique_ptr<TestSlaveHal> make_hal(bool callback_result        = true,
                                           const bwl::hal_conf_t &conf = bwl::hal_conf_t())
    {
        m_callback_result = callback_result;
        return std::unique_ptr<TestSlaveHal>(new TestSlaveHal(
            [this](bwl::base_wlan_hal::hal_event_ptr_t event) {
                m_events.push_back(event);
                return m_callback_result;
            },
            conf));
    }

    std::vector<bwl::base_wlan_hal::hal_event_ptr_t> m_events;
    bool m_callback_result = true;
};

} // namespace

TEST_F(SlaveWlanHalTest, event_enum_values_are_stable)
{
    using Event = bwl::slave_wlan_hal::Event;
    EXPECT_EQ(0, static_cast<int>(Event::Invalid));
    EXPECT_EQ(1, static_cast<int>(Event::Dpp_Client_Connected));
    EXPECT_EQ(2, static_cast<int>(Event::Dpp_Client_Disconnected));
    EXPECT_EQ(3, static_cast<int>(Event::Dpp_Frame_Received));
    EXPECT_EQ(4, static_cast<int>(Event::Dpp_Chirp_Received));
    EXPECT_EQ(5, static_cast<int>(Event::Dpp_Presence_Rx));
}

TEST_F(SlaveWlanHalTest, hal_type_and_name)
{
    auto hal = make_hal();
    EXPECT_EQ(bwl::HALType::Slave, hal->get_type());
    EXPECT_EQ("test0", hal->get_iface_name());
}

TEST_F(SlaveWlanHalTest, dpp_defaults_are_inert)
{
    auto hal              = make_hal();
    const uint8_t frame[] = {0x01, 0x02, 0x03};

    EXPECT_FALSE(hal->init_dpp_relay());
    EXPECT_FALSE(hal->refresh_dpp_relay());
    EXPECT_FALSE(hal->dpp_send_frame(9, frame, sizeof(frame)));
    EXPECT_FALSE(hal->dpp_send_frame(0, nullptr, 0));
    EXPECT_FALSE(hal->is_dpp_client_connected());

    // stop is a no-op in the default implementation and must not change anything
    hal->stop_dpp_relay();
    EXPECT_FALSE(hal->is_dpp_client_connected());
}

TEST_F(SlaveWlanHalTest, dpp_defaults_are_reachable_through_base_pointer)
{
    auto hal                      = make_hal();
    bwl::slave_wlan_hal *base_hal = hal.get();

    EXPECT_FALSE(base_hal->init_dpp_relay());
    EXPECT_FALSE(base_hal->is_dpp_client_connected());
}

TEST_F(SlaveWlanHalTest, hal_conf_dpp_onboarding_disabled_by_default)
{
    bwl::hal_conf_t conf;
    EXPECT_FALSE(conf.enable_dpp_onboarding);

    auto hal = make_hal();
    EXPECT_FALSE(hal->get_hal_conf().enable_dpp_onboarding);
}

TEST_F(SlaveWlanHalTest, hal_conf_dpp_onboarding_is_passed_through)
{
    bwl::hal_conf_t conf;
    conf.enable_dpp_onboarding = true;

    auto hal = make_hal(true, conf);
    EXPECT_TRUE(hal->get_hal_conf().enable_dpp_onboarding);
}

TEST_F(SlaveWlanHalTest, internal_event_fd_is_valid)
{
    auto hal = make_hal();
    EXPECT_GE(hal->get_int_events_fd(), 0);
}

TEST_F(SlaveWlanHalTest, external_event_fds_default_to_invalid)
{
    auto hal = make_hal();
    EXPECT_EQ(-1, hal->get_ext_events_fd(0));
}

TEST_F(SlaveWlanHalTest, empty_queue_is_processed_successfully)
{
    auto hal = make_hal();
    EXPECT_TRUE(hal->process_int_events());
    EXPECT_TRUE(m_events.empty());
}

TEST_F(SlaveWlanHalTest, process_int_events_without_callback_fails)
{
    TestSlaveHal hal(nullptr);
    EXPECT_FALSE(hal.process_int_events());
}

TEST_F(SlaveWlanHalTest, connected_and_disconnected_events_are_delivered_in_order)
{
    using Event = TestSlaveHal::Event;
    auto hal    = make_hal();

    ASSERT_TRUE(hal->push(Event::Dpp_Client_Connected));
    ASSERT_TRUE(hal->push(Event::Dpp_Client_Disconnected));
    EXPECT_TRUE(hal->process_int_events());

    ASSERT_EQ(2u, m_events.size());
    EXPECT_EQ(static_cast<int>(Event::Dpp_Client_Connected), m_events[0]->first);
    EXPECT_EQ(static_cast<int>(Event::Dpp_Client_Disconnected), m_events[1]->first);

    // Queue is now drained
    m_events.clear();
    EXPECT_TRUE(hal->process_int_events());
    EXPECT_TRUE(m_events.empty());
}

TEST_F(SlaveWlanHalTest, frame_event_payload_is_delivered)
{
    using Event = TestSlaveHal::Event;
    auto hal    = make_hal();

    auto frame_event      = std::make_shared<bwl::slave_wlan_hal::sDppFrameEvent>();
    frame_event->tcp_type = 9;
    frame_event->frame    = {0x50, 0x6f, 0x9a, 0x1a, 0x01, 0x0d};

    ASSERT_TRUE(hal->push(Event::Dpp_Frame_Received, frame_event));
    EXPECT_TRUE(hal->process_int_events());

    ASSERT_EQ(1u, m_events.size());
    EXPECT_EQ(static_cast<int>(Event::Dpp_Frame_Received), m_events[0]->first);
    auto received =
        std::static_pointer_cast<bwl::slave_wlan_hal::sDppFrameEvent>(m_events[0]->second);
    ASSERT_NE(nullptr, received);
    EXPECT_EQ(9, received->tcp_type);
    EXPECT_EQ(frame_event->frame, received->frame);
}

TEST_F(SlaveWlanHalTest, chirp_event_payload_is_delivered)
{
    using Event = TestSlaveHal::Event;
    auto hal    = make_hal();

    auto chirp = std::make_shared<bwl::slave_wlan_hal::sDppChirpEvent>();
    for (uint8_t i = 0; i < 6; ++i) {
        chirp->enrollee_mac.oct[i] = static_cast<uint8_t>(0x10 + i);
    }
    for (uint8_t i = 0; i < 32; ++i) {
        chirp->hash[i] = i;
    }

    ASSERT_TRUE(hal->push(Event::Dpp_Chirp_Received, chirp));
    EXPECT_TRUE(hal->process_int_events());

    ASSERT_EQ(1u, m_events.size());
    EXPECT_EQ(static_cast<int>(Event::Dpp_Chirp_Received), m_events[0]->first);
    auto received =
        std::static_pointer_cast<bwl::slave_wlan_hal::sDppChirpEvent>(m_events[0]->second);
    ASSERT_NE(nullptr, received);
    EXPECT_EQ(0, memcmp(chirp->enrollee_mac.oct, received->enrollee_mac.oct, 6));
    EXPECT_EQ(0, memcmp(chirp->hash, received->hash, 32));
}

TEST_F(SlaveWlanHalTest, callback_failure_is_reported)
{
    using Event = TestSlaveHal::Event;
    auto hal    = make_hal(false);

    ASSERT_TRUE(hal->push(Event::Dpp_Client_Connected));
    EXPECT_FALSE(hal->process_int_events());
    EXPECT_EQ(1u, m_events.size());
}

TEST_F(SlaveWlanHalTest, presence_payload_is_delivered_unchanged)
{
    auto hal                      = make_hal();
    auto presence                 = std::make_shared<bwl::slave_wlan_hal::sDppPresenceRxEvent>();
    presence->enrollee_mac.oct[5] = 1;
    presence->ifname              = "wlan0";
    ASSERT_TRUE(hal->push(TestSlaveHal::Event::Dpp_Presence_Rx, presence));
    ASSERT_TRUE(hal->process_int_events());
    ASSERT_EQ(1u, m_events.size());
    EXPECT_EQ(static_cast<int>(TestSlaveHal::Event::Dpp_Presence_Rx), m_events[0]->first);
    EXPECT_EQ(presence, std::static_pointer_cast<bwl::slave_wlan_hal::sDppPresenceRxEvent>(
                            m_events[0]->second));
}

} // namespace tests
} // namespace bwl
