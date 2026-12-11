/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

// Runs the real WHM AP, STA and slave HALs against a fake Ambiorix bus. This executable defines the
// AmbiorixConnection methods used by the HAL and AmbiorixConnectionManager::get_connection(),
// so they take precedence over the shared wbapi library.

#include "../whm/ap_wlan_hal_whm.h"
#include "../whm/sta_wlan_hal_whm.h"
#include "../whm/slave_wlan_hal_whm.h"

#include <ambiorix_connection.h>
#include <ambiorix_connection_manager.h>
#include <tlvf/tlvftypes.h>

#include <gtest/gtest.h>

#include <list>
#include <map>
#include <memory>
#include <string>
#include <vector>

// The test target is built with AddressSanitizer to catch use-after-free; leaks are not checked.
extern "C" const char *__asan_default_options() { return "detect_leaks=0"; }

namespace beerocks {
namespace wbapi {
namespace {

constexpr char RADIO[]   = "Device.WiFi.Radio.1.";
constexpr char AP[]      = "Device.WiFi.AccessPoint.1.";
constexpr char SSID[]    = "Device.WiFi.SSID.1.";
constexpr char RADIO_Q[] = "Device.WiFi.Radio.[Name == 'wlan0'].";
constexpr char AP_Q[]    = "Device.WiFi.AccessPoint.[Alias == 'wlan0.1'].";
constexpr char AP_ALL[]  = "Device.WiFi.AccessPoint.*.";

constexpr char ENDPOINT[]   = "Device.WiFi.EndPoint.1.";
constexpr char ENDPOINT_Q[] = "Device.WiFi.EndPoint.[IntfName == 'wlan0'].";
constexpr char PROFILES_Q[] = "Device.WiFi.EndPoint.1.Profile.*";
constexpr char PROFILE[]    = "Device.WiFi.EndPoint.1.Profile.2.";

amxc_var_t *new_table()
{
    amxc_var_t *var = nullptr;
    amxc_var_new(&var);
    amxc_var_set_type(var, AMXC_VAR_ID_HTABLE);
    return var;
}

amxc_var_t *copy_of(const amxc_var_t *src)
{
    amxc_var_t *dst = nullptr;
    amxc_var_new(&dst);
    amxc_var_copy(dst, src);
    return dst;
}

struct Subscription {
    std::string path;
    std::string filter;
    std::shared_ptr<sAmbiorixEventHandler> handler;
};

struct FakeBus {
    std::map<std::string, amxc_var_t *> objects;
    // Parameters served by get_param(), keyed by object path + parameter name.
    std::map<std::string, amxc_var_t *> params;
    std::vector<Subscription> subscriptions;
    amxc_var_t *last_update = nullptr;
    std::string update_path;
    bool update_success = true;
    std::vector<std::string> removed_instances;
    bool remove_success = true;

    static FakeBus &get()
    {
        static FakeBus bus;
        return bus;
    }

    void clear()
    {
        for (auto &object : objects) {
            amxc_var_delete(&object.second);
        }
        objects.clear();
        for (auto &param : params) {
            amxc_var_delete(&param.second);
        }
        params.clear();
        subscriptions.clear();
        amxc_var_delete(&last_update);
        update_path.clear();
        update_success = true;
        removed_instances.clear();
        remove_success = true;
    }

    void set_object(const std::string &path, amxc_var_t *object)
    {
        auto &slot = objects[path];
        amxc_var_delete(&slot);
        slot = object;
    }

    void remove_object(const std::string &path)
    {
        auto it = objects.find(path);
        if (it != objects.end()) {
            amxc_var_delete(&it->second);
            objects.erase(it);
        }
    }

    void populate()
    {
        auto radio = new_table();
        amxc_var_add_key(cstring_t, radio, "Name", "wlan0");
        amxc_var_add_key(bool, radio, "Enable", true);
        amxc_var_add_key(cstring_t, radio, "OperatingFrequencyBand", "5GHz");
        set_object(RADIO, radio);

        auto ssid = new_table();
        amxc_var_add_key(cstring_t, ssid, "MACAddress", "02:00:00:00:00:01");
        amxc_var_add_key(cstring_t, ssid, "SSID", "test-ssid");
        amxc_var_add_key(int8_t, ssid, "MLDUnit", -1);
        set_object(SSID, ssid);

        set_ap(true);
    }

    // Without Enable, the AccessPoint is still listed but its refresh fails.
    void set_ap(bool with_enable)
    {
        auto ap = new_table();
        amxc_var_add_key(cstring_t, ap, "Alias", "wlan0.1");
        amxc_var_add_key(cstring_t, ap, "SSIDReference", "Device.WiFi.SSID.1");
        amxc_var_add_key(cstring_t, ap, "RadioReference", "Device.WiFi.Radio.1");
        if (with_enable) {
            amxc_var_add_key(bool, ap, "Enable", true);
        }
        amxc_var_add_key(cstring_t, ap, "MultiAPType", "FronthaulBSS");
        amxc_var_add_key(cstring_t, ap, "CustomAlias", "");
        amxc_var_add_key(cstring_t, ap, "Status", "Enabled");
        set_object(AP, ap);
    }

    // A connected EndPoint on wlan0 whose selected profile is PROFILE.
    void populate_endpoint()
    {
        populate();
        auto endpoint = new_table();
        amxc_var_add_key(cstring_t, endpoint, "RadioReference", "Device.WiFi.Radio.1");
        amxc_var_add_key(cstring_t, endpoint, "SSIDReference", "Device.WiFi.SSID.1");
        amxc_var_add_key(cstring_t, endpoint, "ConnectionStatus", "Connected");
        amxc_var_add_key(cstring_t, endpoint, "ProfileReference",
                         "Device.WiFi.EndPoint.1.Profile.2");
        set_object(ENDPOINT, endpoint);
        set_object(PROFILE, new_table());

        amxc_var_t *channel = nullptr;
        amxc_var_new(&channel);
        amxc_var_set(uint32_t, channel, 36);
        params[std::string(RADIO) + "Channel"] = channel;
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
// The slave HAL connects lazily through AmbiorixClient::connect_private().
bool AmbiorixConnection::init() { return true; }
const std::string &AmbiorixConnection::uri() const { return m_bus_uri; }
int AmbiorixConnection::get_fd() { return 100; }
int AmbiorixConnection::get_signal_fd() { return 101; }

AmbiorixVariantSmartPtr AmbiorixConnection::get_object(const std::string &path, const int32_t, bool)
{
    auto &bus = FakeBus::get();
    if (path == AP_ALL) {
        auto all = new_table();
        auto ap  = bus.objects.find(AP);
        if (ap != bus.objects.end()) {
            amxc_var_set_key(all, AP, copy_of(ap->second), AMXC_VAR_FLAG_DEFAULT);
        }
        return AmbiorixVariant::bind(all);
    }
    auto it = bus.objects.find(path);
    if (it == bus.objects.end()) {
        return AmbiorixVariantSmartPtr{};
    }
    return AmbiorixVariant::bind(copy_of(it->second));
}

AmbiorixVariantSmartPtr AmbiorixConnection::get_param(const std::string &path,
                                                      const std::string &name)
{
    auto &params = FakeBus::get().params;
    auto it      = params.find(path + name);
    if (it == params.end()) {
        return AmbiorixVariantSmartPtr{};
    }
    return AmbiorixVariant::bind(copy_of(it->second));
}

bool AmbiorixConnection::update_object(const std::string &path, AmbiorixVariant &data)
{
    auto &bus = FakeBus::get();
    amxc_var_delete(&bus.last_update);
    bus.last_update = copy_of(get_amxc_var_ptr(data));
    bus.update_path = path;
    return bus.update_success;
}

bool AmbiorixConnection::remove_instances(const std::string &path)
{
    auto &bus = FakeBus::get();
    bus.removed_instances.push_back(path);
    return bus.remove_success;
}

bool AmbiorixConnection::resolve_path(const std::string &search, std::vector<std::string> &out,
                                      int &status)
{
    const auto &objects = FakeBus::get().objects;
    status              = 0;
    out.clear();
    if (search == RADIO_Q) {
        out = {RADIO};
    } else if (search == AP_Q) {
        out = {AP};
    } else if (search == ENDPOINT_Q && objects.count(ENDPOINT)) {
        out = {ENDPOINT};
    } else if (search == PROFILES_Q && objects.count(PROFILE)) {
        out = {PROFILE};
    } else if (objects.count(search)) {
        out = {search};
    }
    return !out.empty();
}

bool AmbiorixConnection::call(const std::string &, const char *, AmbiorixVariant &,
                              AmbiorixVariant &)
{
    return false;
}

bool AmbiorixConnection::subscribe(const std::string &path, const std::string &filter,
                                   sAmbiorixSubscriptionInfo &info)
{
    FakeBus::get().subscriptions.push_back({path, filter, info.handler});
    return true;
}

bool AmbiorixConnection::unsubscribe(sAmbiorixSubscriptionInfo &) { return true; }

namespace {

class TestApHal : public bwl::whm::ap_wlan_hal_whm {
public:
    TestApHal()
        : bwl::base_wlan_hal(bwl::HALType::AccessPoint, "wlan0", bwl::IfaceType::Intel, cb(), {}),
          bwl::whm::ap_wlan_hal_whm("wlan0", cb(), {})
    {
    }
    static bwl::base_wlan_hal::hal_event_cb_t cb()
    {
        return [](bwl::base_wlan_hal::hal_event_ptr_t) { return true; };
    }
    using bwl::whm::base_wlan_hal_whm::m_vapsExtInfo;
    bwl::RadioInfo &radio_info() { return m_radio_info; }
};

struct BusCleanup {
    ~BusCleanup() { FakeBus::get().clear(); }
};

// One object-changed event that carries Status=Disabled and WDSEnable=true for the AP.
amxc_var_t *status_and_wds_event()
{
    auto event = new_table();
    amxc_var_add_key(cstring_t, event, "path", AP);
    auto params = amxc_var_add_key(amxc_htable_t, event, "parameters", nullptr);
    auto status = amxc_var_add_key(amxc_htable_t, params, "Status", nullptr);
    amxc_var_add_key(cstring_t, status, "to", "Disabled");
    auto wds = amxc_var_add_key(amxc_htable_t, params, "WDSEnable", nullptr);
    amxc_var_add_key(bool, wds, "to", true);
    return event;
}

std::shared_ptr<sAmbiorixEventHandler> find_ap_status_handler()
{
    for (auto &s : FakeBus::get().subscriptions) {
        if (s.path == "Device.WiFi.AccessPoint." && s.handler &&
            s.handler->event_type == AMX_CL_OBJECT_CHANGED_EVT &&
            s.filter.find("parameters.Status") != std::string::npos) {
            return s.handler;
        }
    }
    return nullptr;
}

// cppcheck-suppress syntaxError
TEST(whm_vap_refresh, removed_access_point_frees_its_slot)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    ASSERT_EQ(1u, hal.radio_info().available_vaps.size());

    FakeBus::get().remove_object(AP);

    EXPECT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    EXPECT_TRUE(hal.radio_info().available_vaps.empty());
    EXPECT_TRUE(hal.m_vapsExtInfo.empty());
}

// The AP event handler processes all changed parameters of one event. A Status change refreshes
// the VAP, and a failed refresh restores m_vapsExtInfo; the later WDSEnable parameter must not
// use an iterator into the old map (AddressSanitizer reports a use-after-free otherwise).
// cppcheck-suppress syntaxError
TEST(whm_vap_refresh, failed_refresh_in_ap_event_keeps_vap_info)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    ASSERT_EQ(1u, hal.m_vapsExtInfo.size());
    auto handler = find_ap_status_handler();
    ASSERT_TRUE(handler);

    FakeBus::get().set_ap(false);

    AmbiorixVariant event(status_and_wds_event(), true);
    handler->callback_fn(event);

    ASSERT_EQ(1u, hal.m_vapsExtInfo.size());
    EXPECT_EQ(1u, hal.m_vapsExtInfo.count("wlan0.1"));
    ASSERT_EQ(1u, hal.radio_info().available_vaps.size());
    EXPECT_EQ("wlan0.1", hal.radio_info().available_vaps.begin()->second.bss);
}

// cppcheck-suppress syntaxError
TEST(whm_cac_cancellation, restores_original_bandwidth_along_with_primary_channel)
{
    BusCleanup cleanup;
    auto &bus = FakeBus::get();
    bus.populate();
    TestApHal hal;
    hal.radio_info().channel         = 64;
    hal.radio_info().bandwidth       = BANDWIDTH_40;
    hal.radio_info().vht_center_freq = 5310;

    ASSERT_TRUE(hal.cancel_cac(36, BANDWIDTH_80, 5210, 1));
    EXPECT_EQ(RADIO, bus.update_path);
    ASSERT_NE(nullptr, bus.last_update);
    AmbiorixVariant update(bus.last_update, false);
    uint32_t channel = 0;
    std::string bandwidth;
    ASSERT_TRUE(update.read_child(channel, "Channel"));
    ASSERT_TRUE(update.read_child(bandwidth, "OperatingChannelBandwidth"));
    EXPECT_EQ(36u, channel);
    EXPECT_EQ("80MHz", bandwidth);
}

// cppcheck-suppress syntaxError
TEST(whm_cac_cancellation, restores_ht40_extension_direction)
{
    BusCleanup cleanup;
    auto &bus = FakeBus::get();
    bus.populate();
    TestApHal hal;

    ASSERT_TRUE(hal.cancel_cac(64, BANDWIDTH_40, 5310, -1));
    AmbiorixVariant update(bus.last_update, false);
    std::string bandwidth, extension;
    ASSERT_TRUE(update.read_child(bandwidth, "OperatingChannelBandwidth"));
    ASSERT_TRUE(update.read_child(extension, "ExtensionChannel"));
    EXPECT_EQ("40MHz", bandwidth);
    EXPECT_EQ("BelowControlChannel", extension);
}

// cppcheck-suppress syntaxError
TEST(whm_cac_cancellation, propagates_restoration_update_failure)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    FakeBus::get().update_success = false;
    TestApHal hal;

    EXPECT_FALSE(hal.cancel_cac(36, BANDWIDTH_80, 5210, 1));
}

// cppcheck-suppress syntaxError
TEST(whm_profile_removal, persistent_profiles_are_deleted_by_instance_path)
{
    for (const bool remove_success : {true, false}) {
        SCOPED_TRACE(remove_success ? "remove succeeds" : "remove fails");
        BusCleanup cleanup;
        auto &bus = FakeBus::get();
        bus.populate_endpoint();
        bus.remove_success = remove_success;
        bwl::whm::sta_wlan_hal_whm hal("wlan0", TestApHal::cb(), {});

        EXPECT_EQ(remove_success, hal.clear_persistent_profiles());
        EXPECT_EQ(std::vector<std::string>{PROFILE}, bus.removed_instances);
    }
}

// cppcheck-suppress syntaxError
TEST(whm_profile_removal, disconnect_deletes_selected_profile_by_instance_path)
{
    for (const bool remove_success : {true, false}) {
        SCOPED_TRACE(remove_success ? "remove succeeds" : "remove fails");
        BusCleanup cleanup;
        auto &bus = FakeBus::get();
        bus.populate_endpoint();
        bus.remove_success = remove_success;
        bwl::whm::sta_wlan_hal_whm hal("wlan0", TestApHal::cb(), {});

        EXPECT_EQ(remove_success, hal.disconnect());
        EXPECT_EQ(std::vector<std::string>{PROFILE}, bus.removed_instances);
    }
}

// DPP CCE Indication on the AP HAL. pWHM has no CCE switch, so the indication gates
// AccessPoint.{i}.DPP.Enable together with EnableDPPOnboarding.
struct DppWrite {
    bool written    = false;
    bool enable     = false;
    bool role_relay = false;
};

DppWrite last_dpp_write()
{
    auto &bus = FakeBus::get();
    DppWrite w;
    if (bus.update_path != std::string(AP) + "DPP." || !bus.last_update) {
        return w;
    }
    AmbiorixVariant update(bus.last_update, false);
    std::string role;
    w.written    = update.read_child(w.enable, "Enable");
    w.role_relay = update.read_child(role, "Role") && role == "Relay";
    return w;
}

// cppcheck-suppress syntaxError
TEST(whm_dpp_cce, disable_survives_dpp_onboarding_update)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    ASSERT_TRUE(hal.set_dpp_onboarding(true));
    EXPECT_TRUE(last_dpp_write().enable);
    EXPECT_TRUE(last_dpp_write().role_relay);

    EXPECT_TRUE(hal.set_cce_indication(0));
    EXPECT_TRUE(last_dpp_write().written);
    EXPECT_FALSE(last_dpp_write().enable);
    EXPECT_FALSE(last_dpp_write().role_relay);

    // A later onboarding update must not re-arm the relay (and the CCE).
    EXPECT_TRUE(hal.set_dpp_onboarding(true));
    EXPECT_TRUE(last_dpp_write().written);
    EXPECT_FALSE(last_dpp_write().enable);

    EXPECT_TRUE(hal.set_cce_indication(1));
    EXPECT_TRUE(last_dpp_write().enable);
    EXPECT_TRUE(last_dpp_write().role_relay);
}

// hostapd advertises the CCE on every BSS while any relay controller exists, so a DISABLE
// also clears a VAP that is being torn down. An ENABLE does not arm it.
// cppcheck-suppress syntaxError
TEST(whm_dpp_cce, disable_clears_vap_being_torn_down)
{
    BusCleanup cleanup;
    auto &bus = FakeBus::get();
    bus.populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    ASSERT_TRUE(hal.set_dpp_onboarding(true));
    hal.m_vapsExtInfo.at("wlan0.1").teardown = true;
    bus.update_path.clear();

    EXPECT_TRUE(hal.set_cce_indication(1));
    EXPECT_TRUE(bus.update_path.empty());

    EXPECT_TRUE(hal.set_cce_indication(0));
    EXPECT_TRUE(last_dpp_write().written);
    EXPECT_FALSE(last_dpp_write().enable);
}

// cppcheck-suppress syntaxError
TEST(whm_dpp_cce, enable_without_dpp_onboarding_is_rejected)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));

    EXPECT_FALSE(hal.set_cce_indication(1));
    EXPECT_TRUE(last_dpp_write().written);
    EXPECT_FALSE(last_dpp_write().enable);
}

// cppcheck-suppress syntaxError
TEST(whm_dpp_cce, failed_disable_write_is_reported)
{
    BusCleanup cleanup;
    auto &bus = FakeBus::get();
    bus.populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    bus.update_success = false;

    EXPECT_FALSE(hal.set_cce_indication(0));
}

// A credentials update rewrites DPP.Enable on the fronthaul VAPs. It must follow the last CCE
// Indication as well as EnableDPPOnboarding, or a later update re-arms a disabled relay.
// cppcheck-suppress syntaxError
TEST(whm_dpp_cce, disable_survives_credentials_update)
{
    BusCleanup cleanup;
    auto &bus = FakeBus::get();
    bus.populate();
    TestApHal hal;
    ASSERT_TRUE(hal.refresh_vaps_info(beerocks::IFACE_RADIO_ID));
    ASSERT_TRUE(hal.set_dpp_onboarding(true));
    ASSERT_TRUE(hal.set_cce_indication(0));

    std::list<son::wireless_utils::sBssInfoConf> bss_list(1);
    auto &bss               = bss_list.front();
    bss.bssid               = tlvf::mac_from_string("02:00:00:00:00:01");
    bss.ssid                = "test-ssid";
    bss.fronthaul           = true;
    bss.authentication_type = WSC::eWscAuth::WSC_AUTH_WPA2PSK;
    bss.encryption_type     = WSC::eWscEncr::WSC_ENCR_AES;
    bss.network_key         = "test-passphrase";
    bus.update_path.clear();

    EXPECT_TRUE(hal.update_vap_credentials(bss_list, "", "", "br-lan"));
    EXPECT_TRUE(last_dpp_write().written);
    EXPECT_FALSE(last_dpp_write().enable);
    EXPECT_FALSE(last_dpp_write().role_relay);

    // After an ENABLE the same update arms the relay again.
    ASSERT_TRUE(hal.set_cce_indication(1));
    bus.update_path.clear();
    EXPECT_TRUE(hal.update_vap_credentials(bss_list, "", "", "br-lan"));
    EXPECT_TRUE(last_dpp_write().written);
    EXPECT_TRUE(last_dpp_write().enable);
    EXPECT_TRUE(last_dpp_write().role_relay);
}

// DPP-over-TCP relay on the slave HAL. DppFrameReceived events come from WiFi.DPPRelay.
constexpr char DPP_RELAY[] = "Device.WiFi.DPPRelay.";

class TestSlaveHal : public bwl::whm::slave_wlan_hal_whm {
public:
    explicit TestSlaveHal(std::vector<int> &events)
        : bwl::base_wlan_hal(bwl::HALType::Slave, "wlan0", bwl::IfaceType::Intel, cb(events), {}),
          bwl::whm::slave_wlan_hal_whm("wlan0", cb(events), {})
    {
    }
    static bwl::base_wlan_hal::hal_event_cb_t cb(std::vector<int> &events)
    {
        return [&events](bwl::base_wlan_hal::hal_event_ptr_t event) {
            events.push_back(event->first);
            return true;
        };
    }
};

void set_dpp_relay(bool client_connected)
{
    auto relay = new_table();
    amxc_var_add_key(bool, relay, "Enable", true);
    amxc_var_add_key(bool, relay, "ClientConnected", client_connected);
    FakeBus::get().set_object(DPP_RELAY, relay);
}

std::shared_ptr<sAmbiorixEventHandler> find_dpp_frame_handler()
{
    for (const auto &s : FakeBus::get().subscriptions) {
        if (s.handler && s.handler->event_type == "DppFrameReceived") {
            return s.handler;
        }
    }
    return {};
}

void send_dpp_frame(const char *frame_hex)
{
    auto handler = find_dpp_frame_handler();
    ASSERT_TRUE(handler);
    auto data = new_table();
    amxc_var_add_key(cstring_t, data, "frame", frame_hex);
    amxc_var_add_key(uint8_t, data, "tcpType", 1);
    AmbiorixVariant event(data, true);
    handler->callback_fn(event);
}

constexpr int CONNECTED = int(bwl::slave_wlan_hal::Event::Dpp_Client_Connected);
constexpr int FRAME     = int(bwl::slave_wlan_hal::Event::Dpp_Frame_Received);
// A relayed frame proves hostapd is connected. Connected must come before the frame, so that
// DppAgentTask flushes its queued downlink frames without waiting for the 2 s poll.
// cppcheck-suppress syntaxError
TEST(whm_dpp_relay, frame_while_disconnected_reports_connected_before_frame)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    set_dpp_relay(false);
    std::vector<int> events;
    TestSlaveHal hal(events);
    ASSERT_TRUE(hal.init_dpp_relay());
    ASSERT_FALSE(hal.is_dpp_client_connected());
    events.clear();

    send_dpp_frame("0a0b0c0d");
    ASSERT_TRUE(hal.process_int_events());

    EXPECT_TRUE(hal.is_dpp_client_connected());
    EXPECT_EQ((std::vector<int>{CONNECTED, FRAME}), events);
}

// cppcheck-suppress syntaxError
TEST(whm_dpp_relay, frame_while_connected_reports_only_frame)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    set_dpp_relay(true);
    std::vector<int> events;
    TestSlaveHal hal(events);
    ASSERT_TRUE(hal.init_dpp_relay());
    ASSERT_TRUE(hal.is_dpp_client_connected());
    ASSERT_TRUE(hal.process_int_events());
    events.clear();

    send_dpp_frame("0a0b0c0d");
    ASSERT_TRUE(hal.process_int_events());

    EXPECT_EQ((std::vector<int>{FRAME}), events);
}

// A frame that is dropped does not change the connection state.
// cppcheck-suppress syntaxError
TEST(whm_dpp_relay, dropped_frame_keeps_disconnected)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    set_dpp_relay(false);
    std::vector<int> events;
    TestSlaveHal hal(events);
    ASSERT_TRUE(hal.init_dpp_relay());
    events.clear();

    send_dpp_frame("0a0b0");
    ASSERT_TRUE(hal.process_int_events());

    EXPECT_FALSE(hal.is_dpp_client_connected());
    EXPECT_TRUE(events.empty());

    // Even length, but hex_to_bytes() would decode "0z" as 0x00 and relay a corrupt frame.
    send_dpp_frame("0a0b0z0d");
    ASSERT_TRUE(hal.process_int_events());

    EXPECT_FALSE(hal.is_dpp_client_connected());
    EXPECT_TRUE(events.empty());
}

// DPP-CHIRP-RX arrives as a wpaCtrlEvents notification on the AccessPoint.
std::shared_ptr<sAmbiorixEventHandler> find_wpa_ctrl_handler()
{
    for (const auto &s : FakeBus::get().subscriptions) {
        if (s.handler && s.handler->event_type == AMX_CL_WPA_CTRL_EVT) {
            return s.handler;
        }
    }
    return {};
}

void send_wpa_ctrl_event(const std::string &event_str)
{
    auto handler = find_wpa_ctrl_handler();
    ASSERT_TRUE(handler);
    auto data = new_table();
    amxc_var_add_key(cstring_t, data, "eventData", event_str.c_str());
    AmbiorixVariant event(data, true);
    handler->callback_fn(event);
}

constexpr int CHIRP = int(bwl::slave_wlan_hal::Event::Dpp_Chirp_Received);

// The hash length check alone lets a non-hex digit through, and hex_to_bytes() decodes it as 0.
// The chirp would then carry a wrong hash to the Controller.
// cppcheck-suppress syntaxError
TEST(whm_dpp_chirp, non_hex_hash_is_dropped)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    set_dpp_relay(true);
    std::vector<int> events;
    TestSlaveHal hal(events);
    ASSERT_TRUE(hal.init_dpp_relay());
    ASSERT_TRUE(hal.process_int_events());
    events.clear();

    std::string hash(64, 'a');
    send_wpa_ctrl_event("<3>DPP-CHIRP-RX src=02:00:00:00:00:02 hash=" + hash);
    ASSERT_TRUE(hal.process_int_events());
    EXPECT_EQ((std::vector<int>{CHIRP}), events);
    events.clear();

    hash[10] = 'z';
    send_wpa_ctrl_event("<3>DPP-CHIRP-RX src=02:00:00:00:00:02 hash=" + hash);
    ASSERT_TRUE(hal.process_int_events());
    EXPECT_TRUE(events.empty());
}

// The chirp src must be a unicast MAC in the xx:xx:xx:xx:xx:xx form.
// cppcheck-suppress syntaxError
TEST(whm_dpp_chirp, bad_src_is_dropped)
{
    BusCleanup cleanup;
    FakeBus::get().populate();
    set_dpp_relay(true);
    std::vector<int> events;
    TestSlaveHal hal(events);
    ASSERT_TRUE(hal.init_dpp_relay());
    ASSERT_TRUE(hal.process_int_events());
    events.clear();

    const std::string hash(64, 'a');
    send_wpa_ctrl_event("<3>DPP-CHIRP-RX src=02:00:00:00:00:0A hash=" + hash);
    ASSERT_TRUE(hal.process_int_events());
    EXPECT_EQ((std::vector<int>{CHIRP}), events);
    events.clear();

    for (const char *src :
         {"00:00:00:00:00:00", "ff:ff:ff:ff:ff:ff", "01:00:5e:00:00:01", "-0:00:00:00:00:01",
          "020:000:00:00:00:02", "020000000002", "02:00:00:00:00:0g"}) {
        send_wpa_ctrl_event(std::string("<3>DPP-CHIRP-RX src=") + src + " hash=" + hash);
        ASSERT_TRUE(hal.process_int_events());
        EXPECT_TRUE(events.empty()) << src;
        events.clear();
    }
}

} // namespace
} // namespace wbapi
} // namespace beerocks
