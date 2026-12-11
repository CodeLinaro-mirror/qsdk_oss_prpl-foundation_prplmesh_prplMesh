/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_SLAVE_WLAN_HAL_DWPALD_H_
#define _BWL_SLAVE_WLAN_HAL_DWPALD_H_

#include "base_wlan_hal_dwpald.h"
#include <bwl/slave_wlan_hal.h>

namespace bwl {
namespace dwpal {

/*!
 * Slave HAL stub for DWPALD. DPP-over-TCP relay is WHM-only; defaults no-op.
 */
class slave_wlan_hal_dwpal : public base_wlan_hal_dwpal, public virtual slave_wlan_hal {
public:
    /**
     * @brief Create the slave HAL of @p iface_name.
     *
     * @param[in] iface_name Interface name.
     * @param[in] callback   Callback for HAL events.
     * @param[in] hal_conf   HAL configuration.
     */
    slave_wlan_hal_dwpal(const std::string &iface_name, hal_event_cb_t callback,
                         const bwl::hal_conf_t &hal_conf);

    /** @brief Destroy the slave HAL. */
    virtual ~slave_wlan_hal_dwpal() = default;

    /**
     * @brief MLD is not supported by this HAL.
     *
     * @return ZERO_MAC.
     */
    sMacAddr get_bsta_mld_mac() override;

    /**
     * @brief MLD is not supported by this HAL.
     *
     * @return ZERO_MAC.
     */
    sMacAddr get_ap_mld_mac() override;

    /**
     * @brief Ignore a DWPALD event; the slave HAL handles none.
     *
     * @param[in] ifname Interface the event came from.
     * @param[in] buffer Event text.
     * @param[in] bufLen Length of @p buffer.
     * @param[in] opcode Event opcode.
     *
     * @return true.
     */
    virtual bool process_dwpal_event(char *ifname, char *buffer, int bufLen,
                                     const std::string &opcode) override;

    /**
     * @brief Ignore a netlink event; the slave HAL handles none.
     *
     * @param[in] msg Netlink message.
     * @param[in] arg Unused.
     *
     * @return true.
     */
    virtual bool process_dwpal_nl_event(struct nl_msg *msg, void *arg = nullptr) override;

protected:
    /**
     * @brief Nothing to attach for the slave HAL.
     *
     * @param[in] ifname Interface name.
     *
     * @return true.
     */
    virtual bool dwpald_attach(char *ifname) override;
};

} // namespace dwpal
} // namespace bwl

#endif // _BWL_SLAVE_WLAN_HAL_DWPALD_H_
