/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

// Runs the real agent_sensing and AmbiorixClient against a fake Ambiorix bus. This executable
// defines the AmbiorixConnection methods used by the client and
// AmbiorixConnectionManager::get_connection(), so they take precedence over the shared wbapi
// library.

#include "../sensing/agent_sensing.h"
#include "agent_db.h"

#include <ambiorix_connection.h>
#include <ambiorix_connection_manager.h>
#include <bcl/beerocks_event_loop_mock.h>
#include <tlvf/tlvftypes.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace beerocks {
namespace wbapi {
namespace {

constexpr char SENSING[]      = "Device.WiFi.Sensing";
constexpr char SESSION_ROOT[] = "Device.WiFi.Sensing.Session.";
constexpr char SESSION_ANY[]  = "Device.WiFi.Sensing.Session.*";
constexpr char SESSION[]      = "Device.WiFi.Sensing.Session.1.";
constexpr char EXCHANGE_Q[]   = "Device.WiFi.Sensing.Session.1.Exchange.[ExchangeID == 42].";
constexpr char EXCHANGES[]    = "Device.WiFi.Sensing.Session.1.Exchange.*";
constexpr char EXCHANGE[]     = "Device.WiFi.Sensing.Session.1.Exchange.3.";

constexpr int AMX_FD    = 100;
constexpr int SIGNAL_FD = 101;

amxc_var_t *new_var(uint32_t type)
{
    amxc_var_t *var = nullptr;
    amxc_var_new(&var);
    amxc_var_set_type(var, type);
    return var;
}

amxc_var_t *copy_of(const amxc_var_t *src)
{
    amxc_var_t *dst = nullptr;
    amxc_var_new(&dst);
    amxc_var_copy(dst, src);
    return dst;
}

struct Call {
    std::string path;
    std::string method;
    AmbiorixVariantSmartPtr args;
};

struct Reply {
    bool success       = true;
    amxc_var_t *result = nullptr;
};

struct Subscription {
    std::string path;
    std::string filter;
    std::shared_ptr<sAmbiorixEventHandler> handler;
};

struct FakeBus {
    // Absolute paths returned by resolve_path(), keyed by search path.
    std::map<std::string, std::vector<std::string>> resolved;
    // Replies of call(), keyed by object path + method. Unlisted calls succeed with no result.
    std::map<std::string, Reply> replies;
    std::vector<Call> calls;
    // Runs after a call is recorded, to model data model changes made by the method.
    std::function<void(const std::string &path, const std::string &method)> on_call;
    std::vector<Subscription> subscriptions;
    bool subscribe_success = true;

    static FakeBus &get()
    {
        static FakeBus bus;
        return bus;
    }

    void clear()
    {
        resolved.clear();
        for (auto &reply : replies) {
            amxc_var_delete(&reply.second.result);
        }
        replies.clear();
        calls.clear();
        on_call = nullptr;
        subscriptions.clear();
        subscribe_success = true;
    }

    void set_reply(const std::string &path, const std::string &method, bool success,
                   amxc_var_t *result = nullptr)
    {
        auto &reply = replies[path + method];
        amxc_var_delete(&reply.result);
        reply = {success, result};
    }

    const Call *find_call(const std::string &method) const
    {
        for (const auto &call : calls) {
            if (call.method == method) {
                return &call;
            }
        }
        return nullptr;
    }

    std::shared_ptr<sAmbiorixEventHandler> exchange_terminated_handler() const
    {
        for (const auto &s : subscriptions) {
            if (s.handler && s.handler->event_type == "ExchangeTerminated!") {
                return s.handler;
            }
        }
        return nullptr;
    }
};

} // namespace

AmbiorixConnectionSmartPtr AmbiorixConnectionManager::get_connection(const std::string &,
                                                                     const std::string &)
{
    static auto connection = std::make_shared<AmbiorixConnection>("fake", "usp:fake");
    return connection;
}

AmbiorixConnection::AmbiorixConnection(const std::string &backend, const std::string &uri)
    : m_amxb_backend(backend), m_bus_uri(uri)
{
}
AmbiorixConnection::~AmbiorixConnection() {}
const std::string &AmbiorixConnection::uri() const { return m_bus_uri; }
int AmbiorixConnection::get_fd() { return AMX_FD; }
int AmbiorixConnection::get_signal_fd() { return SIGNAL_FD; }

bool AmbiorixConnection::resolve_path(const std::string &search, std::vector<std::string> &out,
                                      int &status)
{
    const auto &resolved = FakeBus::get().resolved;
    status               = 0;
    auto it              = resolved.find(search);
    out                  = (it == resolved.end()) ? std::vector<std::string>{} : it->second;
    return !out.empty();
}

bool AmbiorixConnection::call(const std::string &path, const char *method, AmbiorixVariant &args,
                              AmbiorixVariant &result)
{
    auto &bus = FakeBus::get();
    bus.calls.push_back({path, method, AmbiorixVariant::bind(copy_of(get_amxc_var_ptr(args)))});
    if (bus.on_call) {
        bus.on_call(path, method);
    }
    auto it = bus.replies.find(path + method);
    if (it == bus.replies.end()) {
        return true;
    }
    if (it->second.result) {
        amxc_var_copy(get_amxc_var_ptr(result), it->second.result);
    }
    return it->second.success;
}

bool AmbiorixConnection::subscribe(const std::string &path, const std::string &filter,
                                   sAmbiorixSubscriptionInfo &info)
{
    auto &bus = FakeBus::get();
    if (!bus.subscribe_success) {
        return false;
    }
    bus.subscriptions.push_back({path, filter, info.handler});
    return true;
}

bool AmbiorixConnection::unsubscribe(sAmbiorixSubscriptionInfo &) { return true; }

namespace {

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

// setupLayer3Path retval, as returned by the ubus backend.
amxc_var_t *layer3_reply(const char *src_ip, uint16_t src_port)
{
    auto reply = new_var(AMXC_VAR_ID_HTABLE);
    amxc_var_add_key(cstring_t, reply, "srcIp", src_ip);
    amxc_var_add_key(uint16_t, reply, "srcPort", src_port);
    return reply;
}

// The USP backend wraps the retval htable as the first element of a list.
amxc_var_t *usp_wrapped(amxc_var_t *htable)
{
    auto list = new_var(AMXC_VAR_ID_LIST);
    amxc_var_set_index(list, -1, htable, AMXC_VAR_FLAG_DEFAULT);
    return list;
}

amxc_var_t *exchange_terminated_event(const char *exchange_id, const char *cause)
{
    auto event = new_var(AMXC_VAR_ID_HTABLE);
    amxc_var_add_key(cstring_t, event, "notification", "ExchangeTerminated!");
    amxc_var_add_key(cstring_t, event, "path", "Device.WiFi.Sensing.Session.1.Exchange.3.");
    if (exchange_id) {
        amxc_var_add_key(cstring_t, event, "ExchangeID", exchange_id);
    }
    if (cause) {
        amxc_var_add_key(cstring_t, event, "Cause", cause);
    }
    return event;
}

template <typename T> T read_arg(const Call &call, const char *name)
{
    T value{};
    EXPECT_TRUE(call.args->read_child(value, name)) << "missing argument " << name;
    return value;
}

class AgentSensingTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        FakeBus::get().clear();
        clear_db();
        m_sensing = std::make_unique<bwl::agent_sensing>();
        FakeBus::get().calls.clear();
    }

    void TearDown() override
    {
        m_sensing.reset();
        FakeBus::get().clear();
        clear_db();
    }

    static void clear_db()
    {
        auto db = AgentDB::get();
        db->layer3_path_entries.clear();
        db->sensing_exchange_entries.clear();
    }

    static void add_layer3_path(const std::string &dest_ip, uint16_t dest_port, uint8_t add_path)
    {
        AgentDB::sLayer3PathEntry entry;
        entry.dest_ip   = dest_ip;
        entry.dest_port = dest_port;
        entry.add_path  = add_path;
        AgentDB::get()->layer3_path_entries.push_back(entry);
    }

    static AgentDB::sSensingExchangeEntry exchange_entry(uint32_t exchange_id)
    {
        AgentDB::sSensingExchangeEntry entry;
        entry.exchange_id       = exchange_id;
        entry.exchange_type_str = "TB";
        entry.rate_tu10         = 10;
        entry.bandwidth_mhz     = 80;
        entry.ntx               = 2;
        entry.nrx               = 4;
        entry.data_type         = 0xAC9A9680;
        entry.tx_mac_valid      = 1;
        entry.rx_mac_valid      = 1;
        entry.tx_mac            = tlvf::mac_from_string("aa:bb:cc:dd:ee:11");
        entry.rx_mac            = tlvf::mac_from_string("aa:bb:cc:dd:ee:22");
        entry.error_code        = "pending";
        return entry;
    }

    static void add_exchange(const AgentDB::sSensingExchangeEntry &entry)
    {
        AgentDB::get()->sensing_exchange_entries.push_back(entry);
    }

    static std::string error_code_of(uint32_t exchange_id)
    {
        auto db = AgentDB::get();
        for (const auto &entry : db->sensing_exchange_entries) {
            if (entry.exchange_id == exchange_id) {
                return entry.error_code;
            }
        }
        ADD_FAILURE() << "no AgentDB entry for exchange_id " << exchange_id;
        return {};
    }

    // An existing session with exchange 42 at EXCHANGE.
    static void populate_exchange(bool other_exchanges_left)
    {
        auto &bus                  = FakeBus::get();
        bus.resolved[SESSION_ROOT] = {SESSION_ROOT, SESSION};
        bus.resolved[EXCHANGE_Q]   = {EXCHANGE};
        bus.resolved[EXCHANGES]    = {EXCHANGE};
        if (!other_exchanges_left) {
            bus.on_call = [](const std::string &, const std::string &method) {
                if (method == "RemoveExchange") {
                    FakeBus::get().resolved.erase(EXCHANGES);
                }
            };
        }
    }

    std::unique_ptr<bwl::agent_sensing> m_sensing;
};

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, constructor_subscribes_to_exchange_terminated)
{
    const auto &subscriptions = FakeBus::get().subscriptions;
    ASSERT_EQ(1u, subscriptions.size());
    EXPECT_EQ(SESSION_ROOT, subscriptions[0].path);
    EXPECT_EQ("(path matches 'Device.WiFi.Sensing.Session.[0-9]+.Exchange.[0-9]+.$')"
              " && (notification == 'ExchangeTerminated!')",
              subscriptions[0].filter);
    ASSERT_TRUE(subscriptions[0].handler);
    EXPECT_EQ("ExchangeTerminated!", subscriptions[0].handler->event_type);
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, subscribe_failure_is_reported)
{
    FakeBus::get().subscribe_success = false;
    EXPECT_FALSE(m_sensing->subscribe_to_exchange_terminated());
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, setup_layer3_path_without_db_entry_fails)
{
    EXPECT_FALSE(m_sensing->setup_layer3_path());
    EXPECT_TRUE(FakeBus::get().calls.empty());
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, setup_layer3_path_stores_source_of_last_entry)
{
    add_layer3_path("192.168.1.10", 4000, 0);
    add_layer3_path("fe80::1", 5000, 1);
    FakeBus::get().set_reply(SENSING, "setupLayer3Path", true,
                             layer3_reply("fe80::2%br-lan", 6000));

    ASSERT_TRUE(m_sensing->setup_layer3_path());

    const auto &calls = FakeBus::get().calls;
    ASSERT_EQ(1u, calls.size());
    EXPECT_EQ(SENSING, calls[0].path);
    EXPECT_EQ("setupLayer3Path", calls[0].method);
    EXPECT_EQ("fe80::1", read_arg<std::string>(calls[0], "DestIP"));
    EXPECT_EQ(5000, read_arg<uint16_t>(calls[0], "DestPort"));
    EXPECT_EQ(1, read_arg<uint8_t>(calls[0], "AddPath"));

    auto db = AgentDB::get();
    EXPECT_EQ("fe80::2", db->layer3_path_entries.back().source_addr);
    EXPECT_EQ(6000, db->layer3_path_entries.back().source_port);
    EXPECT_TRUE(db->layer3_path_entries.front().source_addr.empty());
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, setup_layer3_path_accepts_usp_wrapped_result)
{
    add_layer3_path("192.168.1.10", 4000, 1);
    FakeBus::get().set_reply(SENSING, "setupLayer3Path", true,
                             usp_wrapped(layer3_reply("192.168.1.1", 7000)));

    ASSERT_TRUE(m_sensing->setup_layer3_path());

    auto db = AgentDB::get();
    EXPECT_EQ("192.168.1.1", db->layer3_path_entries.back().source_addr);
    EXPECT_EQ(7000, db->layer3_path_entries.back().source_port);
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, setup_layer3_path_rejects_failed_or_incomplete_results)
{
    struct TestCase {
        const char *name;
        bool call_success;
        amxc_var_t *(*make_result)();
    };
    const TestCase cases[] = {
        {"call fails", false, [] { return layer3_reply("192.168.1.1", 7000); }},
        {"sensing error srcPort=0", true, [] { return layer3_reply("192.168.1.1", 0); }},
        {"missing srcPort", true,
         [] {
             auto reply = new_var(AMXC_VAR_ID_HTABLE);
             amxc_var_add_key(cstring_t, reply, "srcIp", "192.168.1.1");
             return reply;
         }},
        {"missing srcIp", true,
         [] {
             auto reply = new_var(AMXC_VAR_ID_HTABLE);
             amxc_var_add_key(uint16_t, reply, "srcPort", 7000);
             return reply;
         }},
    };
    for (const auto &test_case : cases) {
        SCOPED_TRACE(test_case.name);
        clear_db();
        add_layer3_path("192.168.1.10", 4000, 1);
        FakeBus::get().set_reply(SENSING, "setupLayer3Path", test_case.call_success,
                                 test_case.make_result());

        EXPECT_FALSE(m_sensing->setup_layer3_path());

        auto db = AgentDB::get();
        EXPECT_TRUE(db->layer3_path_entries.back().source_addr.empty());
        EXPECT_EQ(0, db->layer3_path_entries.back().source_port);
    }
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_layer3_path_without_db_entry_fails)
{
    EXPECT_FALSE(m_sensing->RemoveLayer3Path());
    EXPECT_TRUE(FakeBus::get().calls.empty());
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_layer3_path_sends_destination_of_last_entry)
{
    for (const bool call_success : {true, false}) {
        SCOPED_TRACE(call_success ? "call succeeds" : "call fails");
        clear_db();
        FakeBus::get().calls.clear();
        add_layer3_path("192.168.1.10", 4000, 0);
        FakeBus::get().set_reply(SENSING, "RemoveLayer3Path", call_success);

        EXPECT_EQ(call_success, m_sensing->RemoveLayer3Path());

        const auto &calls = FakeBus::get().calls;
        ASSERT_EQ(1u, calls.size());
        EXPECT_EQ(SENSING, calls[0].path);
        EXPECT_EQ("RemoveLayer3Path", calls[0].method);
        EXPECT_EQ("192.168.1.10", read_arg<std::string>(calls[0], "DestinationAddress"));
        EXPECT_EQ(4000, read_arg<uint16_t>(calls[0], "DestinationPort"));
    }
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_without_db_entry_fails)
{
    EXPECT_FALSE(m_sensing->SensingExchangeRequest());
    EXPECT_TRUE(FakeBus::get().calls.empty());
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_adds_exchange_to_existing_session)
{
    add_exchange(exchange_entry(42));
    auto &bus                  = FakeBus::get();
    bus.resolved[SESSION_ROOT] = {SESSION_ROOT, "Device.WiFi.Sensing.Session.1"};
    auto reply                 = new_var(AMXC_VAR_ID_HTABLE);
    amxc_var_add_key(uint32_t, reply, "SensingExchangeID", 42);
    amxc_var_add_key(cstring_t, reply, "ResultCode", "0");
    bus.set_reply(SESSION, "AddExchange", true, reply);

    ASSERT_TRUE(m_sensing->SensingExchangeRequest());

    ASSERT_EQ(1u, bus.calls.size());
    const auto &call = bus.calls[0];
    EXPECT_EQ(SESSION, call.path);
    EXPECT_EQ("AddExchange", call.method);
    EXPECT_EQ(10, read_arg<uint8_t>(call, "SensingPeriod"));
    EXPECT_EQ(80, read_arg<uint16_t>(call, "SensingBandwidth"));
    EXPECT_EQ(2, read_arg<uint16_t>(call, "SensingNTx"));
    EXPECT_EQ(4, read_arg<uint16_t>(call, "SensingNRx"));
    EXPECT_EQ("TB", read_arg<std::string>(call, "SensingExchangeType"));
    EXPECT_EQ("AC9A9680", read_arg<std::string>(call, "SensingDataType"));
    EXPECT_EQ("aa:bb:cc:dd:ee:11", read_arg<std::string>(call, "TransmitterMACAddress"));
    EXPECT_EQ("aa:bb:cc:dd:ee:22", read_arg<std::string>(call, "ReceiverMACAddress"));
    EXPECT_EQ(42u, read_arg<uint32_t>(call, "SensingExchangeID"));

    EXPECT_EQ("0", error_code_of(42));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_creates_session_when_none_exists)
{
    add_exchange(exchange_entry(42));
    auto &bus   = FakeBus::get();
    bus.on_call = [](const std::string &, const std::string &method) {
        if (method == "CreateSession") {
            FakeBus::get().resolved[SESSION_ANY] = {SESSION};
        }
    };

    ASSERT_TRUE(m_sensing->SensingExchangeRequest());

    ASSERT_EQ(2u, bus.calls.size());
    EXPECT_EQ(SENSING, bus.calls[0].path);
    EXPECT_EQ("CreateSession", bus.calls[0].method);
    EXPECT_EQ(SESSION, bus.calls[1].path);
    EXPECT_EQ("AddExchange", bus.calls[1].method);
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_fails_without_session)
{
    for (const bool create_success : {true, false}) {
        SCOPED_TRACE(create_success ? "no session after CreateSession" : "CreateSession fails");
        clear_db();
        add_exchange(exchange_entry(42));
        auto &bus = FakeBus::get();
        bus.calls.clear();
        bus.set_reply(SENSING, "CreateSession", create_success);

        EXPECT_FALSE(m_sensing->SensingExchangeRequest());
        EXPECT_EQ(nullptr, bus.find_call("AddExchange"));
        EXPECT_EQ("pending", error_code_of(42));
    }
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_omits_invalid_macs)
{
    auto entry         = exchange_entry(42);
    entry.tx_mac_valid = 0;
    entry.rx_mac_valid = 0;
    add_exchange(entry);
    auto &bus                  = FakeBus::get();
    bus.resolved[SESSION_ROOT] = {SESSION};

    ASSERT_TRUE(m_sensing->SensingExchangeRequest());

    auto call = bus.find_call("AddExchange");
    ASSERT_NE(nullptr, call);
    EXPECT_EQ("", read_arg<std::string>(*call, "TransmitterMACAddress"));
    EXPECT_FALSE(call->args->find_child("ReceiverMACAddress"));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_stores_result_by_returned_exchange_id)
{
    add_exchange(exchange_entry(7));
    add_exchange(exchange_entry(42));
    auto &bus                  = FakeBus::get();
    bus.resolved[SESSION_ROOT] = {SESSION};
    auto reply                 = new_var(AMXC_VAR_ID_HTABLE);
    amxc_var_add_key(uint32_t, reply, "ExchangeID", 7);
    amxc_var_add_key(cstring_t, reply, "ErrorCode", "3");
    bus.set_reply(SESSION, "AddExchange", true, usp_wrapped(reply));

    ASSERT_TRUE(m_sensing->SensingExchangeRequest());

    auto call = bus.find_call("AddExchange");
    ASSERT_NE(nullptr, call);
    EXPECT_EQ(42u, read_arg<uint32_t>(*call, "SensingExchangeID"));
    EXPECT_EQ("3", error_code_of(7));
    EXPECT_EQ("pending", error_code_of(42));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_request_failure_keeps_db_entry)
{
    add_exchange(exchange_entry(42));
    auto &bus                  = FakeBus::get();
    bus.resolved[SESSION_ROOT] = {SESSION};
    bus.set_reply(SESSION, "AddExchange", false);

    EXPECT_FALSE(m_sensing->SensingExchangeRequest());
    EXPECT_EQ("pending", error_code_of(42));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_exchange_rejects_missing_or_zero_exchange_id)
{
    EXPECT_FALSE(m_sensing->RemoveExchange());
    add_exchange(exchange_entry(0));
    EXPECT_FALSE(m_sensing->RemoveExchange());
    EXPECT_TRUE(FakeBus::get().calls.empty());
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_exchange_fails_when_session_or_exchange_is_missing)
{
    add_exchange(exchange_entry(42));
    EXPECT_FALSE(m_sensing->RemoveExchange());

    FakeBus::get().resolved[SESSION_ROOT] = {SESSION};
    EXPECT_FALSE(m_sensing->RemoveExchange());

    EXPECT_TRUE(FakeBus::get().calls.empty());
    EXPECT_EQ("pending", error_code_of(42));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_exchange_keeps_session_with_other_exchanges)
{
    add_exchange(exchange_entry(42));
    populate_exchange(true);

    ASSERT_TRUE(m_sensing->RemoveExchange());

    const auto &calls = FakeBus::get().calls;
    ASSERT_EQ(1u, calls.size());
    EXPECT_EQ(EXCHANGE, calls[0].path);
    EXPECT_EQ("RemoveExchange", calls[0].method);
    EXPECT_EQ("", error_code_of(42));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_last_exchange_deletes_session)
{
    for (const bool delete_success : {true, false}) {
        SCOPED_TRACE(delete_success ? "DeleteSession succeeds" : "DeleteSession fails");
        clear_db();
        add_exchange(exchange_entry(42));
        populate_exchange(false);
        auto &bus = FakeBus::get();
        bus.calls.clear();
        bus.set_reply(SESSION, "DeleteSession", delete_success);

        EXPECT_EQ(delete_success, m_sensing->RemoveExchange());

        ASSERT_EQ(2u, bus.calls.size());
        EXPECT_EQ("RemoveExchange", bus.calls[0].method);
        EXPECT_EQ(SESSION, bus.calls[1].path);
        EXPECT_EQ("DeleteSession", bus.calls[1].method);
    }
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, remove_exchange_call_failure_keeps_db_entry)
{
    add_exchange(exchange_entry(42));
    populate_exchange(false);
    FakeBus::get().set_reply(EXCHANGE, "RemoveExchange", false);

    EXPECT_FALSE(m_sensing->RemoveExchange());
    EXPECT_EQ(nullptr, FakeBus::get().find_call("DeleteSession"));
    EXPECT_EQ("pending", error_code_of(42));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_terminated_event_is_forwarded)
{
    struct TestCase {
        const char *name;
        const char *exchange_id;
        const char *cause;
        bool forwarded;
        std::string expected_cause;
    };
    const TestCase cases[] = {
        {"valid event", "42", "Timeout", true, "Timeout"},
        {"missing Cause", "42", nullptr, true, ""},
        {"max ExchangeID", "4294967295", "Timeout", true, "Timeout"},
        {"missing ExchangeID", nullptr, "Timeout", false, ""},
        {"non-numeric ExchangeID", "42abc", "Timeout", false, ""},
        {"empty ExchangeID", "", "Timeout", false, ""},
        {"out of range ExchangeID", "4294967296", "Timeout", false, ""},
    };
    auto handler = FakeBus::get().exchange_terminated_handler();
    ASSERT_TRUE(handler);

    for (const auto &test_case : cases) {
        SCOPED_TRACE(test_case.name);
        int count                 = 0;
        uint32_t last_exchange_id = 0;
        std::string last_cause    = "unset";
        m_sensing->set_exchange_terminated_callback(
            [&](uint32_t exchange_id, const std::string &cause) {
                ++count;
                last_exchange_id = exchange_id;
                last_cause       = cause;
            });

        AmbiorixVariant event(exchange_terminated_event(test_case.exchange_id, test_case.cause),
                              true);
        handler->callback_fn(event);

        if (test_case.forwarded) {
            EXPECT_EQ(1, count);
            EXPECT_EQ(std::stoul(test_case.exchange_id), last_exchange_id);
            EXPECT_EQ(test_case.expected_cause, last_cause);
        } else {
            EXPECT_EQ(0, count);
        }
    }
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, exchange_terminated_event_without_callback_is_dropped)
{
    auto handler = FakeBus::get().exchange_terminated_handler();
    ASSERT_TRUE(handler);

    AmbiorixVariant event(exchange_terminated_event("42", "Timeout"), true);
    handler->callback_fn(event);
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, init_event_loop_rejects_null_loop)
{
    EXPECT_FALSE(m_sensing->init_ambiorix_event_loop(nullptr));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, init_event_loop_registers_amx_and_signal_fds)
{
    auto loop = std::make_shared<NiceMock<EventLoopMock>>();
    EXPECT_CALL(*loop, register_handlers(AMX_FD, _)).WillOnce(Return(true));
    EXPECT_CALL(*loop, register_handlers(SIGNAL_FD, _)).WillOnce(Return(true));

    EXPECT_TRUE(m_sensing->init_ambiorix_event_loop(loop));
}

// cppcheck-suppress syntaxError
TEST_F(AgentSensingTest, init_event_loop_stops_on_registration_failure)
{
    auto loop = std::make_shared<NiceMock<EventLoopMock>>();
    EXPECT_CALL(*loop, register_handlers(AMX_FD, _)).WillOnce(Return(false));
    EXPECT_CALL(*loop, register_handlers(SIGNAL_FD, _)).Times(0);
    EXPECT_FALSE(m_sensing->init_ambiorix_event_loop(loop));

    auto signal_failure = std::make_shared<NiceMock<EventLoopMock>>();
    EXPECT_CALL(*signal_failure, register_handlers(AMX_FD, _)).WillOnce(Return(true));
    EXPECT_CALL(*signal_failure, register_handlers(SIGNAL_FD, _)).WillOnce(Return(false));
    EXPECT_FALSE(m_sensing->init_ambiorix_event_loop(signal_failure));
}

} // namespace
} // namespace wbapi
} // namespace beerocks
