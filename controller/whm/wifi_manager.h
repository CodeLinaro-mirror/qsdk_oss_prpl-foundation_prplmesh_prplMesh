/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <bcl/beerocks_event_loop.h>
#include <bpl/bpl_cfg.h>
#include <easylogging++.h>

#include <map>
#include <string>

#include "ambiorix_client.h"
#include "wbapi_utils.h"

#include "../src/beerocks/master/db/db.h"
#include "../src/beerocks/master/son_actions.h"

namespace prplmesh {
namespace controller {
namespace whm {

class WifiManager {
public:
    WifiManager(std::shared_ptr<beerocks::EventLoop> event_loop, son::db *master_db);

    ~WifiManager();

    void subscribe_to_bss_info_config_change();

private:
    bool bss_info_config_change();
    bool send_ap_config_renew_msg();

    void restore_ap_enable_states();
    void update_ap_enable_states(
        const std::map<std::string, beerocks::bpl::sApEnableState> &current_states);

    std::shared_ptr<beerocks::wbapi::AmbiorixClient> m_ambiorix_cl = nullptr;
    son::db *m_ctx_wifi_db;
    std::shared_ptr<beerocks::EventLoop> m_event_loop;
    std::shared_ptr<beerocks::TimerManager> m_timer_manager;
    int m_timer = beerocks::net::FileDescriptor::invalid_descriptor;

    std::map<std::string, beerocks::bpl::sApEnableState> m_ap_enable_states;
};

} // namespace whm
} // namespace controller
} // namespace prplmesh
#endif // WIFI_MANAGER_H
