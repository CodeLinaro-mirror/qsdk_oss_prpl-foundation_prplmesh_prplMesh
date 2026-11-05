/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef ON_ACTION_H
#define ON_ACTION_H

#include "agent_db.h"

namespace prplmesh {
namespace agent {
namespace actions {

/**
 * @brief Callback type used by the WPS action handler for the action TriggerLocal.
 * Should run WPS PBC automatically (AP vs bSTA decided internally).
 *
 * @return true on success, false on failure.
 */
using WpsAutoCb = std::function<bool()>;

/**
 * @brief Install the callback.
 * Must be set during agent startup (after BackhaulManager is constructed).
 */
void set_wps_callback(WpsAutoCb auto_cb);

/**
 * @brief Callback type used by the WPS action handler for the action NotifyController.
 * Should hand the press to the thread that runs the bSTA path, local WPS PBC or the Multi-AP
 * Push-Button Request (decided there), and return at once.
 *
 * @return true when the press was handed over, false when it was not.
 */
using PbcNotifyControllerCb = std::function<bool()>;

/**
 * @brief Install the NotifyController callback.
 * Must be set during agent startup (after BackhaulManager is constructed).
 */
void set_pbc_notify_controller_callback(PbcNotifyControllerCb cb);

/**
 * @brief Register the NBAPI functions exposed by the Agent.
 */
std::vector<beerocks::nbapi::sFunctions> get_func_list(void);

} // namespace actions
} // namespace agent
} // namespace prplmesh
#endif // ON_ACTION_H
