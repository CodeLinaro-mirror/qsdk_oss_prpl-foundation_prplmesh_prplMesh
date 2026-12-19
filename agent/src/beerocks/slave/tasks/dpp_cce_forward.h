/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_CCE_FORWARD_H_
#define _DPP_CCE_FORWARD_H_

#include <functional>
#include <string>
#include <vector>

namespace beerocks {
namespace dpp_cce {

/**
 * @brief Forward a DPP CCE Indication to the AP manager of every radio.
 *
 * Every radio is tried, also after a failure: one failed radio must not keep
 * the others on the old CCE state.
 *
 * @param[in] ifaces Fronthaul interface of each radio.
 * @param[in] forward Forwards the indication to the AP manager of one interface,
 * returns false on failure.
 * @return The interfaces whose forward failed, in order.
 */
inline std::vector<std::string>
forward_cce_indication(const std::vector<std::string> &ifaces,
                       const std::function<bool(const std::string &)> &forward)
{
    std::vector<std::string> failed;
    for (const auto &iface : ifaces) {
        if (!forward(iface)) {
            failed.push_back(iface);
        }
    }
    return failed;
}

} // namespace dpp_cce
} // namespace beerocks

#endif // _DPP_CCE_FORWARD_H_
