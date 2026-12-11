/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../dpp_enrollee_chirp_campaign.h"

#include <gtest/gtest.h>

#include <memory>
#include <stdlib.h>
#include <type_traits>
#include <unistd.h>

using namespace beerocks;
using namespace beerocks::dpp_enrollee;
using Campaign = DppEnrolleeChirpCampaign;
using State    = Campaign::eDppChirpState;
using Event    = bwl::sta_dpp::eEnrolleeEvent;

namespace {

const std::string kIface = "wl0-sta";

class FakeHost : public DppChirpHost {
public:
    FakeHost()
    {
        bootstrap.id                  = 7;
        bootstrap.generation          = 1;
        bootstrap.validation_required = false;
        bootstrap.chan_list           = "115/36";
    }

    bool chirp_allowed() const override { return allowed; }
    bool agent_unconfigured() const override { return unconfigured; }
    std::vector<sChirpBsta> chirp_bstas() const override
    {
        sChirpBsta bsta;
        bsta.iface      = kIface;
        bsta.generation = 1;
        bsta.not_before = not_before;
        return {bsta};
    }
    bool chirp_radio(const std::string &, eFreqType &band, ChannelDfsMap &) const override
    {
        band = eFreqType::FREQ_5G;
        return true;
    }
    eFreqType preferred_band() const override { return eFreqType::FREQ_5G; }
    const DppBootstrapCache *main_bootstrap(const std::string &iface) const override
    {
        return iface == kIface ? &bootstrap : nullptr;
    }
    bool chirp_start(const std::string &, uint32_t id) override
    {
        start_ids.push_back(id);
        return start_ok;
    }
    eChirpStopResult chirp_stop(const std::string &) override
    {
        ++stops;
        return eChirpStopResult::OK;
    }
    bool request_cce_scan(const std::string &) override
    {
        ++scans;
        return true;
    }
    void read_scan_results(const std::string &, std::vector<bwl::sScanResult> &) override {}
    bwl::sta_dpp::eBootstrapValidation
    validate_bootstrap(const std::string &, uint32_t, const std::string &, std::string &) override
    {
        return bwl::sta_dpp::eBootstrapValidation::VALID;
    }
    bool bootstrap_gen(const std::string &, const std::string &, const std::string &,
                       bwl::sta_dpp::sBootstrapResult &) override
    {
        return false;
    }

    bool allowed      = true;
    bool unconfigured = true;
    bool start_ok     = true;
    Campaign::Clock::time_point not_before{};
    DppBootstrapCache bootstrap;
    std::vector<uint32_t> start_ids;
    int stops = 0;
    int scans = 0;
};
class DppEnrolleeChirpCampaignTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        char tmpl[] = "/tmp/dpp_enrollee_ks_XXXXXX";
        ASSERT_NE(mkdtemp(tmpl), nullptr);
        m_dir = tmpl;
        // Nothing touches the disk until load_or_create().
        m_key_store = std::make_unique<DppEnrolleeKeyStore>(m_dir + "/key.pem");
        m_campaign  = std::make_unique<Campaign>(m_host, *m_key_store, [this]() { return m_now; });
    }
    void TearDown() override
    {
        m_campaign.reset();
        m_key_store.reset();
        if (!m_dir.empty()) {
            rmdir(m_dir.c_str());
        }
    }

    State state() const { return m_campaign->campaign().state; }
    void advance(int seconds) { m_now += std::chrono::seconds(seconds); }
    // Run once per second until the campaign reaches target, at most max_seconds.
    bool run_until(State target, int max_seconds)
    {
        m_campaign->run();
        for (int i = 0; i < max_seconds && state() != target; ++i) {
            advance(1);
            m_campaign->run();
        }
        return state() == target;
    }
    // IDLE -> WATCH -> (fallback due) PAUSE -> PASS.
    void start_first_pass()
    {
        ASSERT_TRUE(run_until(State::WATCH, 0));
        ASSERT_TRUE(run_until(State::PASS, m_campaign->DPP_CHIRP_FALLBACK_FIRST_SECONDS + 60));
    }

    FakeHost m_host;
    Campaign::Clock::time_point m_now = Campaign::Clock::time_point{} + std::chrono::hours(1);
    std::string m_dir;
    std::unique_ptr<DppEnrolleeKeyStore> m_key_store;
    std::unique_ptr<Campaign> m_campaign;
};

} // namespace
TEST_F(DppEnrolleeChirpCampaignTest, not_eligible_stays_idle)
{
    m_host.allowed = false;
    EXPECT_FALSE(run_until(State::WATCH, 30));
    EXPECT_EQ(state(), State::IDLE);
    EXPECT_EQ(m_host.scans, 0);
    EXPECT_TRUE(m_host.start_ids.empty());
}

TEST_F(DppEnrolleeChirpCampaignTest, settling_bsta_is_not_a_candidate)
{
    m_host.not_before = m_now + std::chrono::seconds(20);
    m_campaign->run();
    EXPECT_EQ(state(), State::IDLE);
    EXPECT_TRUE(run_until(State::WATCH, 30));
}

TEST_F(DppEnrolleeChirpCampaignTest, ready_starts_in_watch_and_scans)
{
    m_campaign->run();
    EXPECT_EQ(state(), State::WATCH);
    EXPECT_TRUE(m_campaign->campaign().fallback.armed);
    EXPECT_GE(m_host.scans, 1);
    EXPECT_TRUE(m_host.start_ids.empty());
    EXPECT_TRUE(m_campaign->owned_iface().empty());
}

TEST_F(DppEnrolleeChirpCampaignTest, cce_scan_done_reads_without_a_new_scan)
{
    m_campaign->run();
    ASSERT_EQ(state(), State::WATCH);
    ASSERT_EQ(m_host.scans, 1);
    const auto next_round = m_campaign->campaign().deadline;
    ASSERT_GT(next_round, m_now);

    // The only requested scan ended: read now instead of at the first read.
    advance(3);
    m_campaign->handle_cce_scan_done(kIface, true);
    EXPECT_TRUE(m_campaign->campaign().watch_early_read);
    EXPECT_EQ(m_campaign->campaign().deadline, m_now);

    m_campaign->run();
    EXPECT_EQ(state(), State::WATCH);
    EXPECT_FALSE(m_campaign->campaign().watch_early_read);
    EXPECT_EQ(m_host.scans, 1) << "an early read starts no scan";
    EXPECT_EQ(m_campaign->campaign().deadline, next_round) << "the round keeps its next read";
    EXPECT_TRUE(m_host.start_ids.empty());

    // The next round scans again.
    m_now = next_round;
    m_campaign->run();
    EXPECT_EQ(m_host.scans, 2);
}

TEST_F(DppEnrolleeChirpCampaignTest, cce_scan_done_ignores_unrequested_and_repeated_ends)
{
    m_campaign->run();
    ASSERT_EQ(state(), State::WATCH);
    const auto next_round = m_campaign->campaign().deadline;
    advance(3);

    // No scan of this round: keep waiting.
    m_campaign->handle_cce_scan_done("wl1-sta", true);
    EXPECT_FALSE(m_campaign->campaign().watch_early_read);
    EXPECT_EQ(m_campaign->campaign().deadline, next_round);

    // A failed scan also ends the round.
    m_campaign->handle_cce_scan_done(kIface, false);
    EXPECT_TRUE(m_campaign->campaign().watch_early_read);
    m_campaign->run();
    EXPECT_EQ(m_campaign->campaign().deadline, next_round);

    // A repeated end reads nothing more.
    m_campaign->handle_cce_scan_done(kIface, true);
    EXPECT_FALSE(m_campaign->campaign().watch_early_read);
    EXPECT_EQ(m_campaign->campaign().deadline, next_round);
    EXPECT_EQ(m_host.scans, 1);
}

TEST_F(DppEnrolleeChirpCampaignTest, cce_scan_done_outside_watch_is_ignored)
{
    start_first_pass();
    const auto deadline = m_campaign->campaign().deadline;
    m_campaign->handle_cce_scan_done(kIface, true);
    EXPECT_EQ(state(), State::PASS);
    EXPECT_FALSE(m_campaign->campaign().watch_early_read);
    EXPECT_EQ(m_campaign->campaign().deadline, deadline);
}

TEST_F(DppEnrolleeChirpCampaignTest, due_fallback_starts_a_pass_with_main_bootstrap)
{
    m_campaign->run();
    ASSERT_EQ(state(), State::WATCH);
    advance(m_campaign->DPP_CHIRP_FALLBACK_FIRST_SECONDS - 10);
    m_campaign->run();
    EXPECT_EQ(state(), State::WATCH) << "fallback not due yet";
    ASSERT_TRUE(run_until(State::PASS, 120));
    EXPECT_TRUE(m_campaign->campaign().fallback_cycle);
    ASSERT_EQ(m_host.start_ids.size(), 1u);
    EXPECT_EQ(m_host.start_ids[0], 7u);
    EXPECT_EQ(m_campaign->campaign().iface, kIface);
    EXPECT_EQ(m_campaign->owned_iface(), kIface);
}
TEST_F(DppEnrolleeChirpCampaignTest, auth_request_moves_pass_to_exchange)
{
    start_first_pass();
    m_campaign->handle_enrollee_event("wl1-sta", Event::AUTH_REQUEST_RX, 0);
    EXPECT_EQ(state(), State::PASS) << "event of another bSTA";
    m_campaign->handle_enrollee_event(kIface, Event::AUTH_REQUEST_RX, 0);
    EXPECT_EQ(state(), State::EXCHANGE);
    EXPECT_TRUE(m_campaign->campaign().auth_pending);
    // The supplicant chirp may still run until the Auth Request is accepted.
    EXPECT_EQ(m_campaign->owned_iface(), kIface);
}

TEST_F(DppEnrolleeChirpCampaignTest, ignored_auth_request_ends_the_pass)
{
    start_first_pass();
    m_campaign->handle_enrollee_event(kIface, Event::AUTH_REQUEST_RX, 0);
    m_campaign->handle_enrollee_event(kIface, Event::AUTH_REQUEST_IGNORED, 0);
    EXPECT_EQ(state(), State::PAUSE);
    EXPECT_EQ(m_campaign->campaign().passes, 1);
    EXPECT_EQ(m_host.stops, 1);
    EXPECT_TRUE(m_campaign->owned_iface().empty());
}

TEST_F(DppEnrolleeChirpCampaignTest, unusable_configuration_restarts_bsta_once)
{
    start_first_pass();
    m_campaign->handle_enrollee_event(kIface, Event::AUTH_REQUEST_RX, 0);
    m_campaign->handle_enrollee_event(kIface, Event::AUTH_SUCCESS, 0);
    m_campaign->handle_enrollee_event(kIface, Event::CONF_RECEIVED, 0);
    EXPECT_TRUE(m_campaign->owned_iface().empty());
    advance(m_campaign->DPP_CHIRP_EXCHANGE_WAIT_SECONDS - 1);
    m_campaign->run();
    EXPECT_EQ(state(), State::EXCHANGE);
    EXPECT_FALSE(m_campaign->take_restart_bsta());
    advance(1);
    m_campaign->run();
    EXPECT_EQ(state(), State::PAUSE);
    EXPECT_EQ(m_campaign->campaign().retry_iface, kIface);
    EXPECT_TRUE(m_campaign->take_restart_bsta());
    EXPECT_FALSE(m_campaign->take_restart_bsta());
}

TEST_F(DppEnrolleeChirpCampaignTest, spent_cycle_returns_to_watch)
{
    start_first_pass();
    const int passes = m_campaign->DPP_CHIRP_PASSES_PER_CYCLE;
    for (int pass = 1; pass <= passes; ++pass) {
        ASSERT_EQ(state(), State::PASS) << "pass " << pass;
        // DPP-CHIRP-STOPPED: the supplicant chirp already ended, no StopActiveChirp.
        m_campaign->handle_enrollee_event(kIface, Event::CHIRP_STOPPED, 0);
        if (pass < passes) {
            ASSERT_EQ(state(), State::PAUSE);
            EXPECT_EQ(m_campaign->campaign().passes, pass);
            ASSERT_TRUE(run_until(State::PASS, 120));
        }
    }
    EXPECT_EQ(state(), State::WATCH);
    EXPECT_EQ(m_campaign->campaign().passes, 0);
    EXPECT_EQ(m_host.start_ids.size(), static_cast<size_t>(passes));
    EXPECT_EQ(m_host.stops, 0);
}
TEST_F(DppEnrolleeChirpCampaignTest, backhaul_connection_ends_the_campaign)
{
    start_first_pass();
    m_campaign->handle_enrollee_event(kIface, Event::AUTH_SUCCESS, 0);
    m_campaign->backhaul_connected(kIface);
    EXPECT_EQ(state(), State::DONE);
    EXPECT_FALSE(m_campaign->take_restart_bsta());
    advance(m_campaign->DPP_CHIRP_HOLD_MAX_SECONDS);
    m_campaign->run();
    EXPECT_EQ(state(), State::DONE);
    EXPECT_EQ(m_host.start_ids.size(), 1u);
    EXPECT_FALSE(m_campaign->holds_wait_wps(m_now));
}

TEST_F(DppEnrolleeChirpCampaignTest, wait_wps_hold_is_capped)
{
    EXPECT_FALSE(m_campaign->holds_wait_wps(m_now)) << "IDLE holds nothing";
    start_first_pass();
    EXPECT_TRUE(m_campaign->holds_wait_wps(m_now));
    EXPECT_TRUE(m_campaign->holds_wait_wps(
        m_now - std::chrono::seconds(m_campaign->DPP_CHIRP_HOLD_MAX_SECONDS)));
    EXPECT_FALSE(m_campaign->holds_wait_wps(
        m_now - std::chrono::seconds(m_campaign->DPP_CHIRP_HOLD_MAX_SECONDS + 1)));
}

TEST_F(DppEnrolleeChirpCampaignTest, configured_agent_releases_the_hold)
{
    start_first_pass();
    m_host.unconfigured = false;
    EXPECT_FALSE(m_campaign->holds_wait_wps(m_now));
}

TEST_F(DppEnrolleeChirpCampaignTest, stop_owned_is_idempotent)
{
    m_campaign->stop_owned("no chirp");
    EXPECT_EQ(m_host.stops, 0);
    start_first_pass();
    m_campaign->stop_owned("test");
    EXPECT_EQ(m_host.stops, 1);
    EXPECT_EQ(state(), State::PAUSE);
    EXPECT_EQ(m_campaign->campaign().passes, 0) << "a stopped pass is not counted";
    EXPECT_EQ(m_campaign->campaign().retry_iface, kIface);
    EXPECT_TRUE(m_campaign->owned_iface().empty());
    m_campaign->stop_owned("test again");
    EXPECT_EQ(m_host.stops, 1);
    // Events of the stopped pass are ignored.
    m_campaign->handle_enrollee_event(kIface, Event::CHIRP_STOPPED, 0);
    EXPECT_EQ(state(), State::PAUSE);
    EXPECT_EQ(m_campaign->campaign().passes, 0);
}

TEST_F(DppEnrolleeChirpCampaignTest, refused_start_retries_later)
{
    m_host.start_ok = false;
    m_campaign->run();
    ASSERT_EQ(state(), State::WATCH);
    advance(m_campaign->DPP_CHIRP_FALLBACK_FIRST_SECONDS);
    ASSERT_TRUE(run_until(State::PAUSE, 60));
    while (m_host.start_ids.empty() && state() == State::PAUSE) {
        advance(1);
        m_campaign->run();
    }
    ASSERT_EQ(m_host.start_ids.size(), 1u);
    EXPECT_EQ(state(), State::PAUSE);
    m_host.start_ok = true;
    advance(m_campaign->DPP_CHIRP_RETRY_SECONDS - 1);
    m_campaign->run();
    EXPECT_EQ(state(), State::PAUSE) << "retry not due yet";
    advance(1);
    m_campaign->run();
    EXPECT_EQ(state(), State::PASS);
    EXPECT_EQ(m_host.start_ids.size(), 2u);
}

TEST_F(DppEnrolleeChirpCampaignTest, state_names)
{
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(State::IDLE), "IDLE");
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(State::PASS), "PASS");
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(State::PAUSE), "PAUSE");
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(State::EXCHANGE), "EXCHANGE");
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(State::WATCH), "WATCH");
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(State::DONE), "DONE");
    EXPECT_STREQ(Campaign::dpp_chirp_state_name(static_cast<State>(99)), "UNKNOWN");
}

// Key material: a PrivateKeyCopy is never copied, so only one copy is ever cleansed.
static_assert(!std::is_copy_constructible<PrivateKeyCopy>::value,
              "PrivateKeyCopy must not be copy constructible");
static_assert(!std::is_copy_assignable<PrivateKeyCopy>::value,
              "PrivateKeyCopy must not be copy assignable");
