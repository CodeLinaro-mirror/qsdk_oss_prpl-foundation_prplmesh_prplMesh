/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_RELAY_BUS_WHM_H_
#define _DPP_RELAY_BUS_WHM_H_

#include "dpp_relay_bus.h"

#include "ambiorix_client.h"

#include <memory>
#include <string>

namespace beerocks {

/**
 * @brief DppRelayBus over a private pWHM USP (Ambiorix) connection.
 *
 * Only extracts the notification fields, without validating them.
 */
class DppRelayBusWhm : public DppRelayBus {
public:
    // DppRelayBus implementation. See DppRelayBus for the API documentation.
    bool connect() override;
    std::vector<int> fds() override;
    int read(int fd) override;
    bool resolve_relay_path() override;
    bool set_relay_enable(bool enable) override;
    bool get_relay_state(bool &enabled, bool &client_connected) override;
    bool send_frame(uint8_t tcp_type, const std::string &frame_hex) override;
    bool subscribe_relay(frame_cb_t cb) override;
    bool subscribe_ap_wpa_ctrl(wpa_ctrl_cb_t cb) override;
    bool subscribe_client_disconnected(client_disconnected_cb_t cb) override;
    void unsubscribe_all() override;

private:
    wbapi::AmbiorixClient m_ambiorix_cl; /**< Private USP connection to pWHM. */
    std::string m_dpp_path;              /**< Resolved WiFi.DPPRelay. object path. */
    /** Handler for DPPRelay DppFrameReceived, set while subscribed. */
    std::shared_ptr<wbapi::sAmbiorixEventHandler> m_dpp_event_handler;
    /** Handler for AccessPoint wpaCtrlEvents, set while subscribed. */
    std::shared_ptr<wbapi::sAmbiorixEventHandler> m_ap_wpa_ctrl_handler;
    /** Handler for DPPRelay ClientConnected changes, set while subscribed. */
    std::shared_ptr<wbapi::sAmbiorixEventHandler> m_client_disconnected_handler;
};

} // namespace beerocks

#endif // _DPP_RELAY_BUS_WHM_H_
