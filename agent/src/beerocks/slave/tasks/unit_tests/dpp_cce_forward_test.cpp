/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <tasks/dpp_cce_forward.h>

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <vector>

// cppcheck does not understand GoogleTest TEST() macros.
// cppcheck-suppress-file syntaxError

namespace beerocks {
namespace {

using Ifaces = std::vector<std::string>;

/** Records each forward and fails it for the interfaces in failing. */
struct FakeForward {
    bool operator()(const std::string &iface)
    {
        calls.push_back(iface);
        return failing.count(iface) == 0;
    }

    std::set<std::string> failing;
    Ifaces calls;
};

Ifaces forward(const Ifaces &ifaces, FakeForward &fake)
{
    return dpp_cce::forward_cce_indication(
        ifaces, [&fake](const std::string &iface) { return fake(iface); });
}

// cppcheck-suppress syntaxError
TEST(DppCceForwardTest, forwards_to_every_radio)
{
    FakeForward fake;

    EXPECT_TRUE(forward({"wlan0", "wlan2", "wlan4"}, fake).empty());
    EXPECT_EQ(fake.calls, (Ifaces{"wlan0", "wlan2", "wlan4"}));
}

TEST(DppCceForwardTest, failed_radio_does_not_stop_the_others)
{
    FakeForward fake;
    fake.failing = {"wlan0"};

    EXPECT_EQ(forward({"wlan0", "wlan2", "wlan4"}, fake), (Ifaces{"wlan0"}));
    EXPECT_EQ(fake.calls, (Ifaces{"wlan0", "wlan2", "wlan4"}));
}

TEST(DppCceForwardTest, reports_every_failed_radio)
{
    FakeForward fake;
    fake.failing = {"wlan0", "wlan4"};

    EXPECT_EQ(forward({"wlan0", "wlan2", "wlan4"}, fake), (Ifaces{"wlan0", "wlan4"}));
    EXPECT_EQ(fake.calls.size(), 3u);
}

TEST(DppCceForwardTest, no_radios_forwards_nothing)
{
    FakeForward fake;

    EXPECT_TRUE(forward({}, fake).empty());
    EXPECT_TRUE(fake.calls.empty());
}

} // namespace
} // namespace beerocks
