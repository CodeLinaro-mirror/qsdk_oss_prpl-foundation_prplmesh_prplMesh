/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../afc_channel_preference.h"
#include "../agent_db.h"
#include "../tlvf_utils.h"

#include <bcl/son/son_wireless_utils.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/ieee_1905_1/eMessageType.h>
#include <tlvf/wfa_map/tlvChannelPreference.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <vector>

namespace {

using namespace beerocks;
using Reason = wfa_map::cPreferenceOperatingClasses::eReasonCode;
using Pref   = wfa_map::cPreferenceOperatingClasses::ePreference;

constexpr const char *IFACE_6G = "wlan_afc6g";
constexpr const char *IFACE_5G = "wlan_afc5g";
const sMacAddr MAC_6G          = tlvf::mac_from_string("02:af:c0:00:00:06");
const sMacAddr MAC_5G          = tlvf::mac_from_string("02:af:c0:00:00:05");
const sMacAddr MAC_UNKNOWN     = tlvf::mac_from_string("02:af:c0:00:00:ff");

std::vector<uint8_t> op_class_channels(uint8_t op_class)
{
    const auto &oc = son::wireless_utils::operating_classes_list.at(op_class);
    return std::vector<uint8_t>(oc.channels.begin(), oc.channels.end());
}

const std::set<uint8_t> *find_pref_channels(const AgentDB::sRadio *radio, uint8_t op_class,
                                            Reason *reason_out = nullptr,
                                            uint8_t *pref_out  = nullptr)
{
    for (const auto &pref : radio->channel_preferences) {
        if (pref.first.operating_class == op_class) {
            if (reason_out) {
                *reason_out = pref.first.flags.reason_code;
            }
            if (pref_out) {
                *pref_out = pref.first.flags.preference;
            }
            return &pref.second;
        }
    }
    return nullptr;
}

beerocks_message::sSupportedBandwidth make_bw(eWiFiBandwidth bw, uint8_t pref)
{
    beerocks_message::sSupportedBandwidth info{};
    info.bandwidth          = bw;
    info.rank               = pref ? 1 : -1;
    info.multiap_preference = pref;
    return info;
}

class AfcAgentTest : public ::testing::Test {
protected:
    AgentDB::sRadio *radio6g = nullptr;
    AgentDB::sRadio *radio5g = nullptr;

    void SetUp() override
    {
        auto db = AgentDB::get();
        radio6g = db->radio(IFACE_6G);
        if (!radio6g) {
            radio6g = db->add_radio(IFACE_6G, "");
        }
        radio5g = db->radio(IFACE_5G);
        if (!radio5g) {
            radio5g = db->add_radio(IFACE_5G, "");
        }
        ASSERT_NE(radio6g, nullptr);
        ASSERT_NE(radio5g, nullptr);

        radio6g->front.iface_mac  = MAC_6G;
        radio6g->wifi_channel     = WifiChannel(37, eFreqType::FREQ_6G, BANDWIDTH_20);
        radio6g->max_supported_bw = BANDWIDTH_320;
        radio6g->channels_list.clear();
        radio6g->channel_preferences.clear();

        radio5g->front.iface_mac  = MAC_5G;
        radio5g->wifi_channel     = WifiChannel(36, eFreqType::FREQ_5G, BANDWIDTH_20);
        radio5g->max_supported_bw = BANDWIDTH_80;
        radio5g->channels_list.clear();
        radio5g->channel_preferences.clear();

        db->afc_radio_platform_data.clear();
        db->afc_radio_states.clear();
    }

    void set_platform(const sMacAddr &mac, bool valid, bool regulatory,
                      std::unordered_set<uint8_t> possible = {})
    {
        auto db                    = AgentDB::get();
        auto &data                 = db->afc_radio_platform_data[mac];
        data.data_valid            = valid;
        data.regulatory_applicable = regulatory;
        data.possible_channels     = std::move(possible);
    }
};

// ---------------------------------------------------------------------------
// is_regulatory_applicable()
// ---------------------------------------------------------------------------

TEST_F(AfcAgentTest, regulatory_applicable_null_radio_is_false)
{
    EXPECT_FALSE(afc_channel_preference::is_regulatory_applicable(nullptr));
}

TEST_F(AfcAgentTest, regulatory_applicable_without_platform_data_is_false)
{
    EXPECT_FALSE(afc_channel_preference::is_regulatory_applicable(radio6g));
}

TEST_F(AfcAgentTest, regulatory_applicable_requires_valid_data)
{
    set_platform(MAC_6G, false, true);
    EXPECT_FALSE(afc_channel_preference::is_regulatory_applicable(radio6g));
}

TEST_F(AfcAgentTest, regulatory_applicable_requires_regulatory_flag)
{
    set_platform(MAC_6G, true, false);
    EXPECT_FALSE(afc_channel_preference::is_regulatory_applicable(radio6g));
}

TEST_F(AfcAgentTest, regulatory_applicable_true_when_valid_and_flagged)
{
    set_platform(MAC_6G, true, true);
    EXPECT_TRUE(afc_channel_preference::is_regulatory_applicable(radio6g));
    // Data is per radio MAC - the 5 GHz radio must not inherit it.
    EXPECT_FALSE(afc_channel_preference::is_regulatory_applicable(radio5g));
}

// ---------------------------------------------------------------------------
// read_possible_channels()
// ---------------------------------------------------------------------------

TEST_F(AfcAgentTest, read_possible_channels_null_radio_clears_output)
{
    std::unordered_set<uint8_t> out{1, 2, 3};
    EXPECT_FALSE(afc_channel_preference::read_possible_channels(nullptr, out));
    EXPECT_TRUE(out.empty());
}

TEST_F(AfcAgentTest, read_possible_channels_missing_or_invalid_data)
{
    std::unordered_set<uint8_t> out{9};
    EXPECT_FALSE(afc_channel_preference::read_possible_channels(radio6g, out));
    EXPECT_TRUE(out.empty());

    set_platform(MAC_6G, false, true, {1, 5});
    out = {9};
    EXPECT_FALSE(afc_channel_preference::read_possible_channels(radio6g, out));
    EXPECT_TRUE(out.empty());
}

TEST_F(AfcAgentTest, read_possible_channels_valid_but_empty_is_false)
{
    set_platform(MAC_6G, true, true, {});
    std::unordered_set<uint8_t> out;
    EXPECT_FALSE(afc_channel_preference::read_possible_channels(radio6g, out));
    EXPECT_TRUE(out.empty());
}

TEST_F(AfcAgentTest, read_possible_channels_returns_copy)
{
    set_platform(MAC_6G, true, false, {1, 5, 37});
    std::unordered_set<uint8_t> out;
    EXPECT_TRUE(afc_channel_preference::read_possible_channels(radio6g, out));
    EXPECT_EQ(out, (std::unordered_set<uint8_t>{1, 5, 37}));
}

// ---------------------------------------------------------------------------
// build_inquiry_preferences()
// ---------------------------------------------------------------------------

TEST_F(AfcAgentTest, build_inquiry_unknown_radio_is_false)
{
    EXPECT_FALSE(afc_channel_preference::build_inquiry_preferences(MAC_UNKNOWN));
}

TEST_F(AfcAgentTest, build_inquiry_non_6g_radio_clears_previous_state)
{
    {
        auto db                                                   = AgentDB::get();
        db->afc_radio_states[MAC_5G].changed_channels             = {1, 5};
        db->afc_radio_states[MAC_5G].channel_operable_snapshot[1] = true;
    }
    set_platform(MAC_5G, true, true, {36});

    EXPECT_FALSE(afc_channel_preference::build_inquiry_preferences(MAC_5G));

    auto db = AgentDB::get();
    EXPECT_TRUE(db->afc_radio_states[MAC_5G].changed_channels.empty());
    EXPECT_TRUE(db->afc_radio_states[MAC_5G].channel_operable_snapshot.empty());
    EXPECT_TRUE(radio5g->channel_preferences.empty());
}

TEST_F(AfcAgentTest, build_inquiry_6g_not_regulatory_is_skipped)
{
    set_platform(MAC_6G, true, false, {37});
    EXPECT_FALSE(afc_channel_preference::build_inquiry_preferences(MAC_6G));
    EXPECT_TRUE(radio6g->channel_preferences.empty());
}

TEST_F(AfcAgentTest, build_inquiry_denies_channels_missing_from_possible_channels)
{
    set_platform(MAC_6G, true, true, {37});

    EXPECT_TRUE(afc_channel_preference::build_inquiry_preferences(MAC_6G));

    // 20 MHz op class 131: every channel except 37 is AFC-denied with reason 0xD.
    Reason reason = Reason::UNSPECIFIED;
    uint8_t pref  = 0xFF;
    auto denied   = find_pref_channels(radio6g, 131, &reason, &pref);
    ASSERT_NE(denied, nullptr);
    EXPECT_EQ(reason, Reason::CHANGE_DUE_TO_AVAILABLE_SPECTRUM_INQUIRY_AFC);
    EXPECT_EQ(pref, static_cast<uint8_t>(Pref::NON_OPERABLE));
    EXPECT_EQ(denied->count(37), 0U);
    for (auto ch : op_class_channels(131)) {
        if (ch != 37) {
            EXPECT_EQ(denied->count(ch), 1U) << "channel " << int(ch);
        }
    }

    // 40 MHz op class 132: center 35 covers beacons 33 and 37 -> 33 is denied -> 35 denied.
    auto denied_40 = find_pref_channels(radio6g, 132);
    ASSERT_NE(denied_40, nullptr);
    EXPECT_EQ(denied_40->count(35), 1U);

    auto db           = AgentDB::get();
    const auto &state = db->afc_radio_states[MAC_6G];
    EXPECT_EQ(state.changed_channels.count(1), 1U);
    EXPECT_EQ(state.changed_channels.count(37), 0U);
    ASSERT_EQ(state.channel_operable_snapshot.count(37), 1U);
    EXPECT_TRUE(state.channel_operable_snapshot.at(37));
    ASSERT_EQ(state.channel_operable_snapshot.count(1), 1U);
    EXPECT_FALSE(state.channel_operable_snapshot.at(1));
}

TEST_F(AfcAgentTest, build_inquiry_falls_back_to_channels_list_preference)
{
    // Regulatory applicable but PossibleChannels empty -> channels_list multiap_preference used.
    set_platform(MAC_6G, true, true, {});
    radio6g->channels_list[37].supported_bw_list = {make_bw(BANDWIDTH_20, 5)};
    radio6g->channels_list[33].supported_bw_list = {make_bw(BANDWIDTH_20, 0)};

    EXPECT_TRUE(afc_channel_preference::build_inquiry_preferences(MAC_6G));

    auto denied = find_pref_channels(radio6g, 131);
    ASSERT_NE(denied, nullptr);
    EXPECT_EQ(denied->count(37), 0U); // preference > 0 -> operable
    EXPECT_EQ(denied->count(33), 1U); // preference 0  -> denied
    EXPECT_EQ(denied->count(1), 1U);  // absent        -> denied
}

TEST_F(AfcAgentTest, build_inquiry_replaces_stale_channel_preferences)
{
    radio6g->channel_preferences[AgentDB::sChannelPreference(115, Pref::PREFERRED1,
                                                             Reason::UNSPECIFIED)] = {36};
    set_platform(MAC_6G, true, true, {37});

    EXPECT_TRUE(afc_channel_preference::build_inquiry_preferences(MAC_6G));
    EXPECT_EQ(find_pref_channels(radio6g, 115), nullptr);
    for (const auto &pref : radio6g->channel_preferences) {
        EXPECT_EQ(son::wireless_utils::which_freq_op_cls(pref.first.operating_class),
                  eFreqType::FREQ_6G);
    }
}

// ---------------------------------------------------------------------------
// add_channel_preference_tlv()
// ---------------------------------------------------------------------------

class AfcAgentTlvTest : public AfcAgentTest {
protected:
    uint8_t tx_buffer[4096];
    uint8_t rx_buffer[4096];
    ieee1905_1::CmduMessageTx cmdu_tx{tx_buffer, sizeof(tx_buffer)};

    void SetUp() override
    {
        AfcAgentTest::SetUp();
        std::memset(tx_buffer, 0, sizeof(tx_buffer));
        std::memset(rx_buffer, 0, sizeof(rx_buffer));
        ASSERT_NE(cmdu_tx.create(0, ieee1905_1::eMessageType::CHANNEL_PREFERENCE_REPORT_MESSAGE),
                  nullptr);
    }

    std::shared_ptr<wfa_map::tlvChannelPreference> parse(ieee1905_1::CmduMessageRx &rx)
    {
        EXPECT_TRUE(cmdu_tx.finalize());
        std::memcpy(rx_buffer, tx_buffer, cmdu_tx.getMessageLength());
        EXPECT_TRUE(rx.parse());
        return rx.getClass<wfa_map::tlvChannelPreference>();
    }
};

TEST_F(AfcAgentTlvTest, unknown_radio_is_false)
{
    EXPECT_FALSE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_UNKNOWN));
}

TEST_F(AfcAgentTlvTest, empty_preferences_adds_no_tlv)
{
    EXPECT_TRUE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_6G));
    ieee1905_1::CmduMessageRx rx(rx_buffer, sizeof(rx_buffer));
    EXPECT_EQ(parse(rx), nullptr);
}

TEST_F(AfcAgentTlvTest, afc_reason_channels_are_reported)
{
    set_platform(MAC_6G, true, true, {37});
    radio6g->channel_preferences[AgentDB::sChannelPreference(
        131, Pref::NON_OPERABLE, Reason::CHANGE_DUE_TO_AVAILABLE_SPECTRUM_INQUIRY_AFC)] = {1, 5};

    ASSERT_TRUE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_6G));

    ieee1905_1::CmduMessageRx rx(rx_buffer, sizeof(rx_buffer));
    auto tlv = parse(rx);
    ASSERT_NE(tlv, nullptr);
    EXPECT_EQ(tlv->radio_uid(), MAC_6G);
    ASSERT_EQ(tlv->operating_classes_list_length(), 1U);
    auto cls = tlv->operating_classes_list(0);
    ASSERT_TRUE(std::get<0>(cls));
    auto &oc = std::get<1>(cls);
    EXPECT_EQ(oc.operating_class(), 131);
    EXPECT_EQ(oc.flags().reason_code, Reason::CHANGE_DUE_TO_AVAILABLE_SPECTRUM_INQUIRY_AFC);
    EXPECT_EQ(oc.flags().preference, static_cast<uint8_t>(Pref::NON_OPERABLE));
    ASSERT_EQ(oc.channel_list_length(), 2U);
    EXPECT_EQ(*oc.channel_list(0), 1);
    EXPECT_EQ(*oc.channel_list(1), 5);
}

TEST_F(AfcAgentTlvTest, regulatory_reason_keeps_statically_non_operable_channels)
{
    // Reason 0xC channels are always reported, whether or not they are in the static
    // non-operable set.
    radio6g->channel_preferences[AgentDB::sChannelPreference(
        131, Pref::NON_OPERABLE, Reason::OPERATION_DISALLOWED_BY_REGULATORY_RESTRICTION)] = {9};

    ASSERT_TRUE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_6G));

    ieee1905_1::CmduMessageRx rx(rx_buffer, sizeof(rx_buffer));
    auto tlv = parse(rx);
    ASSERT_NE(tlv, nullptr);
    ASSERT_EQ(tlv->operating_classes_list_length(), 1U);
    auto &oc = std::get<1>(tlv->operating_classes_list(0));
    EXPECT_EQ(oc.flags().reason_code, Reason::OPERATION_DISALLOWED_BY_REGULATORY_RESTRICTION);
    ASSERT_EQ(oc.channel_list_length(), 1U);
    EXPECT_EQ(*oc.channel_list(0), 9);
}

TEST_F(AfcAgentTlvTest, non_afc_reason_filters_static_non_operable_channels)
{
    // 5 GHz radio with empty channels_list: every op class channel is statically non-operable,
    // so a non-AFC preference is filtered out entirely.
    radio5g->channel_preferences[AgentDB::sChannelPreference(115, Pref::PREFERRED1,
                                                             Reason::UNSPECIFIED)] = {36, 40};
    // An empty set is skipped as well.
    radio5g->channel_preferences[AgentDB::sChannelPreference(116, Pref::PREFERRED1,
                                                             Reason::UNSPECIFIED)] = {};

    ASSERT_TRUE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_5G));

    ieee1905_1::CmduMessageRx rx(rx_buffer, sizeof(rx_buffer));
    auto tlv = parse(rx);
    ASSERT_NE(tlv, nullptr);
    EXPECT_EQ(tlv->radio_uid(), MAC_5G);
    EXPECT_EQ(tlv->operating_classes_list_length(), 0U);
}

TEST_F(AfcAgentTlvTest, non_afc_reason_keeps_dynamic_channels)
{
    // Channel 36 supported at 20 MHz -> not static non-operable -> reported. 40 is filtered.
    radio5g->channels_list[36].supported_bw_list = {make_bw(BANDWIDTH_20, 10)};
    radio5g->channel_preferences[AgentDB::sChannelPreference(
        115, Pref::PREFERRED2, Reason::REDUCED_COVERAGE_LIMITED_TRANSMIT_POWER)] = {36, 40};

    ASSERT_TRUE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_5G));

    ieee1905_1::CmduMessageRx rx(rx_buffer, sizeof(rx_buffer));
    auto tlv = parse(rx);
    ASSERT_NE(tlv, nullptr);
    ASSERT_EQ(tlv->operating_classes_list_length(), 1U);
    auto &oc = std::get<1>(tlv->operating_classes_list(0));
    EXPECT_EQ(oc.operating_class(), 115);
    ASSERT_EQ(oc.channel_list_length(), 1U);
    EXPECT_EQ(*oc.channel_list(0), 36);
}

TEST_F(AfcAgentTlvTest, pre_grant_6g_non_operable_channels_are_reported)
{
    // 6 GHz Standard Power before the first AFC grant: no platform data, channels_list empty.
    // The channels are not statically non-operable (the radio supports them), so the
    // non-operable preference must reach the controller instead of being filtered out.
    radio6g->channel_preferences[AgentDB::sChannelPreference(131, Pref::NON_OPERABLE,
                                                             Reason::UNSPECIFIED)] = {1, 5, 37};

    ASSERT_TRUE(afc_channel_preference::add_channel_preference_tlv(cmdu_tx, MAC_6G));

    ieee1905_1::CmduMessageRx rx(rx_buffer, sizeof(rx_buffer));
    auto tlv = parse(rx);
    ASSERT_NE(tlv, nullptr);
    ASSERT_EQ(tlv->operating_classes_list_length(), 1U);
    auto &oc = std::get<1>(tlv->operating_classes_list(0));
    EXPECT_EQ(oc.operating_class(), 131);
    EXPECT_EQ(oc.flags().preference, static_cast<uint8_t>(Pref::NON_OPERABLE));
    ASSERT_EQ(oc.channel_list_length(), 3U);
    EXPECT_EQ(*oc.channel_list(0), 1);
    EXPECT_EQ(*oc.channel_list(1), 5);
    EXPECT_EQ(*oc.channel_list(2), 37);
}

// ---------------------------------------------------------------------------
// get_radio_static_non_oper_channels() (tlvf_utils.cpp)
// ---------------------------------------------------------------------------

TEST_F(AfcAgentTest, static_non_oper_non_6g_uses_channels_list)
{
    EXPECT_EQ(get_radio_static_non_oper_channels(*radio5g, 115), op_class_channels(115));

    radio5g->channels_list[36].supported_bw_list = {make_bw(BANDWIDTH_20, 10)};
    auto non_oper = get_radio_static_non_oper_channels(*radio5g, 115);
    EXPECT_EQ(std::count(non_oper.begin(), non_oper.end(), 36), 0);
}

TEST_F(AfcAgentTest, static_non_oper_6g_not_regulatory_uses_channels_list)
{
    // Not regulatory applicable and channels_list holds a usable channel -> channels_list used.
    set_platform(MAC_6G, true, false, {37});
    radio6g->channels_list[37].supported_bw_list = {make_bw(BANDWIDTH_20, 10)};
    auto non_oper = get_radio_static_non_oper_channels(*radio6g, 131);
    EXPECT_EQ(std::count(non_oper.begin(), non_oper.end(), 37), 0);
    EXPECT_EQ(non_oper.size(), op_class_channels(131).size() - 1);
}

TEST_F(AfcAgentTest, static_non_oper_6g_no_usable_channel_ignores_channels_list)
{
    // Standard Power boot before the first AFC grant: no AFC platform data and an empty
    // channels_list (PossibleChannels is empty while the band is NO_IR). Only max BW applies,
    // so the 6 GHz op classes stay in the AP Radio Basic Capabilities TLV.
    radio6g->max_supported_bw = BANDWIDTH_80;
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 131).empty());
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 133).empty());
    EXPECT_EQ(get_radio_static_non_oper_channels(*radio6g, 134), op_class_channels(134));

    // Same with platform data that is not (yet) regulatory applicable.
    set_platform(MAC_6G, true, false, {});
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 131).empty());
}

TEST_F(AfcAgentTest, static_non_oper_6g_channel_without_bw_is_not_usable)
{
    // A channel entry without any applicable bandwidth does not make channels_list usable.
    radio6g->max_supported_bw                    = BANDWIDTH_80;
    radio6g->channels_list[37].supported_bw_list = {};
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 131).empty());
}

TEST_F(AfcAgentTest, static_non_oper_6g_unknown_bw_uses_channels_list)
{
    set_platform(MAC_6G, true, true, {37});
    radio6g->max_supported_bw = BANDWIDTH_UNKNOWN;
    EXPECT_EQ(get_radio_static_non_oper_channels(*radio6g, 131), op_class_channels(131));
}

TEST_F(AfcAgentTest, static_non_oper_6g_regulatory_ignores_grant_within_max_bw)
{
    set_platform(MAC_6G, true, true, {37});
    radio6g->max_supported_bw = BANDWIDTH_80;
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 131).empty());
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 133).empty());
}

TEST_F(AfcAgentTest, static_non_oper_6g_regulatory_bw_above_max_is_all_channels)
{
    set_platform(MAC_6G, true, true, {37});
    radio6g->max_supported_bw = BANDWIDTH_80;
    EXPECT_EQ(get_radio_static_non_oper_channels(*radio6g, 134), op_class_channels(134));
    EXPECT_EQ(get_radio_static_non_oper_channels(*radio6g, 137), op_class_channels(137));
}

TEST_F(AfcAgentTest, static_non_oper_6g_regulatory_320_variants_are_normalized)
{
    set_platform(MAC_6G, true, true, {37});
    radio6g->max_supported_bw = BANDWIDTH_320_1;
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 137).empty());
    radio6g->max_supported_bw = BANDWIDTH_320_2;
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 137).empty());
}

TEST_F(AfcAgentTest, static_non_oper_6g_regulatory_unknown_op_class_is_empty)
{
    set_platform(MAC_6G, true, true, {37});
    EXPECT_TRUE(get_radio_static_non_oper_channels(*radio6g, 250).empty());
}

} // namespace
