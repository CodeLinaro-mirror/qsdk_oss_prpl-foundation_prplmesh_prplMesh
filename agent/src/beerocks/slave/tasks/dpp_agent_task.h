/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2024 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_AGENT_TASK_H_
#define _DPP_AGENT_TASK_H_

#include "task.h"

#include <tlvf/CmduMessageTx.h>
#include <tlvf/common/sMacAddr.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace beerocks {

/**
 * @brief Agent services used by DppAgentTask.
 *
 * Implemented by slave_thread. Unit tests provide a fake, so the task can be tested
 * without the Agent, the relay HAL or the Agent database.
 */
class DppAgentTaskContext {
public:
    virtual ~DppAgentTaskContext() = default;

    /**
     * @brief Send a CMDU to the Controller.
     *
     * @param[in] cmdu_tx CMDU to send.
     * @return true on success, false otherwise.
     */
    virtual bool send_dpp_cmdu_to_controller(ieee1905_1::CmduMessageTx &cmdu_tx) = 0;

    /**
     * @brief Send a raw DPP frame to hostapd over the DPP-over-TCP relay.
     *
     * @param[in] tcp_type  hostapd TCP frame type (802.11 Public Action field).
     * @param[in] frame     Frame body, without the TCP type byte.
     * @param[in] frame_len Length of the frame body in bytes.
     * @return true on success, false if the relay HAL is not started or the send failed.
     */
    virtual bool send_dpp_frame_to_hostapd(uint8_t tcp_type, const uint8_t *frame,
                                           size_t frame_len) = 0;

    /**
     * @brief Get the Controller AL MAC address.
     *
     * @return the Controller AL MAC, or ZERO_MAC while it is not known.
     */
    virtual sMacAddr get_dpp_controller_mac() const = 0;
};

/**
 * @brief DPP Agent Task
 *
 * Implements the DPP Relay Proxy role for the prplMesh Agent.
 *
 * The relay is owned by slave_thread's bwl::slave_wlan_hal (WHM backend only,
 * common/beerocks/bwl/include/bwl/slave_wlan_hal.h), which talks to pWHM over
 * Ambiorix (WiFi.DPPRelay). pWHM terminates the hostapd TCP relay connection.
 * This task is notified of received frames via on_dpp_frame_received() and sends
 * frames back via DppAgentTaskContext::send_dpp_frame_to_hostapd(), which
 * slave_thread implements with slave_wlan_hal::dpp_send_frame() (SendDppFrame).
 *
 *   Uplink:   Receives DPP frame notifications from the relay HAL, encapsulates them
 *             into IEEE 1905.1 Proxied Encap DPP / Chirp Notification CMDUs, and
 *             forwards to the Controller.
 *   Downlink: Receives Proxied Encap DPP CMDUs from the Controller, extracts the
 *             raw DPP frame, and sends it to hostapd via the relay HAL.
 */
class DppAgentTask : public Task {
public:
    /**
     * @brief Create the DPP relay task.
     *
     * Only stores @p ctx and @p cmdu_tx, by reference: both must outlive the task. The Agent's
     * slave_thread is the context and owns the buffer and the task, so this holds there.
     *
     * @param[in] ctx     Agent services used by the task.
     * @param[in] cmdu_tx Buffer used to build the CMDUs sent to the Controller.
     */
    DppAgentTask(DppAgentTaskContext &ctx, ieee1905_1::CmduMessageTx &cmdu_tx);

    ~DppAgentTask() = default;

    /**
     * @brief Handle incoming CMDU messages (downlink from Controller).
     *
     * Handles PROXIED_ENCAP_DPP_MESSAGE from the Controller and forwards the
     * encapsulated DPP frame to hostapd via the relay HAL. Messages that do not come from the
     * Controller, and frames that only travel Enrollee -> Controller, are dropped.
     *
     * @param[in] cmdu_rx        Received CMDU.
     * @param[in] iface_index    Receiving interface index (unused).
     * @param[in] dst_mac        Destination MAC (unused).
     * @param[in] src_mac        Sender AL MAC, compared with the Controller AL MAC.
     * @param[in] fd             Socket the CMDU came from (unused).
     * @param[in] beerocks_header Beerocks header, if any (unused).
     * @return true if the message is a PROXIED_ENCAP_DPP_MESSAGE (handled or dropped), false
     * for any other message type.
     */
    bool handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                     const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                     std::shared_ptr<beerocks_header> beerocks_header) override;

    /**
     * @brief Send a held Chirp Notification once DPP-CHIRP-RX arrives, or without a MAC
     * after a short deadline.
     */
    void work() override;

    /**
     * @brief Notify the task that a DPP frame was received from hostapd via the relay HAL.
     *
     * @param[in] tcp_type  TCP type byte (first byte of payload after length header).
     * @param[in] frame     Pointer to the frame body (after TCP header strip).
     * @param[in] frame_len Length of the frame body in bytes.
     */
    void on_dpp_frame_received(uint8_t tcp_type, const uint8_t *frame, size_t frame_len);

    /**
     * @brief Cache the Enrollee MAC from hostapd DPP-CHIRP-RX, keyed by the chirp hash.
     *
     * The TCP Presence Announcement carries the hash only. A Chirp Notification held for the
     * same hash is sent now, with this MAC.
     *
     * @param[in] enrollee_mac Enrollee MAC reported by DPP-CHIRP-RX.
     * @param[in] hash         Bootstrapping key hash of the chirp.
     */
    void on_chirp_received(const sMacAddr &enrollee_mac, const uint8_t hash[32]);

    /**
     * @brief Record the 802.11 source of an AccessPoint DPP-RX type=13 (Presence Announcement).
     *
     * Fallback Enrollee MAC source when no DPP-CHIRP-RX matches the hash.
     *
     * @param[in] enrollee_mac 802.11 source address of the frame.
     * @param[in] ifname       AccessPoint interface that received the frame.
     */
    void on_presence_rx(const sMacAddr &enrollee_mac, const std::string &ifname);

    /**
     * @brief Notify the task that hostapd's connection state to the relay changed, as
     * reported by slave_thread's bwl::slave_wlan_hal Dpp_Client_Connected/
     * Dpp_Client_Disconnected events (routed through hal_event_handler()). The listener itself
     * is always active once slave_thread has started the relay via init_dpp_relay(), so there
     * is no separate "server active" signal.
     *
     * @param[in] client_connected true if hostapd is currently connected to the relay.
     */
    void on_relay_status(bool client_connected);

    /**
     * @brief Clear relay-active state after stop_dpp_relay() so OPERATIONAL/re-init can re-arm.
     */
    void on_relay_stopped();

    /**
     * @brief Check whether slave_thread has started the relay HAL's TCP listener.
     *
     * Used by slave_thread to decide whether to suppress the ap_manager's
     * CHIRP_NOTIFICATION_MESSAGE (which would be a duplicate), and as the
     * idempotency guard before starting the listener.
     *
     * @return true if the relay listener is active.
     */
    bool is_relay_active() const { return m_relay_active; }

private:
    /**
     * @brief Send a raw DPP frame to hostapd via the relay HAL.
     *
     * @param[in] tcp_type  802.11 Public Action type byte (e.g. 0x09 or 0x0B).
     * @param[in] frame     Raw DPP frame body.
     * @param[in] frame_len Length of the raw DPP frame in bytes.
     * @return true on success, false if no active hostapd connection or send failed.
     */
    bool send_dpp_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len);

    // -------------------------------------------------------------------------
    // Uplink frame dispatch (hostapd → Controller)
    // -------------------------------------------------------------------------

    /**
     * @brief Dispatch a complete TCP frame received from hostapd.
     *
     * Duplicates (see is_duplicate_uplink()) and malformed frames are dropped.
     *
     * @param[in] tcp_type  TCP type byte (first byte of payload after length header).
     * @param[in] frame     Pointer to the frame body (after TCP header strip).
     * @param[in] frame_len Length of the frame body in bytes.
     */
    void dispatch_dpp_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len);

    /**
     * @brief Handle a DPP Presence Announcement frame (subtype 0x0D).
     *
     * Extracts the bootstrapping key hash and sends a Chirp Notification CMDU. When no
     * DPP-CHIRP-RX MAC is cached for the hash, the notification is held for up to 1 s (see
     * work()).
     *
     * @param[in] frame     DPP Public Action frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     */
    void handle_presence_announcement(const uint8_t *frame, size_t frame_len);

    /**
     * @brief Send a Chirp Notification to the Controller.
     *
     * @param[in] hash         Bootstrapping key hash of the chirp.
     * @param[in] enrollee_mac Enrollee MAC, or nullptr to leave Enrollee MAC Address present
     *                         clear.
     */
    void send_chirp_notification(const uint8_t hash[32], const sMacAddr *enrollee_mac);
    /**
     * @brief Log a sent Chirp Notification.
     *
     * An Enrollee chirps every few seconds until it is
     * onboarded, so the first notification per hash is logged at INFO, repeats at DEBUG and
     * a summary with the count once per minute. Logging only: nothing is suppressed.
     *
     * @param[in] hash         Bootstrapping key hash of the chirp.
     * @param[in] enrollee_mac Enrollee MAC sent in the notification, or nullptr.
     */
    void log_chirp_notification_sent(const uint8_t hash[32], const sMacAddr *enrollee_mac);

    /**
     * @brief Find the Enrollee MAC cached from DPP-CHIRP-RX for a chirp hash.
     *
     * @param[in] hash Bootstrapping key hash of the chirp.
     * @return the MAC seen within the last 5 s for this hash, or nullptr.
     */
    const sMacAddr *find_chirp_mac(const uint8_t hash[32]) const;

    /**
     * @brief Record a chirp hash heard on this Agent (Presence Announcement or DPP-CHIRP-RX).
     *
     * @param[in] hash Bootstrapping key hash of the chirp.
     */
    void note_heard_chirp(const uint8_t hash[32]);

    /**
     * @brief Check whether a chirp hash was heard on this Agent recently.
     *
     * @param[in] hash Bootstrapping key hash from a Chirp Value TLV.
     * @return true if the hash was heard within k_heard_chirp_keep.
     */
    bool is_heard_chirp(const uint8_t hash[32]) const;

    /**
     * @brief Find the Enrollee MAC from AccessPoint DPP-RX near a chirp.
     *
     * @param[in] ref Time the Presence Announcement was received over the relay.
     * @return the only Presence Announcement source seen by an AccessPoint within
     * k_presence_mac_window of ref, or nullptr when none or several were seen.
     */
    const sMacAddr *find_unique_presence_mac(std::chrono::steady_clock::time_point ref) const;

    /**
     * @brief Check for, and otherwise record, a duplicate uplink frame.
     *
     * GAS Comeback Requests are never duplicates: they repeat by design.
     *
     * @param[in] tcp_type  TCP type byte of the frame.
     * @param[in] frame     Frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     * @return true if the same uplink frame (Enrollee MAC, frame type, payload hash) was
     * forwarded within k_uplink_dedup_window on the current relay connection.
     */
    bool is_duplicate_uplink(uint8_t tcp_type, const uint8_t *frame, size_t frame_len);

    /**
     * @brief Handle a DPP Authentication Response frame (subtype 0x01).
     *
     * Sends a Proxied Encap DPP CMDU (Public Action) to the Controller.
     *
     * @param[in] frame     DPP Public Action frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     */
    void handle_auth_response(const uint8_t *frame, size_t frame_len);

    /**
     * @brief Handle a DPP Configuration Result frame (subtype 0x0B).
     *
     * Sends a Proxied Encap DPP CMDU (Public Action) to the Controller.
     *
     * @param[in] frame     DPP Public Action frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     */
    void handle_config_result(const uint8_t *frame, size_t frame_len);

    /**
     * @brief Handle a GAS Initial/Comeback Request frame.
     *
     * Sends a Proxied Encap DPP CMDU (GAS frame) to the Controller.
     *
     * @param[in] frame      GAS frame body, without the Action byte.
     * @param[in] frame_len  Length of the frame body in bytes.
     * @param[in] gas_action 802.11 GAS Action (0x0A Initial Req / 0x0C Comeback Req).
     */
    void handle_gas_request(const uint8_t *frame, size_t frame_len, uint8_t gas_action);

    /**
     * @brief Send a Proxied Encap DPP CMDU to the Controller.
     *
     * @param[in] frame      Raw DPP frame body (OUI at byte 0 for Public Action).
     * @param[in] frame_len  Length of the frame body.
     * @param[in] is_gas     true for GAS frames, false for Public Action frames.
     * @param[in] gas_action When is_gas, Action byte prepended to the encap payload.
     */
    void send_proxied_encap_dpp(const uint8_t *frame, size_t frame_len, bool is_gas,
                                uint8_t gas_action = 0x0A);

    // -------------------------------------------------------------------------
    // Downlink frame dispatch (Controller → hostapd)
    // -------------------------------------------------------------------------

    /**
     * @brief Handle a Proxied Encap DPP message received from the Controller.
     *
     * Extracts the encapsulated DPP frame and sends it to hostapd via TCP.
     * While the relay is active, an Authentication Request whose Chirp Value TLV carries a
     * hash this Agent did not hear is dropped: hostapd would broadcast it to any Enrollee.
     * If hostapd is not connected to the relay (or earlier frames are still
     * pending), the frame is queued in m_pending_downlink and flushed in order
     * on the next hostapd connect.
     *
     * @param[in] cmdu_rx Received PROXIED_ENCAP_DPP_MESSAGE.
     */
    void handle_proxied_encap_dpp_from_controller(ieee1905_1::CmduMessageRx &cmdu_rx);

    // -------------------------------------------------------------------------
    // Member variables
    // -------------------------------------------------------------------------

    DppAgentTaskContext &m_ctx;           ///< Agent services (slave_thread).
    ieee1905_1::CmduMessageTx &m_cmdu_tx; ///< Buffer for CMDUs sent to the Controller.

    /** True if slave_thread's slave_wlan_hal DPP relay listener is active. */
    bool m_relay_active = false;

    /** True if hostapd is currently connected to the relay. */
    bool m_hostapd_connected = false;

    /**
     * Last Enrollee STA MAC from downlink Proxied Encap (Controller dest_sta).
     * TCP Presence/Auth Response from hostapd carry no STA MAC; reuse this on uplink.
     */
    sMacAddr m_last_enrollee_mac{};
    bool m_last_enrollee_mac_valid = false; ///< True when m_last_enrollee_mac is set.

    /** @brief Enrollee MAC reported by hostapd DPP-CHIRP-RX for a chirp hash. */
    struct ChirpMac {
        uint8_t hash[32];                           ///< Bootstrapping key hash of the chirp.
        sMacAddr mac;                               ///< Enrollee MAC.
        std::chrono::steady_clock::time_point seen; ///< When DPP-CHIRP-RX was received.
    };
    std::vector<ChirpMac> m_chirp_macs; ///< Recent DPP-CHIRP-RX entries (5 s, at most 8).

    /** @brief Chirp hash heard on this Agent, see is_heard_chirp(). */
    struct HeardChirp {
        uint8_t hash[32];                           ///< Bootstrapping key hash of the chirp.
        std::chrono::steady_clock::time_point seen; ///< When the chirp was last heard.
    };
    /** Recent entries (60 s, at most 8). Kept across relay restarts. */
    std::vector<HeardChirp> m_heard_chirps;

    bool m_pending_chirp = false; ///< A Chirp Notification is held for the Enrollee MAC.
    uint8_t m_pending_hash[32]{}; ///< Hash of the held Chirp Notification.
    std::chrono::steady_clock::time_point m_pending_deadline{}; ///< Send without waiting more.
    std::chrono::steady_clock::time_point m_pending_since{};    ///< When the hold started.

    /** @brief Source of an AccessPoint DPP-RX Presence Announcement. */
    struct PresenceRx {
        sMacAddr mac;                               ///< 802.11 source address.
        std::string ifname;                         ///< Receiving AccessPoint interface.
        std::chrono::steady_clock::time_point seen; ///< When the frame was received.
    };
    std::vector<PresenceRx> m_presence_rx; ///< Recent entries (2 s, at most 16).

    /** @brief Uplink frame already forwarded, for is_duplicate_uplink(). */
    struct UplinkSeen {
        sMacAddr mac;        ///< Enrollee MAC, or ZERO_MAC when not known.
        uint16_t type;       ///< TCP type byte << 8, plus the DPP frame type for Public Action.
        size_t payload_hash; ///< Hash of the frame body.
        std::chrono::steady_clock::time_point seen; ///< When the frame was forwarded.
    };
    /** Reset on every relay connection change. */
    std::vector<UplinkSeen> m_uplink_seen;

    /** Log state of one relayed chirp hash (see log_chirp_notification_sent()). */
    struct ChirpLog {
        uint8_t hash[32] = {};                             ///< Bootstrapping key hash of the chirp.
        uint32_t repeats = 0;                              ///< Notifications since the last report.
        std::chrono::steady_clock::time_point last_report; ///< Last INFO log for this hash.
        std::chrono::steady_clock::time_point last_seen;   ///< Last notification for this hash.
    };
    /** Reset when the relay stops. */
    std::vector<ChirpLog> m_chirp_log;

    /**
     * @brief Queue a Controller->hostapd frame while the relay client is down.
     *
     * Bounded (k_downlink_queue_max frames, oldest dropped first).
     *
     * @param[in] tcp_type  TCP type byte to send the frame with.
     * @param[in] frame     Frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     * @param[in] mid       Message ID of the Proxied Encap DPP CMDU, for logs.
     * @param[in] chirp_hash Chirp hash of an Authentication Request queued while the relay
     *                       was not active, checked by flush_pending_downlink(); or nullptr.
     * @param[in] dest      Enrollee MAC to use once that request is sent; or nullptr.
     */
    void queue_downlink_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len,
                              uint16_t mid, const uint8_t *chirp_hash = nullptr,
                              const sMacAddr *dest = nullptr);

    /**
     * @brief Send queued frames in order while hostapd is connected.
     *
     * Drops a queued Authentication Request whose chirp hash is not heard.
     */
    void flush_pending_downlink();

    /** @brief Drop queued frames older than k_downlink_queue_max_age. */
    void drop_stale_downlink();

    /** @brief Controller->hostapd frame waiting for hostapd to connect to the relay. */
    struct PendingDownlink {
        uint8_t tcp_type;                             ///< TCP type byte to send the frame with.
        uint16_t mid;                                 ///< Message ID of the Proxied Encap DPP CMDU.
        std::vector<uint8_t> frame;                   ///< Frame body.
        std::chrono::steady_clock::time_point queued; ///< When the frame was queued.
        bool check_chirp       = false;               ///< Drop at flush unless chirp_hash is heard.
        uint8_t chirp_hash[32] = {};                  ///< Chirp Value TLV hash, when check_chirp.
        bool has_dest          = false; ///< Set m_last_enrollee_mac to dest once sent.
        sMacAddr dest{};                ///< Enrollee MAC, when has_dest.
    };
    /**
     * Downlink frames that arrived while hostapd was not connected to the relay.
     * Kept across relay restarts; the age bound discards them if hostapd does
     * not reconnect in time.
     */
    std::deque<PendingDownlink> m_pending_downlink;
};

} // namespace beerocks

#endif // _DPP_AGENT_TASK_H_
