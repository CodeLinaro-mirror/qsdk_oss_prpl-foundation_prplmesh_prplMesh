/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../dpp_relay_client.h"

#include <tlvf/tlvftypes.h>

#include <gtest/gtest.h>

#include <poll.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// cppcheck does not understand GoogleTest TEST() macros.
// cppcheck-suppress-file syntaxError

using namespace beerocks;

namespace {

const std::string k_mac  = "02:11:22:33:44:55";
const std::string k_hash = std::string(62, 'a') + "0F";

/** Scripted DppRelayBus; state is shared so the test can inspect it after the client owns the bus. */
class FakeDppBus : public DppRelayBus {
public:
    /** Bus results to return and calls recorded by the fake. */
    struct State {
        bool connect_ok       = true;
        std::vector<int> fds  = {10, 11};
        bool resolve_ok       = true;
        bool sub_relay_ok     = true;
        bool sub_wpa_ok       = true;
        bool sub_disc_ok      = true;
        bool enable_ok        = true;
        bool state_ok         = true;
        bool enabled          = true;
        bool connected        = false;
        bool send_ok          = true;
        int read_ret          = 0;
        int unsubscribe_calls = 0;
        bool in_read          = false; /**< true while read() runs; callbacks must not see it. */
        std::function<void()> during_read; /**< Bus events delivered from inside read(). */
        std::vector<bool> enable_calls;
        std::vector<std::pair<uint8_t, std::string>> sent;
        frame_cb_t frame_cb;
        wpa_ctrl_cb_t wpa_cb;
        client_disconnected_cb_t disconnect_cb;
    };

    explicit FakeDppBus(std::shared_ptr<State> state) : m_s(std::move(state)) {}

    bool connect() override { return m_s->connect_ok; }
    std::vector<int> fds() override { return m_s->fds; }
    int read(int) override
    {
        m_s->in_read = true;
        if (m_s->during_read) {
            m_s->during_read();
        }
        m_s->in_read = false;
        return m_s->read_ret;
    }
    bool resolve_relay_path() override { return m_s->resolve_ok; }
    bool set_relay_enable(bool enable) override
    {
        m_s->enable_calls.push_back(enable);
        return m_s->enable_ok;
    }
    bool get_relay_state(bool &enabled, bool &client_connected) override
    {
        enabled          = m_s->enabled;
        client_connected = m_s->connected;
        return m_s->state_ok;
    }
    bool send_frame(uint8_t tcp_type, const std::string &frame_hex) override
    {
        m_s->sent.emplace_back(tcp_type, frame_hex);
        return m_s->send_ok;
    }
    bool subscribe_relay(frame_cb_t cb) override
    {
        m_s->frame_cb = std::move(cb);
        return m_s->sub_relay_ok;
    }
    bool subscribe_ap_wpa_ctrl(wpa_ctrl_cb_t cb) override
    {
        m_s->wpa_cb = std::move(cb);
        return m_s->sub_wpa_ok;
    }
    bool subscribe_client_disconnected(client_disconnected_cb_t cb) override
    {
        m_s->disconnect_cb = std::move(cb);
        return m_s->sub_disc_ok;
    }
    void unsubscribe_all() override { m_s->unsubscribe_calls++; }

private:
    std::shared_ptr<State> m_s;
};

/** Fixture that owns a FakeDppBus state and records the client callbacks. */
class DppRelayClientTest : public ::testing::Test {
protected:
    std::unique_ptr<DppRelayClient> make_client()
    {
        DppRelayClient::Callbacks cb;
        cb.on_client_status = [this](bool connected) {
            statuses.push_back(connected);
            order.push_back(connected ? "connected" : "disconnected");
            seen_in_read.push_back(bus->in_read);
            note_thread();
            if (stop_on_status) {
                stop_on_status->stop();
            }
        };
        cb.on_frame = [this](uint8_t type, const uint8_t *frame, size_t len) {
            frames.emplace_back(type, std::vector<uint8_t>(frame, frame + len));
            order.push_back("frame");
            seen_in_read.push_back(bus->in_read);
            note_thread();
        };
        cb.on_chirp = [this](const sMacAddr &mac, const uint8_t hash[32]) {
            chirps.emplace_back(mac, std::vector<uint8_t>(hash, hash + 32));
            seen_in_read.push_back(bus->in_read);
            note_thread();
        };
        cb.on_presence_rx = [this](const sMacAddr &mac, const std::string &ifname) {
            presences.emplace_back(mac, ifname);
            seen_in_read.push_back(bus->in_read);
            note_thread();
        };
        return std::make_unique<DppRelayClient>(std::make_unique<FakeDppBus>(bus), std::move(cb));
    }
    /** Start a client with the relay client already connected; no callback is expected. */
    std::unique_ptr<DppRelayClient> start_connected()
    {
        bus->connected = true;
        auto client    = make_client();
        EXPECT_TRUE(client->start());
        EXPECT_TRUE(client->is_client_connected());
        return client;
    }

    /** Deliver a wpa_ctrl event the way pWHM does: from inside the bus read. */
    void deliver_wpa_event(DppRelayClient &client, const std::string &event,
                           const std::string &ifname = "wlan0")
    {
        bus->during_read = [this, event, ifname]() { bus->wpa_cb(event, ifname); };
        EXPECT_TRUE(client.process_fd(10));
        bus->during_read = nullptr;
    }

    /** Deliver a DppFrameReceived notification from inside the bus read. */
    void deliver_frame(DppRelayClient &client, uint8_t tcp_type, const std::string &frame_hex)
    {
        bus->during_read = [this, tcp_type, frame_hex]() { bus->frame_cb(tcp_type, frame_hex); };
        EXPECT_TRUE(client.process_fd(10));
        bus->during_read = nullptr;
    }

    /** Deliver a ClientConnected change to false from inside the bus read. */
    void deliver_disconnect(DppRelayClient &client)
    {
        bus->during_read = [this]() { bus->disconnect_cb(); };
        EXPECT_TRUE(client.process_fd(10));
        bus->during_read = nullptr;
    }

    /** Callbacks must run on the thread that called start(), the test thread. */
    void note_thread()
    {
        if (std::this_thread::get_id() != test_thread) {
            off_thread_callback = true;
        }
    }

    void TearDown() override { EXPECT_FALSE(off_thread_callback); }

    const std::thread::id test_thread = std::this_thread::get_id();
    std::atomic<bool> off_thread_callback{false};
    std::shared_ptr<FakeDppBus::State> bus = std::make_shared<FakeDppBus::State>();
    DppRelayClient *stop_on_status         = nullptr;
    std::vector<bool> statuses;
    std::vector<std::string> order;
    std::vector<bool> seen_in_read;
    std::vector<std::pair<uint8_t, std::vector<uint8_t>>> frames;
    std::vector<std::pair<sMacAddr, std::vector<uint8_t>>> chirps;
    std::vector<std::pair<sMacAddr, std::string>> presences;
};

// cppcheck-suppress syntaxError
TEST_F(DppRelayClientTest, start_success_sets_initial_state_without_callback)
{
    auto client = start_connected();
    ASSERT_EQ(client->fds().size(), 3u);
    EXPECT_EQ(client->fds()[0], 10);
    EXPECT_EQ(client->fds()[1], 11);
    EXPECT_GE(client->fds()[2], 0); // wake eventfd
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{true}));
    EXPECT_TRUE(statuses.empty());
}

TEST_F(DppRelayClientTest, start_fails_before_subscribe_without_cleanup)
{
    bus->connect_ok = false;
    EXPECT_FALSE(make_client()->start());
    bus->connect_ok = true;
    bus->fds        = {10, -1};
    EXPECT_FALSE(make_client()->start());
    bus->fds        = {10, 11};
    bus->resolve_ok = false;
    EXPECT_FALSE(make_client()->start());
    EXPECT_EQ(bus->unsubscribe_calls, 0);
    EXPECT_TRUE(bus->enable_calls.empty());
}

TEST_F(DppRelayClientTest, start_failure_after_resolve_unsubscribes_and_disables)
{
    bus->sub_wpa_ok = false;
    auto client     = make_client();
    EXPECT_FALSE(client->start());
    EXPECT_EQ(bus->unsubscribe_calls, 1);
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{false}));
    EXPECT_TRUE(client->fds().empty());

    bus->sub_wpa_ok = true;
    bus->enabled    = false; // relay reports itself disabled right after enable
    EXPECT_FALSE(make_client()->start());
    EXPECT_EQ(bus->unsubscribe_calls, 2);
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{false, true, false}));
}

TEST_F(DppRelayClientTest, stop_unsubscribes_disables_and_drops_pending)
{
    auto client = start_connected();
    // A frame queued but not yet dispatched is dropped by stop().
    bus->frame_cb(1, "0a0b");
    client->stop();
    EXPECT_EQ(bus->unsubscribe_calls, 1);
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{true, false}));
    EXPECT_TRUE(client->fds().empty());
    EXPECT_FALSE(client->is_client_connected());
    EXPECT_FALSE(client->refresh());
    EXPECT_FALSE(client->process_fd(10));
    EXPECT_TRUE(frames.empty());
    EXPECT_TRUE(statuses.empty());
    // Idempotent.
    client->stop();
    EXPECT_EQ(bus->unsubscribe_calls, 1);
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{true, false}));
}

TEST_F(DppRelayClientTest, refresh_notifies_only_on_change)
{
    auto client = make_client();
    ASSERT_TRUE(client->start());
    EXPECT_FALSE(client->is_client_connected());

    EXPECT_TRUE(client->refresh());
    EXPECT_TRUE(statuses.empty());

    bus->connected = true;
    EXPECT_TRUE(client->refresh());
    EXPECT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{true}));
    EXPECT_TRUE(client->is_client_connected());

    bus->connected = false;
    EXPECT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{true, false}));

    // Bus error or relay disabled: refresh() fails and does not touch the state.
    bus->connected = true;
    bus->state_ok  = false;
    EXPECT_FALSE(client->refresh());
    bus->state_ok = true;
    bus->enabled  = false;
    EXPECT_FALSE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{true, false}));
}

TEST_F(DppRelayClientTest, process_fd_rejects_unknown_fd_and_read_error)
{
    auto client = start_connected();
    EXPECT_FALSE(client->process_fd(-1));
    EXPECT_TRUE(client->process_fd(10));
    EXPECT_TRUE(client->process_fd(11));
    bus->read_ret = -1;
    EXPECT_FALSE(client->process_fd(10));
}

/** True if the wake eventfd of the client is readable. */
bool wake_pending(const DppRelayClient &client)
{
    struct pollfd pfd = {client.fds().back(), POLLIN, 0};
    return poll(&pfd, 1, 0) == 1 && (pfd.revents & POLLIN);
}
TEST_F(DppRelayClientTest, send_frame_needs_client_and_defers_bus_failure_report)
{
    const uint8_t frame[] = {0x0a, 0x0b};
    auto client           = make_client();
    ASSERT_TRUE(client->start());
    // Not connected: nothing goes to the bus.
    EXPECT_FALSE(client->send_frame(1, frame, sizeof(frame)));
    EXPECT_TRUE(bus->sent.empty());

    bus->connected = true;
    ASSERT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{true}));
    EXPECT_TRUE(client->send_frame(1, frame, sizeof(frame)));
    ASSERT_EQ(bus->sent.size(), 1u);
    EXPECT_EQ(bus->sent[0].first, 1);
    EXPECT_EQ(bus->sent[0].second, "0a0b");

    // Bus failure: the client is marked disconnected at once, but the Agent is told on the next
    // event loop pass, through the wake eventfd, never from inside send_frame().
    EXPECT_FALSE(wake_pending(*client));
    bus->send_ok = false;
    EXPECT_FALSE(client->send_frame(2, frame, sizeof(frame)));
    EXPECT_FALSE(client->is_client_connected());
    EXPECT_EQ(statuses, (std::vector<bool>{true}));
    EXPECT_TRUE(wake_pending(*client));
    EXPECT_FALSE(client->send_frame(2, frame, sizeof(frame))); // no second bus call
    EXPECT_EQ(bus->sent.size(), 2u);
    EXPECT_TRUE(client->process_fd(client->fds().back()));
    EXPECT_EQ(statuses, (std::vector<bool>{true, false}));
    EXPECT_FALSE(wake_pending(*client));

    // The bus still reports Connected: the next poll restores the state and reports it.
    EXPECT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{true, false, true}));
    EXPECT_TRUE(client->is_client_connected());
}

TEST_F(DppRelayClientTest, relay_frame_validates_hex_and_keeps_disconnected_on_drop)
{
    auto client = make_client();
    ASSERT_TRUE(client->start());
    deliver_frame(*client, 1, "0a0b0");    // odd length
    deliver_frame(*client, 1, "0a0b0z0d"); // non-hex digit
    deliver_frame(*client, 1, "");         // empty
    EXPECT_TRUE(frames.empty());
    EXPECT_TRUE(statuses.empty());
    EXPECT_FALSE(client->is_client_connected());

    deliver_frame(*client, 1, "0a0b0c0d");
    ASSERT_EQ(frames.size(), 1u);
    EXPECT_EQ(frames[0].first, 1);
    EXPECT_EQ(frames[0].second, (std::vector<uint8_t>{0x0a, 0x0b, 0x0c, 0x0d}));
}

TEST_F(DppRelayClientTest, relay_frame_reports_connected_before_frame)
{
    auto client = make_client();
    ASSERT_TRUE(client->start());
    ASSERT_FALSE(client->is_client_connected());

    deliver_frame(*client, 1, "0a0b0c0d");
    EXPECT_EQ(order, (std::vector<std::string>{"connected", "frame"}));
    EXPECT_TRUE(client->is_client_connected());

    // Already connected: only the frame is reported.
    deliver_frame(*client, 2, "0102");
    EXPECT_EQ(order, (std::vector<std::string>{"connected", "frame", "frame"}));
    EXPECT_EQ(statuses, (std::vector<bool>{true}));
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[1].first, 2);
}

TEST_F(DppRelayClientTest, client_disconnected_is_reported_once)
{
    const uint8_t frame[] = {0x0a, 0x0b};
    auto client           = start_connected();

    deliver_disconnect(*client);
    EXPECT_EQ(statuses, (std::vector<bool>{false}));
    EXPECT_EQ(seen_in_read, (std::vector<bool>{false}));
    EXPECT_FALSE(client->is_client_connected());
    EXPECT_FALSE(client->send_frame(1, frame, sizeof(frame)));
    EXPECT_TRUE(bus->sent.empty());

    // A repeated event and the next poll see no change.
    deliver_disconnect(*client);
    bus->connected = false;
    EXPECT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{false}));

    // The next session's first frame reports Connected again.
    deliver_frame(*client, 1, "0a0b");
    EXPECT_EQ(order, (std::vector<std::string>{"disconnected", "connected", "frame"}));

    // A failed send already reported the disconnect: the event adds nothing.
    bus->send_ok = false;
    EXPECT_FALSE(client->send_frame(1, frame, sizeof(frame)));
    deliver_disconnect(*client);
    EXPECT_EQ(statuses, (std::vector<bool>{false, true, false}));
}

TEST_F(DppRelayClientTest, client_disconnected_subscription_failure_is_not_fatal)
{
    bus->sub_disc_ok = false;
    bus->connected   = true;
    auto client      = make_client();
    EXPECT_TRUE(client->start());
    EXPECT_EQ(bus->unsubscribe_calls, 0);
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{true}));

    // Polling still reports the disconnect.
    bus->connected = false;
    EXPECT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{false}));
}

TEST_F(DppRelayClientTest, client_disconnected_from_another_thread_wakes_the_owner)
{
    auto client = start_connected();

    std::thread other([this]() { bus->disconnect_cb(); });
    other.join();
    EXPECT_TRUE(statuses.empty());
    EXPECT_FALSE(client->is_client_connected());
    ASSERT_TRUE(wake_pending(*client));

    EXPECT_TRUE(client->process_fd(client->fds().back()));
    EXPECT_EQ(statuses, (std::vector<bool>{false}));
    EXPECT_FALSE(wake_pending(*client));
}

TEST_F(DppRelayClientTest, callbacks_run_after_the_bus_call_returns)
{
    auto client = make_client();
    ASSERT_TRUE(client->start());

    // Everything pWHM delivers from inside read() is reported only once read() has returned.
    bus->during_read = [this]() {
        bus->frame_cb(1, "0a0b");
        bus->wpa_cb("<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + k_hash, "wlan0");
        bus->wpa_cb("<3>DPP-RX src=" + k_mac + " freq=2412 type=13", "wlan0");
        EXPECT_TRUE(statuses.empty());
        EXPECT_TRUE(frames.empty());
        EXPECT_TRUE(chirps.empty());
        EXPECT_TRUE(presences.empty());
    };
    EXPECT_TRUE(client->process_fd(10));
    bus->during_read = nullptr;
    EXPECT_EQ(order, (std::vector<std::string>{"connected", "frame"}));
    EXPECT_EQ(chirps.size(), 1u);
    EXPECT_EQ(presences.size(), 1u);
    EXPECT_EQ(seen_in_read, (std::vector<bool>{false, false, false, false}));

    // refresh() dispatches too, so a pending report never waits for the next fd event.
    bus->connected = false;
    EXPECT_TRUE(client->refresh());
    EXPECT_EQ(statuses, (std::vector<bool>{true, false}));
    EXPECT_EQ(seen_in_read.size(), 5u);
}

TEST_F(DppRelayClientTest, callback_may_stop_the_client)
{
    auto client    = make_client();
    stop_on_status = client.get();
    ASSERT_TRUE(client->start());

    // Connected is reported first; stop() from that callback drops the queued frame.
    deliver_frame(*client, 1, "0a0b0c0d");
    EXPECT_EQ(order, (std::vector<std::string>{"connected"}));
    EXPECT_TRUE(frames.empty());
    EXPECT_EQ(bus->unsubscribe_calls, 1);
    EXPECT_EQ(bus->enable_calls, (std::vector<bool>{true, false}));
    EXPECT_FALSE(client->process_fd(10));
}

TEST_F(DppRelayClientTest, chirp_requires_unicast_src_and_64_hex_hash)
{
    auto client = start_connected();

    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + k_hash);
    ASSERT_EQ(chirps.size(), 1u);
    EXPECT_EQ(chirps[0].first, tlvf::mac_from_string(k_mac));
    std::vector<uint8_t> expected(32, 0xaa);
    expected[31] = 0x0f;
    EXPECT_EQ(chirps[0].second, expected);

    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=02:00:00:00:00:0A hash=" + k_hash);
    ASSERT_EQ(chirps.size(), 2u);
    EXPECT_EQ(chirps[1].first, tlvf::mac_from_string("02:00:00:00:00:0a"));

    // Missing fields.
    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX hash=" + k_hash);
    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=" + k_mac);
    // Bad hash: wrong length, odd length, non-hex digit at a 64-char length.
    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + std::string(62, 'a'));
    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + std::string(63, 'a'));
    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + std::string(66, 'a'));
    std::string bad_hash = std::string(64, 'a');
    bad_hash[10]         = 'z';
    deliver_wpa_event(*client, "<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + bad_hash);
    // Bad src: zero, broadcast, multicast, malformed, bare hex, non-hex digit.
    for (const auto &src :
         {"00:00:00:00:00:00", "ff:ff:ff:ff:ff:ff", "01:00:5e:00:00:01", "-0:00:00:00:00:01",
          "020:000:00:00:00:02", "020000000002", "02:00:00:00:00:0g"}) {
        deliver_wpa_event(*client, std::string("<3>DPP-CHIRP-RX src=") + src + " hash=" + k_hash);
    }
    EXPECT_EQ(chirps.size(), 2u);
    // Other events are ignored.
    deliver_wpa_event(*client, "<3>AP-STA-CONNECTED " + k_mac);
    deliver_wpa_event(*client, "");
    EXPECT_EQ(chirps.size(), 2u);
    EXPECT_TRUE(presences.empty());
}

TEST_F(DppRelayClientTest, dpp_rx_only_presence_announcements)
{
    auto client = start_connected();

    deliver_wpa_event(*client, "<3>DPP-RX src=" + k_mac + " freq=2412 type=13", "wlan0");
    ASSERT_EQ(presences.size(), 1u);
    EXPECT_EQ(presences[0].first, tlvf::mac_from_string(k_mac));
    EXPECT_EQ(presences[0].second, "wlan0");

    // No type: pWHM only forwards Presence Announcements, accept it.
    deliver_wpa_event(*client, "<3>DPP-RX src=" + k_mac, "wlan1");
    ASSERT_EQ(presences.size(), 2u);
    EXPECT_EQ(presences[1].second, "wlan1");

    // Other DPP frame types, missing or unusable src are ignored.
    deliver_wpa_event(*client, "<3>DPP-RX src=" + k_mac + " freq=2412 type=0");
    deliver_wpa_event(*client, "<3>DPP-RX freq=2412 type=13");
    deliver_wpa_event(*client, "<3>DPP-RX src=00:00:00:00:00:00 type=13");
    // Same src rules as DPP-CHIRP-RX: unicast, xx:xx:xx:xx:xx:xx form only.
    deliver_wpa_event(*client, "<3>DPP-RX src=ff:ff:ff:ff:ff:ff type=13");
    deliver_wpa_event(*client, "<3>DPP-RX src=020000000002 type=13");
    EXPECT_EQ(presences.size(), 2u);
    EXPECT_TRUE(chirps.empty());
    EXPECT_TRUE(frames.empty());
}

TEST_F(DppRelayClientTest, events_from_another_thread_wake_the_owner)
{
    auto client = make_client();
    ASSERT_TRUE(client->start());
    const int wake_fd = client->fds().back();

    // Owner thread: dispatched when process_fd() returns, no wake-up.
    deliver_frame(*client, 1, "0a0b");
    EXPECT_FALSE(wake_pending(*client));

    // Another thread drains the process-wide signal fd: nothing runs there, the owner is woken.
    std::thread other([this]() {
        bus->frame_cb(2, "0c0d");
        bus->wpa_cb("<3>DPP-CHIRP-RX src=" + k_mac + " hash=" + k_hash, "wlan0");
    });
    other.join();
    EXPECT_EQ(frames.size(), 1u);
    EXPECT_TRUE(chirps.empty());
    ASSERT_TRUE(wake_pending(*client));

    EXPECT_TRUE(client->process_fd(wake_fd));
    EXPECT_FALSE(wake_pending(*client));
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[1].first, 2);
    EXPECT_EQ(chirps.size(), 1u);
    EXPECT_EQ(order, (std::vector<std::string>{"connected", "frame", "frame"}));
}

TEST_F(DppRelayClientTest, concurrent_events_are_all_delivered_in_order)
{
    auto client        = start_connected();
    const int wake_fd  = client->fds().back();
    const size_t count = 200;

    std::thread other([this, count]() {
        for (size_t i = 0; i < count; ++i) {
            bus->frame_cb(static_cast<uint8_t>(i), "0a0b");
        }
    });
    // The owner keeps polling and sending while the other thread queues frames.
    const uint8_t frame[] = {0x01};
    const auto deadline   = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (frames.size() < count && std::chrono::steady_clock::now() < deadline) {
        struct pollfd pfd = {wake_fd, POLLIN, 0};
        if (poll(&pfd, 1, 10) == 1) {
            EXPECT_TRUE(client->process_fd(wake_fd));
        }
        EXPECT_TRUE(client->refresh());
        EXPECT_TRUE(client->send_frame(0, frame, sizeof(frame)));
    }
    other.join();
    EXPECT_TRUE(client->process_fd(wake_fd));

    ASSERT_EQ(frames.size(), count);
    for (size_t i = 0; i < count; ++i) {
        EXPECT_EQ(frames[i].first, static_cast<uint8_t>(i));
    }
    EXPECT_TRUE(statuses.empty());
}

} // namespace
