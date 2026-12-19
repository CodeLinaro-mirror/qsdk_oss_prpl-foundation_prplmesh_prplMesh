/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_SLAVE_WLAN_HAL_WHM_H_
#define _BWL_SLAVE_WLAN_HAL_WHM_H_

#include "base_wlan_hal_whm.h"
#include <bwl/slave_wlan_hal.h>

#include <atomic>
#include <utility>
#include <vector>

namespace bwl {
namespace whm {

/**
 * @brief Slave HAL for pWHM: the device-wide DPP-over-TCP relay (WiFi.DPPRelay.).
 */
class slave_wlan_hal_whm : public base_wlan_hal_whm, public virtual slave_wlan_hal {
public:
    /**
     * @brief Constructor.
     *
     * @param[in] iface_name Interface name passed to the HAL.
     * @param[in] callback   Callback that receives the HAL events.
     * @param[in] hal_conf   HAL configuration.
     */
    explicit slave_wlan_hal_whm(const std::string &iface_name,
                                base_wlan_hal::hal_event_cb_t callback, const hal_conf_t &hal_conf);
    /** @brief Destructor: stops the DPP relay. */
    virtual ~slave_wlan_hal_whm();

    // DPP-over-TCP relay
    /**
     * @brief Start the DPP relay listener.
     *
     * Connects a private bus client, subscribes to DppFrameReceived and to the AccessPoint
     * wpa_ctrl events, and sets WiFi.DPPRelay.Enable.
     *
     * @return true when the relay is enabled and its state was read, false otherwise.
     */
    bool init_dpp_relay() override;

    /** @brief Unsubscribe from the DPP events and clear WiFi.DPPRelay.Enable. */
    void stop_dpp_relay() override;

    /**
     * @brief Read WiFi.DPPRelay.Enable and ClientConnected.
     *
     * Reports Dpp_Client_Connected or Dpp_Client_Disconnected when ClientConnected changed.
     *
     * @return false if the relay is not started, not enabled or cannot be read, true otherwise.
     */
    bool refresh_dpp_relay() override;

    /**
     * @brief Send a frame to hostapd with WiFi.DPPRelay.SendDppFrame().
     *
     * A failed call reports Dpp_Client_Disconnected.
     *
     * @param[in] tcp_type  TCP type byte of the frame.
     * @param[in] frame     Frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     * @return false if no client is connected or the call failed, true otherwise.
     */
    bool dpp_send_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len) override;

    /**
     * @brief Check whether hostapd is connected to the DPP relay.
     *
     * @return the last known client state.
     */
    bool is_dpp_client_connected() const override;

protected:
    /**
     * @brief Queue a slave HAL event for the Agent.
     *
     * @param[in] event Event to report.
     * @param[in] data  Event payload, if any.
     * @return true on success, false otherwise.
     */
    bool event_queue_push(slave_wlan_hal::Event event, std::shared_ptr<void> data = {})
    {
        return base_wlan_hal::event_queue_push(int(event), std::move(data));
    }

private:
    /**
     * @brief Subscribe to DppFrameReceived and to the AccessPoint wpa_ctrl events.
     *
     * @return false if a subscription failed, true otherwise.
     */
    bool subscribe_to_dpp_events();

    /**
     * @brief Handle DppFrameReceived: report Dpp_Frame_Received.
     *
     * Frames with bad hex are dropped. A frame also reports Dpp_Client_Connected first, when
     * the client was not known to be connected.
     *
     * @param[in] event_data Notification data ({frame, tcpType}).
     */
    void on_dpp_ambiorix_event(beerocks::wbapi::AmbiorixVariant &event_data);

    /**
     * @brief Handle an AccessPoint wpa_ctrl event.
     *
     * DPP-CHIRP-RX with a unicast src and a 32-byte hash reports Dpp_Chirp_Received. DPP-RX is
     * passed to on_ap_dpp_rx_event(). Other events are ignored.
     *
     * @param[in] event_data Notification data.
     */
    void on_ap_wpa_ctrl_event(beerocks::wbapi::AmbiorixVariant &event_data);

    /**
     * @brief Handle AccessPoint DPP-RX (Presence Announcement): report Dpp_Presence_Rx.
     *
     * @param[in] event_data Notification data, for the interface name.
     * @param[in] parsed     Parsed event line.
     */
    void on_ap_dpp_rx_event(beerocks::wbapi::AmbiorixVariant &event_data,
                            const parsed_line_t &parsed);

    /** @brief DppFrameReceived subscription. */
    std::shared_ptr<beerocks::wbapi::sAmbiorixEventHandler> m_dpp_event_handler;
    /** @brief AccessPoint wpa_ctrl event subscription. */
    std::shared_ptr<beerocks::wbapi::sAmbiorixEventHandler> m_ap_wpa_ctrl_handler;
    std::string m_dpp_path; ///< Resolved WiFi.DPPRelay. path, empty while stopped.
    /// Written from bus callbacks, read by the Agent; see is_dpp_client_connected().
    std::atomic<bool> m_dpp_client_connected{false};
};

} // namespace whm
} // namespace bwl

#endif // _BWL_SLAVE_WLAN_HAL_WHM_H_
