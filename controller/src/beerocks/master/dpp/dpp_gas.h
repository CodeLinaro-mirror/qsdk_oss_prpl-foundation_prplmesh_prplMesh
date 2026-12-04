/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_GAS_H_
#define _DPP_GAS_H_

#include <cstdint>
#include <vector>

namespace son {
namespace controller_dpp {

/**
 * @brief Extract DPP attribute blob from a GAS Initial Request encapsulation.
 *
 * Expected layout (EasyMesh Proxied Encap / hostapd TCP):
 *   [Action 0x0A] Dialog Token | Adv Proto IE (0x6C...) | Query Len (LE16) | DPP attrs
 *
 * Fallback (no Adv Proto layout): accepted as raw DPP attributes only if the data starts
 * with a DPP attribute header (LE16 ID 0x10xx). GAS Response / Comeback frames
 * (0x0B / 0x0C / 0x0D) are always rejected - they are never an uplink Configuration Request.
 *
 * @param[in] encap GAS frame body from the encapsulation, optionally starting with the
 *         Action byte.
 * @param[out] out_dpp_attrs DPP attributes (GAS Query Request); cleared first and empty
 *         on failure.
 * @param[out] dialog_token Optional (may be nullptr). Set to the Dialog Token when the Adv
 *         Proto layout parses cleanly, or to 0 when the raw-attribute fallback is used.
 * @return true if a non-empty DPP attribute blob was extracted, false otherwise.
 */
bool extract_dpp_query_from_gas_encap(const std::vector<uint8_t> &encap,
                                      std::vector<uint8_t> &out_dpp_attrs,
                                      uint8_t *dialog_token = nullptr);

/**
 * @brief Wrap a DPP Configuration Response attribute blob in GAS Initial Response (0x0B).
 *
 * Status Code and GAS Comeback Delay are 0 and the Advertisement Protocol element carries
 * the WFA DPP tuple. The Query Response Length field is 16 bits, so @a dpp_resp_attrs
 * must not exceed 65535 bytes; longer input is not rejected.
 *
 * @param[in] dpp_resp_attrs DPP Configuration Response attributes (Query Response).
 * @param[in] dialog_token Dialog Token copied from the GAS Initial Request.
 * @return GAS Initial Response frame body, starting with the Action byte 0x0B.
 */
std::vector<uint8_t> wrap_dpp_response_in_gas(const std::vector<uint8_t> &dpp_resp_attrs,
                                              uint8_t dialog_token = 0);

} // namespace controller_dpp
} // namespace son

#endif
