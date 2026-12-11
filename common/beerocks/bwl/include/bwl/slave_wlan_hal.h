/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BWL_SLAVE_WLAN_HAL_H_
#define _BWL_SLAVE_WLAN_HAL_H_

#include "base_wlan_hal.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bwl {

/*!
 * Hardware abstraction layer for Slave
 * Read more about virtual inheritance: https://en.wikipedia.org/wiki/Virtual_inheritance
 */
// TODO: PPM-4425 move the device-wide DPP relay out of bwl (AmbiorixClient by composition).
class slave_wlan_hal : public virtual base_wlan_hal {

    // Public definitions
public:
    /** @brief Events of the slave HAL, reported through the HAL event callback. */
    enum class Event {
        Invalid = 0, ///< Not an event.

        // DPP-over-TCP relay events
        Dpp_Client_Connected,    ///< hostapd connected to the DPP relay.
        Dpp_Client_Disconnected, ///< hostapd disconnected from the DPP relay.
        Dpp_Frame_Received,      ///< Frame from hostapd, payload sDppFrameEvent.
        /** hostapd DPP-CHIRP-RX: 802.11 source of a Presence Announcement (sDppChirpEvent). */
        Dpp_Chirp_Received,
        /**
         * hostapd AccessPoint DPP-RX type=13: 802.11 source of a Presence Announcement
         * (sDppPresenceRxEvent).
         */
        Dpp_Presence_Rx,
    };

    /** Payload pushed via event_queue_push() for Event::Dpp_Frame_Received. */
    struct sDppFrameEvent {
        uint8_t tcp_type;           ///< TCP type byte of the frame.
        std::vector<uint8_t> frame; ///< Frame body.
    };

    /** Payload pushed via event_queue_push() for Event::Dpp_Chirp_Received. */
    struct sDppChirpEvent {
        sMacAddr enrollee_mac; ///< 802.11 source of the chirp.
        uint8_t hash[32];      ///< Bootstrapping key hash of the chirp.
    };

    /** Payload pushed via event_queue_push() for Event::Dpp_Presence_Rx. */
    struct sDppPresenceRxEvent {
        sMacAddr enrollee_mac; ///< 802.11 source of the Presence Announcement.
        std::string ifname;    ///< AccessPoint interface that received it.
    };

    // Public methods:
public:
    virtual ~slave_wlan_hal() = default;

    /**
     * @brief Start the DPP-over-TCP relay listener, if supported by this backend. No-op
     * (returns false) on backends that don't relay DPP over TCP.
     *
     * @return true when the listener is enabled and its state was read, false otherwise.
     */
    virtual bool init_dpp_relay() { return false; }

    /**
     * @brief Stop the DPP-over-TCP relay listener, if it was started.
     */
    virtual void stop_dpp_relay() {}

    /**
     * @brief Refresh the listener and client state of the DPP relay.
     *
     * Reports Dpp_Client_Connected or Dpp_Client_Disconnected when the client state changed.
     *
     * @return false when the relay is not usable and the HAL must be recreated, true otherwise.
     */
    virtual bool refresh_dpp_relay() { return false; }

    /**
     * @brief Send a raw DPP frame to hostapd on the active relay connection.
     *
     * @param[in] tcp_type  TCP type byte of the frame.
     * @param[in] frame     Frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     * @return false if no client is connected or the send failed, true otherwise.
     */
    virtual bool dpp_send_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len)
    {
        return false;
    }

    /**
     * @brief Check whether hostapd is currently connected to the DPP relay.
     *
     * @return true if hostapd is connected.
     */
    virtual bool is_dpp_client_connected() const { return false; }
};

/**
 * @brief Create the slave HAL of the platform backend.
 *
 * @param[in] iface_name Interface name passed to the HAL.
 * @param[in] cb         Callback that receives the HAL events.
 * @param[in] hal_conf   HAL configuration.
 * @return the new slave HAL.
 */
std::shared_ptr<slave_wlan_hal> slave_wlan_hal_create(const std::string &iface_name,
                                                      base_wlan_hal::hal_event_cb_t cb,
                                                      const hal_conf_t &hal_conf);

} // namespace bwl

#endif // _BWL_SLAVE_WLAN_HAL_H_
