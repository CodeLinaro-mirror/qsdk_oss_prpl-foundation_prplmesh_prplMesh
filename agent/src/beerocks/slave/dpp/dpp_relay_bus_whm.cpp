/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_relay_bus_whm.h"

#include "wbapi_utils.h"
#include <easylogging++.h>

#include <utility>

namespace beerocks {

using namespace wbapi;

bool DppRelayBusWhm::connect()
{
    return m_ambiorix_cl.get_fd() >= 0 ||
           m_ambiorix_cl.connect_private(AMBIORIX_USP_BACKEND_PATH, AMBIORIX_PWHM_USP_BACKEND_URI);
}

std::vector<int> DppRelayBusWhm::fds()
{
    return {m_ambiorix_cl.get_fd(), m_ambiorix_cl.get_signal_fd()};
}

int DppRelayBusWhm::read(int fd)
{
    if (fd == m_ambiorix_cl.get_fd()) {
        return m_ambiorix_cl.read();
    }
    if (fd == m_ambiorix_cl.get_signal_fd()) {
        // -1 means the signal pipe is empty, maybe drained by another thread: not an error.
        m_ambiorix_cl.read_signal();
        return 0;
    }
    return -1;
}

bool DppRelayBusWhm::resolve_relay_path()
{
    return m_ambiorix_cl.resolve_path(wbapi_utils::search_path_wifi() + "DPPRelay.", m_dpp_path);
}

bool DppRelayBusWhm::set_relay_enable(bool enable)
{
    if (m_dpp_path.empty()) {
        return false;
    }
    AmbiorixVariant enable_map(AMXC_VAR_ID_HTABLE);
    enable_map.add_child("Enable", enable);
    return m_ambiorix_cl.update_object(m_dpp_path, enable_map);
}

bool DppRelayBusWhm::get_relay_state(bool &enabled, bool &client_connected)
{
    auto relay = m_ambiorix_cl.get_object(m_dpp_path);
    return relay && relay->read_child(enabled, "Enable") &&
           relay->read_child(client_connected, "ClientConnected");
}

bool DppRelayBusWhm::send_frame(uint8_t tcp_type, const std::string &frame_hex)
{
    AmbiorixVariant args(AMXC_VAR_ID_HTABLE), result;
    args.add_child("tcpType", tcp_type);
    args.add_child("frame", frame_hex);
    return m_ambiorix_cl.call(m_dpp_path, "SendDppFrame", args, result);
}

bool DppRelayBusWhm::subscribe_relay(frame_cb_t cb)
{
    // Ambiorix matches event_type exactly - need one handler per notification name.
    m_dpp_event_handler              = std::make_shared<sAmbiorixEventHandler>();
    m_dpp_event_handler->event_type  = "DppFrameReceived";
    m_dpp_event_handler->callback_fn = [cb = std::move(cb)](const AmbiorixVariant &event_data) {
        std::string frame_hex;
        uint8_t tcp_type = 0;
        if (event_data.read_child(frame_hex, "frame") &&
            event_data.read_child(tcp_type, "tcpType")) {
            cb(tcp_type, frame_hex);
        }
    };
    if (!m_ambiorix_cl.subscribe_to_object_event(
            m_dpp_path, m_dpp_event_handler,
            "(path matches '" + m_dpp_path + "$') && (notification == 'DppFrameReceived')")) {
        m_dpp_event_handler.reset();
        return false;
    }
    return true;
}

bool DppRelayBusWhm::subscribe_ap_wpa_ctrl(wpa_ctrl_cb_t cb)
{
    const std::string wifi_ap_path     = wbapi_utils::search_path_ap();
    m_ap_wpa_ctrl_handler              = std::make_shared<sAmbiorixEventHandler>();
    m_ap_wpa_ctrl_handler->event_type  = AMX_CL_WPA_CTRL_EVT;
    m_ap_wpa_ctrl_handler->callback_fn = [cb = std::move(cb)](const AmbiorixVariant &event_data) {
        std::string event_str, ifname;
        if (!event_data.read_child(event_str, "eventData")) {
            return;
        }
        event_data.read_child(ifname, "ifName");
        cb(event_str, ifname);
    };
    const std::string wpa_filter = "(path matches '" + wifi_ap_path +
                                   "[0-9]+.$') && (notification == '" + AMX_CL_WPA_CTRL_EVT + "')";
    if (!m_ambiorix_cl.subscribe_to_object_event(wifi_ap_path, m_ap_wpa_ctrl_handler, wpa_filter)) {
        m_ap_wpa_ctrl_handler.reset();
        return false;
    }
    return true;
}

bool DppRelayBusWhm::subscribe_client_disconnected(client_disconnected_cb_t cb)
{
    // pWHM signals ClientConnected changes with the standard dm:object-changed notification.
    m_client_disconnected_handler             = std::make_shared<sAmbiorixEventHandler>();
    m_client_disconnected_handler->event_type = AMX_CL_OBJECT_CHANGED_EVT;
    m_client_disconnected_handler->callback_fn =
        [cb = std::move(cb)](const AmbiorixVariant &event_data) {
            auto to        = event_data.find_child_deep("parameters.ClientConnected.to");
            bool connected = true;
            if (to && to->get(connected) && !connected) {
                cb();
            }
        };
    const std::string filter = "(path matches '" + m_dpp_path + "$') && (notification == '" +
                               AMX_CL_OBJECT_CHANGED_EVT +
                               "') && contains('parameters.ClientConnected')";
    if (!m_ambiorix_cl.subscribe_to_object_event(m_dpp_path, m_client_disconnected_handler,
                                                 filter)) {
        m_client_disconnected_handler.reset();
        return false;
    }
    return true;
}

void DppRelayBusWhm::unsubscribe_all()
{
    if (m_dpp_event_handler) {
        m_ambiorix_cl.unsubscribe_from_object_event(m_dpp_event_handler);
    }
    m_dpp_event_handler.reset();
    if (m_ap_wpa_ctrl_handler) {
        m_ambiorix_cl.unsubscribe_from_object_event(m_ap_wpa_ctrl_handler);
    }
    m_ap_wpa_ctrl_handler.reset();
    if (m_client_disconnected_handler) {
        m_ambiorix_cl.unsubscribe_from_object_event(m_client_disconnected_handler);
    }
    m_client_disconnected_handler.reset();
}

} // namespace beerocks
