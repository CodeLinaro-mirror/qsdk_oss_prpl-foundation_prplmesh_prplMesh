/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "db.h"
#include "on_action.h"

#include <bcl/beerocks_config_file.h>
#include <bcl/beerocks_event_loop_impl.h>
#include <bcl/beerocks_logging.h>

#include <ambiorix_impl.h>
#include <ambiorix_runtime.h>
#include <amxd/amxd_dm.h>
#include <amxd/amxd_object.h>
#include <amxd/amxd_transaction.h>
#include <amxp/amxp_signal.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
std::vector<std::string> g_bootstrapping_triggers;
} // namespace

// controller.cpp is not linked here; record the trigger instead of running onboarding.
void son::Controller::notify_dpp_bootstrapping_trigger(const std::string &reason)
{
    g_bootstrapping_triggers.push_back(reason);
}

namespace {

const std::string g_dpp_uri =
    "DPP:C:81/1;V:3;"
    "K:MDkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDIgADesMV9KvHJ+ih374aYRoZlNHUdSjV1uZx2mHhRgotxmI=;;";

/**
 * @brief No-op event callback used to subscribe without side effects.
 *
 * @param[in] sig_name Signal name (unused).
 * @param[in] data Event data (unused).
 * @param[in] priv Private pointer (unused).
 */
void ignore_event(const char *const sig_name, const amxc_var_t *const data, void *const priv)
{
    (void)sig_name;
    (void)data;
    (void)priv;
}

class ProvisionedDppEventTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        m_log_conf.sLog.global_levels = "error,fatal,warning";
        m_log_conf.sLog.syslog_levels = "off";
        m_logger.reset(new beerocks::logging("provisioned_dpp_event_test", m_log_conf.sLog));

        m_event_loop             = std::make_shared<beerocks::EventLoopImpl>();
        m_amxrt                  = std::make_shared<beerocks::nbapi::Amxrt>(m_event_loop);
        char app_name[]          = "provisioned_dpp_event_test";
        std::vector<char *> argv = {app_name, nullptr};

        ASSERT_EQ(0, m_amxrt->Initialize(argv.size() - 1, argv.data(), nullptr));

        ASSERT_TRUE(m_event_loop->register_handlers(amxp_signal_fd(), {}));

        // Only the ProvisionedDPP handlers run; the others need a full Controller.
        auto events = prplmesh::controller::actions::get_events_list();
        for (auto &event : events) {
            if (event.name.rfind("event_provisioned_dpp_", 0) != 0) {
                event.callback = ignore_event;
            }
        }
        m_ambiorix = std::make_shared<beerocks::nbapi::AmbiorixImpl>(
            m_event_loop, prplmesh::controller::actions::get_actions_callback_list(), events,
            std::vector<beerocks::nbapi::sFunctions>{});
        ASSERT_TRUE(m_ambiorix->load_datamodel(CONTROLLER_ODL_PATH));

        m_database = std::make_unique<son::db>(m_db_config, *m_logger,
                                               tlvf::mac_from_string("02:00:00:00:00:01"), nullptr);
        // Never constructed: the recording notify above does not touch members.
        m_database->set_controller_ctx(reinterpret_cast<son::Controller *>(m_controller_storage));
        prplmesh::controller::actions::g_database = m_database.get();
        read_all_pending_signals();
        g_bootstrapping_triggers.clear();
    }

    void TearDown() override
    {
        prplmesh::controller::actions::g_database = nullptr;
        m_database.reset();
        m_ambiorix.reset();
        m_event_loop.reset();
        m_amxrt.reset();
    }

    /**
     * @brief Process all pending ambiorix signals.
     */
    void read_all_pending_signals()
    {
        while (amxp_signal_read() == 0)
            ;
    }

    /**
     * @brief Add a ProvisionedDPP instance, like ProvisionedDPP.+{Alias=...,DPPURI=...}.
     *
     * Uses one transaction and no later update.
     *
     * @param[in] alias Alias of the new instance.
     * @param[in] dpp_uri DPPURI of the new instance.
     */
    void add_provisioned_dpp(const std::string &alias, const std::string &dpp_uri)
    {
        amxd_trans_t trans;
        ASSERT_EQ(amxd_status_ok, amxd_trans_init(&trans));
        amxd_trans_select_pathf(&trans, DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.");
        amxd_trans_add_inst(&trans, 0, nullptr);
        amxd_trans_set_value(cstring_t, &trans, "Alias", alias.c_str());
        if (!dpp_uri.empty()) {
            amxd_trans_set_value(cstring_t, &trans, "DPPURI", dpp_uri.c_str());
        }
        EXPECT_EQ(amxd_status_ok, amxd_trans_apply(&trans, beerocks::nbapi::Amxrt::getDatamodel()));
        amxd_trans_clean(&trans);
        read_all_pending_signals();
    }

    /**
     * @brief Read ProvisionedDPP.<index>.DPPURI from the data model.
     *
     * @param[in] index Instance index.
     * @return The value, or an empty string if the instance does not exist.
     */
    std::string get_dm_dpp_uri(uint32_t index)
    {
        auto object = amxd_dm_findf(beerocks::nbapi::Amxrt::getDatamodel(),
                                    DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.%u.", index);
        if (!object) {
            return std::string();
        }
        char *value        = amxd_object_get_cstring_t(object, "DPPURI", nullptr);
        std::string result = value ? value : "";
        free(value);
        return result;
    }

    /**
     * @brief Load saved ProvisionedDPP instances the way the controller ODL is loaded.
     *
     * Same state as the startup load: events off and g_database null, so DPPURI values the
     * parser rejects are accepted. Instances get index 1, 2, ... in order.
     *
     * @param[in] saved Alias and DPPURI per instance; an empty DPPURI is left unset.
     */
    void load_saved_provisioned_dpp(const std::vector<std::pair<std::string, std::string>> &saved)
    {
        auto *dm = beerocks::nbapi::Amxrt::getDatamodel();

        prplmesh::controller::actions::g_database = nullptr;
        amxp_sigmngr_enable(&dm->sigmngr, false);
        amxd_trans_t trans;
        amxd_trans_init(&trans);
        uint32_t index = 0;
        for (const auto &instance : saved) {
            amxd_trans_select_pathf(&trans, DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.");
            amxd_trans_add_inst(&trans, ++index, nullptr);
            amxd_trans_set_value(cstring_t, &trans, "Alias", instance.first.c_str());
            if (!instance.second.empty()) {
                amxd_trans_set_value(cstring_t, &trans, "DPPURI", instance.second.c_str());
            }
        }
        EXPECT_EQ(amxd_status_ok, amxd_trans_apply(&trans, dm));
        amxd_trans_clean(&trans);
        amxp_sigmngr_enable(&dm->sigmngr, true);
        read_all_pending_signals();
        prplmesh::controller::actions::g_database = m_database.get();
    }
    beerocks::config_file::sConfigMaster m_log_conf{};
    son::db::sDbMasterConfig m_db_config{};
    std::unique_ptr<beerocks::logging> m_logger;
    std::shared_ptr<beerocks::nbapi::Amxrt> m_amxrt;
    std::shared_ptr<beerocks::EventLoopImpl> m_event_loop;
    std::shared_ptr<beerocks::nbapi::AmbiorixImpl> m_ambiorix;
    std::unique_ptr<son::db> m_database;
    alignas(son::Controller) unsigned char m_controller_storage[sizeof(son::Controller)];
};

// cppcheck-suppress syntaxError
TEST_F(ProvisionedDppEventTest, create_with_alias_and_uri_imports_uri)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);

    EXPECT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_NE(nullptr, m_database->get_dpp_bootstrap_info("dpp-test"));
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP added alias=dpp-test"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, set_uri_after_create_imports_uri)
{
    add_provisioned_dpp("dpp-test", "");
    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_TRUE(g_bootstrapping_triggers.empty());

    ASSERT_TRUE(
        m_ambiorix->set(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1", "DPPURI", g_dpp_uri));
    read_all_pending_signals();

    EXPECT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP changed alias=dpp-test"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, clear_uri_removes_stored_uri)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);
    ASSERT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    g_bootstrapping_triggers.clear();

    ASSERT_TRUE(
        m_ambiorix->set(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1", "DPPURI", std::string()));
    read_all_pending_signals();

    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(nullptr, m_database->get_dpp_bootstrap_info("dpp-test"));
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP DPPURI cleared alias=dpp-test"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, delete_instance_removes_stored_uri)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);
    ASSERT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    g_bootstrapping_triggers.clear();

    ASSERT_TRUE(m_ambiorix->remove_instance(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP", 1));
    read_all_pending_signals();

    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(nullptr, m_database->get_dpp_bootstrap_info("dpp-test"));
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP removed alias=dpp-test"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, invalid_uri_set_is_rejected_and_keeps_entry)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);
    ASSERT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    g_bootstrapping_triggers.clear();

    // The URI parser rejects all three. This test loads controller.odl without mod-dmext.so,
    // so matches_regexp is not active here.
    for (const std::string uri : {"not-a-dpp-uri", "DPP:K:abc;;", "DPP:V:3;;"}) {
        SCOPED_TRACE(uri);
        EXPECT_FALSE(
            m_ambiorix->set(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1", "DPPURI", uri));
        read_all_pending_signals();

        EXPECT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
        EXPECT_NE(nullptr, m_database->get_dpp_bootstrap_info("dpp-test"));
        EXPECT_TRUE(g_bootstrapping_triggers.empty());
        EXPECT_EQ(g_dpp_uri, get_dm_dpp_uri(1));
    }
}

TEST_F(ProvisionedDppEventTest, create_with_invalid_uri_is_rejected)
{
    amxd_trans_t trans;
    ASSERT_EQ(amxd_status_ok, amxd_trans_init(&trans));
    amxd_trans_select_pathf(&trans, DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.");
    amxd_trans_add_inst(&trans, 0, nullptr);
    amxd_trans_set_value(cstring_t, &trans, "Alias", "dpp-test");
    amxd_trans_set_value(cstring_t, &trans, "DPPURI", "DPP:K:abc;;");
    EXPECT_NE(amxd_status_ok, amxd_trans_apply(&trans, beerocks::nbapi::Amxrt::getDatamodel()));
    amxd_trans_clean(&trans);
    read_all_pending_signals();

    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_TRUE(g_bootstrapping_triggers.empty());
    EXPECT_EQ(nullptr, amxd_dm_findf(beerocks::nbapi::Amxrt::getDatamodel(),
                                     DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1."));
}

TEST_F(ProvisionedDppEventTest, saved_uri_is_imported_at_startup)
{
    load_saved_provisioned_dpp({{"dpp-test", g_dpp_uri}, {"dpp-empty", ""}});
    EXPECT_EQ(g_dpp_uri, get_dm_dpp_uri(1));
    ASSERT_EQ(0U, m_database->get_dpp_bootstrap_info_count());

    prplmesh::controller::actions::import_provisioned_dpp();
    read_all_pending_signals();

    EXPECT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_NE(nullptr, m_database->get_dpp_bootstrap_info("dpp-test"));
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP restored alias=dpp-test"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, invalid_saved_uri_loads_and_is_cleared_at_startup)
{
    // The invalid URI must not stop the rest of the saved file from loading.
    load_saved_provisioned_dpp({{"dpp-bad", "DPP:K:abc;;"}, {"dpp-test", g_dpp_uri}});
    EXPECT_EQ("DPP:K:abc;;", get_dm_dpp_uri(1));
    EXPECT_EQ(g_dpp_uri, get_dm_dpp_uri(2));

    prplmesh::controller::actions::import_provisioned_dpp();
    read_all_pending_signals();

    EXPECT_EQ("", get_dm_dpp_uri(1));
    EXPECT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(nullptr, m_database->get_dpp_bootstrap_info("dpp-bad"));
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP restored alias=dpp-test"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, rename_alias_moves_entry_and_keeps_state)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);
    auto *info = m_database->get_dpp_bootstrap_info("dpp-test");
    ASSERT_NE(nullptr, info);
    info->onboarded = true;
    g_bootstrapping_triggers.clear();

    ASSERT_TRUE(m_ambiorix->set(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1", "Alias",
                                std::string("dpp-new")));
    read_all_pending_signals();

    EXPECT_EQ(1U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(nullptr, m_database->get_dpp_bootstrap_info("dpp-test"));
    info = m_database->get_dpp_bootstrap_info("dpp-new");
    ASSERT_NE(nullptr, info);
    EXPECT_EQ("dpp-new", info->alias);
    EXPECT_TRUE(info->onboarded);
    // Notified so a session tracking the old alias is reset at once.
    EXPECT_EQ(
        std::vector<std::string>{"ProvisionedDPP Alias changed alias=dpp-test to alias=dpp-new"},
        g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, rename_without_stored_uri_is_ignored)
{
    add_provisioned_dpp("dpp-test", "");

    ASSERT_TRUE(m_ambiorix->set(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1", "Alias",
                                std::string("dpp-new")));
    read_all_pending_signals();

    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_TRUE(g_bootstrapping_triggers.empty());
}

TEST_F(ProvisionedDppEventTest, delete_after_rename_removes_stored_uri)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);
    ASSERT_TRUE(m_ambiorix->set(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1", "Alias",
                                std::string("dpp-new")));
    read_all_pending_signals();
    g_bootstrapping_triggers.clear();

    ASSERT_TRUE(m_ambiorix->remove_instance(DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP", 1));
    read_all_pending_signals();

    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP removed alias=dpp-new"},
              g_bootstrapping_triggers);
}

TEST_F(ProvisionedDppEventTest, rename_and_clear_uri_in_one_transaction)
{
    add_provisioned_dpp("dpp-test", g_dpp_uri);
    g_bootstrapping_triggers.clear();

    amxd_trans_t trans;
    ASSERT_EQ(amxd_status_ok, amxd_trans_init(&trans));
    amxd_trans_select_pathf(&trans, DATAELEMENTS_ROOT_DM ".Network.ProvisionedDPP.1.");
    amxd_trans_set_value(cstring_t, &trans, "Alias", "dpp-new");
    amxd_trans_set_value(cstring_t, &trans, "DPPURI", "");
    EXPECT_EQ(amxd_status_ok, amxd_trans_apply(&trans, beerocks::nbapi::Amxrt::getDatamodel()));
    amxd_trans_clean(&trans);
    read_all_pending_signals();

    EXPECT_EQ(0U, m_database->get_dpp_bootstrap_info_count());
    EXPECT_EQ(std::vector<std::string>{"ProvisionedDPP DPPURI cleared alias=dpp-new"},
              g_bootstrapping_triggers);
}

} // namespace
