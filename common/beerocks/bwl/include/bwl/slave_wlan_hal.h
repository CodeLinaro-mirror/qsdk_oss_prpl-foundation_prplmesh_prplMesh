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
    // Slave Events
    enum class Event {
        Invalid = 0,

        // DPP-over-TCP relay events
        Dpp_Client_Connected,
        Dpp_Client_Disconnected,
        Dpp_Frame_Received,
        /** hostapd DPP-CHIRP-RX: 802.11 source of a Presence Announcement. */
        Dpp_Chirp_Received,
        /** hostapd AccessPoint DPP-RX type=13: 802.11 source of a Presence Announcement. */
        Dpp_Presence_Rx,
    };

    /** Payload pushed via event_queue_push() for Event::Dpp_Frame_Received. */
    struct sDppFrameEvent {
        uint8_t tcp_type;
        std::vector<uint8_t> frame;
    };

    /** Payload pushed via event_queue_push() for Event::Dpp_Chirp_Received. */
    struct sDppChirpEvent {
        sMacAddr enrollee_mac;
        uint8_t hash[32];
    };

    /** Payload pushed via event_queue_push() for Event::Dpp_Presence_Rx. */
    struct sDppPresenceRxEvent {
        sMacAddr enrollee_mac;
        std::string ifname;
    };

    // Public methods:
public:
    virtual ~slave_wlan_hal() = default;

    /**
     * @brief Start the DPP-over-TCP relay listener, if supported by this backend. No-op
     * (returns false) on backends that don't relay DPP over TCP.
     */
    virtual bool init_dpp_relay() { return false; }

    /**
     * @brief Stop the DPP-over-TCP relay listener, if it was started.
     */
    virtual void stop_dpp_relay() {}

    // Refresh actual listener/client state; false requests deferred HAL recovery.
    virtual bool refresh_dpp_relay() { return false; }

    /**
     * @brief Send a raw DPP frame to hostapd on the active relay connection.
     */
    virtual bool dpp_send_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len)
    {
        return false;
    }

    /**
     * @brief Returns true if hostapd is currently connected to the DPP relay.
     */
    virtual bool is_dpp_client_connected() const { return false; }
};

// Slave HAL factory types
std::shared_ptr<slave_wlan_hal> slave_wlan_hal_create(const std::string &iface_name,
                                                      base_wlan_hal::hal_event_cb_t cb,
                                                      const hal_conf_t &hal_conf);

} // namespace bwl

#endif // _BWL_SLAVE_WLAN_HAL_H_
