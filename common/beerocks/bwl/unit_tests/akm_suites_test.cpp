/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2025 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bwl/akm_suites.h>

#include <gtest/gtest.h>

using namespace bwl::akm;

namespace {

SelectorSet set_of(std::initializer_list<sSelector> l) { return SelectorSet(l); }

} // namespace

TEST(akm_suites_hostapd, plain_psk_and_sae)
{
    EXPECT_EQ(from_hostapd_key_mgmt("WPA-PSK SAE"), set_of({PSK, SAE}));
}

TEST(akm_suites_hostapd, psk_sha256_keeps_its_own_selector)
{
    const auto result = from_hostapd_key_mgmt("WPA-PSK-SHA256");
    EXPECT_EQ(result, set_of({sSelector{OUI_IEEE80211, 0x06}}));
    EXPECT_EQ(result.count(PSK), 0u);
}

TEST(akm_suites_hostapd, sae_ext_key_keeps_its_own_selector)
{
    const auto result = from_hostapd_key_mgmt("SAE-EXT-KEY");
    EXPECT_EQ(result, set_of({sSelector{OUI_IEEE80211, 0x18}}));
    EXPECT_EQ(result.count(SAE), 0u);
}

TEST(akm_suites_hostapd, fast_transition_variants)
{
    EXPECT_EQ(from_hostapd_key_mgmt("FT-PSK FT-SAE FT-SAE-EXT-KEY"),
              set_of({sSelector{OUI_IEEE80211, 0x04}, sSelector{OUI_IEEE80211, 0x09},
                      sSelector{OUI_IEEE80211, 0x19}}));
}

TEST(akm_suites_hostapd, dpp_uses_wfa_oui)
{
    EXPECT_EQ(from_hostapd_key_mgmt("DPP"), set_of({sSelector{OUI_WFA, 0x02}}));
}

TEST(akm_suites_hostapd, unknown_and_empty)
{
    EXPECT_TRUE(from_hostapd_key_mgmt("").empty());
    EXPECT_TRUE(from_hostapd_key_mgmt("WPA-EAP").empty());
    // tokens must match exactly, "WPA-PSK" is not a prefix match of "WPA-PSK-SHA256"
    EXPECT_EQ(from_hostapd_key_mgmt("WPA-PSK-SHA256 WPA-PSK").size(), 2u);
}

TEST(akm_suites_whm, single_modes)
{
    EXPECT_EQ(from_whm_modes_available("WPA2-Personal", false), set_of({PSK}));
    EXPECT_EQ(from_whm_modes_available("WPA3-Personal", false), set_of({SAE}));
    EXPECT_EQ(from_whm_modes_available("WPA2-WPA3-Personal", false), set_of({PSK, SAE}));
    EXPECT_EQ(from_whm_modes_available("DPP", false), set_of({DPP}));
}

TEST(akm_suites_whm, transition_reports_psk_and_sae)
{
    EXPECT_EQ(from_whm_modes_available("WPA3-Personal-Transition", false), set_of({PSK, SAE}));
}

TEST(akm_suites_whm, compatibility_reports_psk_and_sae_on_2g_5g)
{
    EXPECT_EQ(from_whm_modes_available("WPA3-Personal-Compatibility", false), set_of({PSK, SAE}));
}

TEST(akm_suites_whm, no_psk_on_6ghz)
{
    EXPECT_EQ(from_whm_modes_available("WPA3-Personal-Compatibility", true), set_of({SAE}));
    EXPECT_EQ(from_whm_modes_available("WPA3-Personal-Transition", true), set_of({SAE}));
    EXPECT_EQ(from_whm_modes_available("WPA3-Personal", true), set_of({SAE}));
}

TEST(akm_suites_whm, comma_separated_list)
{
    EXPECT_EQ(from_whm_modes_available("WPA2-Personal,WPA3-Personal,DPP", false),
              set_of({PSK, SAE, DPP}));
    EXPECT_TRUE(from_whm_modes_available("None", false).empty());
}

TEST(akm_suites, to_string_format)
{
    EXPECT_EQ(to_string(set_of({PSK, DPP})), "00:0F:AC:02 50:6F:9A:02");
}
