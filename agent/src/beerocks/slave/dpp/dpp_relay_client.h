/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_RELAY_CLIENT_H_
#define _DPP_RELAY_CLIENT_H_

#include "dpp_relay_bus.h"

#include <bwl/key_value_parser.h>
#include <tlvf/common/sMacAddr.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace beerocks {

/**
 * @brief Parser for wpa_ctrl event strings.
 *
 * Makes the protected bwl::KeyValueParser::parse_event() public.
 */
class DppEventParser : public bwl::KeyValueParser {
public:
    using bwl::KeyValueParser::parse_event;
};

/**
 * @brief Agent side of the pWHM DPP-over-TCP relay (WiFi.DPPRelay.).
 *
 * Owned by slave_thread, which registers fds() in its event loop and calls process_fd() when
 * one of them is readable, and refresh() from its 2 s relay poll. All public methods must be
 * called from that thread, the owner thread.
 *
 * Callbacks run on the owner thread, never from inside a bus call: the bus subscription handlers
 * only validate and queue, and the queue is dispatched after the bus read returned, at the end of
 * process_fd() and refresh(). send_frame() never dispatches, so a callback may call send_frame()
 * without nesting a bus call inside a bus notification. A callback may call stop(), but must not
 * destroy the client.
 *
 * The bus handlers may also run on another thread that drains the process-wide Ambiorix
 * signal fd. The queue and the connection state are guarded by a mutex, which is never held
 * across a bus call or a callback, and a handler running on another thread wakes the owner
 * thread through an eventfd, the last of fds().
 */
class DppRelayClient {
public:
    /**
     * @brief Callbacks fired by DppRelayClient. Any of them may be left empty.
     */
    struct Callbacks {
        /**
         * @brief hostapd TCP client connected or disconnected (DPPRelay.ClientConnected).
         *
         * @param[in] connected New ClientConnected value.
         */
        std::function<void(bool connected)> on_client_status;
        /**
         * @brief Valid DPP frame received from hostapd.
         *
         * @param[in] tcp_type DPP-over-TCP frame type.
         * @param[in] frame Frame body. Only valid during the call.
         * @param[in] frame_len Length of frame in bytes.
         */
        std::function<void(uint8_t tcp_type, const uint8_t *frame, size_t frame_len)> on_frame;

        /**
         * @brief Valid DPP-CHIRP-RX event received on an AccessPoint.
         *
         * @param[in] enrollee_mac Enrollee MAC address (src field), unicast.
         * @param[in] hash 32-byte chirp hash. Only valid during the call.
         */
        std::function<void(const sMacAddr &enrollee_mac, const uint8_t hash[32])> on_chirp;

        /**
         * @brief DPP-RX Presence Announcement (type 13) received on an AccessPoint.
         *
         * @param[in] enrollee_mac Enrollee MAC address (src field).
         * @param[in] ifname Interface name of the receiving AccessPoint, may be empty.
         */
        std::function<void(const sMacAddr &enrollee_mac, const std::string &ifname)> on_presence_rx;
    };

    /**
     * @brief Constructor.
     *
     * @param[in] bus Bus to the pWHM DPPRelay object. The client takes ownership.
     * @param[in] callbacks Callbacks to fire on relay events.
     */
    DppRelayClient(std::unique_ptr<DppRelayBus> bus, Callbacks callbacks);

    /**
     * @brief Destructor. Calls stop().
     */
    ~DppRelayClient();

    /**
     * @brief Connect, subscribe to the relay and AccessPoint events and enable the relay.
     *
     * The calling thread becomes the owner thread: callbacks run on it.
     *
     * Does not fire on_client_status. Read the initial state with is_client_connected().
     * On failure nothing stays subscribed and the relay is disabled again.
     *
     * @return true on success, false otherwise.
     */
    bool start();

    /**
     * @brief Unsubscribe, disable the relay, forget the fds and drop queued callbacks.
     *
     * Safe to call more than once. Does not fire any callback.
     */
    void stop();

    /**
     * @brief Poll Enable and ClientConnected, then dispatch the queued callbacks.
     *
     * Fires on_client_status if ClientConnected changed.
     *
     * @return true if the relay is started and enabled, false otherwise (recovery is needed).
     */
    bool refresh();

    /**
     * @brief Send a frame to hostapd with DPPRelay.SendDppFrame().
     *
     * Never fires a callback. On bus failure the client is marked as disconnected,
     * on_client_status(false) is queued and the wake eventfd is signalled, so the next event loop
     * pass reports it from process_fd().
     *
     * @param[in] tcp_type DPP-over-TCP frame type.
     * @param[in] frame Frame body.
     * @param[in] frame_len Length of frame in bytes.
     * @return true if the frame was sent, false if no client is connected or the call failed.
     */
    bool send_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len);

    /**
     * @brief Get the last known hostapd TCP client state.
     *
     * @return true if a client is connected, false otherwise.
     */
    bool is_client_connected() const;

    /**
     * @brief Get the fds to register in the event loop.
     *
     * @return The bus fd, the signal fd and the wake eventfd after a successful start(), empty
     * otherwise.
     */
    const std::vector<int> &fds() const { return m_fds; }

    /**
     * @brief Process pending data on one of the fds() descriptors, then dispatch the queued
     * callbacks.
     *
     * @param[in] fd File descriptor that became readable.
     * @return false on read error or if fd is not one of fds(), true otherwise.
     */
    bool process_fd(int fd);

private:
    /**
     * @brief Read Enable and ClientConnected and update m_client_connected.
     *
     * @param[in] notify true to queue on_client_status if ClientConnected changed.
     * @return true if the relay is started and enabled, false otherwise.
     */
    bool poll_state(bool notify);

    /**
     * @brief Queue a callback for dispatch_pending() and wake the owner thread if needed.
     *
     * @param[in] fn Callback invocation to queue.
     */
    void defer(std::function<void()> fn);

    /**
     * @brief Wake the owner thread through m_wake_fd.
     *
     * Does nothing on the owner thread, which dispatches the queue when the current
     * process_fd() or refresh() returns.
     */
    void wake_owner();

    /**
     * @brief Signal m_wake_fd, from any thread.
     *
     * send_frame() uses it on the owner thread: it queues a callback, but no bus read follows to
     * dispatch it.
     */
    void signal_wake_fd();

    /**
     * @brief Run the queued callbacks in order, until the queue is empty or stop() was called.
     *
     * Not re-entrant: a nested call returns at once.
     */
    void dispatch_pending();

    /**
     * @brief Validate a DppFrameReceived frame and queue on_frame.
     *
     * A valid frame proves that hostapd is connected: on_client_status(true) is queued before
     * the frame when the client was not known to be connected.
     *
     * @param[in] tcp_type DPP-over-TCP frame type.
     * @param[in] frame_hex Frame body as a hex string. Dropped if not valid even-length hex.
     */
    void on_relay_frame(uint8_t tcp_type, const std::string &frame_hex);

    /**
     * @brief Handle DPPRelay.ClientConnected changing to false.
     *
     * Queues on_client_status(false) if the client was known to be connected. The refresh() poll
     * and a failed send_frame() report the same change, so it is reported only once.
     */
    void on_client_disconnected();

    /**
     * @brief Parse an AccessPoint wpa_ctrl event and queue on_chirp or on_presence_rx.
     *
     * @param[in] event_str Raw wpa_ctrl event string.
     * @param[in] ifname Interface name of the AccessPoint.
     */
    void on_ap_wpa_ctrl(const std::string &event_str, const std::string &ifname);

    /**
     * @brief Handle a parsed DPP-CHIRP-RX event: validate src and hash and queue on_chirp.
     *
     * @param[in] parsed Parsed event line.
     * @param[in] event_str Raw event string, for the logs.
     */
    void on_chirp_rx(const bwl::parsed_line_t &parsed, const std::string &event_str);

    /**
     * @brief Handle a parsed DPP-RX event: queue on_presence_rx for a Presence Announcement.
     *
     * @param[in] parsed Parsed event line.
     * @param[in] ifname Interface name of the AccessPoint.
     */
    void on_presence_rx(const bwl::parsed_line_t &parsed, const std::string &ifname);

    std::unique_ptr<DppRelayBus> m_bus; /**< Bus to the pWHM DPPRelay object. */
    Callbacks m_cb;                     /**< Callbacks given to the constructor. */
    /** Parser for wpa_ctrl event strings. Bus handlers are serialized (see DppRelayBus). */
    DppEventParser m_parser;
    std::vector<int> m_fds; /**< Bus fds and wake fd, set by start(), cleared by stop(). */
    int m_wake_fd = -1;     /**< eventfd that wakes the owner thread, owned by the client. */
    std::thread::id m_owner_thread; /**< Thread that called start(). */
    bool m_started       = false;   /**< start() subscribed to the bus. */
    bool m_path_resolved = false;   /**< DPPRelay path resolved, relay may be enabled. */
    bool m_dispatching   = false;   /**< dispatch_pending() is running. */

    /** Guards m_pending and m_client_connected, written by the bus handlers on any thread. */
    mutable std::mutex m_mutex;
    /** Callbacks queued by the bus handlers, run by dispatch_pending(). */
    std::deque<std::function<void()>> m_pending;
    bool m_client_connected = false; /**< Last known ClientConnected value. */
};

} // namespace beerocks

#endif // _DPP_RELAY_CLIENT_H_
