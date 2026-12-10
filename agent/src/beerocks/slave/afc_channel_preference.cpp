/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "afc_channel_preference.h"
#include "tlvf_utils.h"

#include <bcl/son/son_wireless_utils.h>
#include <easylogging++.h>
#include <tlvf/wfa_map/tlvChannelPreference.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace beerocks {
namespace afc_channel_preference {

namespace {

/**
 * @brief Build AFC-denied 6 GHz channel preferences from PossibleChannels / channels_list.
 *
 * The AFC-allowed beacon channels are taken from PossibleChannels when available, otherwise
 * from the radio channels_list (channels with a positive Multi-AP preference).
 * radio->channel_preferences is rebuilt: every 6 GHz operating class channel with at least
 * one beacon channel not allowed by AFC is added as non-operable with @p reason.
 *
 * @param[in,out] radio Radio whose channel_preferences are rebuilt. Ignored unless it is a
 * 6 GHz radio.
 * @param[in] reason Reason code set on the denied channel preferences.
 * @param[out] changed_channels_out Receives denied channel indices (inquiry delta tracking).
 * @param[out] beacon_operable_snapshot_out Receives per-beacon AFC operability snapshot.
 * @return Number of denied channel entries added (0 for a null or non-6 GHz radio).
 */
size_t
build_denied_channel_preferences(AgentDB::sRadio *radio,
                                 wfa_map::cPreferenceOperatingClasses::eReasonCode reason,
                                 std::set<uint8_t> &changed_channels_out,
                                 std::unordered_map<uint8_t, bool> &beacon_operable_snapshot_out)
{
    if (!radio || radio->wifi_channel.get_freq_type() != beerocks::eFreqType::FREQ_6G) {
        return 0;
    }

    std::unordered_set<uint8_t> afc_allowed_channels;
    const bool use_dm_allowed_channels = read_possible_channels(radio, afc_allowed_channels);

    const auto is_beacon_channel_operable = [&](uint8_t beacon_channel) -> bool {
        if (use_dm_allowed_channels) {
            return afc_allowed_channels.count(beacon_channel) > 0;
        }

        const auto channel_it = radio->channels_list.find(beacon_channel);
        if (channel_it == radio->channels_list.end()) {
            return false;
        }
        for (const auto &bw_info : channel_it->second.supported_bw_list) {
            if (bw_info.multiap_preference > 0) {
                return true;
            }
        }
        return false;
    };

    radio->channel_preferences.clear();

    size_t denied_channel_count = 0;
    for (const auto &oper_class : son::wireless_utils::operating_classes_list) {
        const auto oper_class_num       = oper_class.first;
        const auto &oper_class_channels = oper_class.second.channels;
        const auto oper_class_bw        = oper_class.second.band;

        if (son::wireless_utils::which_freq_op_cls(oper_class_num) !=
            beerocks::eFreqType::FREQ_6G) {
            continue;
        }

        AgentDB::sChannelPreference oper_class_preference_key(
            oper_class_num, wfa_map::cPreferenceOperatingClasses::ePreference::NON_OPERABLE,
            reason);

        for (auto channel_of_oper_class : oper_class_channels) {
            const auto &beacon_channels =
                son::wireless_utils::is_operating_class_using_central_channel(oper_class_num)
                    ? son::wireless_utils::center_channel_to_beacon_channels(
                          channel_of_oper_class, oper_class_bw, beerocks::eFreqType::FREQ_6G)
                    : std::vector<uint8_t>{channel_of_oper_class};

            for (const auto beacon_channel : beacon_channels) {
                beacon_operable_snapshot_out[beacon_channel] =
                    is_beacon_channel_operable(beacon_channel);
            }

            const bool operable = !beacon_channels.empty() &&
                                  std::all_of(beacon_channels.begin(), beacon_channels.end(),
                                              [&](uint8_t beacon_channel) {
                                                  return is_beacon_channel_operable(beacon_channel);
                                              });

            if (!operable) {
                radio->channel_preferences[oper_class_preference_key].insert(channel_of_oper_class);
                changed_channels_out.insert(channel_of_oper_class);
                denied_channel_count++;
            }
        }
    }

    return denied_channel_count;
}

} // namespace

bool is_regulatory_applicable(const AgentDB::sRadio *radio)
{
    if (!radio) {
        return false;
    }
    auto db       = AgentDB::get();
    const auto it = db->afc_radio_platform_data.find(radio->front.iface_mac);
    return it != db->afc_radio_platform_data.end() && it->second.data_valid &&
           it->second.regulatory_applicable;
}

bool read_possible_channels(const AgentDB::sRadio *radio, std::unordered_set<uint8_t> &channels)
{
    channels.clear();
    if (!radio) {
        return false;
    }
    auto db       = AgentDB::get();
    const auto it = db->afc_radio_platform_data.find(radio->front.iface_mac);
    if (it == db->afc_radio_platform_data.end() || !it->second.data_valid) {
        return false;
    }
    channels = it->second.possible_channels;
    return !channels.empty();
}

bool build_inquiry_preferences(const sMacAddr &radio_mac)
{
    auto db    = AgentDB::get();
    auto radio = db->get_radio_by_mac(radio_mac, AgentDB::eMacType::RADIO);
    if (!radio) {
        return false;
    }

    auto &afc_state = db->afc_radio_states[radio_mac];
    afc_state.changed_channels.clear();
    afc_state.channel_operable_snapshot.clear();

    if (radio->wifi_channel.get_freq_type() != beerocks::eFreqType::FREQ_6G) {
        return false;
    }
    if (!is_regulatory_applicable(radio)) {
        LOG(INFO) << "Skipping AFC inquiry channel preference TLV for radio " << radio_mac
                  << " (requires StandardPower and successful AFC grant)";
        return false;
    }

    const auto afc_reason = wfa_map::cPreferenceOperatingClasses::eReasonCode::
        CHANGE_DUE_TO_AVAILABLE_SPECTRUM_INQUIRY_AFC;

    const size_t denied_channel_count = build_denied_channel_preferences(
        radio, afc_reason, afc_state.changed_channels, afc_state.channel_operable_snapshot);

    if (denied_channel_count > 0) {
        LOG(INFO) << "AFC inquiry channel preferences for radio " << radio_mac << ": "
                  << denied_channel_count << " AFC-denied channel(s) with reason 0xD";
    } else {
        LOG(WARNING) << "No AFC-denied channels for radio " << radio_mac
                     << " (all 6 GHz channels appear AFC-allowed)";
    }

    return !afc_state.changed_channels.empty();
}

bool add_channel_preference_tlv(ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &radio_mac)
{
    auto db    = AgentDB::get();
    auto radio = db->get_radio_by_mac(radio_mac, AgentDB::eMacType::RADIO);
    if (!radio) {
        return false;
    }
    if (radio->channel_preferences.empty()) {
        return true;
    }

    std::stringstream ss;

    auto channel_preference_tlv = cmdu_tx.addClass<wfa_map::tlvChannelPreference>();
    if (!channel_preference_tlv) {
        LOG(ERROR) << "addClass ieee1905_1::tlvChannelPreference has failed";
        return false;
    }

    channel_preference_tlv->radio_uid() = radio_mac;

    ss << "Preference for radio: " << channel_preference_tlv->radio_uid() << std::endl;

    for (const auto &preference : radio->channel_preferences) {
        auto &operating_class_info          = preference.first;
        auto &operating_class_channels_list = preference.second;

        if (operating_class_channels_list.empty()) {
            continue;
        }

        auto static_non_oper_channels =
            get_radio_static_non_oper_channels(*radio, operating_class_info.operating_class);

        std::unordered_set<uint8_t> static_non_oper_set(static_non_oper_channels.begin(),
                                                        static_non_oper_channels.end());

        std::vector<uint8_t> dynamic_non_oper_channels;
        const auto reason_code = operating_class_info.flags.reason_code;
        const bool include_static_non_operable_channels =
            reason_code == wfa_map::cPreferenceOperatingClasses::eReasonCode::
                               CHANGE_DUE_TO_AVAILABLE_SPECTRUM_INQUIRY_AFC ||
            reason_code == wfa_map::cPreferenceOperatingClasses::eReasonCode::
                               OPERATION_DISALLOWED_BY_REGULATORY_RESTRICTION;

        if (include_static_non_operable_channels) {
            // AFC-denied channels are absent from PossibleChannels and therefore appear in the
            // static non-operable set. They must still be reported with the AFC reason code.
            dynamic_non_oper_channels.assign(operating_class_channels_list.begin(),
                                             operating_class_channels_list.end());
        } else {
            std::copy_if(operating_class_channels_list.begin(), operating_class_channels_list.end(),
                         std::back_inserter(dynamic_non_oper_channels), [&](uint8_t channel) {
                             return static_non_oper_set.find(channel) == static_non_oper_set.end();
                         });
        }

        // dynamic_non_oper_channels is empty only if all channels are statically non-operable
        if (dynamic_non_oper_channels.empty()) {
            continue;
        }

        auto op_class_channels = channel_preference_tlv->create_operating_classes_list();
        if (!op_class_channels) {
            LOG(ERROR) << "create_operating_classes_list() has failed!";
            return false;
        }

        op_class_channels->operating_class() = operating_class_info.operating_class;
        ss << "operating class #" << int(op_class_channels->operating_class());
        ss << " preference: " << int(operating_class_info.flags.preference);
        ss << " reason code: " << int(operating_class_info.flags.reason_code) << std::endl;

        if (!op_class_channels->alloc_channel_list(dynamic_non_oper_channels.size())) {
            LOG(ERROR) << "alloc_channel_list() has failed!";
            return false;
        }
        ss << " channels: [ ";
        uint8_t idx = 0;
        for (auto channel : dynamic_non_oper_channels) {
            ss << int(channel) << " ";
            *op_class_channels->channel_list(idx) = channel;
            idx++;
        }
        ss << "]." << std::endl;

        // Update channel list flags
        op_class_channels->flags() = operating_class_info.flags;

        // Push operating class object to the list of operating class objects
        if (!channel_preference_tlv->add_operating_classes_list(std::move(op_class_channels))) {
            LOG(ERROR) << "add_operating_classes_list() has failed!";
            return false;
        }
    }
    ss << std::endl;
    if (std::any_of(radio->channel_preferences.begin(), radio->channel_preferences.end(),
                    [](const auto &pref) {
                        const auto reason = pref.first.flags.reason_code;
                        return reason == wfa_map::cPreferenceOperatingClasses::eReasonCode::
                                             CHANGE_DUE_TO_AVAILABLE_SPECTRUM_INQUIRY_AFC ||
                               reason == wfa_map::cPreferenceOperatingClasses::eReasonCode::
                                             OPERATION_DISALLOWED_BY_REGULATORY_RESTRICTION;
                    })) {
        LOG(INFO) << ss.str();
    } else {
        LOG(DEBUG) << ss.str();
    }

    return true;
}

} // namespace afc_channel_preference
} // namespace beerocks
