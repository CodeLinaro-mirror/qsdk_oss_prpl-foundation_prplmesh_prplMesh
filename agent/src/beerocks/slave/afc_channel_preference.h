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
 */
bool is_regulatory_applicable(const AgentDB::sRadio *radio);

/**
 * @brief Read the AFC-allowed beacon channels (PossibleChannels) last reported for the radio.
 *
 * @return true if a non-empty channel set is available.
 */
bool read_possible_channels(const AgentDB::sRadio *radio, std::unordered_set<uint8_t> &channels);

/**
 * @brief Populate radio->channel_preferences with the AFC-denied 6 GHz channels (reason 0xD)
 * and record them in AgentDB::afc_radio_states for the Available Spectrum Inquiry message.
 *
 * @return true if at least one AFC-denied channel was found.
 */
bool build_inquiry_preferences(const sMacAddr &radio_mac);

/**
 * @brief Encode radio->channel_preferences as tlvChannelPreference on the given CMDU.
 *
 * Generic for any message (preference report, AFC inquiry, etc.). What goes into the TLV
 * depends on how radio->channel_preferences was populated beforehand.
 */
bool add_channel_preference_tlv(ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &radio_mac);

} // namespace afc_channel_preference
} // namespace beerocks

#endif // _AFC_CHANNEL_PREFERENCE_H_
