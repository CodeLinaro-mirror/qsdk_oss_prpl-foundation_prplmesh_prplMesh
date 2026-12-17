/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../ucc_wired_isolation.h"

#include <gtest/gtest.h>

namespace beerocks {
namespace {

struct Network {
    static std::map<std::string, std::string> bridges;
    static std::set<std::string> up;
    static std::string fail_disable;
    static std::string fail_restore;

    static bool linux_iface_exists(const std::string &iface) { return bridges.count(iface); }

    static std::string linux_iface_get_host_bridge(const std::string &iface)
    {
        return bridges.at(iface);
    }

    static bool linux_iface_is_up(const std::string &iface) { return up.count(iface); }

    static bool linux_remove_iface_from_bridge(const std::string &bridge, const std::string &iface)
    {
        EXPECT_EQ(bridge, bridges.at(iface));
        bridges.at(iface).clear();
        return true;
    }

    static bool linux_add_iface_to_bridge(const std::string &bridge, const std::string &iface)
    {
        if (iface == fail_restore) {
            return false;
        }
        bridges.at(iface) = bridge;
        return true;
    }

    static bool linux_iface_ctrl(const std::string &iface, bool enable)
    {
        EXPECT_FALSE(enable);
        if (iface == fail_disable) {
            return false;
        }
        up.erase(iface);
        return true;
    }

    static void set_interface_state(const std::string &iface, bool enable)
    {
        EXPECT_TRUE(enable);
        up.insert(iface);
    }
};

std::map<std::string, std::string> Network::bridges;
std::set<std::string> Network::up;
std::string Network::fail_disable;
std::string Network::fail_restore;

class UccWiredIsolationTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        Network::bridges = {{"eth0", "br-lan"}, {"eth1", "br-lan"}, {"eth2", "br-other"}};
        Network::up      = {"eth0", "eth1", "eth2"};
        Network::fail_disable.clear();
        Network::fail_restore.clear();
    }

    UccWiredIsolation<Network> isolation;
    std::string error;
};

TEST_F(UccWiredIsolationTest, PreservesUnrelatedPortsAndRestoresOriginalState)
{
    Network::up.erase("eth1");
    Network::bridges["eth3"] = "";
    Network::up.insert("eth3");
    const auto original_bridges = Network::bridges;
    const auto original_up      = Network::up;

    ASSERT_TRUE(isolation.isolate("br-lan", {"eth0", "eth1", "eth2", "eth3", "missing"}, error));
    EXPECT_EQ((std::set<std::string>{"eth2"}), Network::up);
    EXPECT_TRUE(Network::bridges.at("eth0").empty());
    EXPECT_TRUE(Network::bridges.at("eth1").empty());
    EXPECT_EQ("br-other", Network::bridges.at("eth2"));

    ASSERT_TRUE(isolation.restore());
    EXPECT_EQ(original_bridges, Network::bridges);
    EXPECT_EQ(original_up, Network::up);
}

TEST_F(UccWiredIsolationTest, RepeatedAndNewlyConfirmedPortsShareOneRestore)
{
    ASSERT_TRUE(isolation.isolate("br-lan", {"eth1"}, error));
    EXPECT_EQ("br-lan", Network::bridges.at("eth0"));
    EXPECT_TRUE(Network::up.count("eth0"));

    ASSERT_TRUE(isolation.isolate("br-lan", {"eth0", "eth1"}, error));
    EXPECT_FALSE(Network::up.count("eth0"));
    EXPECT_FALSE(Network::up.count("eth1"));
    ASSERT_TRUE(isolation.restore());
    EXPECT_EQ("br-lan", Network::bridges.at("eth0"));
    EXPECT_EQ("br-lan", Network::bridges.at("eth1"));
    EXPECT_TRUE(Network::up.count("eth0"));
    EXPECT_TRUE(Network::up.count("eth1"));
}

TEST_F(UccWiredIsolationTest, PartialFailureRollsBackAndAllowsRetry)
{
    const auto original_bridges = Network::bridges;
    const auto original_up      = Network::up;
    Network::fail_disable       = "eth1";
    EXPECT_FALSE(isolation.isolate("br-lan", {"eth0", "eth1"}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(original_bridges, Network::bridges);
    EXPECT_EQ(original_up, Network::up);

    Network::fail_disable.clear();
    ASSERT_TRUE(isolation.isolate("br-lan", {"eth0", "eth1"}, error));
    Network::fail_restore = "eth0";
    EXPECT_FALSE(isolation.restore());
    EXPECT_TRUE(Network::up.count("eth1"));
    Network::fail_restore.clear();
    EXPECT_TRUE(isolation.restore());
    EXPECT_EQ(original_bridges, Network::bridges);
    EXPECT_EQ(original_up, Network::up);
}

TEST_F(UccWiredIsolationTest, FailedRollbackPreservesEarlierIsolationAndCanBeRetried)
{
    ASSERT_TRUE(isolation.isolate("br-lan", {"eth0"}, error));
    Network::fail_disable = "eth1";
    Network::fail_restore = "eth1";
    EXPECT_FALSE(isolation.isolate("br-lan", {"eth1"}, error));
    EXPECT_FALSE(Network::up.count("eth0"));
    EXPECT_TRUE(Network::bridges.at("eth0").empty());
    EXPECT_TRUE(Network::bridges.at("eth1").empty());

    Network::fail_restore.clear();
    ASSERT_TRUE(isolation.restore());
    EXPECT_EQ("br-lan", Network::bridges.at("eth0"));
    EXPECT_EQ("br-lan", Network::bridges.at("eth1"));
}

} // namespace
} // namespace beerocks
