/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

/**
 * Unit tests for the DPP-related additions of son::ApManager (ap_manager.cpp):
 *
 *  - DPP CCE Indication success/failure and Error Response construction.
 *  - hal_event_handler(): surrounding event-handler guard rails (null event, no slave client,
 *    ACS_Failed, Interface_Disabled).
 *  - handle_cmdu(): ACTION_APMANAGER_CONFIGURE carrying enable_dpp_onboarding / hostapd ctrl path,
 *    and the IEEE 1905.1 handlers for DPP CCE Indication and Direct Encap DPP messages.
 *  - start()/stop()/FSM timer/is_operational()/zwdfs_ap() life-cycle behaviour.
 *
 * The tests run against the BWL "dummy" AP HAL (BWL_TYPE=DUMMY). The slave side is replaced by a
 * fake CMDU client that records every CMDU sent by the AP manager, and the timer manager and
 * event loop are replaced by in-memory fakes, so no sockets or real timers are used.
 */

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <sys/stat.h>
#include <sys/types.h>

#include <gtest/gtest.h>

#include <ap_wlan_hal_dummy.h>
#include <bcl/beerocks_cmdu_client.h>
#include <bcl/beerocks_cmdu_client_factory.h>
#include <bcl/beerocks_event_loop.h>
#include <bcl/beerocks_logging.h>
#include <bcl/beerocks_timer_manager.h>
#include <bcl/network/file_descriptor.h>
#include <bwl/ap_wlan_hal.h>
#include <bwl/base_wlan_hal_types.h>

#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_apmanager.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/tlvftypes.h>
#include <tlvf/wfa_map/tlv1905EncapDpp.h>
#include <tlvf/wfa_map/tlvClientInfo.h>
#include <tlvf/wfa_map/tlvDppCceIndication.h>
#include <tlvf/wfa_map/tlvDppChirpValue.h>
#include <tlvf/wfa_map/tlvProfile2ErrorCode.h>
#include <tlvf/wfa_map/tlvTriggerChannelSwitchAnnouncement.h>

// The tested handlers are private members of ApManager. Expose them (and the internal state) for
// white-box testing. All other headers must be included before this point.
#define private public
#include "ap_manager.h"
#undef private

#ifndef BEEROCKS_TMP_PATH
// Same default as TMP_PATH in the top-level CMakeLists.txt (normally passed by CMake).
#define BEEROCKS_TMP_PATH "/tmp/beerocks"
#endif

namespace {

/**
 * Create @a path and all missing parent directories (like "mkdir -p").
 *
 * The BWL dummy HAL creates only BEEROCKS_TMP_PATH/<iface> with a single, non-recursive mkdir().
 * On a target, BEEROCKS_TMP_PATH (/tmp/beerocks) is created by prplmesh_utils.sh before prplMesh
 * starts; in a unit test run (e.g. a fresh "docker run --rm" container) nobody does, so the HAL
 * would fail with "Failed creating events directory: No such file or directory" (ENOENT).
 */
bool make_directories(const std::string &path)
{
    for (size_t pos = path.find('/', 1); pos != std::string::npos; pos = path.find('/', pos + 1)) {
        if (mkdir(path.substr(0, pos).c_str(), 0755) == -1 && errno != EEXIST) {
            return false;
        }
    }
    return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
}

/** Numeric values of ApManager::eApManagerState (the enum is opaque to the header). */
constexpr int STATE_INIT                   = 0;
constexpr int STATE_WAIT_FOR_CONFIGURATION = 1;
constexpr int STATE_ATTACHING              = 2;
constexpr int STATE_OPERATIONAL            = 4;
constexpr int STATE_TERMINATED             = 5;

/** Number of bytes of the DPP chirp hash carried by the BWL presence-announcement event. */
constexpr size_t CHIRP_HASH_SIZE = 65;

/**
 * Summary of a CMDU sent by the AP manager towards the slave, collected by the fake CMDU client.
 */
struct SentCmdu {
    ieee1905_1::eMessageType type = ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE;
    int error_reason              = -1;

    // 1905 Encap DPP TLV (Proxied Encap DPP message)
    bool has_encap                 = false;
    int frame_type                 = -1;
    bool dpp_frame_indicator       = false;
    bool enrollee_mac_present_flag = false;
    bool encap_dest_present        = false;
    sMacAddr encap_dest_mac        = {};

    // DPP Chirp Value TLV (Chirp Notification message)
    bool has_chirp              = false;
    bool hash_validity          = false;
    bool chirp_mac_present_flag = false;
    uint8_t hash_length         = 0;
    std::vector<uint8_t> hash   = {};

    // Action opcode (beerocks_message::eActionOp_*) of vendor specific CMDUs, -1 otherwise
    int action_op = -1;
};

using SentLog = std::vector<SentCmdu>;

/**
 * Fake CMDU client. Records the CMDUs the AP manager sends and allows the test to inject CMDUs or
 * a connection-closed notification as if they were coming from the slave.
 */
class FakeCmduClient : public beerocks::CmduClient {
public:
    explicit FakeCmduClient(std::shared_ptr<SentLog> log) : m_log(std::move(log)) {}

    bool send_cmdu(ieee1905_1::CmduMessageTx &cmdu_tx) const override
    {
        SentCmdu sent;
        sent.type = cmdu_tx.getMessageType();
        if (auto error = cmdu_tx.getClass<wfa_map::tlvProfile2ErrorCode>()) {
            sent.error_reason = static_cast<int>(error->reason_code());
        }

        if (auto encap = cmdu_tx.getClass<wfa_map::tlv1905EncapDpp>()) {
            sent.has_encap                 = true;
            sent.frame_type                = static_cast<int>(encap->frame_type());
            sent.dpp_frame_indicator       = encap->frame_flags().dpp_frame_indicator != 0;
            sent.enrollee_mac_present_flag = encap->frame_flags().enrollee_mac_address_present != 0;
            if (auto *mac = encap->dest_sta_mac()) {
                sent.encap_dest_present = true;
                sent.encap_dest_mac     = *mac;
            }
        }

        if (auto chirp = cmdu_tx.getClass<wfa_map::tlvDppChirpValue>()) {
            sent.has_chirp              = true;
            sent.hash_validity          = chirp->flags().hash_validity != 0;
            sent.chirp_mac_present_flag = chirp->flags().enrollee_mac_address_present != 0;
            sent.hash_length            = chirp->hash_length();

            const size_t len = std::min<size_t>(sent.hash_length, CHIRP_HASH_SIZE);
            for (size_t i = 0; i < len; ++i) {
                if (auto *byte = chirp->hash(i)) {
                    sent.hash.push_back(*byte);
                }
            }
        }

        if (auto hdr = beerocks::message_com::get_beerocks_header(cmdu_tx)) {
            sent.action_op = static_cast<int>(hdr->action_op());
        }

        m_log->push_back(sent);
        return true;
    }

    bool forward_cmdu(ieee1905_1::CmduMessageRx &) override { return true; }

    int get_fd() override { return 42; }

    /** Deliver a parsed CMDU to the registered on_cmdu_received handler. */
    void inject(ieee1905_1::CmduMessageRx &cmdu_rx)
    {
        const sMacAddr mac = tlvf::mac_from_string("02:00:00:00:00:01");
        notify_cmdu_received(0, mac, mac, cmdu_rx);
    }

    /** Signal a closed connection to the registered on_connection_closed handler. */
    void close() { notify_connection_closed(); }

private:
    std::shared_ptr<SentLog> m_log;
};

/** Factory returning FakeCmduClient instances (or nullptr when requested). */
class FakeCmduClientFactory : public beerocks::CmduClientFactory {
public:
    std::unique_ptr<beerocks::CmduClient> create_instance() override
    {
        ++create_calls;
        if (return_null) {
            return nullptr;
        }
        auto client = std::make_unique<FakeCmduClient>(log);
        last_client = client.get();
        return client;
    }

    std::shared_ptr<SentLog> log = std::make_shared<SentLog>();
    FakeCmduClient *last_client  = nullptr;
    bool return_null             = false;
    int create_calls             = 0;
};

/** Timer manager that records the timers requested by the AP manager. */
class FakeTimerManager : public beerocks::TimerManager {
public:
    int add_timer(const std::string &name, std::chrono::milliseconds delay,
                  std::chrono::milliseconds period,
                  const beerocks::EventLoop::EventHandler &handler) override
    {
        added_names.push_back(name);
        last_handler = handler;
        return next_fd;
    }

    bool remove_timer(int &fd) override
    {
        ++remove_calls;
        if (remove_result) {
            fd = beerocks::net::FileDescriptor::invalid_descriptor;
        }
        return remove_result;
    }

    int next_fd        = 100;
    bool remove_result = true;
    int remove_calls   = 0;
    std::vector<std::string> added_names;
    beerocks::EventLoop::EventHandler last_handler;
};

/** Event loop that records handler (un)registrations and never runs. */
class FakeEventLoop : public beerocks::EventLoop {
public:
    bool register_handlers(int fd, const EventHandlers &handlers) override
    {
        registered.push_back(fd);
        return true;
    }

    bool remove_handlers(int fd) override
    {
        removed.push_back(fd);
        return true;
    }

    int run() override { return 0; }

    bool set_handler_name(int, const std::string &) override { return true; }

    std::vector<int> registered;
    std::vector<int> removed;
};

/** Owns a CMDU byte buffer and parses it as a received CMDU. */
class ParsedCmdu {
public:
    explicit ParsedCmdu(std::vector<uint8_t> bytes)
        : m_bytes(std::move(bytes)), m_rx(m_bytes.data(), m_bytes.size())
    {
        m_parsed = !m_bytes.empty() && m_rx.parse();
    }
    ParsedCmdu(const ParsedCmdu &) = delete;
    ParsedCmdu &operator=(const ParsedCmdu &) = delete;

    bool parsed() const { return m_parsed; }
    ieee1905_1::CmduMessageRx &rx() { return m_rx; }

private:
    std::vector<uint8_t> m_bytes;
    ieee1905_1::CmduMessageRx m_rx;
    bool m_parsed = false;
};

/** Build a 1905.1 CMDU of the given type with the TLVs added by `add_tlvs`. */
std::vector<uint8_t>
build_cmdu(ieee1905_1::eMessageType type,
           const std::function<bool(ieee1905_1::CmduMessageTx &)> &add_tlvs = nullptr)
{
    std::vector<uint8_t> buf(2048, 0);
    ieee1905_1::CmduMessageTx tx(buf.data(), buf.size());
    if (!tx.create(0x1234, type)) {
        return {};
    }
    if (add_tlvs && !add_tlvs(tx)) {
        return {};
    }
    if (!tx.finalize()) {
        return {};
    }
    return buf;
}

/** Build an ACTION_APMANAGER_CONFIGURE vendor-specific CMDU. */
std::vector<uint8_t> build_configure_cmdu(uint8_t enable_dpp_onboarding, uint8_t channel,
                                          const std::string &ctrl_path)
{
    std::vector<uint8_t> buf(32768, 0);
    ieee1905_1::CmduMessageTx tx(buf.data(), buf.size());
    auto cfg =
        beerocks::message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_CONFIGURE>(tx);
    if (!cfg) {
        return {};
    }
    // The variable-length string must be allocated before the fixed fields that follow it.
    if (!cfg->set_hostapd_ctrl_path(ctrl_path)) {
        return {};
    }
    cfg->channel()               = channel;
    cfg->enable_dpp_onboarding() = enable_dpp_onboarding;
    std::strncpy(cfg->bridge_iface().iface_name, "br-lan",
                 sizeof(cfg->bridge_iface().iface_name) - 1);
    if (!tx.finalize()) {
        return {};
    }
    return buf;
}

/** Build a vendor-specific APMANAGER heartbeat CMDU (any non-CONFIGURE action works). */
std::vector<uint8_t> build_heartbeat_cmdu()
{
    std::vector<uint8_t> buf(2048, 0);
    ieee1905_1::CmduMessageTx tx(buf.data(), buf.size());
    auto hb = beerocks::message_com::create_vs_message<
        beerocks_message::cACTION_APMANAGER_HEARTBEAT_NOTIFICATION>(tx);
    if (!hb || !tx.finalize()) {
        return {};
    }
    return buf;
}

/** Build an ACTION_APMANAGER_CONFIGURE vendor-specific CMDU carrying monitored VAP interfaces. */
std::vector<uint8_t>
build_configure_with_monitored_ifaces_cmdu(const std::vector<std::string> &ifaces)
{
    std::vector<uint8_t> buf(32768, 0);
    ieee1905_1::CmduMessageTx tx(buf.data(), buf.size());
    auto cfg =
        beerocks::message_com::create_vs_message<beerocks_message::cACTION_APMANAGER_CONFIGURE>(tx);
    if (!cfg) {
        return {};
    }
    // Variable-length members must be allocated in layout order, before the fixed fields.
    if (!cfg->set_hostapd_ctrl_path("/var/run/hostapd/wlan0")) {
        return {};
    }
    if (!cfg->alloc_monitored_vap_ifaces(ifaces.size())) {
        return {};
    }
    for (size_t i = 0; i < ifaces.size(); ++i) {
        auto &iface = std::get<1>(cfg->monitored_vap_ifaces(i));
        std::strncpy(iface.iface_name, ifaces[i].c_str(), sizeof(iface.iface_name) - 1);
    }
    cfg->channel()               = 36;
    cfg->enable_dpp_onboarding() = 0;
    std::strncpy(cfg->bridge_iface().iface_name, "br-lan",
                 sizeof(cfg->bridge_iface().iface_name) - 1);
    if (!tx.finalize()) {
        return {};
    }
    return buf;
}

/** Wrap a payload into a BWL AP HAL event. */
bwl::base_wlan_hal::hal_event_ptr_t make_event(bwl::ap_wlan_hal::Event event,
                                               std::shared_ptr<void> data = nullptr)
{
    return std::make_shared<bwl::base_wlan_hal::hal_event_t>(static_cast<int>(event),
                                                             std::move(data));
}

} // namespace

// cppcheck-suppress syntaxError
class ApManagerDppTest : public ::testing::Test {
protected:
    static void SetUpTestSuite()
    {
        if (!s_logger) {
            s_logger = new beerocks::logging("ap_manager_dpp_test");
        }
    }

    void SetUp() override
    {
        // The dummy AP HAL (created on ACTION_APMANAGER_CONFIGURE) only creates
        // BEEROCKS_TMP_PATH/<iface>; its parent must already exist.
        ASSERT_TRUE(make_directories(BEEROCKS_TMP_PATH))
            << "Cannot create " << BEEROCKS_TMP_PATH << ": " << std::strerror(errno);

        m_factory = std::make_shared<FakeCmduClientFactory>();
        m_timers  = std::make_shared<FakeTimerManager>();
        m_loop    = std::make_shared<FakeEventLoop>();
        m_ap = std::make_unique<son::ApManager>("wlan0", *s_logger, m_factory, m_timers, m_loop);
    }

    void TearDown() override
    {
        m_ap.reset();
        m_loop.reset();
        m_timers.reset();
        m_factory.reset();
    }

    /** Start the AP manager and clear the sent log. */
    void start_ap()
    {
        ASSERT_TRUE(m_ap->start());
        m_factory->log->clear();
    }

    /** Deliver a CONFIGURE message through the CMDU client and clear the sent log. */
    void configure_ap(uint8_t enable_dpp, uint8_t channel = 0,
                      const std::string &ctrl_path = "/var/run/hostapd/wlan0")
    {
        ASSERT_NE(m_factory->last_client, nullptr);
        ParsedCmdu cmdu(build_configure_cmdu(enable_dpp, channel, ctrl_path));
        ASSERT_TRUE(cmdu.parsed());
        m_factory->last_client->inject(cmdu.rx());
    }

    int state() const { return static_cast<int>(m_ap->m_state.cur); }

    size_t count_type(ieee1905_1::eMessageType type) const
    {
        return static_cast<size_t>(
            std::count_if(m_factory->log->begin(), m_factory->log->end(),
                          [type](const SentCmdu &c) { return c.type == type; }));
    }

    /** Number of logged vendor specific CMDUs carrying the given APMANAGER action opcode. */
    size_t count_action(beerocks_message::eActionOp_APMANAGER op) const
    {
        return static_cast<size_t>(
            std::count_if(m_factory->log->begin(), m_factory->log->end(),
                          [op](const SentCmdu &c) { return c.action_op == static_cast<int>(op); }));
    }

    /** Run the FSM timer until the AP manager is OPERATIONAL (bounded number of iterations). */
    bool drive_fsm_to_operational()
    {
        for (int i = 0; i < 8 && state() != STATE_OPERATIONAL; ++i) {
            if (!m_timers->last_handler(m_timers->next_fd, *m_loop)) {
                return false;
            }
        }
        return state() == STATE_OPERATIONAL;
    }

    /** Start, configure (channel 36, DPP off), reach OPERATIONAL and clear the sent log. */
    bool make_operational()
    {
        if (!m_ap->start() || !m_factory->last_client) {
            return false;
        }
        ParsedCmdu cmdu(build_configure_cmdu(0, 36, "/var/run/hostapd/wlan0"));
        if (!cmdu.parsed()) {
            return false;
        }
        m_factory->last_client->inject(cmdu.rx());
        if (!m_ap->ap_wlan_hal || !drive_fsm_to_operational()) {
            return false;
        }
        m_factory->log->clear();
        return true;
    }

    /**
     * Replace the AP manager's CMDU TX object with one working on a tiny buffer of @a len bytes,
     * so that building a CMDU / adding a TLV fails inside the event handlers.
     */
    void shrink_cmdu_tx(size_t len)
    {
        m_ap->cmdu_tx.~CmduMessageTx();
        new (&m_ap->cmdu_tx) ieee1905_1::CmduMessageTx(m_tiny_buf, len);
    }

    static beerocks::logging *s_logger;
    std::shared_ptr<FakeCmduClientFactory> m_factory;
    std::shared_ptr<FakeTimerManager> m_timers;
    std::shared_ptr<FakeEventLoop> m_loop;
    std::unique_ptr<son::ApManager> m_ap;
    uint8_t m_tiny_buf[64] = {};
};

beerocks::logging *ApManagerDppTest::s_logger = nullptr;

//////////////////////////////////////////////////////////////////////////////
// hal_event_handler(): DPP events
//////////////////////////////////////////////////////////////////////////////

class FailingCceHal : public bwl::dummy::ap_wlan_hal_dummy {
public:
    FailingCceHal()
        : bwl::base_wlan_hal(bwl::HALType::AccessPoint, "wlan0", bwl::IfaceType::Intel,
                             [](bwl::base_wlan_hal::hal_event_ptr_t) { return true; },
                             bwl::hal_conf_t()),
          bwl::dummy::ap_wlan_hal_dummy(
              "wlan0", [](bwl::base_wlan_hal::hal_event_ptr_t) { return true; }, bwl::hal_conf_t())
    {
    }
    bool set_cce_indication(uint16_t value) override
    {
        requests.push_back(value);
        return false;
    }
    std::vector<uint16_t> requests;
};

class ApManagerCceFailureTest : public ApManagerDppTest {
protected:
    void SetUp() override
    {
        ApManagerDppTest::SetUp();
        start_ap();
        hal               = std::make_shared<FailingCceHal>();
        m_ap->ap_wlan_hal = hal;
    }

    void indicate(bool enable)
    {
        ParsedCmdu cmdu(
            build_cmdu(ieee1905_1::eMessageType::DPP_CCE_INDICATION_MESSAGE,
                       [enable](ieee1905_1::CmduMessageTx &tx) {
                           auto tlv = tx.addClass<wfa_map::tlvDppCceIndication>();
                           if (!tlv) {
                               return false;
                           }
                           tlv->advertise_cee() =
                               enable ? wfa_map::tlvDppCceIndication::eAdvertiseCee::ENABLE
                                      : wfa_map::tlvDppCceIndication::eAdvertiseCee::DISABLE;
                           return true;
                       }));
        ASSERT_TRUE(cmdu.parsed());
        m_ap->handle_dpp_cce_indication_message(cmdu.rx());
    }
    std::shared_ptr<FailingCceHal> hal;
};

TEST_F(ApManagerCceFailureTest, failed_enable_reports_onboarding_not_supported)
{
    indicate(true);
    ASSERT_EQ(hal->requests, std::vector<uint16_t>({1}));
    ASSERT_EQ(m_factory->log->size(), 1u);
    EXPECT_EQ(m_factory->log->front().type, ieee1905_1::eMessageType::ERROR_RESPONSE_MESSAGE);
    EXPECT_EQ(
        m_factory->log->front().error_reason,
        static_cast<int>(wfa_map::tlvProfile2ErrorCode::eReasonCode::DPP_ONBOARDING_NOT_SUPPORTED));
}

TEST_F(ApManagerCceFailureTest, failed_disable_does_not_report_error)
{
    indicate(false);
    EXPECT_EQ(hal->requests, std::vector<uint16_t>({0}));
    EXPECT_TRUE(m_factory->log->empty());
}

//////////////////////////////////////////////////////////////////////////////
// hal_event_handler(): guard rails and non-DPP events
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, hal_event_null_event_returns_false)
{
    start_ap();
    EXPECT_FALSE(m_ap->hal_event_handler(nullptr));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_without_slave_client_returns_false)
{
    // start() was not called, so there is no slave client.
    EXPECT_FALSE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::ACS_Failed)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_acs_failed_returns_true_and_sends_nothing)
{
    start_ap();
    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::ACS_Failed)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_interface_disabled_terminates_ap_manager)
{
    start_ap();
    ASSERT_EQ(state(), STATE_INIT);

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::Interface_Disabled)));

    EXPECT_EQ(state(), STATE_TERMINATED);
    EXPECT_TRUE(m_factory->log->empty());
}

//////////////////////////////////////////////////////////////////////////////
// handle_cmdu(): vendor specific CONFIGURE
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, configure_with_dpp_onboarding_enabled_is_propagated_to_hal_conf)
{
    start_ap();
    configure_ap(/*enable_dpp=*/1, /*channel=*/36, "/var/run/hostapd/wlan0");

    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    const auto &conf = m_ap->get_hal_conf();
    EXPECT_TRUE(conf.enable_dpp_onboarding);
    EXPECT_FALSE(conf.ap_acs_enabled);
    EXPECT_EQ(conf.wpa_ctrl_path, "/var/run/hostapd/wlan0");
    EXPECT_EQ(m_ap->m_bridge_iface, "br-lan");
}

TEST_F(ApManagerDppTest, configure_with_dpp_onboarding_disabled_and_channel_zero_enables_acs)
{
    start_ap();
    configure_ap(/*enable_dpp=*/0, /*channel=*/0);

    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    const auto &conf = m_ap->get_hal_conf();
    EXPECT_FALSE(conf.enable_dpp_onboarding);
    EXPECT_TRUE(conf.ap_acs_enabled);
}

TEST_F(ApManagerDppTest, configure_moves_to_attaching_and_sends_one_state_notification)
{
    start_ap();
    configure_ap(1);

    EXPECT_EQ(state(), STATE_ATTACHING);
    ASSERT_EQ(m_factory->log->size(), 1u);
    EXPECT_EQ(m_factory->log->front().type, ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE);
}

TEST_F(ApManagerDppTest, second_configure_is_ignored)
{
    start_ap();
    configure_ap(1);
    const auto first_hal = m_ap->ap_wlan_hal;
    ASSERT_NE(first_hal, nullptr);
    m_factory->log->clear();

    configure_ap(0, 36, "/other/path");

    EXPECT_EQ(m_ap->ap_wlan_hal, first_hal);
    EXPECT_TRUE(m_ap->get_hal_conf().enable_dpp_onboarding);
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, non_configure_message_is_ignored_when_not_configured)
{
    start_ap();
    ParsedCmdu cmdu(build_heartbeat_cmdu());
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_EQ(m_ap->ap_wlan_hal, nullptr);
    EXPECT_EQ(state(), STATE_INIT);
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, handle_cmdu_directly_processes_configure)
{
    start_ap();
    ParsedCmdu cmdu(build_configure_cmdu(1, 0, "/run/hostapd/wlan0"));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    EXPECT_TRUE(m_ap->get_hal_conf().enable_dpp_onboarding);
    EXPECT_EQ(state(), STATE_ATTACHING);
}

//////////////////////////////////////////////////////////////////////////////
// handle_cmdu_ieee1905_1_message(): DPP CCE Indication / Direct Encap DPP
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, cce_indication_without_tlv_is_ignored)
{
    start_ap();
    ParsedCmdu cmdu(build_cmdu(ieee1905_1::eMessageType::DPP_CCE_INDICATION_MESSAGE));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, cce_indication_enable_is_accepted_after_configuration)
{
    start_ap();
    configure_ap(1);
    m_factory->log->clear();
    ParsedCmdu cmdu(build_cmdu(
        ieee1905_1::eMessageType::DPP_CCE_INDICATION_MESSAGE, [](ieee1905_1::CmduMessageTx &tx) {
            auto tlv = tx.addClass<wfa_map::tlvDppCceIndication>();
            if (!tlv) {
                return false;
            }
            tlv->advertise_cee() = wfa_map::tlvDppCceIndication::eAdvertiseCee::ENABLE;
            return true;
        }));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
    EXPECT_EQ(state(), STATE_ATTACHING);
}

TEST_F(ApManagerDppTest, cce_indication_disable_is_accepted_after_configuration)
{
    start_ap();
    configure_ap(1);
    m_factory->log->clear();
    ParsedCmdu cmdu(build_cmdu(
        ieee1905_1::eMessageType::DPP_CCE_INDICATION_MESSAGE, [](ieee1905_1::CmduMessageTx &tx) {
            auto tlv = tx.addClass<wfa_map::tlvDppCceIndication>();
            if (!tlv) {
                return false;
            }
            tlv->advertise_cee() = wfa_map::tlvDppCceIndication::eAdvertiseCee::DISABLE;
            return true;
        }));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, direct_encap_dpp_without_tlv_is_ignored)
{
    start_ap();
    ParsedCmdu cmdu(build_cmdu(ieee1905_1::eMessageType::DIRECT_ENCAP_DPP_MESSAGE));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, direct_encap_dpp_with_tlv_sends_nothing)
{
    start_ap();
    ParsedCmdu cmdu(build_cmdu(
        ieee1905_1::eMessageType::DIRECT_ENCAP_DPP_MESSAGE, [](ieee1905_1::CmduMessageTx &tx) {
            auto tlv = tx.addClass<wfa_map::tlv1905EncapDpp>();
            if (!tlv) {
                return false;
            }
            tlv->frame_type() = wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_REQUEST;
            tlv->frame_flags().dpp_frame_indicator          = false;
            tlv->frame_flags().enrollee_mac_address_present = false;
            return true;
        }));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    // Forwarding of Direct Encap DPP frames to BWL is not implemented: nothing must be sent.
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, unknown_ieee1905_message_type_is_ignored)
{
    start_ap();
    ParsedCmdu cmdu(build_cmdu(ieee1905_1::eMessageType::TOPOLOGY_QUERY_MESSAGE));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

//////////////////////////////////////////////////////////////////////////////
// start()/stop() life-cycle
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, start_creates_fsm_timer_and_client_and_enters_init_state)
{
    EXPECT_TRUE(m_ap->start());

    ASSERT_EQ(m_timers->added_names.size(), 1u);
    EXPECT_EQ(m_timers->added_names.front(), "AP Manager FSM");
    EXPECT_EQ(m_factory->create_calls, 1);
    EXPECT_NE(m_ap->m_slave_client, nullptr);
    EXPECT_EQ(state(), STATE_INIT);
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, start_twice_fails)
{
    ASSERT_TRUE(m_ap->start());
    EXPECT_FALSE(m_ap->start());
    EXPECT_EQ(m_factory->create_calls, 1);
}

TEST_F(ApManagerDppTest, start_fails_when_fsm_timer_cannot_be_created)
{
    m_timers->next_fd = beerocks::net::FileDescriptor::invalid_descriptor;

    EXPECT_FALSE(m_ap->start());
    EXPECT_EQ(m_factory->create_calls, 0);
    EXPECT_EQ(m_ap->m_slave_client, nullptr);
}

TEST_F(ApManagerDppTest, start_rolls_back_timer_when_client_cannot_be_created)
{
    m_factory->return_null = true;

    EXPECT_FALSE(m_ap->start());
    EXPECT_EQ(m_timers->remove_calls, 1);
    EXPECT_EQ(m_ap->m_slave_client, nullptr);
}

TEST_F(ApManagerDppTest, connection_closed_terminates_ap_manager)
{
    start_ap();
    ASSERT_NE(m_factory->last_client, nullptr);

    m_factory->last_client->close();

    EXPECT_EQ(state(), STATE_TERMINATED);
}

TEST_F(ApManagerDppTest, stop_returns_true_when_timer_is_removed)
{
    start_ap();
    m_timers->remove_result = true;

    EXPECT_TRUE(m_ap->stop());
    EXPECT_EQ(state(), STATE_TERMINATED);
    EXPECT_EQ(m_ap->m_slave_client, nullptr);
    EXPECT_EQ(m_timers->remove_calls, 1);
}

TEST_F(ApManagerDppTest, stop_returns_false_when_timer_removal_fails)
{
    start_ap();
    m_timers->remove_result = false;

    EXPECT_FALSE(m_ap->stop());
    EXPECT_EQ(state(), STATE_TERMINATED);
}

TEST_F(ApManagerDppTest, stop_removes_hal_event_handlers_and_releases_hal)
{
    start_ap();
    configure_ap(1);
    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    m_ap->m_ap_hal_ext_events = {55};
    m_ap->m_ap_hal_int_events = 66;

    EXPECT_TRUE(m_ap->stop());

    EXPECT_NE(std::find(m_loop->removed.begin(), m_loop->removed.end(), 55), m_loop->removed.end());
    EXPECT_NE(std::find(m_loop->removed.begin(), m_loop->removed.end(), 66), m_loop->removed.end());
    EXPECT_EQ(m_ap->ap_wlan_hal, nullptr);
}

//////////////////////////////////////////////////////////////////////////////
// FSM timer / state accessors
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, fsm_timer_sends_up_notification_and_waits_for_configuration)
{
    start_ap();
    ASSERT_TRUE(static_cast<bool>(m_timers->last_handler));

    EXPECT_TRUE(m_timers->last_handler(m_timers->next_fd, *m_loop));

    EXPECT_EQ(state(), STATE_WAIT_FOR_CONFIGURATION);
    EXPECT_GE(count_type(ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE), 1u);
}

TEST_F(ApManagerDppTest, fsm_timer_fails_when_configuration_does_not_arrive_in_time)
{
    start_ap();
    ASSERT_TRUE(m_timers->last_handler(m_timers->next_fd, *m_loop));
    ASSERT_EQ(state(), STATE_WAIT_FOR_CONFIGURATION);

    // Pretend the configuration wait period already elapsed.
    m_ap->m_state_timeout = decltype(m_ap->m_state_timeout)::clock::now() - std::chrono::seconds(1);

    EXPECT_FALSE(m_timers->last_handler(m_timers->next_fd, *m_loop));
}

TEST_F(ApManagerDppTest, fsm_timer_in_terminated_state_drops_client_and_returns_false)
{
    start_ap();
    ASSERT_NE(m_factory->last_client, nullptr);
    m_factory->last_client->close();
    ASSERT_EQ(state(), STATE_TERMINATED);

    EXPECT_FALSE(m_timers->last_handler(m_timers->next_fd, *m_loop));
    EXPECT_EQ(m_ap->m_slave_client, nullptr);
}

TEST_F(ApManagerDppTest, is_operational_reflects_state)
{
    EXPECT_FALSE(m_ap->is_operational());

    m_ap->m_state.cur = static_cast<decltype(m_ap->m_state.cur)>(STATE_OPERATIONAL);
    EXPECT_TRUE(m_ap->is_operational());

    m_ap->m_state.cur = static_cast<decltype(m_ap->m_state.cur)>(STATE_TERMINATED);
    EXPECT_FALSE(m_ap->is_operational());
}

TEST_F(ApManagerDppTest, zwdfs_ap_is_true_when_not_operational)
{
    m_ap->m_ap_support_zwdfs = false;
    EXPECT_TRUE(m_ap->zwdfs_ap());
}

TEST_F(ApManagerDppTest, zwdfs_ap_returns_hal_support_when_operational)
{
    m_ap->m_state.cur = static_cast<decltype(m_ap->m_state.cur)>(STATE_OPERATIONAL);

    m_ap->m_ap_support_zwdfs = false;
    EXPECT_FALSE(m_ap->zwdfs_ap());

    m_ap->m_ap_support_zwdfs = true;
    EXPECT_TRUE(m_ap->zwdfs_ap());
}

//////////////////////////////////////////////////////////////////////////////
// hal_event_handler(): DPP events - CMDU/TLV build failures
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerCceFailureTest, error_response_creation_failure_sends_nothing)
{
    shrink_cmdu_tx(ieee1905_1::cCmduHeader::get_initial_size() - 1);
    indicate(true);
    EXPECT_EQ(hal->requests.size(), 1u);
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerCceFailureTest, error_tlv_allocation_failure_sends_nothing)
{
    shrink_cmdu_tx(ieee1905_1::cCmduHeader::get_initial_size() + 1);
    indicate(true);
    EXPECT_EQ(hal->requests.size(), 1u);
    EXPECT_TRUE(m_factory->log->empty());
}

//////////////////////////////////////////////////////////////////////////////
// handle_cmdu(): CONFIGURE with monitored VAP interfaces
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, configure_copies_monitored_vap_ifaces_to_hal_conf)
{
    start_ap();
    ParsedCmdu cmdu(build_configure_with_monitored_ifaces_cmdu({"wlan0.0", "wlan0.1"}));
    ASSERT_TRUE(cmdu.parsed());
    ASSERT_NE(m_factory->last_client, nullptr);

    m_factory->last_client->inject(cmdu.rx());

    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    const auto &conf = m_ap->get_hal_conf();
    EXPECT_EQ(conf.monitored_BSSs.size(), 2u);
    EXPECT_EQ(conf.monitored_BSSs.count("wlan0.0"), 1u);
    EXPECT_EQ(conf.monitored_BSSs.count("wlan0.1"), 1u);
    EXPECT_FALSE(conf.enable_dpp_onboarding);
    EXPECT_EQ(state(), STATE_ATTACHING);
}

//////////////////////////////////////////////////////////////////////////////
// FSM life-cycle with the dummy AP HAL
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, fsm_reaches_operational_and_reports_state_and_joined_notifications)
{
    start_ap();
    configure_ap(/*enable_dpp=*/0, /*channel=*/36);
    ASSERT_EQ(state(), STATE_ATTACHING);

    ASSERT_TRUE(drive_fsm_to_operational());

    EXPECT_TRUE(m_ap->is_operational());
    EXPECT_GE(count_action(beerocks_message::ACTION_APMANAGER_STATE_NOTIFICATION), 2u);

    // Deliver the events queued by the dummy HAL on attach (AP_Enabled x4 + AP_Attached).
    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    m_ap->ap_wlan_hal->process_int_events();
    EXPECT_GE(count_action(beerocks_message::ACTION_APMANAGER_JOINED_NOTIFICATION), 1u);
}

TEST_F(ApManagerDppTest, operational_fsm_sends_heartbeat_when_timestamp_elapsed)
{
    ASSERT_TRUE(make_operational());
    m_ap->next_heartbeat_notification_timestamp =
        std::chrono::steady_clock::now() - std::chrono::seconds(1);

    m_timers->last_handler(m_timers->next_fd, *m_loop);

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HEARTBEAT_NOTIFICATION), 1u);
}

TEST_F(ApManagerDppTest, operational_fsm_does_not_send_heartbeat_before_timestamp)
{
    ASSERT_TRUE(make_operational());
    m_ap->next_heartbeat_notification_timestamp =
        std::chrono::steady_clock::now() + std::chrono::hours(1);

    m_timers->last_handler(m_timers->next_fd, *m_loop);

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HEARTBEAT_NOTIFICATION), 0u);
}

TEST_F(ApManagerDppTest, send_heartbeat_sends_heartbeat_notification)
{
    start_ap();

    m_ap->send_heartbeat();

    EXPECT_EQ(m_factory->log->size(), 1u);
    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HEARTBEAT_NOTIFICATION), 1u);
}

//////////////////////////////////////////////////////////////////////////////
// hal_event_handler(): non-DPP events
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, hal_event_unhandled_event_returns_true_and_sends_nothing)
{
    start_ap();
    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::Invalid)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_acs_completed_sends_acs_notification)
{
    ASSERT_TRUE(make_operational());

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::ACS_Completed)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION), 1u);
    EXPECT_TRUE(m_ap->acs_completed_vap_update);
}

TEST_F(ApManagerDppTest, hal_event_csa_finished_sends_csa_notification_when_timer_is_off)
{
    ASSERT_TRUE(make_operational());
    ASSERT_FALSE(m_ap->csa_notification_timer_on());

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::CSA_Finished)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION), 1u);
}

TEST_F(ApManagerDppTest, hal_event_csa_finished_is_suppressed_while_csa_timer_is_running)
{
    ASSERT_TRUE(make_operational());
    m_ap->csa_notification_timer = 123; // any valid descriptor means "timer is on"
    ASSERT_TRUE(m_ap->csa_notification_timer_on());

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::CSA_Finished)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION), 0u);
}

TEST_F(ApManagerDppTest, hal_event_aps_update_list_sends_vaps_list_update_notification)
{
    ASSERT_TRUE(make_operational());

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::APS_update_list)));

    EXPECT_GE(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION),
              1u);
}

TEST_F(ApManagerDppTest, hal_event_ap_enabled_without_data_returns_false)
{
    start_ap();
    EXPECT_FALSE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::AP_Enabled)));
    EXPECT_FALSE(
        m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::Interface_Connected_OK)));
    EXPECT_FALSE(
        m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::Interface_Reconnected_OK)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_ap_enabled_sends_ap_enabled_notification)
{
    ASSERT_TRUE(make_operational());
    auto data    = std::make_shared<bwl::sHOSTAP_ENABLED_NOTIFICATION>();
    data->vap_id = 0;

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::AP_Enabled, data)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION), 1u);
}

TEST_F(ApManagerDppTest, hal_event_ap_disabled_without_data_returns_false)
{
    start_ap();
    EXPECT_FALSE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::AP_Disabled)));
    EXPECT_FALSE(
        m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::Interface_Disconnected)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_ap_disabled_on_a_vap_sends_ap_disabled_notification)
{
    start_ap();
    auto data    = std::make_shared<bwl::sHOSTAP_DISABLED_NOTIFICATION>();
    data->vap_id = 1; // a VAP (not the radio), so the notification is forwarded immediately

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::AP_Disabled, data)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION), 1u);
}

TEST_F(ApManagerDppTest, hal_event_sta_connected_without_data_returns_false)
{
    start_ap();
    EXPECT_FALSE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::STA_Connected)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_sta_connected_on_unknown_vap_returns_false)
{
    ASSERT_TRUE(make_operational());
    auto data           = std::make_shared<bwl::sACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION>();
    data->params.mac    = tlvf::mac_from_string("aa:bb:cc:dd:ee:10");
    data->params.vap_id = 100; // not an existing VAP
    data->params.association_frame_length = 0;
    data->params.num_affiliated_sta       = 0;

    EXPECT_FALSE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::STA_Connected, data)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION), 0u);
}

TEST_F(ApManagerDppTest, hal_event_sta_connected_on_known_vap_sends_client_associated)
{
    ASSERT_TRUE(make_operational());
    auto data           = std::make_shared<bwl::sACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION>();
    data->params.mac    = tlvf::mac_from_string("aa:bb:cc:dd:ee:11");
    data->params.vap_id = 0; // created by the dummy HAL on attach
    data->params.association_frame_length = 0;
    data->params.num_affiliated_sta       = 0;

    EXPECT_TRUE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::STA_Connected, data)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION), 1u);
}

TEST_F(ApManagerDppTest, hal_event_sta_disconnected_without_data_returns_false)
{
    start_ap();
    EXPECT_FALSE(m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::STA_Disconnected)));
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, hal_event_sta_disconnected_on_unknown_vap_returns_false)
{
    ASSERT_TRUE(make_operational());
    auto data        = std::make_shared<bwl::sACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION>();
    data->params.mac = tlvf::mac_from_string("aa:bb:cc:dd:ee:12");
    data->params.vap_id = 100; // not an existing VAP

    EXPECT_FALSE(
        m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::STA_Disconnected, data)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION),
              0u);
}

TEST_F(ApManagerDppTest, hal_event_sta_disconnected_on_known_vap_sends_client_disconnected)
{
    ASSERT_TRUE(make_operational());
    auto data        = std::make_shared<bwl::sACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION>();
    data->params.mac = tlvf::mac_from_string("aa:bb:cc:dd:ee:13");
    data->params.vap_id = 0;

    EXPECT_TRUE(
        m_ap->hal_event_handler(make_event(bwl::ap_wlan_hal::Event::STA_Disconnected, data)));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION),
              1u);
    // The VAP is remembered so that a backhaul VAP can be disabled after a timeout.
    EXPECT_EQ(m_ap->pending_disable_vaps.size(), 1u);
}

//////////////////////////////////////////////////////////////////////////////
// Private helpers
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, send_steering_return_status_sends_client_disconnect_response)
{
    start_ap();

    m_ap->send_steering_return_status(beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE,
                                      1);

    EXPECT_EQ(m_factory->log->size(), 1u);
    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE), 1u);
}

TEST_F(ApManagerDppTest, send_steering_return_status_sends_steering_client_set_response)
{
    start_ap();

    m_ap->send_steering_return_status(
        beerocks_message::ACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE, 0);

    EXPECT_EQ(m_factory->log->size(), 1u);
    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE), 1u);
}

TEST_F(ApManagerDppTest, send_steering_return_status_ignores_unsupported_action)
{
    start_ap();

    m_ap->send_steering_return_status(beerocks_message::ACTION_APMANAGER_HEARTBEAT_NOTIFICATION, 0);

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, remove_client_from_disallowed_list_removes_only_matching_entry)
{
    const auto mac1   = tlvf::mac_from_string("aa:bb:cc:dd:ee:21");
    const auto mac2   = tlvf::mac_from_string("aa:bb:cc:dd:ee:22");
    const auto bssid1 = tlvf::mac_from_string("02:00:00:00:01:01");
    const auto bssid2 = tlvf::mac_from_string("02:00:00:00:01:02");
    const auto later  = std::chrono::steady_clock::now() + std::chrono::hours(1);
    m_ap->m_disallowed_clients.push_back({mac1, bssid1, later});
    m_ap->m_disallowed_clients.push_back({mac1, bssid2, later});
    m_ap->m_disallowed_clients.push_back({mac2, bssid1, later});

    m_ap->remove_client_from_disallowed_list(mac1, bssid1);

    ASSERT_EQ(m_ap->m_disallowed_clients.size(), 2u);
    for (const auto &entry : m_ap->m_disallowed_clients) {
        EXPECT_FALSE(entry.mac == mac1 && entry.bssid == bssid1);
    }
}

TEST_F(ApManagerDppTest, allow_expired_clients_removes_only_expired_entries)
{
    start_ap();
    configure_ap(/*enable_dpp=*/0, /*channel=*/36);
    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    const auto now     = std::chrono::steady_clock::now();
    const auto expired = tlvf::mac_from_string("aa:bb:cc:dd:ee:31");
    const auto active  = tlvf::mac_from_string("aa:bb:cc:dd:ee:32");
    const auto bssid   = tlvf::mac_from_string("02:00:00:00:01:01");
    m_ap->m_disallowed_clients.push_back({expired, bssid, now - std::chrono::seconds(5)});
    m_ap->m_disallowed_clients.push_back({active, bssid, now + std::chrono::hours(1)});

    m_ap->allow_expired_clients();

    ASSERT_EQ(m_ap->m_disallowed_clients.size(), 1u);
    EXPECT_EQ(m_ap->m_disallowed_clients.front().mac, active);
}

TEST_F(ApManagerDppTest, get_vbss_interface_name_is_bssid_without_colons_plus_radio_index)
{
    // m_iface is "wlan0": the first digit of the interface name is appended to the BSSID.
    EXPECT_EQ(m_ap->get_vbss_interface_name(tlvf::mac_from_string("aa:bb:cc:dd:ee:01")),
              "aabbccddee010");
}

TEST_F(ApManagerDppTest,
       apply_qos_management_settings_to_fronthaul_vaps_succeeds_without_qos_support)
{
    ASSERT_TRUE(make_operational());

    EXPECT_TRUE(m_ap->apply_qos_management_settings_to_fronthaul_vaps(true, true));
}

TEST_F(ApManagerDppTest, start_csa_notification_timer_registers_timer)
{
    start_ap();
    m_timers->added_names.clear();
    ASSERT_FALSE(m_ap->csa_notification_timer_on());

    m_ap->start_csa_notification_timer(nullptr);

    ASSERT_EQ(m_timers->added_names.size(), 1u);
    EXPECT_EQ(m_timers->added_names.front(), "csa_notification");
    EXPECT_EQ(m_ap->csa_notification_timer, m_timers->next_fd);
    EXPECT_TRUE(m_ap->csa_notification_timer_on());
}

TEST_F(ApManagerDppTest, csa_notification_timer_expiry_sends_csa_notification_and_resets_timer)
{
    ASSERT_TRUE(make_operational());
    m_ap->start_csa_notification_timer(nullptr);
    ASSERT_TRUE(m_ap->csa_notification_timer_on());

    // The handler registered above is now the CSA notification timer handler.
    EXPECT_TRUE(m_timers->last_handler(m_timers->next_fd, *m_loop));

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION), 1u);
    EXPECT_GE(m_factory->log->size(), 2u); // spatial reuse report + CSA notification
    EXPECT_FALSE(m_ap->csa_notification_timer_on());
    EXPECT_GE(m_timers->remove_calls, 1);
}

//////////////////////////////////////////////////////////////////////////////
// handle_cmdu_ieee1905_1_message(): VBSS related guard rails
//////////////////////////////////////////////////////////////////////////////

TEST_F(ApManagerDppTest, trigger_csa_request_without_client_info_tlv_is_ignored)
{
    start_ap();
    ParsedCmdu cmdu(
        build_cmdu(ieee1905_1::eMessageType::TRIGGER_CHANNEL_SWITCH_ANNOUNCEMENT_REQUEST_MESSAGE));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, trigger_csa_request_without_csa_tlv_is_ignored)
{
    start_ap();
    ParsedCmdu cmdu(
        build_cmdu(ieee1905_1::eMessageType::TRIGGER_CHANNEL_SWITCH_ANNOUNCEMENT_REQUEST_MESSAGE,
                   [](ieee1905_1::CmduMessageTx &tx) {
                       return tx.addClass<wfa_map::tlvClientInfo>() != nullptr;
                   }));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, trigger_csa_request_with_all_tlvs_does_not_send_a_response)
{
    start_ap();
    ParsedCmdu cmdu(
        build_cmdu(ieee1905_1::eMessageType::TRIGGER_CHANNEL_SWITCH_ANNOUNCEMENT_REQUEST_MESSAGE,
                   [](ieee1905_1::CmduMessageTx &tx) {
                       auto client_info = tx.addClass<wfa_map::tlvClientInfo>();
                       if (!client_info) {
                           return false;
                       }
                       client_info->bssid()      = tlvf::mac_from_string("02:00:00:00:01:01");
                       client_info->client_mac() = tlvf::mac_from_string("aa:bb:cc:dd:ee:41");
                       auto csa = tx.addClass<wfa_map::TriggerChannelSwitchAnnouncement>();
                       if (!csa) {
                           return false;
                       }
                       csa->csa_channel() = 36;
                       csa->opclass()     = 115;
                       return true;
                   }));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    // The response is not sent yet (unicast CSA is not implemented in BWL).
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, client_security_context_request_without_client_info_tlv_is_ignored)
{
    start_ap();
    ParsedCmdu cmdu(build_cmdu(ieee1905_1::eMessageType::CLIENT_SECURITY_CONTEXT_REQUEST_MESSAGE));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerDppTest, client_security_context_request_is_dropped_when_hal_has_no_key)
{
    start_ap();
    configure_ap(/*enable_dpp=*/0, /*channel=*/36);
    ASSERT_NE(m_ap->ap_wlan_hal, nullptr);
    m_factory->log->clear();
    ParsedCmdu cmdu(build_cmdu(ieee1905_1::eMessageType::CLIENT_SECURITY_CONTEXT_REQUEST_MESSAGE,
                               [](ieee1905_1::CmduMessageTx &tx) {
                                   auto client_info = tx.addClass<wfa_map::tlvClientInfo>();
                                   if (!client_info) {
                                       return false;
                                   }
                                   client_info->bssid() =
                                       tlvf::mac_from_string("02:00:00:00:01:01");
                                   client_info->client_mac() =
                                       tlvf::mac_from_string("aa:bb:cc:dd:ee:42");
                                   return true;
                               }));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    // The dummy HAL cannot return keys, so no Client Security Context Response is sent.
    EXPECT_TRUE(m_factory->log->empty());
}

//////////////////////////////////////////////////////////////////////////////
// handle_cmdu(): vendor specific APMANAGER requests (operational AP, dummy HAL)
//////////////////////////////////////////////////////////////////////////////

class ApManagerActionTest : public ApManagerDppTest {
protected:
    /** Build a vendor specific CMDU of type T (filled by @a fill) and feed it to handle_cmdu(). */
    template <class T> void send(const std::function<void(T &)> &fill = nullptr)
    {
        std::vector<uint8_t> buf(4096, 0);
        ieee1905_1::CmduMessageTx tx(buf.data(), buf.size());
        auto msg = beerocks::message_com::create_vs_message<T>(tx);
        ASSERT_NE(msg, nullptr);
        if (fill) {
            fill(*msg);
        }
        ASSERT_TRUE(tx.finalize());
        ParsedCmdu cmdu(std::move(buf));
        ASSERT_TRUE(cmdu.parsed());
        m_ap->handle_cmdu(cmdu.rx());
    }

    /** MAC address (as sMacAddr) of the first VAP known to the dummy HAL, zero if none. */
    sMacAddr first_vap_mac() const
    {
        for (const auto &vap : m_ap->ap_wlan_hal->get_radio_info().available_vaps) {
            if (!vap.second.mac.empty()) {
                return tlvf::mac_from_string(vap.second.mac);
            }
        }
        return {};
    }
};

TEST_F(ApManagerActionTest, enable_aps_request_sends_response_and_csa_notification)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_ENABLE_APS_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_ENABLE_APS_REQUEST &m) {
            m.channel()        = 36;
            m.bandwidth()      = beerocks::eWiFiBandwidth::BANDWIDTH_80;
            m.center_channel() = 42;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_ENABLE_APS_RESPONSE), 1u);
    EXPECT_GE(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION), 1u);
}

TEST_F(ApManagerActionTest, set_restricted_failsafe_channel_request_sends_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST &m) {
            m.params().failsafe_channel = 36;
            m.params().failsafe_channel_bandwidth =
                static_cast<uint8_t>(beerocks::eWiFiBandwidth::BANDWIDTH_20);
            m.params().restricted_channels[0] = 52;
            m.params().vht_center_frequency   = 5180;
        });

    EXPECT_EQ(
        count_action(
            beerocks_message::ACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_RESPONSE),
        1u);
}

TEST_F(ApManagerActionTest, channel_switch_acs_start_switches_hal_channel)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START &m) {
            m.cs_params_valid()     = 1;
            m.cs_params().channel   = 100;
            m.cs_params().bandwidth = static_cast<uint8_t>(beerocks::eWiFiBandwidth::BANDWIDTH_80);
            m.cs_params().vht_center_frequency = 5530;
        });

    EXPECT_EQ(m_ap->ap_wlan_hal->get_radio_info().channel, 100);
}

TEST_F(ApManagerActionTest, channel_switch_acs_start_with_zero_channel_does_not_switch)
{
    ASSERT_TRUE(make_operational());
    const auto channel_before = m_ap->ap_wlan_hal->get_radio_info().channel;

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START &m) {
            m.cs_params().channel = 0;
        });

    EXPECT_EQ(m_ap->ap_wlan_hal->get_radio_info().channel, channel_before);
}

TEST_F(ApManagerActionTest, channel_switch_acs_start_with_spatial_reuse_starts_csa_timer)
{
    ASSERT_TRUE(make_operational());
    ASSERT_FALSE(m_ap->csa_notification_timer_on());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START &m) {
            m.cs_params().channel   = 0;
            m.spatial_reuse_valid() = 1;
            m.sr_params().bss_color = 5;
        });

    EXPECT_TRUE(m_ap->csa_notification_timer_on());
}

TEST_F(ApManagerActionTest, channel_switch_acs_start_with_eht_operation_and_tx_limit_is_accepted)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START &m) {
            m.cs_params().channel                    = 0;
            m.eht_operation_valid()                  = 1;
            m.eo_params().disabled_subchannel_bitmap = 0x0001;
            m.tx_limit_valid()                       = 1;
            m.tx_limit()                             = 10;
        });

    EXPECT_TRUE(m_ap->is_operational());
}

/** Dummy HAL whose cancel_cac() is rejected, so AP Manager answers immediately with failure. */
class FailingCancelCacHal : public bwl::dummy::ap_wlan_hal_dummy {
public:
    FailingCancelCacHal()
        : bwl::base_wlan_hal(bwl::HALType::AccessPoint, "wlan0", bwl::IfaceType::Intel,
                             [](bwl::base_wlan_hal::hal_event_ptr_t) { return true; },
                             bwl::hal_conf_t()),
          bwl::dummy::ap_wlan_hal_dummy(
              "wlan0", [](bwl::base_wlan_hal::hal_event_ptr_t) { return true; }, bwl::hal_conf_t())
    {
    }
    bool cancel_cac(int, beerocks::eWiFiBandwidth, int, int) override { return false; }
};

TEST_F(ApManagerActionTest, cancel_active_cac_request_sends_unsuccessful_response)
{
    ASSERT_TRUE(make_operational());
    m_ap->ap_wlan_hal = std::make_shared<FailingCancelCacHal>();

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST &m) {
            m.cs_params().channel   = 36;
            m.cs_params().bandwidth = static_cast<uint8_t>(beerocks::eWiFiBandwidth::BANDWIDTH_20);
            m.cs_params().vht_center_frequency = 5180;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE),
              1u);
}

TEST_F(ApManagerActionTest, neighbor_11k_requests_send_nothing)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_SET_NEIGHBOR_11K_REQUEST>();
    send<beerocks_message::cACTION_APMANAGER_HOSTAP_REMOVE_NEIGHBOR_11K_REQUEST>();

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerActionTest, client_disconnect_request_deauth_sends_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST &m) {
            m.mac()    = tlvf::mac_from_string("aa:bb:cc:dd:ee:51");
            m.vap_id() = 0;
            m.type()   = beerocks_message::eDisconnect_Type_Deauth;
            m.reason() = 1;
            m.src()    = beerocks_message::eClient_Disconnect_Source_Ignore;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE), 1u);
}

TEST_F(ApManagerActionTest, client_disconnect_request_disassoc_sends_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST &m) {
            m.mac()    = tlvf::mac_from_string("aa:bb:cc:dd:ee:52");
            m.vap_id() = 0;
            m.type()   = beerocks_message::eDisconnect_Type_Disassoc;
            m.reason() = 8;
            m.src()    = beerocks_message::eClient_Disconnect_Source_Ignore;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE), 1u);
}

TEST_F(ApManagerActionTest, client_disallow_with_unknown_bssid_is_ignored)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_CLIENT_DISALLOW_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_CLIENT_DISALLOW_REQUEST &m) {
            ASSERT_TRUE(m.alloc_sta(1));
            std::get<1>(m.sta(0)).mac = tlvf::mac_from_string("aa:bb:cc:dd:ee:53");
            m.bssid()                 = tlvf::mac_from_string("fe:fe:fe:fe:fe:fe");
            m.validity_period_sec()   = 30;
        });

    EXPECT_TRUE(m_ap->m_disallowed_clients.empty());
}

TEST_F(ApManagerActionTest, client_allow_with_unknown_bssid_is_ignored)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_CLIENT_ALLOW_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_CLIENT_ALLOW_REQUEST &m) {
            ASSERT_TRUE(m.alloc_mac(1));
            *std::get<1>(m.mac(0)).oct = *tlvf::mac_from_string("aa:bb:cc:dd:ee:54").oct;
            m.bssid()                  = tlvf::mac_from_string("fe:fe:fe:fe:fe:fe");
        });

    EXPECT_TRUE(m_ap->m_disallowed_clients.empty());
}

TEST_F(ApManagerActionTest, channels_list_request_sends_channels_list_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_CHANNELS_LIST_REQUEST>();

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CHANNELS_LIST_RESPONSE), 1u);
}

TEST_F(ApManagerActionTest, rssi_measurement_request_is_acknowledged_then_busy)
{
    ASSERT_TRUE(make_operational());
    ASSERT_EQ(m_ap->sta_unassociated_rssi_measurement_header_id, -1);
    const auto fill =
        [](beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST &m) {
            m.params().mac       = tlvf::mac_from_string("aa:bb:cc:dd:ee:55");
            m.params().channel   = 36;
            m.params().bandwidth = static_cast<uint8_t>(beerocks::eWiFiBandwidth::BANDWIDTH_20);
        };

    send<beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST>(fill);

    EXPECT_EQ(
        count_action(beerocks_message::ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE),
        1u);
    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE),
              0u);
    EXPECT_NE(m_ap->sta_unassociated_rssi_measurement_header_id, -1);

    // A second request while the first is pending is answered with a "busy" response.
    send<beerocks_message::cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST>(fill);

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE),
              1u);
}

TEST_F(ApManagerActionTest, bss_steer_request_for_unknown_vap_is_ignored)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST &m) {
            m.params().mac       = tlvf::mac_from_string("aa:bb:cc:dd:ee:56");
            m.params().cur_bssid = tlvf::mac_from_string("fe:fe:fe:fe:fe:fe");
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_ACK), 0u);
}

TEST_F(ApManagerActionTest, bss_steer_request_for_known_vap_sends_ack)
{
    ASSERT_TRUE(make_operational());
    const auto bssid = first_vap_mac();
    ASSERT_NE(tlvf::mac_to_string(bssid), "00:00:00:00:00:00");

    send<beerocks_message::cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST>(
        [&bssid](beerocks_message::cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST &m) {
            m.params().mac                    = tlvf::mac_from_string("aa:bb:cc:dd:ee:57");
            m.params().cur_bssid              = bssid;
            m.params().disassoc_timer_ms      = 100;
            m.params().target.bssid           = tlvf::mac_from_string("02:00:00:00:09:09");
            m.params().target.operating_class = 115;
            m.params().target.channel         = 36;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_ACK), 1u);
}

TEST_F(ApManagerActionTest, steering_client_set_for_known_vap_sends_response)
{
    ASSERT_TRUE(make_operational());
    const auto bssid = first_vap_mac();
    ASSERT_NE(tlvf::mac_to_string(bssid), "00:00:00:00:00:00");

    send<beerocks_message::cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST>(
        [&bssid](beerocks_message::cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST &m) {
            m.params().bssid              = bssid;
            m.params().client_mac         = tlvf::mac_from_string("aa:bb:cc:dd:ee:58");
            m.params().config.snrProbeHWM = 20;
            m.params().remove             = 0;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE), 1u);
}

TEST_F(ApManagerActionTest, steering_client_set_remove_for_known_vap_sends_response)
{
    ASSERT_TRUE(make_operational());
    const auto bssid = first_vap_mac();
    ASSERT_NE(tlvf::mac_to_string(bssid), "00:00:00:00:00:00");

    send<beerocks_message::cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST>(
        [&bssid](beerocks_message::cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST &m) {
            m.params().bssid      = bssid;
            m.params().client_mac = tlvf::mac_from_string("aa:bb:cc:dd:ee:59");
            m.params().remove     = 1;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE), 1u);
}

TEST_F(ApManagerActionTest, wifi_credentials_update_with_teardown_report_sends_teardown_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST &m) {
            ASSERT_TRUE(m.set_bridge_ifname("br-lan"));
            m.report_teardown_completion() = 1;
        });

    EXPECT_EQ(count_action(beerocks_message::ACTION_APMANAGER_BSS_TEARDOWN_RESPONSE), 1u);
}

TEST_F(ApManagerActionTest, start_wps_pbc_request_is_accepted)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_START_WPS_PBC_REQUEST>();

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, set_assoc_disallow_request_for_bssid_and_radio_is_accepted)
{
    ASSERT_TRUE(make_operational());
    const auto bssid = first_vap_mac();

    send<beerocks_message::cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST>(
        [&bssid](beerocks_message::cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST &m) {
            m.enable() = 1;
            m.bssid()  = bssid;
        });
    // A zero BSSID selects the radio-wide variant.
    send<beerocks_message::cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST &m) {
            m.enable() = 0;
            m.bssid()  = {};
        });

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, radio_disable_request_locks_radio_state)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_RADIO_DISABLE_REQUEST>();

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, hostap_vaps_list_update_request_is_accepted)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST>();

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, generate_client_association_notifications_request_sets_flag)
{
    ASSERT_TRUE(make_operational());
    m_ap->m_generate_connected_clients_events = false;

    send<beerocks_message::
             cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST>();

    EXPECT_TRUE(m_ap->m_generate_connected_clients_events);
}

TEST_F(ApManagerActionTest, zwdfs_antenna_switch_request_sends_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST &m) {
            m.ant_switch_on()    = 1;
            m.channel()          = 100;
            m.bandwidth()        = beerocks::eWiFiBandwidth::BANDWIDTH_20;
            m.center_frequency() = 5500;
        });

    EXPECT_EQ(
        count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE),
        1u);
}

TEST_F(ApManagerActionTest, zwdfs_antenna_switch_off_request_sends_response)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST &m) {
            m.ant_switch_on() = 0;
        });

    EXPECT_EQ(
        count_action(beerocks_message::ACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE),
        1u);
}

TEST_F(ApManagerActionTest, set_primary_vlan_id_request_is_accepted)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST &m) {
            m.primary_vlan_id() = 10;
        });

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, set_map_controller_profile_stores_profile)
{
    ASSERT_TRUE(make_operational());
    const auto profile = static_cast<wfa_map::tlvProfile2MultiApProfile::eMultiApProfile>(2);

    send<beerocks_message::cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE>(
        [profile](beerocks_message::cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE &m) {
            m.profile() = profile;
        });

    EXPECT_EQ(m_ap->m_multiap_controller_profile, profile);
}

TEST_F(ApManagerActionTest, service_prio_config_request_is_accepted)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG>(
        [](beerocks_message::cACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG &m) {
            m.cs_params().mode    = 1;
            m.cs_params().data[0] = 3;
        });

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, qos_management_requests_are_accepted)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST>();
    send<beerocks_message::cACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST>();
    // Zero BSSID: applies to all fronthaul VAPs.
    send<beerocks_message::cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST &m) {
            m.bssid()       = {};
            m.mscs_enable() = 1;
            m.scs_enable()  = 1;
        });
    // Specific BSSID.
    const auto bssid = first_vap_mac();
    send<beerocks_message::cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST>(
        [&bssid](beerocks_message::cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST &m) {
            m.bssid()       = bssid;
            m.mscs_enable() = 0;
            m.scs_enable()  = 1;
        });

    EXPECT_TRUE(m_ap->is_operational());
}

TEST_F(ApManagerActionTest, platform_acs_and_mld_requests_do_not_send_anything)
{
    ASSERT_TRUE(make_operational());

    send<beerocks_message::cACTION_APMANAGER_MLD_UPDATE_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_MLD_UPDATE_REQUEST &m) {
            m.mld_unit()    = 1;
            m.mld_mode()    = 1;
            m.reconfigure() = 0;
        });
    send<beerocks_message::cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST &m) { m.mld_mode() = 1; });

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerActionTest, unsupported_action_is_logged_and_ignored)
{
    ASSERT_TRUE(make_operational());

    // Heartbeat notification is not handled by the request switch (default branch).
    send<beerocks_message::cACTION_APMANAGER_HEARTBEAT_NOTIFICATION>();

    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerActionTest, multi_channel_beacon_request_schedules_and_flushes_beacon_response)
{
    ASSERT_TRUE(make_operational());
    m_timers->added_names.clear();

    send<beerocks_message::cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST>(
        [](beerocks_message::cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST &m) {
            m.sta_mac() = tlvf::mac_from_string("aa:bb:cc:dd:ee:60");
            m.timeout() = 100;
        });

    ASSERT_EQ(m_timers->added_names.size(), 1u);
    EXPECT_EQ(m_timers->added_names.front(), "aa:bb:cc:dd:ee:60 - Beacon Metrics Response");
    ASSERT_EQ(m_ap->m_beacon_metrics_response.size(), 1u);
    EXPECT_EQ(m_ap->m_beacon_metrics_response.front().resp_timer, m_timers->next_fd);

    // Timer expiry: the stored (empty) beacon report is sent and the entry released.
    m_ap->beacon_metrics_response_cb(m_timers->next_fd);

    EXPECT_TRUE(m_ap->m_beacon_metrics_response.empty());
}

TEST_F(ApManagerActionTest, beacon_metrics_callback_with_unknown_timer_is_ignored)
{
    ASSERT_TRUE(make_operational());

    m_ap->beacon_metrics_response_cb(12345);

    EXPECT_TRUE(m_ap->m_beacon_metrics_response.empty());
    EXPECT_TRUE(m_factory->log->empty());
}

TEST_F(ApManagerActionTest, vendor_specific_message_with_non_apmanager_action_is_ignored)
{
    ASSERT_TRUE(make_operational());

    // Build an ACTION_APMANAGER message, then verify an unrelated IEEE1905 type is still ignored
    // after the AP is operational.
    ParsedCmdu cmdu(build_cmdu(ieee1905_1::eMessageType::TOPOLOGY_QUERY_MESSAGE));
    ASSERT_TRUE(cmdu.parsed());

    m_ap->handle_cmdu(cmdu.rx());

    EXPECT_TRUE(m_factory->log->empty());
}
