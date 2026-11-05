/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */
#include "../pbc_initiation_action.h"

#include <gtest/gtest.h>

#include <string>

using beerocks::choose_pbc_press_path;
using beerocks::ePbcInitiationAction;
using beerocks::ePbcPressPath;
using beerocks::resolve_pbc_initiation_action;

namespace {

constexpr bool g_operational     = true;
constexpr bool g_not_operational = false;
constexpr bool g_configured      = true;
constexpr bool g_not_configured  = false;
constexpr bool g_support         = true;
constexpr bool g_no_support      = false;

// cppcheck-suppress syntaxError
TEST(PbcInitiationActionTest, parameter_without_argument)
{
    auto action        = ePbcInitiationAction::TriggerLocal;
    bool from_argument = true;
    EXPECT_TRUE(resolve_pbc_initiation_action(nullptr, "NotifyController", action, from_argument));
    EXPECT_EQ(action, ePbcInitiationAction::NotifyController);
    EXPECT_FALSE(from_argument);

    EXPECT_TRUE(resolve_pbc_initiation_action(nullptr, "TriggerLocal", action, from_argument));
    EXPECT_EQ(action, ePbcInitiationAction::TriggerLocal);
    EXPECT_FALSE(from_argument);
}

TEST(PbcInitiationActionTest, argument_overrides_parameter)
{
    auto action        = ePbcInitiationAction::NotifyController;
    bool from_argument = false;
    const std::string trigger_local("TriggerLocal");
    EXPECT_TRUE(
        resolve_pbc_initiation_action(&trigger_local, "NotifyController", action, from_argument));
    EXPECT_EQ(action, ePbcInitiationAction::TriggerLocal);
    EXPECT_TRUE(from_argument);

    const std::string notify_controller("NotifyController");
    EXPECT_TRUE(
        resolve_pbc_initiation_action(&notify_controller, "TriggerLocal", action, from_argument));
    EXPECT_EQ(action, ePbcInitiationAction::NotifyController);
    EXPECT_TRUE(from_argument);
}

TEST(PbcInitiationActionTest, invalid_argument_gives_no_action)
{
    bool from_argument = false;
    for (const std::string argument : {"", "Local", "notifycontroller", "TriggerLocal "}) {
        auto action = ePbcInitiationAction::TriggerLocal;
        EXPECT_FALSE(
            resolve_pbc_initiation_action(&argument, "NotifyController", action, from_argument))
            << "argument '" << argument << "'";
        EXPECT_TRUE(from_argument);
        EXPECT_EQ(action, ePbcInitiationAction::TriggerLocal) << "argument '" << argument << "'";
    }
}

TEST(PbcInitiationActionTest, invalid_parameter_gives_no_action)
{
    auto action        = ePbcInitiationAction::TriggerLocal;
    bool from_argument = true;
    EXPECT_FALSE(resolve_pbc_initiation_action(nullptr, "", action, from_argument));
    EXPECT_FALSE(from_argument);
    EXPECT_FALSE(resolve_pbc_initiation_action(nullptr, "Local", action, from_argument));
    EXPECT_EQ(action, ePbcInitiationAction::TriggerLocal);
}

TEST(PbcInitiationActionTest, notify_controller_with_support_sends_request)
{
    EXPECT_EQ(choose_pbc_press_path(ePbcInitiationAction::NotifyController, g_operational,
                                    g_configured, g_support),
              ePbcPressPath::Request);
}

TEST(PbcInitiationActionTest, notify_controller_without_support_starts_local_wps)
{
    EXPECT_EQ(choose_pbc_press_path(ePbcInitiationAction::NotifyController, g_operational,
                                    g_configured, g_no_support),
              ePbcPressPath::LocalWps);
}

TEST(PbcInitiationActionTest, trigger_local_starts_local_wps)
{
    EXPECT_EQ(choose_pbc_press_path(ePbcInitiationAction::TriggerLocal, g_operational, g_configured,
                                    g_support),
              ePbcPressPath::LocalWps);
    EXPECT_EQ(choose_pbc_press_path(ePbcInitiationAction::TriggerLocal, g_operational, g_configured,
                                    g_no_support),
              ePbcPressPath::LocalWps);
}

TEST(PbcInitiationActionTest, not_onboarded_uses_bsta_for_each_action)
{
    for (const auto action :
         {ePbcInitiationAction::NotifyController, ePbcInitiationAction::TriggerLocal}) {
        for (const bool support : {g_support, g_no_support}) {
            EXPECT_EQ(choose_pbc_press_path(action, g_not_operational, g_configured, support),
                      ePbcPressPath::Bsta);
            EXPECT_EQ(choose_pbc_press_path(action, g_operational, g_not_configured, support),
                      ePbcPressPath::Bsta);
            EXPECT_EQ(choose_pbc_press_path(action, g_not_operational, g_not_configured, support),
                      ePbcPressPath::Bsta);
        }
    }
}

TEST(PbcInitiationActionTest, text_forms)
{
    EXPECT_STREQ(beerocks::pbc_initiation_action_to_string(ePbcInitiationAction::NotifyController),
                 "NotifyController");
    EXPECT_STREQ(beerocks::pbc_initiation_action_to_string(ePbcInitiationAction::TriggerLocal),
                 "TriggerLocal");
    EXPECT_STREQ(beerocks::pbc_press_path_to_string(ePbcPressPath::Request), "Request");
    EXPECT_STREQ(beerocks::pbc_press_path_to_string(ePbcPressPath::LocalWps), "local WPS");
    EXPECT_STREQ(beerocks::pbc_press_path_to_string(ePbcPressPath::Bsta), "bSTA");
}

} // namespace
