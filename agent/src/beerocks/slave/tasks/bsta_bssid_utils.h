/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BSTA_BSSID_UTILS_H_
#define _BSTA_BSSID_UTILS_H_

#include <bcl/network/network_utils.h>
#include <tlvf/tlvftypes.h>

namespace beerocks {
namespace bsta_bssid_utils {

/**
 * @brief Get the BSSID to force on a bSTA profile from the MAC Address of an M8 Credential.
 *
 * The WSC Credential MAC Address is the Enrollee MAC, which for an Agent is its own AL MAC,
 * not the BSSID of an upstream AP. Forced on the bSTA profile, it matches no AP and blocks
 * every connection, so an own MAC means that no BSSID is forced.
 *
 * @param m8_bssid MAC Address of the M8 Credential.
 * @param al_mac AL MAC of this Agent.
 * @param radio_mac Radio UID of the bSTA radio.
 * @return m8_bssid, or ZERO_MAC (no BSSID forced) when it is the AL MAC or the radio UID.
 */
inline sMacAddr bsta_forced_bssid(const sMacAddr &m8_bssid, const sMacAddr &al_mac,
                                  const sMacAddr &radio_mac)
{
    if (m8_bssid == al_mac || m8_bssid == radio_mac) {
        return net::network_utils::ZERO_MAC;
    }
    return m8_bssid;
}

} // namespace bsta_bssid_utils
} // namespace beerocks

#endif // _BSTA_BSSID_UTILS_H_