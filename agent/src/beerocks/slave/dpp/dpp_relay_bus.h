/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_RELAY_BUS_H_
#define _DPP_RELAY_BUS_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace beerocks {

/**
 * @brief Bus used by DppRelayClient to talk to the pWHM WiFi.DPPRelay. object.
 *
 * Subscription callbacks may run on any thread that drains the process-wide Ambiorix signal
 * fd. Callbacks and unsubscribe_all() must be serialized, so that no callback is running once
 * unsubscribe_all() returned.
 */
class DppRelayBus {
public:
    /**
     * @brief Callback for a DPPRelay DppFrameReceived notification.
     *
     * @param[in] tcp_type DPP-over-TCP frame type (tcpType field).
     * @param[in] frame_hex Frame body as a hex string (frame field), not yet validated.
     */
    using frame_cb_t = std::function<void(uint8_t tcp_type, const std::string &frame_hex)>;

    /**
     * @brief Callback for an AccessPoint wpaCtrlEvents notification.
     *
     * @param[in] event Raw wpa_ctrl event string (eventData field).
     * @param[in] ifname Interface name of the AccessPoint (ifName field), may be empty.
     */
    using wpa_ctrl_cb_t = std::function<void(const std::string &event, const std::string &ifname)>;

    /**
     * @brief Callback for DPPRelay.ClientConnected changing to false (hostapd TCP client gone).
     */
    using client_disconnected_cb_t = std::function<void()>;

    virtual ~DppRelayBus() = default;

    /**
     * @brief Open the private bus connection.
     *
     * Does nothing if the connection is already open.
     *
     * @return true on success, false otherwise.
     */
    virtual bool connect() = 0;

    /**
     * @brief Get the file descriptors to watch in the event loop.
     *
     * @return The bus fd and the signal fd, in this order. Negative values mean not connected.
     */
    virtual std::vector<int> fds() = 0;

    /**
     * @brief Process pending data on one of the fds() descriptors.
     *
     * Subscription callbacks may run from inside this call.
     *
     * @param[in] fd File descriptor that became readable.
     * @return A negative value on bus read error or unknown fd, otherwise a value >= 0. An empty
     * signal fd is not an error: it is process-wide and other threads drain it too.
     */
    virtual int read(int fd) = 0;

    /**
     * @brief Resolve and store the WiFi.DPPRelay. object path.
     *
     * Must succeed before the other relay calls are used.
     *
     * @return true on success, false otherwise.
     */
    virtual bool resolve_relay_path() = 0;

    /**
     * @brief Set WiFi.DPPRelay.Enable.
     *
     * @param[in] enable true to start the hostapd relay listener, false to stop it.
     * @return true on success, false otherwise.
     */
    virtual bool set_relay_enable(bool enable) = 0;

    /**
     * @brief Read WiFi.DPPRelay.Enable and ClientConnected.
     *
     * @param[out] enabled Value of Enable.
     * @param[out] client_connected Value of ClientConnected (hostapd TCP client connected).
     * @return true if both values were read, false otherwise.
     */
    virtual bool get_relay_state(bool &enabled, bool &client_connected) = 0;

    /**
     * @brief Call WiFi.DPPRelay.SendDppFrame() to send a frame to hostapd.
     *
     * @param[in] tcp_type DPP-over-TCP frame type.
     * @param[in] frame_hex Frame body as a hex string.
     * @return true if the call succeeded, false otherwise.
     */
    virtual bool send_frame(uint8_t tcp_type, const std::string &frame_hex) = 0;

    /**
     * @brief Subscribe to the DPPRelay DppFrameReceived notification.
     *
     * @param[in] cb Callback to run for each notification.
     * @return true on success, false otherwise.
     */
    virtual bool subscribe_relay(frame_cb_t cb) = 0;

    /**
     * @brief Subscribe to AccessPoint wpaCtrlEvents (DPP-CHIRP-RX, DPP-RX).
     *
     * @param[in] cb Callback to run for each notification.
     * @return true on success, false otherwise.
     */
    virtual bool subscribe_ap_wpa_ctrl(wpa_ctrl_cb_t cb) = 0;

    /**
     * @brief Subscribe to DPPRelay.ClientConnected changes to false.
     *
     * Changes to true are not reported: a DppFrameReceived notification follows each new
     * connection and already reports it.
     *
     * @param[in] cb Callback to run for each disconnect.
     * @return true on success, false otherwise.
     */
    virtual bool subscribe_client_disconnected(client_disconnected_cb_t cb) = 0;

    /**
     * @brief Drop all subscriptions made with the subscribe_*() methods.
     */
    virtual void unsubscribe_all() = 0;
};

} // namespace beerocks

#endif // _DPP_RELAY_BUS_H_
