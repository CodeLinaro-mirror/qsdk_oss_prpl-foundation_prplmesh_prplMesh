/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../bsta_bssid_utils.h"

#include <gtest/gtest.h>

namespace {

using beerocks::bsta_bssid_utils::bsta_forced_bssid;
using beerocks::net::network_utils;

const sMacAddr al_mac    = tlvf::mac_from_string("e8:c7:cf:b1:33:8c");
const sMacAddr radio_mac = tlvf::mac_from_string("e8:c7:cf:b1:33:90");
const sMacAddr upstream  = tlvf::mac_from_string("e8:c7:cf:b1:21:46");

// The controller sends the Enrollee AL MAC as the M8 Credential MAC Address.
// cppcheck-suppress syntaxError
TEST(bsta_bssid_utils_test, al_mac_is_not_forced)
{
    EXPECT_EQ(bsta_forced_bssid(al_mac, al_mac, radio_mac), network_utils::ZERO_MAC);
}

TEST(bsta_bssid_utils_test, radio_uid_is_not_forced)
{
    EXPECT_EQ(bsta_forced_bssid(radio_mac, al_mac, radio_mac), network_utils::ZERO_MAC);
}

TEST(bsta_bssid_utils_test, upstream_bssid_is_forced)
{
    EXPECT_EQ(bsta_forced_bssid(upstream, al_mac, radio_mac), upstream);
}

TEST(bsta_bssid_utils_test, zero_bssid_is_not_forced)
{
    EXPECT_EQ(bsta_forced_bssid(network_utils::ZERO_MAC, al_mac, radio_mac),
              network_utils::ZERO_MAC);
}

} // namespace