/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

// Controller desired CCE state only: no Controller context is set, so no indication is sent.
// Checks the desired state that drives ENABLE and the AP Capability Report re-send.

#include "../dpp_onboarding_task.h"
#include "db.h"

#include <bcl/beerocks_event_loop_impl.h>

#include <ambiorix_impl.h>
#include <ambiorix_runtime.h>

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace {

class TestableDppOnboardingTask : public son::dpp_onboarding_task {
public:
    using son::dpp_onboarding_task::dpp_onboarding_task;
    using son::dpp_onboarding_task::handle_event;
    using son::dpp_onboarding_task::wifi_backhaul_hold;
    using son::dpp_onboarding_task::work;

    /**
     * @brief Make the task's event wait expire immediately.
     */
    void expire_event_wait()
    {
        set_events_timeout(0);
        wait_for(0);
    }

    void handle_events_timeout(std::multiset<int> pending_events) override
    {
        timed_out_events = pending_events;
        ++timeout_count;
        son::dpp_onboarding_task::handle_events_timeout(std::move(pending_events));
    }

    std::multiset<int> timed_out_events;
    int timeout_count = 0;
};

class DppOnboardingTaskTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_log_conf.files_enabled  = "false";
        m_log_conf.stdout_enabled = "true";
        m_log_conf.global_levels  = "all";
        m_log_conf.syslog_levels  = "off";
        m_logger = std::make_unique<beerocks::logging>("dpp_onboarding_task_test", m_log_conf);

        m_event_loop             = std::make_shared<beerocks::EventLoopImpl>();
        m_amxrt                  = std::make_shared<beerocks::nbapi::Amxrt>(m_event_loop);
        char app_name[]          = "dpp_onboarding_task_test";
        std::vector<char *> argv = {app_name, nullptr};
        ASSERT_EQ(0, m_amxrt->Initialize(argv.size() - 1, argv.data(), nullptr));

        ASSERT_TRUE(m_event_loop->register_handlers(amxp_signal_fd(), {}));

        m_ambiorix = std::make_shared<beerocks::nbapi::AmbiorixImpl>(
            m_event_loop, std::vector<beerocks::nbapi::sActionsCallback>{},
            std::vector<beerocks::nbapi::sEvents>{}, std::vector<beerocks::nbapi::sFunctions>{});
        ASSERT_TRUE(m_ambiorix->load_datamodel(IEEE1905_ODL_PATH));

        m_master_conf.enable_dpp_cce = m_enable_dpp_cce;
        m_database                   = std::make_unique<son::db>(
            m_master_conf, *m_logger, tlvf::mac_from_string("11:22:33:44:55:66"), m_ambiorix);
        m_task = std::make_unique<TestableDppOnboardingTask>(*m_database, nullptr);
    }

    void TearDown() override
    {
        m_task.reset();
        m_database.reset();
        m_ambiorix.reset();
        m_event_loop.reset();
        m_amxrt.reset();
    }

    /**
     * @brief Add a bootstrap URI entry to the database.
     *
     * @param[in] alias Alias of the entry.
     * @param[in] public_key Public key of the entry.
     */
    void add_uri(const std::string &alias, const std::string &public_key)
    {
        son::db::sDppBootstrappingInfo info;
        info.alias      = alias;
        info.public_key = public_key;
        std::string error;
        ASSERT_TRUE(m_database->add_dpp_bootstrap_info(std::move(info), error)) << error;
    }

    /**
     * @brief Add an Agent whose backhaul topology_task recorded as Wi-Fi.
     *
     * @param[in] al_mac AL MAC address of the Agent.
     * @return The Agent, so the test can change its backhaul later.
     */
    std::shared_ptr<prplmesh::controller::db::Agent>
    add_wifi_backhaul_agent(const std::string &al_mac)
    {
        auto agent = m_database->m_agents.add(tlvf::mac_from_string(al_mac));
        agent->backhaul.backhaul_iface_type = beerocks::IFACE_TYPE_WIFI_UNSPECIFIED;
        return agent;
    }

    /**
     * @brief Mark an entry onboarded, as dpp_protocol_task does before pushing CONF_RECEIVED.
     *
     * @param[in] alias Alias of the bootstrap entry to mark.
     */
    void onboard(const std::string &alias)
    {
        auto *info = m_database->get_dpp_bootstrap_info(alias);
        ASSERT_NE(nullptr, info);
        info->onboarded = true;
        m_task->handle_event(son::dpp_onboarding_task::CONF_RECEIVED, nullptr);
    }

    beerocks::config_file::SConfigLog m_log_conf{};
    std::unique_ptr<beerocks::logging> m_logger;
    std::shared_ptr<beerocks::nbapi::Amxrt> m_amxrt;
    std::shared_ptr<beerocks::EventLoopImpl> m_event_loop;
    std::shared_ptr<beerocks::nbapi::AmbiorixImpl> m_ambiorix;
    // Controller.Configuration.EnableDPPCCE; true is the production default (sDbMasterConfig{}
    // is false).
    bool m_enable_dpp_cce = true;
    son::db::sDbMasterConfig m_master_conf{};
    std::unique_ptr<son::db> m_database;
    std::unique_ptr<TestableDppOnboardingTask> m_task;
};

// cppcheck-suppress syntaxError
TEST_F(DppOnboardingTaskTest, no_uri_cce_desired)
{
    EXPECT_FALSE(m_task->is_cce_desired());
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

/** Controller started with Controller.Configuration.EnableDPPCCE = false. */
class DppOnboardingTaskCceDisabledTest : public DppOnboardingTaskTest {
protected:
    DppOnboardingTaskCceDisabledTest() { m_enable_dpp_cce = false; }
};

// EnableDPPCCE=false: CCE is desired only while a URI is stored.
TEST_F(DppOnboardingTaskCceDisabledTest, cce_waits_for_first_uri)
{
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());
    // A joining agent (AP Capability Report) does not enable it either.
    m_task->send_cce_to_agent(tlvf::mac_from_string("02:00:00:00:00:01"));
    EXPECT_FALSE(m_task->is_cce_desired());

    add_uri("enrollee1", "KEY1");
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee1"));
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());
}

// EnableDPPCCE set to false at runtime withdraws the CCE; setting it back re-enables it.
TEST_F(DppOnboardingTaskTest, runtime_disable_withdraws_cce)
{
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    m_database->settings_enable_dpp_cce(false);
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());
    // A joining agent gets DISABLE and does not re-enable it.
    m_task->send_cce_to_agent(tlvf::mac_from_string("02:00:00:00:00:01"));
    EXPECT_FALSE(m_task->is_cce_desired());
    m_database->settings_enable_dpp_cce(true);
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

// EnableDPPCCE set to false at runtime keeps the CCE while a URI is stored.
TEST_F(DppOnboardingTaskTest, runtime_disable_keeps_cce_with_uri)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_database->settings_enable_dpp_cce(false);
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee1"));
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());
}

// EnableDPPCCE=false: an Agent with a Wi-Fi backhaul enables CCE without any URI
// (EasyMesh 5.3.10.2), and it stays enabled while that backhaul lasts.
TEST_F(DppOnboardingTaskCceDisabledTest, wifi_backhaul_enables_cce_without_uri)
{
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());
    add_wifi_backhaul_agent("02:00:00:00:00:01");
    m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
    m_task->execute();
    EXPECT_TRUE(m_task->is_cce_desired());
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
}

// EnableDPPCCE set to false at runtime does not withdraw the CCE while an Agent has a Wi-Fi
// backhaul (EasyMesh 5.3.10.2).
TEST_F(DppOnboardingTaskTest, runtime_disable_keeps_cce_with_wifi_backhaul)
{
    m_task->work();
    add_wifi_backhaul_agent("02:00:00:00:00:01");
    m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
    m_task->execute();
    m_database->settings_enable_dpp_cce(false);
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

// EnableDPPCCE=false: the CCE is withdrawn once the last Wi-Fi backhaul is gone for the hold time.
TEST_F(DppOnboardingTaskCceDisabledTest, wifi_backhaul_gone_withdraws_cce)
{
    auto agent = add_wifi_backhaul_agent("02:00:00:00:00:01");
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());

    // Within the hold time a Topology Response reporting Ethernet does not withdraw it.
    agent->backhaul.backhaul_iface_type = beerocks::IFACE_TYPE_ETHERNET;
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());

    m_task->wifi_backhaul_hold = std::chrono::milliseconds(0);
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());

    agent->backhaul.backhaul_iface_type = beerocks::IFACE_TYPE_WIFI_UNSPECIFIED;
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    ASSERT_TRUE(m_database->m_agents.erase(agent->al_mac));
    m_task->work();
    EXPECT_FALSE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, uri_provisioned_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, session_failure_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->handle_event(son::dpp_onboarding_task::FAIL, nullptr);
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, session_timeout_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->handle_events_timeout({});
    EXPECT_TRUE(m_task->is_cce_desired());
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, success_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    onboard("enrollee1");
    EXPECT_TRUE(m_task->is_cce_desired());
    // Same (onboarded) URI still stored: no DISABLE.
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, uri_removal_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee1"));
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

// Whole-store clear never withdraws the CCE, also after success.
TEST_F(DppOnboardingTaskTest, uri_clear_after_success_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    onboard("enrollee1");
    ASSERT_TRUE(m_task->is_cce_desired());
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee1"));
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, new_uri_after_success_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    onboard("enrollee1");
    ASSERT_TRUE(m_task->is_cce_desired());
    add_uri("enrollee2", "KEY2");
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    EXPECT_EQ(2U, m_database->get_dpp_bootstrap_info_count());
}

// Review point 5: completion is tracked per URI, not for the whole store.
TEST_F(DppOnboardingTaskTest, second_uri_onboarding_keeps_cce_desired)
{
    add_uri("enrollee1", "KEY1");
    add_uri("enrollee2", "KEY2");
    m_task->work();
    ASSERT_TRUE(m_task->is_cce_desired());
    onboard("enrollee1");
    EXPECT_TRUE(m_task->is_cce_desired());
    EXPECT_TRUE(m_database->has_pending_dpp_bootstrap_info());
    // URI store unchanged: the task must still wait for enrollee2.
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
    onboard("enrollee2");
    EXPECT_FALSE(m_database->has_pending_dpp_bootstrap_info());
    EXPECT_TRUE(m_task->is_cce_desired());
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, removing_pending_uri_keeps_cce_when_rest_onboarded)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    onboard("enrollee1");
    add_uri("enrollee2", "KEY2");
    m_task->work();
    ASSERT_TRUE(m_task->is_cce_desired());
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee2"));
    m_task->work();
    EXPECT_TRUE(m_task->is_cce_desired());
}

// A URI change is synced when it is notified, not deferred to a later work() that would reset
// a session started by a chirp in between. Observable: clearing the store
// while waiting for Authentication drops the pending Auth events on the trigger alone, so
// the expired wait never times out. Deferred to work(), the wait would time out once.
TEST_F(DppOnboardingTaskTest, bootstrap_trigger_syncs_store_immediately)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->handle_event(son::dpp_onboarding_task::AUTH_STARTED, nullptr);
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee1"));
    m_task->handle_event(son::dpp_onboarding_task::BOOTSTRAP_TRIGGERED, nullptr);
    // No Auth events are left pending, so this pass ends the event wait.
    m_task->execute();
    m_task->expire_event_wait();
    m_task->execute();
    EXPECT_EQ(0, m_task->timeout_count);
    EXPECT_TRUE(m_task->is_cce_desired());
}

// A (restarted) Authentication Request re-arms the wait; the URI stays pending.
TEST_F(DppOnboardingTaskTest, auth_started_keeps_onboarding_pending)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->handle_event(son::dpp_onboarding_task::AUTH_STARTED, nullptr);
    m_task->handle_event(son::dpp_onboarding_task::AUTH_STARTED, nullptr);
    EXPECT_TRUE(m_task->is_cce_desired());
    onboard("enrollee1");
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, send_cce_to_agent_without_controller_is_safe)
{
    m_task->send_cce_to_agent(tlvf::mac_from_string("02:00:00:00:00:01"));
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->send_cce_to_agent(tlvf::mac_from_string("02:00:00:00:00:01"));
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, uri_clear_never_disables_cce)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    ASSERT_TRUE(m_database->remove_dpp_bootstrap_info("enrollee1"));
    m_task->event_received(son::dpp_onboarding_task::BOOTSTRAP_TRIGGERED);
    EXPECT_TRUE(m_task->is_cce_desired());
    m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, wifi_observation_preserves_auth_events_and_deadline)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    // A pending URI keeps the task IDLE; AUTH_STARTED enters WAIT_AUTH.
    m_task->event_received(son::dpp_onboarding_task::AUTH_STARTED);
    m_task->expire_event_wait();
    m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
    m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
    m_task->execute();
    // An expired deadline must not be rearmed by a repeated topology observation.
    EXPECT_EQ(1, m_task->timeout_count);
    using Task = son::dpp_onboarding_task;
    const std::multiset<int> expected{Task::AUTH_SUCCESS,       Task::AUTH_INIT_FAILED,
                                      Task::CONF_SENT,          Task::CONF_RECEIVED,
                                      Task::CONF_FAILED,        Task::FAIL,
                                      Task::BOOTSTRAP_TRIGGERED};
    EXPECT_EQ(expected, m_task->timed_out_events);
    EXPECT_TRUE(m_task->is_cce_desired());
}

TEST_F(DppOnboardingTaskTest, wifi_observation_and_resend_preserve_configuration_wait)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->event_received(son::dpp_onboarding_task::AUTH_STARTED);
    m_task->event_received(son::dpp_onboarding_task::AUTH_SUCCESS);
    m_task->expire_event_wait();
    m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
    m_task->send_cce_to_agent(tlvf::mac_from_string("02:00:00:00:00:01"));
    m_task->execute();
    EXPECT_EQ(1, m_task->timeout_count);
    using Task = son::dpp_onboarding_task;
    const std::multiset<int> expected{Task::CONF_SENT, Task::CONF_RECEIVED, Task::CONF_FAILED,
                                      Task::FAIL, Task::BOOTSTRAP_TRIGGERED};
    EXPECT_EQ(expected, m_task->timed_out_events);
    EXPECT_TRUE(m_task->is_cce_desired());
}

// A new Authentication Request while waiting for Configuration means the session was
// replaced: the task waits for Authentication again instead of for the old Configuration.
TEST_F(DppOnboardingTaskTest, auth_started_in_configuration_wait_restarts_auth_wait)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->event_received(son::dpp_onboarding_task::AUTH_STARTED);
    m_task->event_received(son::dpp_onboarding_task::AUTH_SUCCESS);
    m_task->event_received(son::dpp_onboarding_task::AUTH_STARTED);
    m_task->expire_event_wait();
    m_task->execute();
    EXPECT_EQ(1, m_task->timeout_count);
    using Task = son::dpp_onboarding_task;
    const std::multiset<int> expected{Task::AUTH_SUCCESS,       Task::AUTH_INIT_FAILED,
                                      Task::CONF_SENT,          Task::CONF_RECEIVED,
                                      Task::CONF_FAILED,        Task::FAIL,
                                      Task::BOOTSTRAP_TRIGGERED};
    EXPECT_EQ(expected, m_task->timed_out_events);
}

TEST_F(DppOnboardingTaskTest, repeated_wifi_observation_keeps_empty_store_idle)
{
    for (int i = 0; i < 3; ++i) {
        m_task->event_received(son::dpp_onboarding_task::WIFI_BACKHAUL_OBSERVED);
        m_task->work();
    }
    EXPECT_TRUE(m_task->is_cce_desired());
    m_task->expire_event_wait();
    m_task->execute();
    EXPECT_EQ(0, m_task->timeout_count);
    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
}

TEST_F(DppOnboardingTaskTest, targeted_resend_reconciles_pending_uri_before_work)
{
    add_uri("enrollee1", "KEY1");
    m_task->send_cce_to_agent(tlvf::mac_from_string("02:00:00:00:00:01"));
    EXPECT_TRUE(m_task->is_cce_desired());
}

// A pending URI without any Authentication Request is not a failure: no event wait is armed.
TEST_F(DppOnboardingTaskTest, pending_uri_stays_idle_without_failure)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->expire_event_wait();
    m_task->execute();
    EXPECT_EQ(0, m_task->timeout_count);
}

// Adding an unrelated URI while waiting for Authentication keeps the session and its wait.
TEST_F(DppOnboardingTaskTest, unrelated_uri_added_keeps_wait_auth)
{
    add_uri("enrollee1", "KEY1");
    m_task->work();
    m_task->event_received(son::dpp_onboarding_task::AUTH_STARTED);
    add_uri("enrollee2", "KEY2");
    m_task->work();
    m_task->expire_event_wait();
    m_task->execute();
    EXPECT_EQ(1, m_task->timeout_count);
}

} // namespace
