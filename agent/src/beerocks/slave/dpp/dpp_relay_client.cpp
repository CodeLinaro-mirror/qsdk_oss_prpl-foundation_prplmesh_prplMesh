/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_relay_client.h"

#include <bcl/beerocks_string_utils.h>
#include <bcl/network/network_utils.h>
#include <easylogging++.h>
#include <tlvf/tlvftypes.h>

#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <utility>

namespace beerocks {

namespace {

// Lookup keys for parse_event() results.
const std::string k_event_opcode_key(bwl::EVENT_KEYLESS_PARAM_OPCODE);
const std::string k_src_key("src");
const std::string k_hash_key("hash");
const std::string k_type_key("type");

constexpr size_t k_chirp_hash_len = 32;

/**
 * @brief Parse the src field of a DPP-CHIRP-RX or DPP-RX event.
 *
 * Only a unicast address is accepted: an Enrollee chirps and announces its presence from its
 * own MAC.
 *
 * @param[in] src src field of the event.
 * @param[out] mac Parsed address on success.
 * @return true if src is a unicast MAC in the xx:xx:xx:xx:xx:xx form, false otherwise.
 */
bool parse_unicast_mac(const std::string &src, sMacAddr &mac)
{
    if (!net::network_utils::is_valid_mac(src)) {
        return false;
    }
    mac = tlvf::mac_from_string(src);
    return mac != net::network_utils::ZERO_MAC && (mac.oct[0] & 0x01) == 0;
}

} // namespace

DppRelayClient::DppRelayClient(std::unique_ptr<DppRelayBus> bus, Callbacks callbacks)
    : m_bus(std::move(bus)), m_cb(std::move(callbacks))
{
}

DppRelayClient::~DppRelayClient() { stop(); }

bool DppRelayClient::start()
{
    if (!m_bus || !m_bus->connect()) {
        return false;
    }
    m_fds = m_bus->fds();
    if (m_fds.size() != 2 || m_fds[0] < 0 || m_fds[1] < 0) {
        m_fds.clear();
        return false;
    }
    if (!m_bus->resolve_relay_path()) {
        LOG(ERROR) << "DPP: failed to resolve WiFi.DPPRelay. object path";
        m_fds.clear();
        return false;
    }
    // Wakes this thread when a bus handler queued a callback on another thread.
    m_wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (m_wake_fd < 0) {
        LOG(ERROR) << "DPP: failed to create relay wake eventfd: " << strerror(errno);
        m_fds.clear();
        return false;
    }
    m_fds.push_back(m_wake_fd);
    m_owner_thread  = std::this_thread::get_id();
    m_path_resolved = true;
    m_started       = true;

    if (!m_bus->subscribe_relay([this](uint8_t tcp_type, const std::string &frame_hex) {
            on_relay_frame(tcp_type, frame_hex);
        })) {
        LOG(ERROR) << "DPP: failed to subscribe to DPPRelay DppFrameReceived";
        stop();
        return false;
    }
    // DPP-CHIRP-RX carries the 802.11 source. The TCP frame does not.
    if (!m_bus->subscribe_ap_wpa_ctrl([this](const std::string &event, const std::string &ifname) {
            on_ap_wpa_ctrl(event, ifname);
        })) {
        LOG(ERROR) << "DPP: failed to subscribe to AccessPoint wpaCtrlEvents";
        stop();
        return false;
    }
    // Only reports a disconnect earlier than the refresh() poll, so a failure is not fatal.
    if (!m_bus->subscribe_client_disconnected([this]() { on_client_disconnected(); })) {
        LOG(WARNING) << "DPP: failed to subscribe to DPPRelay ClientConnected, relying on polling";
    }
    if (!m_bus->set_relay_enable(true)) {
        LOG(ERROR) << "DPP: failed to enable relay listener";
        stop();
        return false;
    }
    // The caller reports the initial state with is_client_connected().
    if (!poll_state(false)) {
        stop();
        return false;
    }
    return true;
}

void DppRelayClient::stop()
{
    if (m_started && m_bus) {
        // Returns once no bus handler runs on any thread (see DppRelayBus).
        m_bus->unsubscribe_all();
    }
    m_started = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_client_connected = false;
        m_pending.clear();
    }
    if (m_wake_fd >= 0) {
        close(m_wake_fd);
        m_wake_fd = -1;
    }
    if (m_path_resolved && m_bus && !m_bus->set_relay_enable(false)) {
        LOG(WARNING) << "DPP: failed to disable relay listener";
    }
    m_path_resolved = false;
    m_fds.clear();
}

bool DppRelayClient::refresh()
{
    const bool ok = poll_state(true);
    dispatch_pending();
    return ok;
}

bool DppRelayClient::is_client_connected() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_client_connected;
}

bool DppRelayClient::poll_state(bool notify)
{
    if (!m_started) {
        return false;
    }
    bool enabled = false, connected = false;
    if (!m_bus->get_relay_state(enabled, connected) || !enabled) {
        return false;
    }
    // Owner thread: the queue is dispatched by the caller, no wake-up needed.
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_client_connected != connected) {
        m_client_connected = connected;
        if (notify && m_cb.on_client_status) {
            m_pending.emplace_back([this, connected]() { m_cb.on_client_status(connected); });
        }
    }
    return true;
}

void DppRelayClient::defer(std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending.push_back(std::move(fn));
    }
    wake_owner();
}

void DppRelayClient::wake_owner()
{
    if (std::this_thread::get_id() == m_owner_thread) {
        return;
    }
    signal_wake_fd();
}

void DppRelayClient::signal_wake_fd()
{
    if (m_wake_fd < 0) {
        return;
    }
    const uint64_t one = 1;
    if (write(m_wake_fd, &one, sizeof(one)) != static_cast<ssize_t>(sizeof(one)) &&
        errno != EAGAIN) {
        LOG(WARNING) << "DPP: failed to wake the Agent thread: " << strerror(errno);
    }
}

void DppRelayClient::dispatch_pending()
{
    if (m_dispatching) {
        return;
    }
    m_dispatching = true;
    // stop() clears the queue, so a callback that stops the client ends the loop. The lock is
    // released before each callback, which may call send_frame() or stop().
    while (m_started) {
        std::function<void()> fn;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_pending.empty()) {
                break;
            }
            fn = std::move(m_pending.front());
            m_pending.pop_front();
        }
        fn();
    }
    m_dispatching = false;
}

bool DppRelayClient::process_fd(int fd)
{
    if (!m_bus || std::find(m_fds.begin(), m_fds.end(), fd) == m_fds.end()) {
        return false;
    }
    bool ok = true;
    if (fd == m_wake_fd) {
        // Only resets the eventfd counter. The queued callbacks are dispatched below.
        uint64_t count = 0;
        if (read(m_wake_fd, &count, sizeof(count)) != static_cast<ssize_t>(sizeof(count)) &&
            errno != EAGAIN) {
            LOG(ERROR) << "DPP: relay wake eventfd read failed: " << strerror(errno);
            ok = false;
        }
    } else {
        ok = m_bus->read(fd) >= 0;
    }
    dispatch_pending();
    return ok;
}

bool DppRelayClient::send_frame(uint8_t tcp_type, const uint8_t *frame, size_t frame_len)
{
    if (!m_started || !is_client_connected()) {
        return false;
    }
    if (!m_bus->send_frame(tcp_type, string_utils::bytes_to_hex_string(frame, frame_len))) {
        // Queue the disconnect report: the caller must not be re-entered, and the next poll
        // sees no change.
        bool queued = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_client_connected = false;
            if (m_cb.on_client_status) {
                m_pending.emplace_back([this]() { m_cb.on_client_status(false); });
                queued = true;
            }
        }
        // No bus read follows to dispatch the queue, so wake the event loop.
        if (queued) {
            signal_wake_fd();
        }
        LOG(WARNING) << "DPP: SendDppFrame failed; awaiting relay/client recovery";
        return false;
    }
    return true;
}

void DppRelayClient::on_relay_frame(uint8_t tcp_type, const std::string &frame_hex)
{
    // Never relay a corrupt frame: hex_to_bytes() accepts odd-length and non-hex input.
    if (frame_hex.empty() || frame_hex.size() % 2 != 0 ||
        !string_utils::has_only_hex_digits(frame_hex)) {
        LOG(WARNING) << "DPP: dropping DppFrameReceived with bad frame hex (length "
                     << frame_hex.size() << ", tcpType=" << int(tcp_type) << ")";
        return;
    }
    // A received frame proves the relay client is connected. Report it before the frame, so
    // queued downlink frames are flushed at once.
    std::vector<uint8_t> frame;
    if (m_cb.on_frame) {
        frame = string_utils::hex_to_bytes<std::vector<uint8_t>>(frame_hex);
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_client_connected) {
            m_client_connected = true;
            if (m_cb.on_client_status) {
                m_pending.emplace_back([this]() { m_cb.on_client_status(true); });
            }
        }
        if (m_cb.on_frame) {
            m_pending.emplace_back([this, tcp_type, frame = std::move(frame)]() {
                m_cb.on_frame(tcp_type, frame.data(), frame.size());
            });
        }
    }
    wake_owner();
}

void DppRelayClient::on_client_disconnected()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_client_connected) {
            return;
        }
        m_client_connected = false;
        if (m_cb.on_client_status) {
            m_pending.emplace_back([this]() { m_cb.on_client_status(false); });
        }
    }
    wake_owner();
}

void DppRelayClient::on_ap_wpa_ctrl(const std::string &event_str, const std::string &ifname)
{
    if (event_str.empty()) {
        return;
    }
    bwl::parsed_line_t parsed;
    m_parser.parse_event(event_str, parsed);
    const auto opcode = parsed.find(k_event_opcode_key);
    if (opcode == parsed.end()) {
        return;
    }
    if (opcode->second == "DPP-RX") {
        on_presence_rx(parsed, ifname);
    } else if (opcode->second == "DPP-CHIRP-RX") {
        on_chirp_rx(parsed, event_str);
    }
}

void DppRelayClient::on_presence_rx(const bwl::parsed_line_t &parsed, const std::string &ifname)
{
    // pWHM forwards AccessPoint DPP-RX only for Presence Announcements (type=13).
    const auto src_it  = parsed.find(k_src_key);
    const auto type_it = parsed.find(k_type_key);
    if (src_it == parsed.end() || (type_it != parsed.end() && type_it->second != "13")) {
        return;
    }
    sMacAddr mac{};
    if (!parse_unicast_mac(src_it->second, mac)) {
        LOG(WARNING) << "DPP-RX has no usable src: " << src_it->second;
        return;
    }
    LOG(DEBUG) << "DPP-RX Presence Announcement src=" << tlvf::mac_to_string(mac)
               << " ifname=" << ifname;
    if (m_cb.on_presence_rx) {
        defer([this, mac, ifname]() { m_cb.on_presence_rx(mac, ifname); });
    }
}

void DppRelayClient::on_chirp_rx(const bwl::parsed_line_t &parsed, const std::string &event_str)
{
    const auto src_it  = parsed.find(k_src_key);
    const auto hash_it = parsed.find(k_hash_key);
    if (src_it == parsed.end() || hash_it == parsed.end()) {
        LOG(WARNING) << "DPP-CHIRP-RX missing src or hash: " << event_str;
        return;
    }
    sMacAddr mac{};
    if (!parse_unicast_mac(src_it->second, mac)) {
        LOG(WARNING) << "DPP-CHIRP-RX has no usable src: " << src_it->second;
        return;
    }
    // hex_to_bytes() accepts odd-length and non-hex input, so check the hex first.
    if (hash_it->second.size() != 2 * k_chirp_hash_len ||
        !string_utils::has_only_hex_digits(hash_it->second)) {
        LOG(WARNING) << "DPP-CHIRP-RX bad hash hex (length " << hash_it->second.size()
                     << "): " << hash_it->second;
        return;
    }
    const auto hash_bytes = string_utils::hex_to_bytes<std::vector<uint8_t>>(hash_it->second);
    if (hash_bytes.size() != k_chirp_hash_len) {
        LOG(ERROR) << "DPP-CHIRP-RX: bad hash length " << hash_bytes.size();
        return;
    }
    std::array<uint8_t, k_chirp_hash_len> hash{};
    std::memcpy(hash.data(), hash_bytes.data(), hash.size());

    LOG(DEBUG) << "DPP-CHIRP-RX src=" << tlvf::mac_to_string(mac) << " hash=" << hash_it->second;
    if (m_cb.on_chirp) {
        defer([this, mac, hash]() { m_cb.on_chirp(mac, hash.data()); });
    }
}

} // namespace beerocks
