/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _AFC_CHANNEL_PREFERENCE_H_
#define _AFC_CHANNEL_PREFERENCE_H_

#include "agent_db.h"

#include <tlvf/CmduMessageTx.h>

#include <cstdint>
#include <unordered_set>

namespace beerocks {
namespace afc_channel_preference {

/**
 * @brief Whether AFC regulatory restrictions apply to the radio (StandardPower with a usable grant).
 *
 * Looks up the AFC platform data stored for the radio front interface MAC in
 * AgentDB::afc_radio_platform_data.
 *
 * @param[in] radio Radio to check. May be nullptr.
 * @return true if valid AFC platform data is stored for the radio and it reports that AFC
 * regulatory restrictions apply, false otherwise (including when @p radio is nullptr).
 */
bool is_regulatory_applicable(const AgentDB::sRadio *radio);

/**
 * @brief Read the AFC-allowed beacon channels (PossibleChannels) last reported for the radio.
 *
 * @param[in] radio Radio whose AFC platform data is read. May be nullptr.
 * @param[out] channels AFC-allowed 20 MHz beacon channel numbers. Cleared first.
 * @return true if valid AFC platform data with a non-empty channel set is available,
 * false otherwise.
 */
bool read_possible_channels(const AgentDB::sRadio *radio, std::unordered_set<uint8_t> &channels);

/**
 * @brief Populate radio->channel_preferences with the AFC-denied 6 GHz channels (reason 0xD)
 * and record them in AgentDB::afc_radio_states for the Available Spectrum Inquiry message.
 *
 * The denied channels and the per-beacon-channel operability snapshot of the radio are reset
 * first. Nothing is built for a non-6 GHz radio or when AFC regulatory restrictions do not
 * apply to the radio (see is_regulatory_applicable()).
 *
 * @param[in] radio_mac Radio UID (radio MAC address).
 * @return true if at least one AFC-denied channel was found, false otherwise (unknown radio,
 * non-6 GHz radio, AFC not applicable or no denied channel).
 */
bool build_inquiry_preferences(const sMacAddr &radio_mac);

/**
 * @brief Encode radio->channel_preferences as tlvChannelPreference on the given CMDU.
 *
 * Generic for any message (preference report, AFC inquiry, etc.). What goes into the TLV
 * depends on how radio->channel_preferences was populated beforehand.
 * No TLV is added when the radio has no channel preferences.
 *
 * @param[in,out] cmdu_tx CMDU under construction to which the TLV is appended.
 * @param[in] radio_mac Radio UID (radio MAC address) reported in the TLV.
 * @return true on success (including when no TLV is needed), false if the radio is unknown
 * or the TLV could not be encoded.
 */
bool add_channel_preference_tlv(ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &radio_mac);

} // namespace afc_channel_preference
} // namespace beerocks

#endif // _AFC_CHANNEL_PREFERENCE_H_
