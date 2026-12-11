/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "backhaul_manager.h"
#include "../agent_db.h"
#include "../agent_dm.h"

#include "../tasks/capability_reporting_task.h"
#include "../tasks/channel_scan_task.h"
#include "../tasks/channel_selection_task.h"
#include "../tasks/coordinated_cac_task.h"
#include "../tasks/higher_layer_collection_task.h"
#include "../tasks/higher_layer_collection_task_ifaddrs_impl.h"
#include "../tasks/spectrum_inquiry_task.h"
#include "../tasks/switch_channel_task.h"
#include "../tasks/topology_task.h"
#include <bcl/beerocks_cmdu_client_factory_factory.h>
#include <bcl/beerocks_cmdu_server_factory.h>
#include <bcl/beerocks_timer_factory_impl.h>
#include <bcl/beerocks_timer_manager_impl.h>
#include <bcl/beerocks_ucc_server_factory.h>
#include <bcl/beerocks_utils.h>
#include <bcl/beerocks_wifi_channel.h>
#include <bcl/son/son_wireless_utils.h>
#include <bcl/transaction.h>
#include <btl/broker_client_factory_factory.h>
#include <easylogging++.h>

#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_backhaul.h>
#include <beerocks/tlvf/beerocks_message_control.h>
#include <beerocks/tlvf/beerocks_message_platform.h>

#include <tlvf/wfa_map/tlvBackhaulSteeringRequest.h>
#include <tlvf/wfa_map/tlvBackhaulSteeringResponse.h>
#include <tlvf/wfa_map/tlvProfile2AssociationStatusNotification.h>
#include <tlvf/wfa_map/tlvProfile2MultiApProfile.h>
#include <tlvf/wfa_map/tlvSearchedService.h>
#include <tlvf/wfa_map/tlvSupportedService.h>

#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/ieee_1905_1/tlvAutoconfigFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSearchedRole.h>

// BPL Error Codes
#include <bpl/bpl_cfg.h>
#include <bpl/bpl_err.h>

#include <algorithm>
#include <cerrno>
#if defined(USE_PRPLMESH_WHM)
#include <openssl/crypto.h>
#include <openssl/evp.h>
#endif
#include <set>
#include <utility>

#include <net/if.h> // if_nametoindex
#include <sys/eventfd.h>
#include <unistd.h>

namespace beerocks {

/**
 * Time between successive timer executions of the tasks timer
 */
// Reduced the tasks_timer_period to 90 from 500 milliseconds to fix
// the issue mentioned in PPM-1939.
// Optimizing the task wakeup time will be handled as part of PPM-1955.
constexpr auto tasks_timer_period = std::chrono::milliseconds(90);

/**
 * Time between successive timer executions of the FSM timer
 */
constexpr auto fsm_timer_period = std::chrono::milliseconds(500);

/**
 * Timeout to process a Backhaul Steering Request message.
 */
constexpr auto backhaul_steering_timeout = std::chrono::milliseconds(10000);

/**
 * While the agent is trying/using wireless backhaul, probe the already configured transport path
 * periodically. If a controller response arrives on a wired candidate, BackhaulManager can restart
 * into the regular wired onboarding flow.
 */
constexpr auto wired_controller_probe_interval = std::chrono::seconds(60);

/**
 * Timeout to process a "dev_reset_default" WFA-CA command.
 */
constexpr auto dev_reset_default_timeout = std::chrono::seconds(UCC_REPLY_COMPLETE_TIMEOUT_SEC);

const std::string dev_set_config_backhaul_param = "backhaul";
const std::string dev_set_config_bss_info_param = "bss_info";
const std::string dev_set_config_mscs_param     = "mscs";
const std::string dev_set_config_scs_param      = "scs";

//////////////////////////////////////////////////////////////////////////////
////////////////////////// Local Module Definitions //////////////////////////
//////////////////////////////////////////////////////////////////////////////

#define FSM_MOVE_STATE(eNewState)                                                                  \
    ({                                                                                             \
        LOG(TRACE) << "FSM: " << s_arrStates[int(m_eFSMState)] << " --> "                          \
                   << s_arrStates[int(EState::eNewState)];                                         \
        m_eFSMState = EState::eNewState;                                                           \
    })

#define FSM_IS_IN_STATE(eState) (m_eFSMState == EState::eState)
#define FSM_CURR_STATE_STR s_arrStates[int(m_eFSMState)]

//////////////////////////////////////////////////////////////////////////////
/////////////////////////////// Static Members ///////////////////////////////
//////////////////////////////////////////////////////////////////////////////

const char *BackhaulManager::s_arrStates[] = {FOREACH_STATE(GENERATE_STRING)};

//////////////////////////////////////////////////////////////////////////////
/////////////////////////////// Implementation ///////////////////////////////
//////////////////////////////////////////////////////////////////////////////

BackhaulManager::BackhaulManager(const config_file::sConfigSlave &config,
                                 const std::set<std::string> &slave_ap_ifaces_,
                                 const std::set<std::string> &slave_sta_ifaces_,
                                 int stop_on_failure_attempts_)
    : cmdu_tx(m_tx_buffer, sizeof(m_tx_buffer)),
      cert_cmdu_tx(m_cert_tx_buffer, sizeof(m_cert_tx_buffer)), slave_ap_ifaces(slave_ap_ifaces_),
      slave_sta_ifaces(slave_sta_ifaces_), m_beerocks_temp_path(config.temp_path),
      m_ucc_listener_port(string_utils::stoi(config.ucc_listener_port))
{
    configuration_stop_on_failure_attempts = stop_on_failure_attempts_;
    stop_on_failure_attempts               = stop_on_failure_attempts_;
    LOG(DEBUG) << "stop_on_failure_attempts=" << stop_on_failure_attempts;
    m_wps_request_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (m_wps_request_fd < 0) {
        // init() then fails start().
        LOG(ERROR) << "Failed creating WPS request eventfd: " << strerror(errno);
    }

    std::string bridge_mac;
    if (!beerocks::net::network_utils::linux_iface_get_mac(config.bridge_iface, bridge_mac)) {
        LOG(ERROR) << "Failed getting MAC address for interface: " << config.bridge_iface;
    } else {
        AgentDM::get()->dm_set_agent_mac(bridge_mac);
    }

    bool is_dummy;
    bool on_boot_scan;
    int dwell_time;
    {
        auto db                           = AgentDB::get();
        db->device_conf.ucc_listener_port = string_utils::stoi(config.ucc_listener_port);
        db->device_conf.vendor            = config.vendor;
        db->device_conf.model             = config.model;
        is_dummy                          = db->agent_is_dummy();
        on_boot_scan                      = db->device_conf.on_boot_scan > 0;
        dwell_time                        = db->device_conf.dwell_time;
    }
    m_eFSMState = EState::INIT;

    // Need add TopologyTask to the dummy Agent workflow, for the
    // handling TOPOLOGY_QUERY messages from the easyMesh Agents
    m_task_pool.add_task(std::make_shared<TopologyTask>(*this, cmdu_tx));

    auto interface_provider = std::make_unique<HigherLayerCollectionTaskIfAddrsImpl>();
    // FriendlyName is the only DeviceInfo field that can change at runtime,
    // so query it on demand and keep Manufacturer/ModelName on the existing AgentDB path.
    HigherLayerCollectionTask::get_friendly_name_f get_friendly_name = []() {
        std::string friendly_name;
        if (!beerocks::bpl::get_friendly_name(friendly_name)) {
            friendly_name.clear();
        }
        return friendly_name;
    };
    m_task_pool.add_task(std::make_shared<HigherLayerCollectionTask>(
        [this](const sMacAddr &dst_mac, ieee1905_1::CmduMessageTx &cmdu_tx) {
            return send_cmdu_to_broker(cmdu_tx, dst_mac, AgentDB::get()->bridge.mac);
        },
        [] { return AgentDB::get()->bridge.mac; }, std::move(interface_provider), cmdu_tx,
        std::move(get_friendly_name)));

    if (is_dummy) {

        // TODO: DHCP management is handled in ApAutoConfigurationTask for MaxLinear platforms (PPM-1777)
        LOG(INFO) << "Agent is dummy (management_mode="
                  << AgentDB::get()->device_conf.management_mode << "). Do not run any tasks!";
        return;
    }

    // Agent tasks
    m_task_pool.add_task(std::make_shared<ChannelSelectionTask>(*this, cmdu_tx));
    m_task_pool.add_task(
        std::make_shared<ChannelScanTask>(*this, cmdu_tx, on_boot_scan, dwell_time));
    m_task_pool.add_task(std::make_shared<SpectrumInquiryTask>(*this, cmdu_tx));

    m_task_pool.add_task(
        std::make_shared<switch_channel::SwitchChannelTask>(m_task_pool, *this, cmdu_tx));
    m_task_pool.add_task(
        std::make_shared<coordinated_cac::CoordinatedCacTask>(m_task_pool, *this, cmdu_tx));
}

BackhaulManager::~BackhaulManager()
{
    stop();
    if (m_wps_request_fd >= 0) {
        close(m_wps_request_fd);
    }
    if (m_cmdu_server) {
        m_cmdu_server->clear_handlers();
    }
}

bool BackhaulManager::init()
{
    // start() returns only this synchronous result; thread_init() runs later on the worker.
    return m_wps_request_fd >= 0;
}

bool BackhaulManager::thread_init()
{
    // Create UDS address where the server socket will listen for incoming connection requests.
    std::string backhaul_manager_server_uds_path =
        m_beerocks_temp_path + std::string(BEEROCKS_BACKHAUL_UDS);
    m_cmdu_server_uds_address =
        beerocks::net::UdsAddress::create_instance(backhaul_manager_server_uds_path);
    LOG_IF(!m_cmdu_server_uds_address, FATAL)
        << "Unable to create UDS server address for backhaul manager!";

    // Create server to exchange CMDU messages with clients connected through a UDS socket
    m_cmdu_server =
        beerocks::CmduServerFactory::create_instance(m_cmdu_server_uds_address, m_event_loop);
    LOG_IF(!m_cmdu_server, FATAL) << "Unable to create CMDU server for backhaul manager!";

    beerocks::CmduServer::EventHandlers cmdu_server_handlers{
        .on_client_connected    = nullptr,
        .on_client_disconnected = [&](int fd) { handle_disconnected(fd); },
        .on_cmdu_received =
            [&](int fd, uint32_t iface_index, const sMacAddr &dst_mac, const sMacAddr &src_mac,
                ieee1905_1::CmduMessageRx &cmdu_rx) {
                handle_cmdu(fd, iface_index, dst_mac, src_mac, cmdu_rx);
            },
    };
    m_cmdu_server->set_handlers(cmdu_server_handlers);

    // UCC server must be created if all the three following conditions are met:
    // - Device has been configured to work in certification mode
    // - A valid TCP port has been set
    // - The controller is not running in this device
    bool certification_mode = beerocks::bpl::cfg_get_certification_mode();
    bool local_controller   = beerocks::bpl::cfg_is_master();
    if (certification_mode && (m_ucc_listener_port != 0) && (!local_controller)) {

        LOG(INFO) << "Certification mode enabled (listening on port " << m_ucc_listener_port << ")";

        // Create server to exchange UCC commands and replies with clients connected through the
        // socket
        m_ucc_server =
            beerocks::UccServerFactory::create_instance(m_ucc_listener_port, m_event_loop);
        LOG_IF(!m_ucc_server, FATAL) << "Unable to create UCC server!";
    }

    // Create UDS address where the server socket will listen for incoming connection requests.
    std::string platform_manager_uds_path =
        m_beerocks_temp_path + std::string(BEEROCKS_PLATFORM_UDS);

    // Create CMDU client factory to create CMDU clients connected to CMDU server running in
    // platform manager when requested
    m_platform_manager_cmdu_client_factory =
        std::move(beerocks::create_cmdu_client_factory(platform_manager_uds_path, m_event_loop));
    LOG_IF(!m_platform_manager_cmdu_client_factory, FATAL)
        << "Unable to create CMDU client factory!";

    // Create broker client factory to create broker clients when requested
    std::string broker_uds_path = m_beerocks_temp_path + std::string(BEEROCKS_BROKER_UDS);
    m_broker_client_factory =
        beerocks::btl::create_broker_client_factory(broker_uds_path, m_event_loop);
    LOG_IF(!m_broker_client_factory, FATAL) << "Unable to create broker client factory!";

    // Create timer factory to create instances of timers.
    auto timer_factory = std::make_shared<beerocks::TimerFactoryImpl>();
    LOG_IF(!timer_factory, FATAL) << "Unable to create timer factory!";

    // Create timer manager to help using application timers.
    m_timer_manager = std::make_shared<beerocks::TimerManagerImpl>(timer_factory, m_event_loop);
    LOG_IF(!m_timer_manager, FATAL) << "Unable to create timer manager!";
    // In case of error in one of the steps of this method, we have to undo all the previous steps
    // (like when rolling back a database transaction, where either all steps get executed or none
    // of them gets executed)
    beerocks::Transaction transaction;

    // Create a timer to run internal tasks periodically
    m_tasks_timer = m_timer_manager->add_timer(
        "Agent Tasks", tasks_timer_period, tasks_timer_period,
        [&](int fd, beerocks::EventLoop &loop) {
            // Allow tasks to execute up to 80% of the timer period
            m_task_pool.run_tasks(int(double(tasks_timer_period.count()) * 0.8));
            return true;
        });
    if (m_tasks_timer == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Failed to create the tasks timer";
        return false;
    }
    LOG(DEBUG) << "Tasks timer created with fd = " << m_tasks_timer;
    transaction.add_rollback_action([&]() { m_timer_manager->remove_timer(m_tasks_timer); });

    // Create a timer to run the FSM periodically
    m_fsm_timer =
        m_timer_manager->add_timer("Backhaul Manager FSM", fsm_timer_period, fsm_timer_period,
                                   [&](int fd, beerocks::EventLoop &loop) {
                                       bool continue_processing = false;
                                       do {
                                           if (!backhaul_fsm_main(continue_processing)) {
                                               return false;
                                           }
                                       } while (continue_processing);

                                       return true;
                                   });
    if (m_fsm_timer == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Failed to create the FSM timer";
        return false;
    }
    LOG(DEBUG) << "FSM timer created with fd = " << m_fsm_timer;
    transaction.add_rollback_action([&]() { m_timer_manager->remove_timer(m_fsm_timer); });

    if (!init_fdb_monitor()) {
        LOG(ERROR) << "Failed to initialize FDB monitor";
    }
    transaction.add_rollback_action([&]() { stop_fdb_monitor(); });

    // Create an instance of a broker client connected to the broker server that is running in the
    // transport process
    m_broker_client = m_broker_client_factory->create_instance();
    if (!m_broker_client) {
        LOG(ERROR) << "Failed to create instance of broker client";
        return false;
    }
    transaction.add_rollback_action([&]() { m_broker_client.reset(); });

    beerocks::btl::BrokerClient::EventHandlers broker_client_handlers;
    // Install a CMDU-received event handler for CMDU messages received from the transport process.
    // These messages are actually been sent by a remote process and the broker server running in
    // the transport process just forwards them to the broker client.
    broker_client_handlers.on_cmdu_received = [&](uint32_t iface_index, const sMacAddr &dst_mac,
                                                  const sMacAddr &src_mac,
                                                  ieee1905_1::CmduMessageRx &cmdu_rx) {
        if (handle_wired_autoconfiguration_response(iface_index, cmdu_rx)) {
            return;
        }
        handle_cmdu_from_broker(iface_index, dst_mac, src_mac, cmdu_rx);
    };

    broker_client_handlers.on_duplicate_cmdu_received =
        [&](const beerocks::btl::BrokerClient::DuplicateCmduNotification &notification) {
            handle_duplicate_cmdu_notification(notification);
        };

    // Install a connection-closed event handler.
    // Currently there is no recovery mechanism if connection with broker server gets interrupted
    // (something that happens if the transport process dies). Just log a message and exit
    broker_client_handlers.on_connection_closed = [&]() {
        LOG(ERROR) << "Broker client got disconnected!";
        return false;
    };

    m_broker_client->set_handlers(broker_client_handlers);
    transaction.add_rollback_action([&]() { m_broker_client->clear_handlers(); });

    // Subscribe for the reception of CMDU messages that this process is interested in
    if (!m_broker_client->subscribe(std::set<ieee1905_1::eMessageType>{
            ieee1905_1::eMessageType::ACK_MESSAGE,
            ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE,
            ieee1905_1::eMessageType::BACKHAUL_STEERING_REQUEST_MESSAGE,
            ieee1905_1::eMessageType::CAC_REQUEST_MESSAGE,
            ieee1905_1::eMessageType::CAC_TERMINATION_MESSAGE,
            ieee1905_1::eMessageType::CHANNEL_PREFERENCE_QUERY_MESSAGE,
            ieee1905_1::eMessageType::CHANNEL_SCAN_REQUEST_MESSAGE,
            ieee1905_1::eMessageType::CHANNEL_SELECTION_REQUEST_MESSAGE,
            ieee1905_1::eMessageType::HIGHER_LAYER_DATA_MESSAGE,
            ieee1905_1::eMessageType::HIGHER_LAYER_QUERY_MESSAGE,
            ieee1905_1::eMessageType::TOPOLOGY_DISCOVERY_MESSAGE,
            ieee1905_1::eMessageType::TOPOLOGY_QUERY_MESSAGE,
            ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE,
            ieee1905_1::eMessageType::UNASSOCIATED_STA_LINK_METRICS_QUERY_MESSAGE,
        })) {
        LOG(ERROR) << "Failed subscribing to the Bus";
        return false;
    }

    if (!m_broker_client->subscribe(std::set<beerocks::transport::messages::Type>{
            beerocks::transport::messages::Type::DuplicateCmduNotificationMessage,
        })) {
        LOG(ERROR) << "Failed subscribing to transport duplicate CMDU notifications";
        return false;
    }

    EventLoop::EventHandlers wps_handlers{
        .name = "WPS requests",
        .on_read =
            [this](int fd, EventLoop &loop) {
                uint64_t requests = 0;
                bool accepted;
                {
                    std::lock_guard<std::mutex> lock(m_wps_request_mutex);
                    if (read(fd, &requests, sizeof(requests)) != sizeof(requests)) {
                        return errno == EAGAIN || errno == EINTR;
                    }
                    accepted = m_accept_wps_requests;
                }
                // The queue lock is released before worker code can acquire AMX or AgentDB.
                while (accepted && requests-- > 0) {
                    if (!initiate_wps_pbc_auto()) {
                        LOG(ERROR) << "Accepted WPS request failed during execution";
                    }
                    std::lock_guard<std::mutex> lock(m_wps_request_mutex);
                    accepted = m_accept_wps_requests;
                }
                return true;
            },
        .on_write      = nullptr,
        .on_disconnect = nullptr,
        .on_error      = nullptr,
    };
    if (!m_event_loop->register_handlers(m_wps_request_fd, wps_handlers)) {
        LOG(ERROR) << "Failed registering WPS request handler";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_wps_request_mutex);
        uint64_t stale_requests;
        while (read(m_wps_request_fd, &stale_requests, sizeof(stale_requests)) > 0) {
        }
        m_accept_wps_requests = true;
    }
    transaction.commit();

    LOG(DEBUG) << "started";

    return true;
}

// WPS is the only Agent NBAPI method. Its callback runs on the AMX dispatch thread, but starting
// WPS uses the HAL objects and the state that belong to this thread. So the callback only queues
// the request through an eventfd, this thread runs it from its event loop, and NBAPI gets back
// only whether the request was queued, not whether WPS started.
bool BackhaulManager::enqueue_wps_request()
{
    std::lock_guard<std::mutex> lock(m_wps_request_mutex);
    if (!m_accept_wps_requests) {
        return false;
    }
    uint64_t request = 1;
    ssize_t result;
    do {
        result = write(m_wps_request_fd, &request, sizeof(request));
    } while (result < 0 && errno == EINTR);
    if (result != sizeof(request)) {
        LOG(ERROR) << "Failed queuing WPS request: " << strerror(errno);
        return false;
    }
    return true;
}

void BackhaulManager::before_stop()
{
    std::lock_guard<std::mutex> lock(m_wps_request_mutex);
    const bool was_accepting = m_accept_wps_requests;
    m_accept_wps_requests    = false;
    // Wake the event loop without waiting for the worker while holding AMX.
    uint64_t wakeup = 1;
    if (was_accepting && m_wps_request_fd >= 0) {
        ssize_t result;
        do {
            result = write(m_wps_request_fd, &wakeup, sizeof(wakeup));
        } while (result < 0 && errno == EINTR);
    }
}

void BackhaulManager::on_thread_stop()
{
    before_stop();
    if (m_wps_request_fd >= 0) {
        m_event_loop->remove_handlers(m_wps_request_fd);
    }
    m_topology_task_initialized = false;
    stop_fdb_monitor();

    if (m_agent_fd != beerocks::net::FileDescriptor::invalid_descriptor) {
        m_cmdu_server->disconnect(m_agent_fd);
    }

    // Before the bSTA HALs are reset below.
    stop_owned_dpp_chirp("shutdown");

    while (m_radios_info.size() > 0) {
        auto radio_info = m_radios_info.back();
        if (radio_info) {
            LOG(DEBUG) << "Closing interface " << radio_info->sta_iface << " bwl";

            if (radio_info->sta_wlan_hal) {
                radio_info->sta_wlan_hal.reset();
            }
            clear_radio_handlers(radio_info);
        }
        m_radios_info.pop_back();
    }

    if (m_platform_manager_client) {
        m_platform_manager_client.reset();
    }

    unregister_wan_monitor_handlers();

    if (m_broker_client) {
        m_broker_client->clear_handlers();
        m_broker_client.reset();
    }

    if (!m_timer_manager->remove_timer(m_fsm_timer)) {
        LOG(ERROR) << "Failed to remove fsm timer";
    }

    if (!m_timer_manager->remove_timer(m_tasks_timer)) {
        LOG(ERROR) << "Failed to remove tasks timer";
    }

    LOG(DEBUG) << "stopped";

    return;
}

const char *BackhaulManager::loop_iface_type_to_string(eLoopIfaceType iface_type) const
{
    switch (iface_type) {
    case eLoopIfaceType::WiredCandidate:
        return "wired_candidate";
    case eLoopIfaceType::WirelessEndpoint:
        return "wireless_endpoint";
    case eLoopIfaceType::Unknown:
        return "unknown";
    }

    return "unknown";
}

int BackhaulManager::wireless_loop_preference(beerocks::eFreqType freq_type) const
{
    // Product policy for choosing between multiple wireless backhaul endpoints involved in a
    // duplicate-path condition. Higher value wins.
    switch (freq_type) {
    case beerocks::FREQ_5G:
        return 3;
    case beerocks::FREQ_24G:
        return 2;
    case beerocks::FREQ_6G:
        return 1;
    default:
        return 0;
    }
}

BackhaulManager::sLoopIfaceInfo BackhaulManager::classify_loop_iface(uint32_t iface_index) const
{
    sLoopIfaceInfo iface_info;
    iface_info.iface_index = iface_index;

    // Index 0 is used by transport for local-bus-originated CMDUs and is not a physical ingress
    // interface. Duplicate-loop notifications should normally be network-originated, but keep this
    // guard to avoid misleading iface-name lookups.
    if (iface_index == 0) {
        return iface_info;
    }

    iface_info.iface_name = beerocks::net::network_utils::linux_get_iface_name(iface_index);
    if (iface_info.iface_name.empty()) {
        return iface_info;
    }

    auto db = AgentDB::get();

    for (size_t i = 0; i < db->ethernet.wan_candidates.size(); i++) {
        const auto &candidate = db->ethernet.wan_candidates[i];
        if (candidate.iface_name != iface_info.iface_name) {
            continue;
        }

        iface_info.iface_type            = eLoopIfaceType::WiredCandidate;
        iface_info.wired_candidate_order = i;
        iface_info.selected_backhaul =
            db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired &&
            db->backhaul.selected_iface_name == iface_info.iface_name;
        return iface_info;
    }

    for (const auto &radio_info : m_radios_info) {
        if (!radio_info || radio_info->sta_iface != iface_info.iface_name) {
            continue;
        }

        iface_info.iface_type = eLoopIfaceType::WirelessEndpoint;
        auto radio            = db->radio(radio_info->sta_iface);
        if (!radio) {
            radio = db->radio(radio_info->hostap_iface);
        }
        if (radio) {
            iface_info.wireless_freq_type = radio->wifi_channel.get_freq_type();
        }
        iface_info.selected_backhaul =
            db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless &&
            db->backhaul.selected_iface_name == iface_info.iface_name;
        return iface_info;
    }

    return iface_info;
}

void BackhaulManager::handle_duplicate_cmdu_notification(
    const beerocks::btl::BrokerClient::DuplicateCmduNotification &notification)
{
    const auto first_iface     = classify_loop_iface(notification.first_iface_index);
    const auto duplicate_iface = classify_loop_iface(notification.duplicate_iface_index);

    LOG(WARNING) << "Duplicate 1905 CMDU notification: first_iface_index="
                 << notification.first_iface_index
                 << ", first_iface_name=" << first_iface.iface_name
                 << ", first_iface_type=" << loop_iface_type_to_string(first_iface.iface_type)
                 << ", duplicate_iface_index=" << notification.duplicate_iface_index
                 << ", duplicate_iface_name=" << duplicate_iface.iface_name
                 << ", duplicate_iface_type="
                 << loop_iface_type_to_string(duplicate_iface.iface_type)
                 << ", src=" << notification.src_mac << ", dst=" << notification.dst_mac
                 << ", message_type=" << notification.message_type
                 << ", message_id=" << notification.message_id
                 << ", fragment_id=" << int(notification.fragment_id);

    if (first_iface.iface_type == eLoopIfaceType::Unknown ||
        duplicate_iface.iface_type == eLoopIfaceType::Unknown) {
        LOG(DEBUG) << "Duplicate 1905 CMDU involves an unknown interface. No loop mitigation "
                      "proposal can be made yet.";
        return;
    }

    const sLoopIfaceInfo *keep_iface  = nullptr;
    const sLoopIfaceInfo *block_iface = nullptr;

    // The selected backhaul path is the safest path to keep. If a duplicate path appears, the
    // non-selected path is the first candidate for future blocking.
    if (first_iface.selected_backhaul != duplicate_iface.selected_backhaul) {
        keep_iface  = first_iface.selected_backhaul ? &first_iface : &duplicate_iface;
        block_iface = first_iface.selected_backhaul ? &duplicate_iface : &first_iface;
    } else if (first_iface.iface_type == eLoopIfaceType::WiredCandidate &&
               duplicate_iface.iface_type == eLoopIfaceType::WiredCandidate) {
        // For two wired candidates, preserve configuration/discovery order.
        keep_iface = first_iface.wired_candidate_order <= duplicate_iface.wired_candidate_order
                         ? &first_iface
                         : &duplicate_iface;
        block_iface = keep_iface == &first_iface ? &duplicate_iface : &first_iface;
    } else if (first_iface.iface_type != duplicate_iface.iface_type) {
        auto db = AgentDB::get();

        // If wireless is already the selected backhaul, do not propose breaking it just because an
        // unproven wired path appeared. Otherwise, prefer wired according to backhaul preference.
        if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless) {
            keep_iface = first_iface.iface_type == eLoopIfaceType::WirelessEndpoint
                             ? &first_iface
                             : &duplicate_iface;
        } else {
            keep_iface = first_iface.iface_type == eLoopIfaceType::WiredCandidate
                             ? &first_iface
                             : &duplicate_iface;
        }
        block_iface = keep_iface == &first_iface ? &duplicate_iface : &first_iface;
    } else if (first_iface.iface_type == eLoopIfaceType::WirelessEndpoint &&
               duplicate_iface.iface_type == eLoopIfaceType::WirelessEndpoint) {
        // For two wireless endpoints without a selected winner, use product band preference:
        // 5GHz > 2.4GHz > 6GHz. If both rank the same, keep the first ingress path for stability.
        const auto first_preference = wireless_loop_preference(first_iface.wireless_freq_type);
        const auto duplicate_preference =
            wireless_loop_preference(duplicate_iface.wireless_freq_type);

        keep_iface  = first_preference >= duplicate_preference ? &first_iface : &duplicate_iface;
        block_iface = keep_iface == &first_iface ? &duplicate_iface : &first_iface;
    }

    if (!keep_iface || !block_iface) {
        LOG(DEBUG) << "Duplicate 1905 CMDU classification did not produce a loop mitigation "
                      "proposal.";
        return;
    }

    // This is intentionally a proposal only. The next step is to add the actual blocking operation
    // behind a separate policy switch after field logs confirm the classification is correct.
    LOG(WARNING) << "Loop mitigation proposal (not applied): keep iface=" << keep_iface->iface_name
                 << " type=" << loop_iface_type_to_string(keep_iface->iface_type)
                 << ", block iface=" << block_iface->iface_name
                 << " type=" << loop_iface_type_to_string(block_iface->iface_type);
}

AgentDB::sEthernetPort
BackhaulManager::wired_candidate_with_mac(const AgentDB::sEthernetPort &candidate) const
{
    auto resolved_candidate = candidate;
    if (resolved_candidate.iface_name.empty() ||
        resolved_candidate.mac != beerocks::net::network_utils::ZERO_MAC) {
        return resolved_candidate;
    }

    auto db = AgentDB::get();
    for (const auto &lan_iface : db->ethernet.lan) {
        if (lan_iface.iface_name == resolved_candidate.iface_name &&
            lan_iface.mac != beerocks::net::network_utils::ZERO_MAC) {
            resolved_candidate.mac = lan_iface.mac;
            return resolved_candidate;
        }
    }

    std::string iface_mac;
    if (beerocks::net::network_utils::linux_iface_get_mac(resolved_candidate.iface_name,
                                                          iface_mac)) {
        resolved_candidate.mac = tlvf::mac_from_string(iface_mac);
    } else {
        LOG(WARNING) << "Failed getting MAC address for wired backhaul candidate "
                     << resolved_candidate.iface_name;
    }

    return resolved_candidate;
}

bool BackhaulManager::find_wired_candidate(const std::string &iface_name,
                                           AgentDB::sEthernetPort &candidate) const
{
    if (iface_name.empty()) {
        return false;
    }

    auto db = AgentDB::get();
    auto it = std::find_if(db->ethernet.wan_candidates.begin(), db->ethernet.wan_candidates.end(),
                           [&](const AgentDB::sEthernetPort &wan_candidate) {
                               return wan_candidate.iface_name == iface_name;
                           });
    if (it == db->ethernet.wan_candidates.end()) {
        return false;
    }

    candidate = wired_candidate_with_mac(*it);
    return true;
}

bool BackhaulManager::wired_candidate_is_available(const std::string &iface_name) const
{
    if (iface_name.empty()) {
        return false;
    }

    auto db = AgentDB::get();

    // This is a cheap point-in-time validation used before probing or preferring a wired path.
    // Runtime link updates can be added later through wan_monitor, but the probe only needs to
    // avoid obviously unusable candidates.
    if (!beerocks::net::network_utils::linux_iface_is_up_and_running(iface_name)) {
        return false;
    }

    auto bridge_ifaces =
        beerocks::net::network_utils::linux_get_iface_list_from_bridge(db->bridge.iface_name);
    return std::find(bridge_ifaces.begin(), bridge_ifaces.end(), iface_name) != bridge_ifaces.end();
}

bool BackhaulManager::has_available_wired_candidate() const
{
    auto db = AgentDB::get();
    for (const auto &candidate : db->ethernet.wan_candidates) {
        if (wired_candidate_is_available(candidate.iface_name)) {
            return true;
        }
    }

    return false;
}

std::string BackhaulManager::select_wired_controller_probe_radio_iface() const
{
    auto db = AgentDB::get();

    for (auto preferred_freq : {beerocks::FREQ_24G, beerocks::FREQ_5G, beerocks::FREQ_6G}) {
        for (const auto &radio : db->get_radios_list()) {
            if (!radio || radio->front.iface_name.empty() ||
                radio->wifi_channel.get_freq_type() != preferred_freq) {
                continue;
            }

            return radio->front.iface_name;
        }
    }

    return {};
}

bool BackhaulManager::send_wired_controller_probe_on_candidate(const std::string &wired_iface)
{
    if (!wired_candidate_is_available(wired_iface)) {
        LOG(DEBUG) << "Skipping wired controller probe on " << wired_iface
                   << ": candidate is not currently up and bridged";
        return false;
    }

    auto probe_radio_iface = select_wired_controller_probe_radio_iface();
    if (probe_radio_iface.empty()) {
        LOG(DEBUG) << "Skipping wired controller probe: no supported radio is available";
        return false;
    }

    return send_wired_controller_probe_search(probe_radio_iface, wired_iface);
}

bool BackhaulManager::send_wired_controller_probe_search(const std::string &radio_iface,
                                                         const std::string &wired_iface)
{
    auto db    = AgentDB::get();
    auto radio = db->radio(radio_iface);
    if (!radio) {
        LOG(DEBUG) << "Radio of iface " << radio_iface << " does not exist on the db";
        return false;
    }

    ieee1905_1::tlvAutoconfigFreqBand::eValue freq_band =
        ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_2_4_GHZ;
    if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_24G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_2_4_GHZ;
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_5G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_5_GHZ;
    } else if (radio->wifi_channel.get_freq_type() == beerocks::eFreqType::FREQ_6G) {
        freq_band = ieee1905_1::tlvAutoconfigFreqBand::IEEE_802_11_6_GHZ;
    } else {
        LOG(DEBUG) << "Skipping wired controller probe on unsupported radio freq_type="
                   << int(radio->wifi_channel.get_freq_type()) << ", iface=" << radio_iface;
        return false;
    }

    if (!cmdu_tx.create(0, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_SEARCH_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type AP_AUTOCONFIGURATION_SEARCH_MESSAGE has failed";
        return false;
    }

    auto tlv_al_mac_address = cmdu_tx.addClass<ieee1905_1::tlvAlMacAddress>();
    if (!tlv_al_mac_address) {
        LOG(ERROR) << "addClass ieee1905_1::tlvAlMacAddress failed";
        return false;
    }
    tlv_al_mac_address->mac() = db->bridge.mac;

    auto tlv_searched_role = cmdu_tx.addClass<ieee1905_1::tlvSearchedRole>();
    if (!tlv_searched_role) {
        LOG(ERROR) << "addClass ieee1905_1::tlvSearchedRole failed";
        return false;
    }
    tlv_searched_role->value() = ieee1905_1::tlvSearchedRole::REGISTRAR;

    auto tlv_autoconfig_freq_band = cmdu_tx.addClass<ieee1905_1::tlvAutoconfigFreqBand>();
    if (!tlv_autoconfig_freq_band) {
        LOG(ERROR) << "addClass ieee1905_1::tlvAutoconfigFreqBand failed";
        return false;
    }
    tlv_autoconfig_freq_band->value() = freq_band;

    auto tlv_supported_service = cmdu_tx.addClass<wfa_map::tlvSupportedService>();
    if (!tlv_supported_service) {
        LOG(ERROR) << "addClass wfa_map::tlvSupportedService failed";
        return false;
    }

    const uint8_t supported_services_count = db->device_conf.certification_mode ? 1 : 2;
    if (!tlv_supported_service->alloc_supported_service_list(supported_services_count)) {
        LOG(ERROR) << "alloc_supported_service_list failed";
        return false;
    }

    for (int service_id = 0; service_id < tlv_supported_service->supported_service_list_length();
         service_id++) {
        auto supported_service = tlv_supported_service->supported_service_list(service_id);
        if (!std::get<0>(supported_service)) {
            LOG(ERROR) << "Invalid tlvSupportedService";
            return false;
        }

        std::get<1>(supported_service) =
            service_id == 0 ? wfa_map::tlvSupportedService::eSupportedService::MULTI_AP_AGENT
                            : wfa_map::tlvSupportedService::eSupportedService::EM_AP_AGENT;
    }

    auto tlv_searched_service = cmdu_tx.addClass<wfa_map::tlvSearchedService>();
    if (!tlv_searched_service) {
        LOG(ERROR) << "addClass wfa_map::tlvSearchedService failed";
        return false;
    }
    if (!tlv_searched_service->alloc_searched_service_list()) {
        LOG(ERROR) << "alloc_searched_service_list failed";
        return false;
    }

    auto searched_service = tlv_searched_service->searched_service_list(0);
    if (!std::get<0>(searched_service)) {
        LOG(ERROR) << "Failed accessing searched_service_list";
        return false;
    }
    std::get<1>(searched_service) =
        wfa_map::tlvSearchedService::eSearchedService::MULTI_AP_CONTROLLER;

    const bool include_profile_tlv =
        (db->device_conf.multi_ap_profile >
         wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1) ||
        db->device_conf.is_multiap_profile_1_as_of_r4;
    if (include_profile_tlv) {
        auto tlv_profile2_multi_ap_profile = cmdu_tx.addClass<wfa_map::tlvProfile2MultiApProfile>();
        if (!tlv_profile2_multi_ap_profile) {
            LOG(ERROR) << "addClass wfa_map::tlvProfile2MultiApProfile failed";
            return false;
        }
        tlv_profile2_multi_ap_profile->profile() = db->device_conf.multi_ap_profile;
    }

    LOG(DEBUG) << "Sending wired controller probe AP-Autoconfiguration Search, radio_iface="
               << radio_iface << ", wired_iface=" << wired_iface
               << ", bridge_mac=" << db->bridge.mac
               << ", multi_ap_profile=" << db->device_conf.multi_ap_profile
               << (include_profile_tlv ? " with Profile TLV" : " without Profile TLV");

    // This probe is intentionally sent through the broker/transport only to discover whether the
    // controller is reachable on one of the wired candidates. A response restarts BackhaulManager
    // into the regular wired onboarding flow; this probe does not complete onboarding by itself.
    return send_cmdu_to_broker(cmdu_tx, beerocks::net::network_utils::MULTICAST_1905_MAC_ADDR,
                               db->bridge.mac, wired_iface,
                               beerocks::transport::messages::CmduTxMessage::IF_TYPE_NET);
}

void BackhaulManager::maybe_send_wired_controller_probe()
{
    auto db = AgentDB::get();

    if (db->device_conf.management_mode == BPL_MGMT_MODE_MULTIAP_CONTROLLER ||
        db->backhaul.connection_type != AgentDB::sBackhaul::eConnectionType::Wireless) {
        return;
    }

    auto now = std::chrono::steady_clock::now();
    if (now < m_next_wired_controller_probe_time) {
        return;
    }
    m_next_wired_controller_probe_time = now + wired_controller_probe_interval;

    std::vector<std::string> available_wired_candidates;
    for (const auto &candidate : db->ethernet.wan_candidates) {
        if (wired_candidate_is_available(candidate.iface_name)) {
            available_wired_candidates.push_back(candidate.iface_name);
        }
    }

    if (available_wired_candidates.empty()) {
        LOG(DEBUG) << "Skipping wired controller probe: no wired candidate is currently up and "
                      "bridged";
        return;
    }

    if (m_next_wired_controller_probe_candidate_index >= available_wired_candidates.size()) {
        m_next_wired_controller_probe_candidate_index = 0;
    }

    const auto &wired_iface =
        available_wired_candidates[m_next_wired_controller_probe_candidate_index];
    m_next_wired_controller_probe_candidate_index =
        (m_next_wired_controller_probe_candidate_index + 1) % available_wired_candidates.size();

    send_wired_controller_probe_on_candidate(wired_iface);
}

bool BackhaulManager::register_wan_monitor_handlers()
{
    const auto wan_monitor_fd = wan_mon.get_netlink_fd();
    if (wan_monitor_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Cannot register wan_monitor handlers: invalid netlink fd";
        return false;
    }

    if (m_wan_monitor_fd == wan_monitor_fd) {
        return true;
    }

    unregister_wan_monitor_handlers();

    beerocks::EventLoop::EventHandlers wan_monitor_handlers{
        .name     = "wan_monitor",
        .on_read  = [this](int fd,
                          beerocks::EventLoop &loop) { return handle_wan_monitor_events(); },
        .on_write = nullptr,
        .on_disconnect =
            [this](int fd, beerocks::EventLoop &loop) {
                LOG(ERROR) << "wan_monitor disconnected on fd " << fd;
                m_wan_monitor_fd = beerocks::net::FileDescriptor::invalid_descriptor;
                return false;
            },
        .on_error =
            [this](int fd, beerocks::EventLoop &loop) {
                LOG(ERROR) << "wan_monitor error on fd " << fd;
                m_wan_monitor_fd = beerocks::net::FileDescriptor::invalid_descriptor;
                return false;
            },
    };

    if (!m_event_loop->register_handlers(wan_monitor_fd, wan_monitor_handlers)) {
        LOG(ERROR) << "Unable to register wan_monitor handlers for fd " << wan_monitor_fd;
        return false;
    }

    m_wan_monitor_fd = wan_monitor_fd;
    LOG(DEBUG) << "wan_monitor handlers registered on fd " << m_wan_monitor_fd;

    return true;
}

void BackhaulManager::unregister_wan_monitor_handlers()
{
    if (m_wan_monitor_fd == beerocks::net::FileDescriptor::invalid_descriptor || !m_event_loop) {
        return;
    }

    if (!m_event_loop->remove_handlers(m_wan_monitor_fd)) {
        LOG(ERROR) << "Failed to remove wan_monitor handlers for fd " << m_wan_monitor_fd;
    }
    m_wan_monitor_fd = beerocks::net::FileDescriptor::invalid_descriptor;
}

bool BackhaulManager::handle_wan_monitor_events()
{
    std::vector<wan_monitor::LinkEvent> events;
    if (!wan_mon.process(events)) {
        LOG(ERROR) << "wan_monitor.process() failed";
        return true;
    }

    for (const auto &event : events) {
        handle_wan_monitor_event(event);
    }

    return true;
}

void BackhaulManager::handle_wan_monitor_event(const wan_monitor::LinkEvent &event)
{
    auto it = m_backhaul_wire_interfaces.find(event.iface_name);
    if (it == m_backhaul_wire_interfaces.end()) {
        LOG(DEBUG) << "Ignoring wan_monitor event for unknown wired candidate " << event.iface_name;
        return;
    }

    auto db                   = AgentDB::get();
    it->second.up_and_running = event.link_state == wan_monitor::ELinkState::eUp;

    auto bridge_ifaces =
        beerocks::net::network_utils::linux_get_iface_list_from_bridge(db->bridge.iface_name);
    it->second.bridge_member = std::find(bridge_ifaces.begin(), bridge_ifaces.end(),
                                         event.iface_name) != bridge_ifaces.end();

    LOG(DEBUG) << "Wired backhaul candidate iface=" << event.iface_name
               << " link_state=" << int(event.link_state)
               << ", bridge_member=" << int(it->second.bridge_member);

    if (event.link_state != wan_monitor::ELinkState::eUp ||
        db->device_conf.management_mode == BPL_MGMT_MODE_MULTIAP_CONTROLLER ||
        db->backhaul.connection_type != AgentDB::sBackhaul::eConnectionType::Wireless) {
        return;
    }

    LOG(INFO) << "Wired backhaul candidate iface=" << event.iface_name
              << " is up, sending immediate wired controller probe";

    if (send_wired_controller_probe_on_candidate(event.iface_name)) {
        m_next_wired_controller_probe_time =
            std::chrono::steady_clock::now() + wired_controller_probe_interval;
    }
}

bool BackhaulManager::remove_wireless_backhaul_ifaces_from_bridge()
{
    auto db      = AgentDB::get();
    bool success = true;

    for (const auto &radio_info : m_radios_info) {
        if (!radio_info || radio_info->sta_iface.empty()) {
            continue;
        }

        const auto &iface_name = radio_info->sta_iface;
        const auto &bridge     = db->bridge.iface_name;
        if (beerocks::net::network_utils::linux_iface_get_host_bridge(iface_name) != bridge) {
            continue;
        }

        LOG(INFO) << "Removing wireless backhaul iface " << iface_name << " from bridge " << bridge
                  << " before switching to wired backhaul";

        if (!beerocks::net::network_utils::linux_remove_iface_from_bridge(bridge, iface_name)) {
            LOG(ERROR) << "Failed to remove wireless backhaul iface " << iface_name
                       << " from bridge " << bridge;
            success = false;
        }
    }

    return success;
}

bool BackhaulManager::handle_wired_controller_detected(uint32_t iface_index)
{
    // Transport uses index 0 for local-bus-originated messages. A real wired controller response
    // must have a network ingress interface.
    if (iface_index == 0) {
        return false;
    }

    auto db         = AgentDB::get();
    auto iface_name = beerocks::net::network_utils::linux_get_iface_name(iface_index);
    if (iface_name.empty()) {
        LOG(WARNING) << "Controller detected on unknown interface index " << iface_index;
        return false;
    }

    auto iface_info = classify_loop_iface(iface_index);
    if (iface_info.iface_type == eLoopIfaceType::WirelessEndpoint) {
        if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
            LOG(INFO) << "Controller AP-Autoconfiguration Response received on wireless "
                         "backhaul iface "
                      << iface_name
                      << " while selected wired backhaul iface=" << db->backhaul.selected_iface_name
                      << ". Correcting active backhaul type to wireless.";

            db->backhaul.connection_type     = AgentDB::sBackhaul::eConnectionType::Wireless;
            db->backhaul.selected_iface_name = iface_name;

            if (auto iface_hal = get_wireless_hal(iface_name)) {
                db->backhaul.backhaul_bssid = tlvf::mac_from_string(iface_hal->get_bssid());
            }
        } else {
            LOG(DEBUG) << "Controller AP-Autoconfiguration Response received on wireless "
                          "backhaul iface "
                       << iface_name;
        }

        return false;
    }

    AgentDB::sEthernetPort candidate;
    if (!find_wired_candidate(iface_name, candidate)) {
        LOG(WARNING) << "Controller detected on non-candidate interface " << iface_name
                     << " (iface_index=" << iface_index
                     << "). Ignoring because it is not in the wired backhaul candidate list.";
        return false;
    }

    if (!wired_candidate_is_available(iface_name)) {
        LOG(DEBUG) << "Ignoring AP-Autoconfiguration Response on wired candidate " << iface_name
                   << ": candidate is no longer up and bridged";
        return false;
    }

    if (!remove_wireless_backhaul_ifaces_from_bridge()) {
        LOG(ERROR) << "Refusing wired backhaul switch on iface " << iface_name
                   << " because a wireless backhaul iface could not be removed from bridge";
        return false;
    }

    if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired) {
        if (db->backhaul.selected_iface_name == iface_name) {
            LOG(DEBUG) << "Controller AP-Autoconfiguration Response received on selected wired "
                          "backhaul iface "
                       << iface_name;
            return true;
        }

        LOG(INFO) << "Updating selected wired backhaul iface from "
                  << db->backhaul.selected_iface_name << " to " << iface_name
                  << " based on AP-Autoconfiguration Response";

        // The response tells us which candidate actually carries controller traffic. Keep the
        // current wired session, but correct the DB metadata so status/logs reflect the real port.
        db->ethernet.wan                  = std::move(candidate);
        db->backhaul.selected_iface_name  = iface_name;
        m_preferred_wired_candidate_iface = std::move(iface_name);
        return true;
    }

    if (FSM_IS_IN_STATE(RESTART) && m_preferred_wired_candidate_iface == iface_name) {
        LOG(DEBUG) << "Ignoring duplicate wired controller detection on candidate " << iface_name;
        return true;
    }

    LOG(INFO) << "Controller AP-Autoconfiguration Response received on wired candidate "
              << iface_name << ". Restarting backhaul manager for wired onboarding.";

    // The response proves that the controller is reachable through this wired candidate. Clear the
    // previous wired-failure guard and remember the responding interface so ENABLED selects it on
    // the next pass instead of falling back to the first configured candidate.
    m_skip_wired_backhaul              = false;
    m_teardown_fronthaul_on_disconnect = false;
    m_preferred_wired_candidate_iface  = std::move(iface_name);
    db->ethernet.wan                   = std::move(candidate);

    if (!FSM_IS_IN_STATE(RESTART)) {
        FSM_MOVE_STATE(RESTART);
    }

    return true;
}

bool BackhaulManager::handle_wired_autoconfiguration_response(uint32_t iface_index,
                                                              ieee1905_1::CmduMessageRx &cmdu_rx)
{
    if (cmdu_rx.getMessageType() !=
        ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE) {
        return false;
    }

    return handle_wired_controller_detected(iface_index);
}

bool BackhaulManager::init_fdb_monitor()
{
    if (m_fdb_monitor_fd != beerocks::net::FileDescriptor::invalid_descriptor) {
        return true;
    }

    if (!m_fdb_monitor.initialize()) {
        return false;
    }

    m_fdb_monitor_fd = m_fdb_monitor.get_netlink_fd();
    if (m_fdb_monitor_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "FDB monitor returned invalid netlink fd";
        m_fdb_monitor.stop();
        return false;
    }

    beerocks::EventLoop::EventHandlers handlers{
        .name = "fdb_monitor",
        .on_read =
            [&](int fd, EventLoop &loop) {
                if (!handle_fdb_monitor()) {
                    LOG(ERROR) << "handle_fdb_monitor failed";
                    return false;
                }
                return true;
            },
        .on_write = nullptr,
        .on_disconnect =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "FDB monitor disconnected";
                stop_fdb_monitor();
                return false;
            },
        .on_error =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "FDB monitor error";
                stop_fdb_monitor();
                return false;
            },
    };

    if (!m_event_loop->register_handlers(m_fdb_monitor_fd, handlers)) {
        LOG(ERROR) << "Unable to register handlers for FDB monitor";
        stop_fdb_monitor();
        return false;
    }

    LOG(DEBUG) << "FDB monitor started with fd = " << m_fdb_monitor_fd;
    return true;
}

void BackhaulManager::stop_fdb_monitor()
{
    if (m_fdb_monitor_fd != beerocks::net::FileDescriptor::invalid_descriptor) {
        m_event_loop->remove_handlers(m_fdb_monitor_fd);
        m_fdb_monitor_fd = beerocks::net::FileDescriptor::invalid_descriptor;
    }

    m_fdb_monitor.stop();
}

bool BackhaulManager::handle_fdb_monitor()
{
    if (m_fdb_monitor.process() != fdb_monitor::EEvent::eFdbChanged) {
        return true;
    }

    if (!m_topology_task_initialized) {
        return true;
    }

    m_task_pool.send_event(eTaskType::TOPOLOGY, TopologyTask::eEvent::FDB_CHANGED);
    return true;
}

bool BackhaulManager::send_cmdu(int fd, ieee1905_1::CmduMessageTx &cmdu_tx)
{
    return m_cmdu_server->send_cmdu(fd, cmdu_tx);
}

bool BackhaulManager::forward_cmdu_to_uds(int fd, uint32_t iface_index, const sMacAddr &dst_mac,
                                          const sMacAddr &src_mac,
                                          ieee1905_1::CmduMessageRx &cmdu_rx)
{
    return m_cmdu_server->forward_cmdu(fd, iface_index, dst_mac, src_mac, cmdu_rx);
}

bool BackhaulManager::send_cmdu_to_broker(
    ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &dst_mac, const sMacAddr &src_mac,
    const std::string &iface_name,
    beerocks::transport::messages::CmduTxMessage::InterfaceType iface_type)
{
    if (!m_broker_client) {
        LOG(ERROR) << "Unable to send CMDU to broker server";
        return false;
    }

    uint32_t iface_index = 0;
    if (!iface_name.empty()) {
        iface_index = if_nametoindex(iface_name.c_str());
    }

    if (dst_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Dropping CMDU type=0x" << std::hex << int(cmdu_tx.getMessageType())
                     << std::dec << " on iface=" << iface_name
                     << ": destination MAC address is empty";
        return false;
    }

    if (src_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Dropping CMDU type=0x" << std::hex << int(cmdu_tx.getMessageType())
                     << std::dec << " on iface=" << iface_name << ": source MAC address is empty";
        return false;
    }

    return m_broker_client->send_cmdu(cmdu_tx, dst_mac, src_mac, iface_index, iface_type);
}

bool BackhaulManager::send_ack_to_controller(ieee1905_1::CmduMessageTx &cmdu_tx, uint32_t mid)
{
    // build ACK message CMDU
    auto cmdu_tx_header = cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE);
    if (!cmdu_tx_header) {
        LOG(ERROR) << "Failed to create ieee1905_1::eMessageType::ACK_MESSAGE";
        return false;
    }

    auto db = AgentDB::get();

    LOG(DEBUG) << "Sending ACK message to the controller, mid=" << std::hex << mid;
    bool ret = send_cmdu_to_broker(cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);
    return ret;
}

bool BackhaulManager::forward_cmdu_to_broker(ieee1905_1::CmduMessageRx &cmdu_rx,
                                             const sMacAddr &dst_mac, const sMacAddr &src_mac,
                                             const std::string &iface_name)
{
    if (!m_broker_client) {
        LOG(ERROR) << "Unable to forward CMDU to broker server";
        return false;
    }

    uint32_t iface_index = 0;
    if (!iface_name.empty()) {
        iface_index = if_nametoindex(iface_name.c_str());
    }

    if (dst_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Dropping forwarded CMDU type=0x" << std::hex
                     << int(cmdu_rx.getMessageType()) << std::dec << " on iface=" << iface_name
                     << ": destination MAC address is empty";
        return false;
    }

    if (src_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Dropping forwarded CMDU type=0x" << std::hex
                     << int(cmdu_rx.getMessageType()) << std::dec << " on iface=" << iface_name
                     << ": source MAC address is empty";
        return false;
    }

    return m_broker_client->forward_cmdu(cmdu_rx, dst_mac, src_mac, iface_index);
}

void BackhaulManager::handle_disconnected(int fd)
{
    if (m_agent_fd != fd) {
        LOG(INFO) << "Unkown socket disconnected, fd=" << fd;
        return;
    }

    LOG(INFO) << "Agent socket disconnected";

    if (!(FSM_IS_IN_STATE(OPERATIONAL) || FSM_IS_IN_STATE(CONNECTED))) {
        // Before the bSTA HALs are reset below.
        stop_owned_dpp_chirp("agent-disconnected");
    }

    for (auto radio_info : m_radios_info) {

        if (!(FSM_IS_IN_STATE(OPERATIONAL) || FSM_IS_IN_STATE(CONNECTED))) {
            if (radio_info->sta_wlan_hal) {
                LOG(INFO) << "dereferencing sta_wlan_hal";
                radio_info->sta_wlan_hal.reset();
            }
            clear_radio_handlers(radio_info);

            if (!m_agent_ucc_listener) {
                LOG(INFO) << "sending platform_notify: Agent disconnected";
                platform_notify_error(bpl::eErrorCode::BH_SLAVE_SOCKET_DISCONNECTED,
                                      "Agent socket disconnected");
            }
            if (m_eFSMState > EState::WAIT_ENABLE) {
                FSM_MOVE_STATE(RESTART);
            }
        }
    }
    return;
}

bool BackhaulManager::handle_cmdu(int fd, uint32_t iface_index, const sMacAddr &dst_mac,
                                  const sMacAddr &src_mac, ieee1905_1::CmduMessageRx &cmdu_rx)
{
    // Check for local handling
    if (dst_mac == beerocks::net::network_utils::ZERO_MAC) {
        if (cmdu_rx.getMessageType() == ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE) {
            return handle_slave_backhaul_message(fd, cmdu_rx);
        } else {
            return handle_slave_1905_1_message(cmdu_rx, iface_index, dst_mac, src_mac);
        }
    }

    // Forward the data (cmdu) to bus
    // LOG(DEBUG) << "forwarding slave->master message, controller_bridge_mac="
    //            << (db->controller_info.bridge_mac);

    auto db = AgentDB::get();
    return forward_cmdu_to_broker(cmdu_rx, dst_mac, db->bridge.mac);
}

bool BackhaulManager::handle_cmdu_from_broker(uint32_t iface_index, const sMacAddr &dst_mac,
                                              const sMacAddr &src_mac,
                                              ieee1905_1::CmduMessageRx &cmdu_rx)
{
    const auto bridge_mac = AgentDB::get()->bridge.mac;

    // Filter messages which are not destined to this agent
    if (dst_mac != beerocks::net::network_utils::MULTICAST_1905_MAC_ADDR && dst_mac != bridge_mac) {
        LOG(DEBUG) << "handle_cmdu() - dropping msg, dst_mac=" << dst_mac
                   << ", local_bridge_mac=" << bridge_mac;
        return true;
    }

    // TODO: Add optimization of PID filtering for cases like the following:
    // 1. If VS message was sent by Controllers local agent to the controller, it is looped back.
    // 2. If IRE is sending message to the Controller of the Controller, it will be received in
    //    Controllers backhaul manager as well, and should ignored.

    // Handle the CMDU message. If the message was processed locally
    // (by the Backhaul Manager), this function will return 'true'.
    // Otherwise, it should be forwarded to the slaves.

    // the destination slave is used to forward the cmdu
    // only to the desired slave.
    // handle_1905_1_message has the opportunity to set it
    // to a specific slave. In this case the cmdu is forward only
    // to this slave. when dest_slave is left as invalid_descriptor
    // the cmdu is forwarded to all slaves
    if (handle_1905_1_message(cmdu_rx, iface_index, dst_mac, src_mac)) {
        //function returns true if message doesn't need to be forwarded
        return true;
    }

    ////////// If got here, message needs to be forwarded //////////

    if (m_agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(INFO) << "No slave sockets, cmdu will not be forwarded.";
        return true;
    }
    if (!forward_cmdu_to_uds(m_agent_fd, iface_index, dst_mac, src_mac, cmdu_rx)) {
        LOG(ERROR) << "forward_cmdu_to_uds() failed - fd=" << m_agent_fd;
    }

    return true;
}

void BackhaulManager::platform_notify_error(bpl::eErrorCode code, const std::string &error_data)
{
    if (!m_platform_manager_client) {
        LOG(ERROR) << "Not connected to Platform Manager!";
        return;
    }

    auto error =
        message_com::create_vs_message<beerocks_message::cACTION_PLATFORM_ERROR_NOTIFICATION>(
            cmdu_tx);

    if (error == nullptr) {
        LOG(ERROR) << "Failed building message!";
        return;
    }

    error->code() = uint32_t(code);

    string_utils::copy_string(error->data(0), error_data.c_str(),
                              message::PLATFORM_ERROR_DATA_SIZE);

    LOG(ERROR) << "platform_notify_error: " << error_data;

    // Send the message
    m_platform_manager_client->send_cmdu(cmdu_tx);
}

bool BackhaulManager::handle_backhaul_connect()
{
    // This flag applies to the current Backhaul Manager connection attempt. A connected link
    // completes that attempt, but does not prove Controller recovery. ControllerConnectivityTask
    // keeps its own absolute recovery deadline and sends an authoritative disconnect command if
    // Controller discovery does not succeed before that deadline.
    m_teardown_fronthaul_on_disconnect = false;

    // Build the notification message
    auto notification =
        message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_CONNECTED_NOTIFICATION>(
            cmdu_tx);

    if (!notification) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    auto db = AgentDB::get();

    LOG_IF(!db->device_conf.local_controller && db->backhaul.selected_iface_name.empty(), FATAL)
        << "selected_iface_name is empty";

    // Update the backhaul BSSID on the AgentDB and detach from any sta_bwl not used for
    // by wireless connection:

    // Initialize backhaul bssid to empty in case in the connected type is wired. If it is not,
    // will be overriden in the loop below.
    db->backhaul.backhaul_bssid = {};

    for (auto &radio_info : m_radios_info) {
        if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless &&
            radio_info->sta_iface == db->backhaul.selected_iface_name) {
            LOG_IF(!radio_info->sta_wlan_hal, FATAL) << "selected sta_hal is nullptr";
            db->backhaul.backhaul_bssid =
                tlvf::mac_from_string(radio_info->sta_wlan_hal->get_bssid());

            if (!radio_info->sta_wlan_hal->unique_file_descriptors() &&
                radio_info->sta_hal_ext_events.empty()) {
                // previous iteration destroyed the sta_wlan_hal instances that are unused
                // if the FDs were registered with another sta_wlan_hal, re-register now

                // Internal Events FD is unique and registered during WPA_ATTACH state

                // External events
                int ext_event_fd_max = -1;
                auto candidate_fds   = radio_info->sta_wlan_hal->get_ext_events_fds();
                std::vector<int> registered_fds;
                LOG(INFO) << "sta_hal_ext_events " << &(radio_info->sta_hal_ext_events);
                if (candidate_fds.empty()) {
                    LOG(WARNING) << "This instance [" << radio_info->sta_iface
                                 << "] of sta_wlan_hal should expose FDs";
                    ext_event_fd_max = 0;
                } else {
                    beerocks::EventLoop::EventHandlers ext_events_handlers{
                        .name = "sta_hal_ext_events",
                        .on_read =
                            [radio_info](int fd, EventLoop &loop) {
                                if (!radio_info->sta_wlan_hal->process_ext_events(fd)) {
                                    LOG(ERROR) << "process_ext_events(" << fd << ") failed!";
                                    return false;
                                }
                                return true;
                            },
                        .on_write = nullptr,
                        .on_disconnect =
                            [radio_info](int fd, EventLoop &loop) {
                                LOG(ERROR) << "sta_hal_ext_events disconnected! on fd " << fd;
                                auto it = std::find(radio_info->sta_hal_ext_events.begin(),
                                                    radio_info->sta_hal_ext_events.end(), fd);
                                if (it != radio_info->sta_hal_ext_events.end()) {
                                    *it = beerocks::net::FileDescriptor::invalid_descriptor;
                                }
                                return false;
                            },
                        .on_error =
                            [radio_info](int fd, EventLoop &loop) {
                                LOG(ERROR) << "sta_hal_ext_events error! on fd " << fd;
                                auto it = std::find(radio_info->sta_hal_ext_events.begin(),
                                                    radio_info->sta_hal_ext_events.end(), fd);
                                if (it != radio_info->sta_hal_ext_events.end()) {
                                    *it = beerocks::net::FileDescriptor::invalid_descriptor;
                                }
                                return false;
                            },
                    };
                    for (auto &ext_event_fd : candidate_fds) {
                        if (ext_event_fd >= 0) {
                            if (!m_event_loop->register_handlers(ext_event_fd,
                                                                 ext_events_handlers)) {
                                LOG(ERROR) << "Unable to register handlers for external event fd "
                                           << ext_event_fd;
                                for (auto registered_fd : registered_fds) {
                                    m_event_loop->remove_handlers(registered_fd);
                                }
                                return false;
                            } else if (ext_event_fd < 0) {
                                ext_event_fd = beerocks::net::FileDescriptor::invalid_descriptor;
                            }
                            registered_fds.push_back(ext_event_fd);
                            LOG(DEBUG) << "External events queue with fd = " << ext_event_fd;
                        }
                        ext_event_fd_max = std::max(ext_event_fd_max, ext_event_fd);
                    }
                }
                if (ext_event_fd_max < 0) {
                    LOG(ERROR) << "Invalid external event file descriptors: " << ext_event_fd_max;
                    return false;
                    // beerocks_agent will not receive ACTION_BACKHAUL_CONNECTED_NOTIFICATION
                }
                radio_info->sta_hal_ext_events = std::move(candidate_fds);
            }
        }
    }

    // Send the message. On failure, let the CONNECTED state retry so the Agent, which waits for
    // this notification without a timeout, is not left waiting.
    if (!send_cmdu(m_agent_fd, cmdu_tx)) {
        LOG(ERROR) << "Failed sending ACTION_BACKHAUL_CONNECTED_NOTIFICATION";
        return false;
    }

    return true;
}

bool BackhaulManager::handle_backhaul_disconnect()
{
    m_topology_task_initialized = false;

    auto notification = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_DISCONNECTED_NOTIFICATION>(cmdu_tx);
    if (!notification) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    notification->stopped() =
        static_cast<uint8_t>(configuration_stop_on_failure_attempts && !stop_on_failure_attempts);
    notification->teardown_fronthaul() = static_cast<uint8_t>(m_teardown_fronthaul_on_disconnect);

    LOG(DEBUG) << "Sending DISCONNECTED notification, teardown_fronthaul="
               << m_teardown_fronthaul_on_disconnect;
    send_cmdu(m_agent_fd, cmdu_tx);
    m_teardown_fronthaul_on_disconnect = false;
    return true;
}

#if defined(USE_PRPLMESH_WHM)
namespace {
struct PrivateKeyCopy {
    std::string value;
    ~PrivateKeyCopy()
    {
        if (!value.empty())
            OPENSSL_cleanse(&value[0], value.size());
    }
};
} // namespace
#endif // USE_PRPLMESH_WHM

void BackhaulManager::prepare_dpp_enrollee()
{
#if defined(USE_PRPLMESH_WHM)
    auto db = AgentDB::get();
    // No Agent policy switch: only a wireless Agent (not the gateway) prepares, and only for a
    // bSTA whose operator-owned EndPoint DPP intent is Enable=1 and Role=Enrollee (see below).
    const bool onboarding_off =
        db->device_conf.local_gw || m_is_in_reset_state ||
        db->backhaul.connection_type != AgentDB::sBackhaul::eConnectionType::Wireless;
    if (onboarding_off || m_dpp_key_io_disabled) {
        if (onboarding_off) {
            stop_owned_dpp_chirp("onboarding-off");
        }
        m_dpp_agent_unconfigured = false;
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < m_dpp_next_check)
        return;
    // WAIT_WPS runs every 500ms; avoid hammering the DM on every FSM tick.
    m_dpp_next_check             = now + std::chrono::seconds(2);
    m_dpp_agent_unconfigured     = false;
    std::set<std::string> ifaces = slave_sta_ifaces;
    for (const auto &info : m_radios_info) {
        if (!info->sta_iface.empty())
            ifaces.insert(info->sta_iface);
    }
    if (ifaces.empty())
        return;

    std::map<std::string, std::shared_ptr<sRadioInfo>> radios;
    for (const auto &iface : ifaces) {
        for (const auto &info : m_radios_info) {
            if (info->sta_iface == iface) {
                // Duplicate or missing bSTA cannot prove the agent is clean.
                if (radios.count(iface))
                    return;
                radios.emplace(iface, info);
            }
        }
        if (!radios.count(iface) || !radios[iface]->sta_wlan_hal ||
            radios[iface]->sta_wlan_hal->get_state() != bwl::HALState::Operational)
            return;
    }
    auto unconfigured = [&]() {
        for (const auto &radio : radios) {
            bool configured = false;
            if (!radio.second->sta_wlan_hal->dpp_has_enabled_profile(configured) || configured)
                return false;
        }
        return true;
    };
    if (!unconfigured())
        return;
    m_dpp_agent_unconfigured = true;
    for (const auto &radio_info : radios) {
        const auto &iface = radio_info.first;
        const auto &info  = radio_info.second;
        auto radio        = db->radio(iface);
        if (!radio || radio->back.iface_name != iface || !info->dpp_attachment_generation)
            continue;
        const auto channels = dpp_enrollee::select_bootstrap_channel_list(
            radio->wifi_channel.get_freq_type(),
            dpp_enrollee::make_channel_dfs_map(radio->channels_list));
        auto &cache            = m_dpp_bootstraps[iface];
        const bool reattached  = cache.generation != info->dpp_attachment_generation;
        const auto previous_id = cache.id;
        const bool list_changed =
            cache.observe_attachment(info->dpp_attachment_generation, channels.chan_list);
        if (reattached || list_changed) {
            cache.next_validate = now;
        }
        if (list_changed) {
            cache.retry_after = {};
            LOG(INFO) << "DPP bootstrap channel list iface=" << iface
                      << " chan=" << (channels.chan_list.empty() ? "none" : channels.chan_list)
                      << " count=" << channels.channel_count << " reason=" << channels.reason;
            if (previous_id) {
                LOG(INFO) << "DPP bootstrap STALE iface=" << iface << " id=" << previous_id
                          << " reason=channel-policy-changed";
            }
        }
        bwl::sta_dpp::sPreparationState state;
        auto read_state = [&]() { return info->sta_wlan_hal->dpp_read_preparation_state(state); };
        auto enrollee   = [&]() {
            return state.endpoint_enabled && state.dpp_enabled && state.role == "Enrollee";
        };
        auto ready = [&]() { return read_state() && enrollee(); };
        if (cache.id) {
            // Unknown readiness is not proof of loss. Revoked intent pauses preparation;
            // on restore validate the owned handle rather than allocating unconditionally.
            if (!read_state())
                continue;
            if (!enrollee()) {
                // Read, not an RPC failure: the operator revoked the intent.
                if (owned_dpp_chirp_iface() == iface) {
                    stop_owned_dpp_chirp("intent-revoked");
                }
                cache.validation_required = true;
                cache.next_validate       = now;
                continue;
            }
            if (now < cache.next_validate)
                continue;
            std::string reason;
            const auto status =
                info->sta_wlan_hal->dpp_validate_bootstrap(cache.id, cache.uri, reason);
            if (status == bwl::sta_dpp::eBootstrapValidation::UNAVAILABLE) {
                cache.validation_required = true;
                cache.next_validate       = now + std::chrono::seconds(10);
                LOG(WARNING) << "DPP bootstrap validation deferred iface=" << iface
                             << " id=" << cache.id << " reason=" << reason;
                continue; // Retain ownership; never generate because a query failed.
            }
            cache.next_validate = now + std::chrono::seconds(30);
            if (status == bwl::sta_dpp::eBootstrapValidation::INVALID) {
                LOG(INFO) << "DPP bootstrap STALE iface=" << iface << " id=" << cache.id
                          << " reason=" << reason;
                cache.id = 0;
                cache.uri.clear();
            } else if (cache.validation_required) {
                LOG(INFO) << "DPP bootstrap REUSE iface=" << iface << " id=" << cache.id
                          << " reason=id-still-registered";
            }
            cache.validation_required = status != bwl::sta_dpp::eBootstrapValidation::VALID;
            continue;
        }
        if (now < cache.retry_after || !ready())
            continue; // The Agent never writes Role or Enable.
        std::string message;
        auto key_result = m_dpp_key_store.load_or_create(message);
        if (!message.empty())
            LOG(WARNING) << "DPP key store: " << message;
        if (!dpp_enrollee::is_success(key_result)) {
            if (key_result == dpp_enrollee::eKeyStoreResult::WRITE_ERROR ||
                key_result == dpp_enrollee::eKeyStoreResult::INVALID_PATH) {
                m_dpp_key_io_disabled = true;
                LOG(ERROR)
                    << "DPP preparation disabled for this process: persistent key I/O failure";
                return;
            }
            cache.retry_after = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            continue;
        }
        // Recheck every bSTA after disk I/O and before each registration RPC.
        if (!unconfigured()) {
            m_dpp_agent_unconfigured = false;
            return;
        }
        if (!ready())
            continue;
        PrivateKeyCopy key;
        if (!m_dpp_key_store.get_private_key_hex(key.value)) {
            cache.retry_after = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            continue;
        }
        bwl::sta_dpp::sBootstrapResult result;
        const bool registered =
            info->sta_wlan_hal->dpp_bootstrap_gen(key.value, channels.chan_list, result);
        if (!key.value.empty())
            OPENSSL_cleanse(&key.value[0], key.value.size());
        key.value.clear();
        if (!registered || !result.ok || !result.id ||
            !dpp_enrollee::uri_matches_key(result.uri, m_dpp_key_store)) {
            LOG(WARNING) << "DPP bootstrap registration rejected iface=" << iface;
            cache.retry_after = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            continue;
        }
        cache.id                  = result.id;
        cache.uri                 = result.uri;
        cache.validation_required = false;
        cache.next_validate       = now + std::chrono::seconds(30);
        LOG(INFO) << "DPP bootstrap READY iface=" << iface << " id=" << result.id
                  << " pkhash=" << m_dpp_key_store.pkhash_hex() << " uri=" << result.uri;
    }
#endif // USE_PRPLMESH_WHM
}

bool BackhaulManager::get_local_bootstrap_uri(std::string &uri, std::string &err_string)
{
#if defined(USE_PRPLMESH_WHM)
    if (m_dpp_key_io_disabled) {
        err_string = "DPP key store disabled: persistent key I/O failure";
        return false;
    }
    std::string message;
    auto key_result = m_dpp_key_store.load_or_create(message);
    if (!message.empty())
        LOG(WARNING) << "DPP key store: " << message;
    if (!dpp_enrollee::is_success(key_result)) {
        if (key_result == dpp_enrollee::eKeyStoreResult::WRITE_ERROR ||
            key_result == dpp_enrollee::eKeyStoreResult::INVALID_PATH) {
            m_dpp_key_io_disabled = true;
            LOG(ERROR) << "DPP preparation disabled for this process: persistent key I/O failure";
        }
        err_string = std::string("DPP key store: ") + dpp_enrollee::to_string(key_result);
        return false;
    }
    uri = dpp_enrollee::build_bootstrap_uri(m_dpp_key_store.public_key_der());
    if (uri.empty()) {
        err_string = "failed to build the DPP bootstrap URI";
        return false;
    }
    return true;
#else
    err_string = "DPP Enrollee is not supported in this build";
    return false;
#endif // USE_PRPLMESH_WHM
}

bool BackhaulManager::dpp_chirp_holds_wait_wps(std::chrono::steady_clock::time_point expired_at)
{
#if defined(USE_PRPLMESH_WHM)
    using dpp_enrollee::eChirpHoldPhase;
    const auto &campaign = m_dpp_chirp;
    auto phase           = eChirpHoldPhase::NONE;
    auto until           = campaign.deadline;
    switch (campaign.state) {
    case eDppChirpState::PASS:
        // The grace covers the tick in which run_dpp_auto_chirp() ends an expired pass.
        phase = eChirpHoldPhase::PASS;
        until = campaign.deadline + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        break;
    case eDppChirpState::PAUSE:
        // Set for the pause between two passes of a cycle only, not for the cycle backoff.
        phase = eChirpHoldPhase::GAP;
        until = campaign.hold_until;
        break;
    case eDppChirpState::EXCHANGE:
        // Bounded here too, independent of when run_dpp_auto_chirp() closes the exchange.
        phase = eChirpHoldPhase::EXCHANGE;
        break;
    case eDppChirpState::WATCH:
        // A restart drops the bSTA and the CCE scan results of the round; hold until the next
        // round reads them. No scan requested (no bSTA): the restart is the recovery.
        if (campaign.watch_scanning) {
            phase = eChirpHoldPhase::WATCH;
            until = campaign.deadline + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        }
        break;
    default:
        break;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!dpp_enrollee::chirp_holds_restart(phase, m_dpp_agent_unconfigured, now, until)) {
        return false;
    }
    if (dpp_enrollee::chirp_hold_limit_reached(now, expired_at,
                                               std::chrono::seconds(DPP_CHIRP_HOLD_MAX_SECONDS))) {
        LOG(WARNING) << "DPP auto-chirp held the WAIT_WPS timeout for more than "
                     << DPP_CHIRP_HOLD_MAX_SECONDS << " s; restart anyway";
        return false;
    }
    if (m_dpp_hold_logged_for != expired_at) {
        m_dpp_hold_logged_for = expired_at;
        LOG(INFO) << "WAIT_WPS timeout deferred by DPP auto-chirp phase="
                  << dpp_enrollee::to_string(phase)
                  << " iface=" << (campaign.iface.empty() ? "-" : campaign.iface);
    }
    return true;
#else
    (void)expired_at;
    return false;
#endif
}

void BackhaulManager::run_dpp_auto_chirp()
{
#if defined(USE_PRPLMESH_WHM)
    auto &campaign = m_dpp_chirp;
    if (!DPP_AUTO_CHIRP_ENABLED || campaign.state == eDppChirpState::DONE) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < campaign.deadline) {
        return;
    }
    if (campaign.state == eDppChirpState::PASS) {
        end_dpp_chirp_pass(dpp_enrollee::eChirpPassEnd::WATCHDOG, true);
        return;
    }
    if (campaign.state == eDppChirpState::EXCHANGE) {
        // A received configuration that never led to Connected is not usable (e.g. a fronthaul
        // 'sta' object). The supplicant keeps retrying that network, so restart the bSTA: the
        // re-attach drops it and the next pass retries this band after the settle time.
        const bool conf_unusable = campaign.conf_received;
        // Log before end_dpp_chirp_pass(): it clears campaign.iface.
        if (conf_unusable) {
            LOG(WARNING) << "DPP auto-chirp configuration not usable iface=" << campaign.iface
                         << ": no connection within " << DPP_CHIRP_EXCHANGE_WAIT_SECONDS
                         << " s, restart bSTA and re-chirp";
        }
        end_dpp_chirp_pass(dpp_enrollee::eChirpPassEnd::EXCHANGE_TIMEOUT, true);
        if (conf_unusable) {
            campaign.restart_bsta = true;
        }
        return;
    }
    // IDLE, PAUSE or WATCH: act while the Agent is still an unconfigured Enrollee.
    // Waiting for eligibility does not use the budget.
    campaign.deadline = now + std::chrono::seconds(DPP_CHIRP_RECHECK_SECONDS);
    auto db           = AgentDB::get();
    if (db->device_conf.local_gw || m_is_in_reset_state || !m_dpp_agent_unconfigured ||
        db->backhaul.connection_type != AgentDB::sBackhaul::eConnectionType::Wireless) {
        campaign.watch_scanning   = false;
        campaign.watch_scans      = {};
        campaign.watch_early_read = false;
        campaign.decide_by        = {};
        campaign.watch_scan_read.clear();
        return;
    }
    const auto candidates = dpp_chirp_candidates(now);
    if (campaign.state == eDppChirpState::IDLE) {
        if (candidates.empty()) {
            return;
        }
        // READY: watch first; the first fallback on the URI channels is due later.
        dpp_enrollee::fallback_timer_arm(campaign.fallback, now,
                                         std::chrono::seconds(DPP_CHIRP_FALLBACK_FIRST_SECONDS));
        dpp_enrollee::watch_cadence_boost(
            campaign.cadence, now, std::chrono::seconds(DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS));
        campaign.state = eDppChirpState::WATCH;
        LOG(INFO) << "DPP auto-chirp WATCH first, fallback in " << DPP_CHIRP_FALLBACK_FIRST_SECONDS
                  << " s";
        campaign.watch_scan_read.clear();
        campaign.decide_by = {};
    }
    if (campaign.state == eDppChirpState::WATCH) {
        run_dpp_watch_round(candidates, now);
        return;
    }
    // Candidates are band ordered. A refused start retries the same bSTA; each bSTA chirps
    // once per iteration, then the Enrollee pauses (EC 6.2.3).
    // A CCE target cycle chirps on its target bSTAs only, primary first: one target per
    // iteration in rank order, DPP_CHIRP_PASSES_PER_CYCLE passes each, the EC 6.2.3 pause
    // after every pass (see chirp_iteration_members()). A fallback cycle sweeps every band.
    std::vector<std::string> all_ifaces;
    for (const auto &candidate : candidates) {
        all_ifaces.push_back(candidate.info->sta_iface);
    }
    const auto members = dpp_enrollee::chirp_cycle_members(all_ifaces, campaign.targets,
                                                           campaign.fallback_cycle);
    std::vector<std::string> cycle_ifaces;
    for (const auto index : members) {
        cycle_ifaces.push_back(all_ifaces[index]);
    }
    const auto active = dpp_enrollee::chirp_iteration_members(
        cycle_ifaces, campaign.targets, campaign.fallback_cycle, campaign.passes,
        DPP_CHIRP_PASSES_PER_CYCLE, campaign.iteration.skipped);
    std::vector<std::string> ifaces;
    for (const auto index : active) {
        ifaces.push_back(cycle_ifaces[index]);
    }
    // The pause ends early by the scan lead: the supplicant scan of the next pass runs inside
    // it, its first chirp still comes a full pause after the last pass end.
    const auto pick = dpp_enrollee::chirp_iteration_pick(
        campaign.iteration, ifaces, campaign.retry_iface, now, dpp_chirp_pause(ifaces));
    if (!pick.ready) {
        campaign.deadline = pick.not_before;
        // Keep the WAIT_WPS hold of a pause inside a cycle up to the deferred start.
        if (campaign.hold_until != std::chrono::steady_clock::time_point{}) {
            campaign.hold_until =
                std::max(campaign.hold_until,
                         pick.not_before + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS));
        }
        return;
    }
    const auto &candidate = candidates[members[active[pick.index]]];
    const auto &iface     = candidate.info->sta_iface;
    std::string chan_list;
    const auto id = dpp_cycle_bootstrap_id(candidate, now, chan_list);
    if (!candidate.info->sta_wlan_hal->dpp_chirp(id)) {
        // Do not starve the other bands behind a bSTA that keeps refusing.
        if (++campaign.start_failures >= DPP_CHIRP_START_FAILURES_BEFORE_SKIP) {
            campaign.start_failures = 0;
            dpp_enrollee::chirp_iteration_skip(campaign.iteration, iface);
        }
        campaign.deadline = now + std::chrono::seconds(DPP_CHIRP_RETRY_SECONDS);
        return;
    }
    campaign.start_failures   = 0;
    campaign.cycle_ifaces     = std::move(cycle_ifaces);
    campaign.iteration_ifaces = std::move(ifaces);
    campaign.retry_iface.clear();
    // wpa_supplicant scans, then chirps and listens about 2 s per channel: URI channels, its
    // default channels and the channels of scanned APs with a CCE. The start guard covers the
    // URI channels; each chirp sent (DPP-TX type=13) extends it, see handle_dpp_enrollee_event().
    const auto uri_channels = static_cast<int>(dpp_enrollee::count_chan_list_channels(chan_list));
    campaign.state          = eDppChirpState::PASS;
    campaign.iface          = iface;
    campaign.pass_start     = now;
    campaign.deadline       = now + std::chrono::seconds(DPP_CHIRP_PASS_WATCHDOG_SECONDS +
                                                   DPP_CHIRP_SECS_PER_URI_CHANNEL * uri_channels);
    // A pass that opens an iteration keeps the EC 6.2.3 pause after the last pass end; its
    // first chirp checks it, see handle_dpp_enrollee_event().
    campaign.pause_from = campaign.iteration.passed.empty()
                              ? campaign.iteration.last_pass_end
                              : std::chrono::steady_clock::time_point{};
    const auto lead     = campaign.scan_leads.find(iface);
    const std::string trigger =
        campaign.fallback_cycle
            ? "schedule fallback=" + std::to_string(campaign.fallback.failed + 1)
            : "cce target=" + iface;
    LOG(INFO) << "DPP auto-chirp START iface=" << iface << " id=" << id
              << " uri_channels=" << uri_channels
              << " chan=" << (chan_list.empty() ? "none" : chan_list)
              << " pass=" << campaign.passes + 1 << "/" << dpp_cycle_passes()
              << " trigger=" << trigger
              << " lead_ms=" << (lead == campaign.scan_leads.end() ? 0 : lead->second.count());
#endif // USE_PRPLMESH_WHM
}

void BackhaulManager::stop_owned_dpp_chirp(const char *reason)
{
#if defined(USE_PRPLMESH_WHM)
    const auto iface = owned_dpp_chirp_iface();
    if (iface.empty()) {
        return;
    }
    const char *result = "no-hal";
    for (const auto &radio_info : m_radios_info) {
        if (radio_info->sta_iface == iface && radio_info->sta_wlan_hal) {
            result = radio_info->sta_wlan_hal->dpp_chirp_stop() ? "ok" : "failed";
            break;
        }
    }
    LOG(DEBUG) << "DPP auto-chirp owned stop iface=" << iface << " reason=" << reason
               << " result=" << result;
    auto &campaign = m_dpp_chirp;
    // No pass is counted, but the bSTA chirped: it counts for the EC 6.2.3 pause and chirps
    // first again once allowed.
    dpp_enrollee::chirp_iteration_pass_end(campaign.iteration, iface,
                                           std::chrono::steady_clock::now());
    campaign.retry_iface     = iface;
    campaign.state           = eDppChirpState::PAUSE;
    campaign.deadline        = std::chrono::steady_clock::now();
    campaign.hold_until      = {};
    campaign.chirps          = 0;
    campaign.conf_received   = false;
    campaign.auth_pending    = false;
    campaign.auth_prev_state = eDppChirpState::IDLE;
    campaign.iface.clear();
    campaign.auth_prev_iface.clear();
#else
    (void)reason;
#endif
}

#if defined(USE_PRPLMESH_WHM)
std::string BackhaulManager::owned_dpp_chirp_iface() const
{
    const auto &campaign = m_dpp_chirp;
    return dpp_enrollee::owned_chirp_iface(campaign.state == eDppChirpState::PASS, campaign.iface,
                                           campaign.state == eDppChirpState::EXCHANGE &&
                                               campaign.auth_pending &&
                                               campaign.auth_prev_state == eDppChirpState::PASS,
                                           campaign.auth_prev_iface);
}

int BackhaulManager::dpp_cycle_passes() const
{
    const auto &campaign = m_dpp_chirp;
    return dpp_enrollee::chirp_cycle_passes(campaign.cycle_ifaces, campaign.targets,
                                            DPP_CHIRP_PASSES_PER_CYCLE);
}

uint32_t BackhaulManager::dpp_cycle_bootstrap_id(const sDppChirpCandidate &candidate,
                                                 std::chrono::steady_clock::time_point now,
                                                 std::string &chan_list)
{
    const auto &campaign = m_dpp_chirp;
    const auto &main     = *candidate.bootstrap;
    const auto &iface    = candidate.info->sta_iface;
    chan_list            = main.chan_list;
    const auto *target   = dpp_enrollee::chirp_cycle_target(campaign.targets, iface);
    const auto freqs     = target ? target->freqs : std::vector<uint32_t>{};
    const auto scoped    = dpp_enrollee::select_cce_channel_list(candidate.band, candidate.channels,
                                                                 freqs);
    if (!dpp_enrollee::use_cce_channel_list(campaign.fallback_cycle, target != nullptr, scoped,
                                            main.chan_list)) {
        return main.id;
    }
    auto &cache = m_dpp_cce_bootstraps[iface];
    if (cache.observe_attachment(main.generation, scoped.chan_list)) {
        cache.retry_after = {};
    }
    auto &hal     = candidate.info->sta_wlan_hal;
    auto validate = [&hal](uint32_t id, const std::string &uri, std::string &reason) {
        const auto status = hal->dpp_validate_bootstrap(id, uri, reason);
        if (status == bwl::sta_dpp::eBootstrapValidation::VALID) {
            return dpp_enrollee::eCceValidation::VALID;
        }
        if (status == bwl::sta_dpp::eBootstrapValidation::INVALID) {
            return dpp_enrollee::eCceValidation::INVALID;
        }
        return dpp_enrollee::eCceValidation::UNAVAILABLE;
    };
    // The key copy lives only in this call and is cleansed before the result is checked.
    auto register_id = [&](uint32_t &id, std::string &uri) {
        PrivateKeyCopy key;
        if (!m_dpp_key_store.get_private_key_hex(key.value)) {
            return false;
        }
        bwl::sta_dpp::sBootstrapResult result;
        const bool registered = hal->dpp_bootstrap_gen(key.value, scoped.chan_list, result);
        if (!key.value.empty())
            OPENSSL_cleanse(&key.value[0], key.value.size());
        key.value.clear();
        if (!registered || !result.ok ||
            !dpp_enrollee::uri_matches_key(result.uri, m_dpp_key_store)) {
            return false;
        }
        id  = result.id;
        uri = result.uri;
        return true;
    };
    const auto pick = dpp_enrollee::resolve_cce_bootstrap(
        cache, now, std::chrono::seconds(DPP_CHIRP_RETRY_SECONDS), validate, register_id);
    if (pick.stale_id) {
        LOG(INFO) << "DPP bootstrap CCE STALE iface=" << iface << " id=" << pick.stale_id
                  << " reason=" << pick.stale_reason;
    }
    if (pick.source == dpp_enrollee::eCceBootstrapSource::MAIN_REJECTED) {
        LOG(WARNING) << "DPP bootstrap CCE registration rejected iface=" << iface
                     << ", main list kept";
    } else if (pick.source == dpp_enrollee::eCceBootstrapSource::REGISTERED) {
        LOG(INFO) << "DPP bootstrap CCE READY iface=" << iface << " id=" << pick.id
                  << " chan=" << scoped.chan_list << " uri=" << cache.uri;
    }
    if (!pick.id) {
        return main.id;
    }
    chan_list = scoped.chan_list;
    return pick.id;
}

std::chrono::milliseconds
BackhaulManager::dpp_chirp_pause(const std::vector<std::string> &ifaces) const
{
    return dpp_enrollee::chirp_effective_pause(m_dpp_chirp.scan_leads, ifaces,
                                               std::chrono::seconds(DPP_CHIRP_PAUSE_SECONDS));
}

void BackhaulManager::end_dpp_chirp_pass(dpp_enrollee::eChirpPassEnd end,
                                         bool stop_supplicant_chirp)
{
    auto &campaign = m_dpp_chirp;
    const auto now = std::chrono::steady_clock::now();
    // A chirp-triggered exchange shows that the configurator hears this band.
    const bool answered = campaign.state == eDppChirpState::EXCHANGE;
    LOG(INFO) << "DPP auto-chirp pass end iface=" << campaign.iface
              << " reason=" << dpp_enrollee::to_string(end) << " chirps=" << campaign.chirps;
    // The Agent gave up on this pass (timeout/failure): stop the supplicant too, otherwise it
    // keeps chirping through the pause/backoff. DPP_STOP_CHIRP is idempotent, and the late
    // DPP-CHIRP-STOPPED it may trigger is ignored because the state is no longer PASS.
    if (stop_supplicant_chirp && !campaign.iface.empty()) {
        for (const auto &radio_info : m_radios_info) {
            if (!radio_info || radio_info->sta_iface != campaign.iface ||
                !radio_info->sta_wlan_hal) {
                continue;
            }
            const bool stopped = radio_info->sta_wlan_hal->dpp_chirp_stop();
            LOG(DEBUG) << "DPP auto-chirp supplicant stop iface=" << campaign.iface
                       << " result=" << (stopped ? "ok" : "failed");
            break;
        }
    }
    auto ended_iface = std::move(campaign.iface);
    if (!ended_iface.empty()) {
        dpp_enrollee::chirp_iteration_pass_end(campaign.iteration, ended_iface, now);
    }
    campaign.chirps        = 0;
    campaign.conf_received = false;
    campaign.auth_pending  = false;
    if (++campaign.passes < dpp_cycle_passes()) {
        // Band switch inside an iteration, full pause after its last band or a failed pass.
        const auto gap = dpp_enrollee::chirp_gap_after_pass(
            end,
            dpp_enrollee::chirp_iteration_exhausted(campaign.iteration, campaign.iteration_ifaces),
            std::chrono::seconds(DPP_CHIRP_BAND_SWITCH_SECONDS),
            dpp_chirp_pause(campaign.iteration_ifaces));
        if (answered) {
            campaign.retry_iface = std::move(ended_iface); // the next iteration starts on this band
        }
        // The WAIT_WPS restart waits for the next pass; the grace fits one refused chirp start.
        const auto grace    = std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        campaign.state      = eDppChirpState::PAUSE;
        campaign.deadline   = now + gap;
        campaign.hold_until = campaign.deadline + grace;
        return;
    }
    // The cycle is spent. An answered last pass keeps its band: a target cycle on it starts
    // after the EC 6.2.3 pause instead of the target backoff (bounded per WATCH start).
    const auto restart_iface = dpp_enrollee::chirp_answered_restart_iface(
        answered, ended_iface, campaign.answered_restarts, DPP_CHIRP_ANSWERED_RESTARTS_MAX);
    std::vector<uint32_t> restart_freqs;
    const auto *restart_target = dpp_enrollee::chirp_cycle_target(campaign.targets, restart_iface);
    if (!campaign.fallback_cycle && restart_target) {
        restart_freqs = restart_target->freqs;
    }
    end_dpp_retry_cycle("cycle spent");
    if (restart_iface.empty()) {
        return;
    }
    campaign.answered_restarts++;
    campaign.fallback_cycle = false;
    campaign.targets        = {{restart_iface, std::move(restart_freqs)}};
    campaign.retry_iface    = restart_iface;
    campaign.state          = eDppChirpState::PAUSE;
    campaign.deadline       = now; // the iteration pick defers the start to the pause end
    campaign.hold_until =
        now + std::chrono::seconds(DPP_CHIRP_PAUSE_SECONDS + DPP_CHIRP_HOLD_GRACE_SECONDS);
    LOG(INFO) << "DPP auto-chirp RETRY trigger=answered iface=" << restart_iface
              << " freqs=" << dpp_enrollee::freqs_string(campaign.targets.front().freqs)
              << " restart=" << campaign.answered_restarts << "/"
              << DPP_CHIRP_ANSWERED_RESTARTS_MAX;
}

void BackhaulManager::handle_dpp_enrollee_event(const std::string &iface,
                                                bwl::sta_dpp::eEnrolleeEvent type, uint32_t freq)
{
    using eEvent   = bwl::sta_dpp::eEnrolleeEvent;
    auto &campaign = m_dpp_chirp;
    if (type == eEvent::NONE) {
        return;
    }
    // Only the bSTA of the running pass or exchange changes the campaign. Late or foreign
    // events (IDLE, PAUSE, WATCH, DONE, another bSTA) change nothing, so a request on
    // another bSTA cannot take the exchange over or end the pass.
    const bool active =
        (campaign.state == eDppChirpState::PASS || campaign.state == eDppChirpState::EXCHANGE) &&
        !campaign.iface.empty();
    if (!active || campaign.iface != iface) {
        LOG(DEBUG) << "DPP auto-chirp event ignored iface=" << iface
                   << " event=" << static_cast<int>(type)
                   << " state=" << dpp_chirp_state_name(campaign.state)
                   << " campaign_iface=" << campaign.iface;
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    switch (type) {
    case eEvent::AUTH_REQUEST_RX:
        // The supplicant stops the chirp on any Auth Request; wait briefly for AUTH-SUCCESS.
        // Reported before its own key check: keep the pass in case of an ignore.
        if (campaign.state == eDppChirpState::PASS) {
            campaign.auth_pending       = true;
            campaign.auth_prev_state    = campaign.state;
            campaign.auth_prev_iface    = campaign.iface;
            campaign.auth_prev_deadline = campaign.deadline;

            campaign.state    = eDppChirpState::EXCHANGE;
            campaign.deadline = now + std::chrono::seconds(DPP_CHIRP_AUTH_WAIT_SECONDS);
            LOG(INFO) << "DPP auto-chirp EXCHANGE iface=" << iface;
        } else {
            // No ignore came for the first request: a real exchange. A later one is about this.
            campaign.auth_pending = false;
        }
        break;
    case eEvent::AUTH_REQUEST_IGNORED:
        // Not for this Enrollee (another bootstrapping key or PKEX peer): back to the saved
        // state, its deadline kept running.
        if (campaign.state == eDppChirpState::EXCHANGE && campaign.auth_pending) {
            campaign.auth_pending = false;
            campaign.state        = campaign.auth_prev_state;
            campaign.iface        = campaign.auth_prev_iface;
            campaign.deadline     = campaign.auth_prev_deadline;
            LOG(INFO) << "DPP auto-chirp Auth Request not for this Enrollee iface=" << iface;
            if (campaign.state == eDppChirpState::PASS) {
                // The request stopped the chirp, but the pass did not fail: no band retry.
                end_dpp_chirp_pass(dpp_enrollee::eChirpPassEnd::COMPLETED, true);
            }
        }
        break;
    case eEvent::AUTH_SUCCESS:
        campaign.auth_pending = false;
        campaign.state        = eDppChirpState::EXCHANGE;
        campaign.deadline     = now + std::chrono::seconds(DPP_CHIRP_EXCHANGE_WAIT_SECONDS);
        break;
    case eEvent::CONF_RECEIVED:
        // Connected ends the campaign; otherwise the EXCHANGE timeout restarts the bSTA.
        campaign.state         = eDppChirpState::EXCHANGE;
        campaign.deadline      = now + std::chrono::seconds(DPP_CHIRP_EXCHANGE_WAIT_SECONDS);
        campaign.conf_received = true;
        campaign.auth_pending  = false;
        break;
    case eEvent::CHIRP_TX:
        // One per chirp channel. Progress keeps the pass alive while the supplicant goes
        // through channels the start guard does not count (scanned APs with a CCE).
        if (campaign.state != eDppChirpState::PASS) {
            LOG(DEBUG) << "DPP auto-chirp chirp during the exchange iface=" << iface;
            break;
        }
        if (campaign.chirps == 0) {
            // The supplicant scans before the first chirp of a pass: that delay sets the scan
            // lead of the bSTA. A first chirp inside the EC 6.2.3 pause drops its lead.
            const auto first_chirp =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - campaign.pass_start);
            const auto lead = dpp_enrollee::chirp_scan_lead_update(
                campaign.scan_leads, iface, first_chirp,
                std::chrono::milliseconds(DPP_CHIRP_SCAN_LEAD_MARGIN_MS),
                std::chrono::seconds(DPP_CHIRP_SCAN_LEAD_MAX_SECONDS));
            if (campaign.pause_from != std::chrono::steady_clock::time_point{}) {
                const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - campaign.pause_from);
                if (gap >= std::chrono::seconds(DPP_CHIRP_PAUSE_SECONDS)) {
                    LOG(INFO) << "DPP auto-chirp pause check iface=" << iface
                              << " gap_ms=" << gap.count() << " result=ok"
                              << " first_chirp_ms=" << first_chirp.count()
                              << " lead_ms=" << lead.count();
                } else {
                    campaign.scan_leads[iface] = std::chrono::milliseconds(0);
                    LOG(WARNING) << "DPP auto-chirp pause check iface=" << iface
                                 << " gap_ms=" << gap.count() << " result=short"
                                 << " first_chirp_ms=" << first_chirp.count() << " lead_ms=0";
                }
            }
        }
        ++campaign.chirps;
        campaign.deadline = dpp_enrollee::extend_chirp_pass_deadline(
            campaign.deadline, campaign.pass_start, now,
            std::chrono::seconds(DPP_CHIRP_TX_PROGRESS_SECONDS),
            std::chrono::seconds(DPP_CHIRP_PASS_MAX_SECONDS));
        if (freq == 0) {
            LOG(DEBUG) << "DPP auto-chirp chirp without frequency iface=" << iface
                       << ": not checked";
            break;
        }
        // The supplicant drops disabled, no-IR and radar channels from its chirp list (hostap
        // feed patch z00); a chirp on a channel the classifier rejects is only logged.
        if (!dpp_chirp_freq_safe(iface, freq)) {
            LOG(WARNING) << "DPP auto-chirp chirp on a channel that is not chirp-safe iface="
                         << iface << " freq=" << freq;
        }
        break;
    case eEvent::CHIRP_STOPPED:
        if (campaign.state == eDppChirpState::PASS) {
            end_dpp_chirp_pass(dpp_enrollee::eChirpPassEnd::COMPLETED, false);
        }
        break;
    case eEvent::FAILED:
        end_dpp_chirp_pass(dpp_enrollee::eChirpPassEnd::FAILED, true);
        break;
    default:
        // NONE is filtered in the HAL before queueing; never reaches here.
        break;
    }
}

const char *BackhaulManager::dpp_chirp_state_name(eDppChirpState state)
{
    switch (state) {
    case eDppChirpState::IDLE:
        return "IDLE";
    case eDppChirpState::PASS:
        return "PASS";
    case eDppChirpState::PAUSE:
        return "PAUSE";
    case eDppChirpState::EXCHANGE:
        return "EXCHANGE";
    case eDppChirpState::WATCH:
        return "WATCH";
    case eDppChirpState::DONE:
        return "DONE";
    }
    return "UNKNOWN";
}

bool BackhaulManager::dpp_chirp_freq_safe(const std::string &sta_iface, uint32_t freq)
{
    auto db          = AgentDB::get();
    const auto radio = db->radio(sta_iface);
    if (!radio) {
        return false;
    }
    return dpp_enrollee::chirp_channel_safe(
        freq, radio->wifi_channel.get_freq_type(),
        dpp_enrollee::make_channel_dfs_map(radio->channels_list));
}

void BackhaulManager::end_dpp_retry_cycle(const char *reason)
{
    auto &campaign = m_dpp_chirp;
    const auto now = std::chrono::steady_clock::now();
    const auto in  = [now](std::chrono::steady_clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::seconds>(t - now).count();
    };
    std::string next;
    if (campaign.fallback_cycle) {
        // The next fallback after the next step plus jitter (jitter only lengthens it).
        std::uniform_int_distribution<int> jitter_dist(0, DPP_CHIRP_COOLDOWN_JITTER_SECONDS);
        dpp_enrollee::fallback_timer_pass_failed(
            campaign.fallback, now, DPP_CHIRP_RETRY_COOLDOWN_SECONDS,
            std::chrono::seconds(jitter_dist(m_dpp_jitter_rng)));
        next = "schedule";
    } else if (!campaign.targets.empty()) {
        // Back off every target of the cycle; a rising edge clears a backoff.
        for (const auto &cycle_target : campaign.targets) {
            auto &target = m_dpp_cce_targets[cycle_target.iface];
            dpp_enrollee::cce_target_failed(target, now, DPP_CHIRP_TARGET_BACKOFF_SECONDS);
            next += next.empty() ? "cce target backoff " : ",";
            next += cycle_target.iface + " " + std::to_string(in(target.next_allowed)) + " s";
        }
    }
    // Fast rounds again; scans resume at once.
    dpp_enrollee::watch_cadence_boost(campaign.cadence, now,
                                      std::chrono::seconds(DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS));
    LOG(INFO) << "DPP auto-chirp WATCH reason=" << reason << " ended=" << next
              << ", next fallback in " << in(campaign.fallback.due) << " s";
    campaign.state          = eDppChirpState::WATCH;
    campaign.deadline       = now;
    campaign.passes         = 0;
    campaign.fallback_cycle = false;
    campaign.targets.clear();
    campaign.hold_until     = {};
    campaign.start_failures = 0;
    campaign.retry_iface.clear();
    campaign.cycle_ifaces.clear();
    campaign.iteration_ifaces.clear();
    // The cycle replaced the WATCH scans: the next round starts a fresh scan and reads it
    // after the scan time.
    campaign.watch_scanning   = false;
    campaign.watch_scans      = {};
    campaign.watch_early_read = false;
    campaign.decide_by        = {};
    campaign.watch_scan_read.clear();
}

std::vector<BackhaulManager::sDppChirpCandidate>
BackhaulManager::dpp_chirp_candidates(std::chrono::steady_clock::time_point now)
{
    auto db = AgentDB::get();
    // Only IDs registered in the current HAL attachment and not awaiting validation.
    std::vector<sDppChirpCandidate> candidates;
    std::vector<eFreqType> bands;
    for (const auto &info : m_radios_info) {
        if (!info || info->sta_iface.empty() || !info->sta_wlan_hal ||
            info->sta_wlan_hal->get_state() != bwl::HALState::Operational) {
            continue;
        }
        const auto it = m_dpp_bootstraps.find(info->sta_iface);
        if (it == m_dpp_bootstraps.end() || !it->second.id || it->second.validation_required ||
            it->second.generation != info->dpp_attachment_generation) {
            continue;
        }
        // The EndPoint writes of the HAL attach are still settling in pWHM.
        if (now < info->dpp_chirp_not_before) {
            continue;
        }
        sDppChirpCandidate candidate;
        candidate.info      = info;
        candidate.bootstrap = &it->second;
        const auto radio    = db->radio(info->sta_iface);
        if (radio) {
            candidate.band     = radio->wifi_channel.get_freq_type();
            candidate.channels = dpp_enrollee::make_channel_dfs_map(radio->channels_list);
            auto safe          = dpp_enrollee::chirp_safe_channels_string(candidate.channels);
            auto &logged       = m_dpp_chirp_safe_logged[info->sta_iface];
            if (logged != safe) {
                LOG(INFO) << "DPP chirp-safe channels iface=" << info->sta_iface << " band="
                          << beerocks::utils::convert_frequency_type_to_string(candidate.band)
                          << " chan=" << safe;
                logged = std::move(safe);
            }
        }
        bands.push_back(candidate.band);
        candidates.push_back(std::move(candidate));
    }
    // Preferred backhaul band first, then 5 GHz, 2.4 GHz, 6 GHz.
    const auto order = dpp_enrollee::chirp_band_order(
        bands, db->device_conf.back_radio.backhaul_preferred_radio_band);
    std::vector<sDppChirpCandidate> ordered;
    for (const auto index : order) {
        ordered.push_back(candidates[index]);
    }
    return ordered;
}

std::vector<BackhaulManager::sDppSettlingRadio>
BackhaulManager::dpp_settling_radios(std::chrono::steady_clock::time_point now)
{
    std::vector<sDppSettlingRadio> settling;
    for (const auto &info : m_radios_info) {
        if (!info || info->sta_iface.empty() || !info->sta_wlan_hal ||
            info->sta_wlan_hal->get_state() != bwl::HALState::Operational ||
            !info->dpp_attachment_generation || now >= info->dpp_chirp_not_before) {
            continue;
        }
        sDppSettlingRadio radio;
        radio.iface      = info->sta_iface;
        radio.not_before = info->dpp_chirp_not_before;
        settling.push_back(radio);
    }
    return settling;
}

bool BackhaulManager::dpp_watch_target_wait(const std::vector<sDppChirpCandidate> &candidates,
                                            std::chrono::steady_clock::time_point now,
                                            std::chrono::steady_clock::time_point &wake)
{
    auto &campaign = m_dpp_chirp;
    std::vector<dpp_enrollee::sWatchRadio> radios;
    for (const auto &candidate : candidates) {
        const auto it = campaign.watch_scan_read.find(candidate.info->sta_iface);
        dpp_enrollee::sWatchRadio radio;
        radio.iface     = candidate.info->sta_iface;
        radio.scan_read = it != campaign.watch_scan_read.end() &&
                          it->second == candidate.info->dpp_attachment_generation;
        radios.push_back(radio);
    }
    // A settling bSTA has no read yet: the round at the end of its settle time scans it.
    auto settle_end = std::chrono::steady_clock::time_point::max();
    for (const auto &settling : dpp_settling_radios(now)) {
        dpp_enrollee::sWatchRadio radio;
        radio.iface    = settling.iface;
        radio.settling = true;
        radios.push_back(radio);
        settle_end = std::min(settle_end, settling.not_before);
    }
    auto decide_by = campaign.decide_by;
    if (decide_by == std::chrono::steady_clock::time_point{}) {
        // First wait: one EndPoint settle plus one first scan read.
        decide_by = now + std::chrono::seconds(DPP_CHIRP_WATCH_DECIDE_MAX_SECONDS);
    }
    const auto decision = dpp_enrollee::watch_decide(radios, now, decide_by);
    if (decision == dpp_enrollee::eWatchDecide::DECIDE) {
        return false;
    }
    campaign.decide_by = decide_by;
    wake               = std::min(decide_by, settle_end);
    const auto until   = std::chrono::duration_cast<std::chrono::seconds>(decide_by - now);
    LOG(DEBUG) << "DPP auto-chirp WATCH decide wait ifaces=" << dpp_enrollee::watch_unread(radios)
               << " until=" << until.count() << " s";
    return true;
}

dpp_enrollee::sCceTarget
BackhaulManager::read_dpp_cce_target(const sDppChirpCandidate &candidate,
                                     std::chrono::steady_clock::time_point now)
{
    // Reads the results pWHM already holds; starts no scan.
    std::vector<bwl::sScanResult> results;
    candidate.info->sta_wlan_hal->get_scan_results(std::string(), results);
    std::vector<dpp_enrollee::sCceScanEntry> entries;
    for (const auto &result : results) {
        if (!result.dpp_cce_known) {
            continue; // no CCE metadata
        }
        dpp_enrollee::sCceScanEntry entry;
        entry.bssid       = tlvf::mac_to_string(result.bssid);
        entry.channel     = result.channel;
        entry.band        = result.freq_type;
        entry.cce_known   = true;
        entry.cce_present = result.dpp_cce_present;
        entry.seen_ms_ago = result.seen_ms_ago;
        entry.rssi_known  = dpp_enrollee::scan_rssi_known(result.rssi);
        entry.rssi        = result.rssi;
        entries.push_back(std::move(entry));
    }
    return dpp_enrollee::cce_target_update(
        m_dpp_cce_targets[candidate.info->sta_iface], entries, candidate.band, candidate.channels,
        now, std::chrono::seconds(DPP_CHIRP_CCE_FRESH_SECONDS), DPP_CHIRP_TARGET_MAX_FREQS);
}

void BackhaulManager::handle_dpp_cce_scan_done(const std::string &iface, bool ok)
{
    auto &campaign = m_dpp_chirp;
    // Read early only in WATCH, once every scan the round started has ended.
    const bool all_done = dpp_enrollee::watch_scan_done(campaign.watch_scans, iface);
    const bool read_now = all_done && campaign.state == eDppChirpState::WATCH;
    LOG(DEBUG) << "DPP auto-chirp CCE scan done iface=" << iface << " ok=" << ok
               << " read=" << (read_now ? "now" : "wait");
    if (!read_now) {
        return;
    }
    campaign.watch_early_read = true;
    campaign.deadline         = std::chrono::steady_clock::now();
}

void BackhaulManager::run_dpp_watch_round(const std::vector<sDppChirpCandidate> &candidates,
                                          std::chrono::steady_clock::time_point now)
{
    auto &campaign         = m_dpp_chirp;
    const auto fast_window = std::chrono::seconds(DPP_CHIRP_WATCH_FAST_WINDOW_SECONDS);
    // Set by handle_dpp_cce_scan_done(): this round only reads, see below.
    const bool early_read     = campaign.watch_early_read;
    campaign.watch_early_read = false;
    std::vector<const sDppChirpCandidate *> eligible;
    // The CCE target read of each candidate, band order.
    std::vector<dpp_enrollee::sCceTarget> reads;
    bool any_cce = false; // a usable CCE, ready or backed off: no fallback
    for (const auto &candidate : candidates) {
        auto read_target = read_dpp_cce_target(candidate, now);
        // A read after a CCE scan WATCH requested on this bSTA.
        if (campaign.watch_scans.requested.count(candidate.info->sta_iface)) {
            campaign.watch_scan_read[candidate.info->sta_iface] =
                candidate.info->dpp_attachment_generation;
        }
        if (read_target.reason == dpp_enrollee::eCceTargetReason::RISING) {
            dpp_enrollee::watch_cadence_boost(campaign.cadence, now, fast_window);
        }
        eligible.push_back(&candidate);
        any_cce = any_cce || read_target.reason != dpp_enrollee::eCceTargetReason::NONE;
        reads.push_back(std::move(read_target));
    }
    // Every ready target joins the cycle, ranked by its scan data (band order last).
    auto ranked = dpp_enrollee::cce_target_order(reads);
    // A ready target waits for a CCE scan read of every radio (bounded), so the band order
    // compares them all. A wait implies a CCE, so no fallback either.
    auto decide_wake = std::chrono::steady_clock::time_point::max();
    if (ranked.empty()) {
        campaign.decide_by = {}; // nothing waits: the next wait starts a new bound
    } else if (dpp_watch_target_wait(candidates, now, decide_wake)) {
        ranked.clear();
    }
    const bool fallback_due = ranked.empty() && !any_cce && !eligible.empty() &&
                              dpp_enrollee::fallback_timer_due(campaign.fallback, now);
    dpp_enrollee::watch_round_record(m_dpp_watch_stats, eligible.size());
    LOG(DEBUG) << "DPP auto-chirp WATCH round radios=" << candidates.size()
               << " eligible=" << eligible.size() << " fresh=" << (any_cce ? 1 : 0)
               << " rounds=" << m_dpp_watch_stats.rounds
               << " no_eligible=" << m_dpp_watch_stats.no_eligible;
    if (!ranked.empty() || fallback_due) {
        // One cycle of the existing chirp: CCE targets chirp on their bSTAs in rank order, a
        // fallback on the band order.
        campaign.fallback_cycle    = ranked.empty();
        campaign.answered_restarts = 0;
        campaign.targets.clear();
        for (size_t rank = 0; rank < ranked.size(); ++rank) {
            const auto &target = reads[ranked[rank]];
            const auto &iface  = candidates[ranked[rank]].info->sta_iface;
            campaign.targets.push_back({iface, target.freqs});
            const auto rssi = target.rssi_known ? std::to_string(target.best_rssi) : "unknown";
            LOG(INFO) << "DPP auto-chirp RETRY target=" << rank + 1 << "/" << ranked.size()
                      << " iface=" << iface << " reason=" << dpp_enrollee::to_string(target.reason)
                      << " freqs=" << dpp_enrollee::freqs_string(target.freqs)
                      << " dropped=" << target.dropped << " bssids=" << target.bssids
                      << " rssi=" << rssi << " unsafe=" << target.unsafe;
        }
        if (!ranked.empty()) {
            const auto &first = campaign.targets.front().iface;
            LOG(INFO) << "DPP auto-chirp RETRY trigger=cce iface=" << first
                      << " targets=" << campaign.targets.size();
        } else {
            LOG(INFO) << "DPP auto-chirp RETRY trigger=schedule fallback="
                      << campaign.fallback.failed + 1;
        }
        campaign.state          = eDppChirpState::PAUSE;
        campaign.passes         = 0;
        campaign.retry_iface    = ranked.empty() ? "" : campaign.targets.front().iface;
        campaign.start_failures = 0;
        campaign.cycle_ifaces.clear();
        campaign.iteration_ifaces.clear();
        campaign.deadline   = now;
        campaign.hold_until = now + std::chrono::seconds(DPP_CHIRP_HOLD_GRACE_SECONDS);
        // A running cycle drops the pending WATCH scans; PAUSE holds with hold_until.
        campaign.watch_scanning = false;
        campaign.watch_scans    = {};
        campaign.decide_by      = {};
        campaign.watch_scan_read.clear();
        return;
    }
    if (early_read) {
        // Read at scan done: no new scan, same next round and watch_scanning, so the scan
        // cadence and the WAIT_WPS hold do not change; a waiting target may wake earlier.
        campaign.deadline = std::max(now, std::min(campaign.watch_next_round, decide_wake));
        const auto wait   = campaign.deadline - now;
        LOG(DEBUG) << "DPP auto-chirp WATCH early read at scan done, next round in "
                   << std::chrono::duration_cast<std::chrono::seconds>(wait).count() << " s";
        return;
    }
    // No cycle: ask for a scan on each eligible bSTA, read next round.
    const bool scan_pending = campaign.watch_scanning; // this round read a scan of the last one
    campaign.watch_scanning = false;
    campaign.watch_scans    = {};
    for (const auto candidate : eligible) {
        const bool started      = candidate->info->sta_wlan_hal->request_dpp_cce_scan();
        campaign.watch_scanning = campaign.watch_scanning || started;
        dpp_enrollee::watch_round_record_request(m_dpp_watch_stats, candidate->info->sta_iface,
                                                 started);
        if (started) {
            campaign.watch_scans.requested.insert(candidate->info->sta_iface);
        } else {
            LOG(DEBUG) << "DPP auto-chirp WATCH scan not started iface="
                       << candidate->info->sta_iface;
        }
    }
    // Fast or slow rounds, a first scan read after the scan time; wake up for a due
    // fallback.
    const auto next_read = dpp_enrollee::watch_next_read(
        scan_pending, campaign.watch_scanning,
        dpp_enrollee::watch_interval(campaign.cadence, now,
                                     std::chrono::seconds(DPP_CHIRP_WATCH_INTERVAL_SECONDS),
                                     std::chrono::seconds(DPP_CHIRP_WATCH_SLOW_INTERVAL_SECONDS)),
        std::chrono::seconds(DPP_CHIRP_WATCH_FIRST_READ_SECONDS));
    campaign.deadline = now + next_read;
    if (campaign.fallback.armed && campaign.fallback.due > now) {
        campaign.deadline = std::min(campaign.deadline, campaign.fallback.due);
    }
    // A waiting target wakes at its bound or when a settling bSTA becomes a candidate.
    campaign.deadline         = std::min(campaign.deadline, decide_wake);
    campaign.watch_next_round = campaign.deadline;
    // Cumulative CCE scan requests per bSTA as iface:started/sent.
    LOG(DEBUG) << "DPP auto-chirp WATCH scan requests "
               << dpp_enrollee::watch_round_requests_string(m_dpp_watch_stats)
               << " next_read=" << next_read.count() << " s";
}
#endif // USE_PRPLMESH_WHM

bool BackhaulManager::backhaul_fsm_main(bool &skip_select)
{
    skip_select = false;

    // Process internal FSMs before the main one, to prevent
    // falling into the "default" case...

    // UCC FSM. If UCC is in RESET, we have to stay in (or move to) ENABLED state.
    if (m_is_in_reset_state) {
        if (m_eFSMState == EState::ENABLED) {
            if (!m_dev_reset_default_completed) {
                // The "dev_reset_default" asynchronous command processing is complete.
                m_dev_reset_default_completed = true;

                // Tear down all VAPs in all radios to make sure no station can connect until APs
                // are given a fresh configuration.
                send_slaves_tear_down();

                if (m_dev_reset_default_timer !=
                    beerocks::net::FileDescriptor::invalid_descriptor) {
                    // Send back second reply to UCC client.
                    m_agent_ucc_listener->send_reply(m_dev_reset_default_fd);

                    // Cancel timer to check if a "dev_reset_default" command handling timed out.
                    m_timer_manager->remove_timer(m_dev_reset_default_timer);
                }
            }

            // Stay in ENABLE state until onboarding_state will change
            return true;
        } else if (m_eFSMState > EState::ENABLED) {
            FSM_MOVE_STATE(RESTART);
        }
    }

    // Wireless FSM
    if (m_eFSMState > EState::_WIRELESS_START_ && m_eFSMState < EState::_WIRELESS_END_) {
        return backhaul_fsm_wireless(skip_select);
    }

    switch (m_eFSMState) {
    // Initialize the module
    case EState::INIT: {
        state_time_stamp_timeout = std::chrono::steady_clock::now() +
                                   std::chrono::seconds(STATE_WAIT_ENABLE_TIMEOUT_SECONDS);
        auto db                        = AgentDB::get();
        db->backhaul.connection_type   = AgentDB::sBackhaul::eConnectionType::Invalid;
        db->controller_info.bridge_mac = beerocks::net::network_utils::ZERO_MAC;
        db->backhaul.backhaul_bss_multi_ap_profile =
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1;

        FSM_MOVE_STATE(WAIT_ENABLE);
        break;
    }
    // Wait for Enable command
    case EState::WAIT_ENABLE: {
        break;
    }
    // Received Backhaul Enable command
    case EState::ENABLED: {

        // Connect/Reconnect to the platform manager
        if (!m_platform_manager_client) {
            m_platform_manager_client = m_platform_manager_cmdu_client_factory->create_instance();

            if (m_platform_manager_client) {
                beerocks::CmduClient::EventHandlers handlers;
                handlers.on_connection_closed = [&]() {
                    LOG(ERROR) << "Client to Platform Manager disconnected, restarting "
                                  "Backhaul Manager";
                    // Don't put here a "m_platform_manager_client.reset()" since it will destruct
                    // this function before it ends, and will lead to a crash.
                    m_remove_platform_manager_client = true;
                    FSM_MOVE_STATE(RESTART);
                    return true;
                };
                m_platform_manager_client->set_handlers(handlers);
            } else {
                LOG(ERROR) << "Failed connecting to Platform Manager!";
            }
        } else {
            LOG(DEBUG) << "Using existing client to Platform Manager";
        }

        auto db = AgentDB::get();

        // Ignore 'selected_backhaul' since this case is not covered by certification flows
        if (db->device_conf.local_controller && db->device_conf.local_gw) {
            LOG(DEBUG) << "local controller && local gw";
            FSM_MOVE_STATE(CONNECTED);
            db->backhaul.connection_type = AgentDB::sBackhaul::eConnectionType::Invalid;
            db->backhaul.selected_iface_name.clear();
            break;
        }

        // Backhaul interface logic

        // Build runtime state for all configured or discovered wired backhaul candidates.
        // AgentDB keeps the static candidate list. Backhaul manager owns runtime state.
        unregister_wan_monitor_handlers();
        m_backhaul_wire_interfaces.clear();

        if (!db->device_conf.local_gw) {
            std::vector<std::string> monitored_ifaces;
            for (const auto &candidate : db->ethernet.wan_candidates) {
                if (!candidate.iface_name.empty()) {
                    monitored_ifaces.push_back(candidate.iface_name);
                }
            }

            // Subscribe before taking the initial snapshot. Link events received after this point
            // remain queued until the candidate map is ready and the event-loop handler is
            // registered.
            bool wan_monitor_initialized = false;
            if (!monitored_ifaces.empty()) {
                wan_monitor_initialized = wan_mon.initialize(monitored_ifaces);
                if (!wan_monitor_initialized) {
                    // Initial selection can still use the state collected below.
                    LOG(WARNING)
                        << "wan_mon.initialize() failed, wired candidate monitoring disabled";
                }
            }

            auto bridge_ifaces = beerocks::net::network_utils::linux_get_iface_list_from_bridge(
                db->bridge.iface_name);

            for (const auto &candidate : db->ethernet.wan_candidates) {
                if (candidate.iface_name.empty()) {
                    continue;
                }

                sBackhaulWireInterface wire_iface;
                wire_iface.ethernet_port = wired_candidate_with_mac(candidate);

                // Initial state is required because netlink reports only changes. Any change after
                // monitor initialization is also queued on its socket and processed later.
                wire_iface.up_and_running =
                    beerocks::net::network_utils::linux_iface_is_up_and_running(
                        candidate.iface_name);

                // Initial bridge membership. Later this can be updated from netlink events.
                wire_iface.bridge_member = std::find(bridge_ifaces.begin(), bridge_ifaces.end(),
                                                     candidate.iface_name) != bridge_ifaces.end();

                m_backhaul_wire_interfaces.emplace(candidate.iface_name, wire_iface);

                LOG(DEBUG) << "Wired backhaul candidate iface=" << candidate.iface_name
                           << ", up_and_running=" << int(wire_iface.up_and_running)
                           << ", bridge_member=" << int(wire_iface.bridge_member);
            }

            if (wan_monitor_initialized && !register_wan_monitor_handlers()) {
                LOG(WARNING) << "register_wan_monitor_handlers() failed, wired candidate "
                                "monitoring disabled";
            }
        }

        bool wired_backhaul_selected = false;
        const bool allow_wired_backhaul_selection =
            !m_skip_wired_backhaul || !m_preferred_wired_candidate_iface.empty();

        // Keep selected_backhaul behavior
        if ((m_selected_backhaul.empty() || m_selected_backhaul == DEV_SET_ETH) &&
            allow_wired_backhaul_selection) {
            if (!m_preferred_wired_candidate_iface.empty()) {
                LOG(DEBUG) << "Trying preferred wired backhaul candidate "
                           << m_preferred_wired_candidate_iface
                           << " because controller discovery was received on it";
            }

            // Do not iterate m_backhaul_wire_interfaces because unordered_map has no stable order.
            for (const auto &candidate : db->ethernet.wan_candidates) {
                if (!m_preferred_wired_candidate_iface.empty() &&
                    candidate.iface_name != m_preferred_wired_candidate_iface) {
                    continue;
                }

                auto it = m_backhaul_wire_interfaces.find(candidate.iface_name);
                if (it == m_backhaul_wire_interfaces.end()) {
                    continue;
                }

                const auto &wire_iface = it->second;

                if (!wire_iface.bridge_member) {
                    LOG(DEBUG) << "Wired backhaul candidate " << candidate.iface_name
                               << " is not on bridge " << db->bridge.iface_name;
                    continue;
                }

                if (!wire_iface.up_and_running) {
                    LOG(DEBUG) << "Wired backhaul candidate " << candidate.iface_name
                               << " is not up and running";
                    continue;
                }

                // Temporary compatibility selection. Existing code still consumes
                // db->ethernet.wan as the selected active wired backhaul.
                db->ethernet.wan = wire_iface.ethernet_port;

                // Initial wired selection cannot require 1905 traffic because transport depends on
                // BackhaulManager reaching wired onboarding first. Runtime reselection will use
                // has_1905_traffic once traffic monitoring is available.
                db->backhaul.connection_type     = AgentDB::sBackhaul::eConnectionType::Wired;
                db->backhaul.selected_iface_name = wire_iface.ethernet_port.iface_name;

                LOG(INFO) << "Selected wired backhaul iface=" << db->backhaul.selected_iface_name;

                wired_backhaul_selected = true;
                m_preferred_wired_candidate_iface.clear();
                break;
            }

            if (!wired_backhaul_selected && !m_preferred_wired_candidate_iface.empty()) {
                LOG(WARNING) << "Preferred wired backhaul candidate "
                             << m_preferred_wired_candidate_iface
                             << " is no longer usable. Continuing with wireless fallback.";
                m_preferred_wired_candidate_iface.clear();
            }
        } else if (!allow_wired_backhaul_selection) {
            LOG(DEBUG) << "Skipping wired backhaul selection after previous wired onboarding "
                          "failure. Wired candidate monitoring remains active.";
        }
        if (!wired_backhaul_selected) {
            // If no wired backhaul is configured, or it is down, we get into this else branch.

            // If selected backhaul is not empty, it's because we are in certification mode and
            // it was given with "dev_set_config".
            // If the RUID of the selected backhaul is null, then restart instead of continuing
            // with the preferred backhaul.
            if (!m_selected_backhaul.empty()) {
                auto selected_ruid = db->get_radio_by_mac(
                    tlvf::mac_from_string(m_selected_backhaul), AgentDB::eMacType::RADIO);

                if (!selected_ruid) {
                    LOG(ERROR) << "UCC configured backhaul RUID which is not enabled";
                    // Restart state will update the onboarding status to failure.
                    FSM_MOVE_STATE(RESTART);
                    break;
                }

                // Override backhaul_preferred_radio_band if UCC set it
                db->device_conf.back_radio.backhaul_preferred_radio_band =
                    selected_ruid->wifi_channel.get_freq_type();
            }

            // Mark the connection as WIRELESS
            db->backhaul.connection_type = AgentDB::sBackhaul::eConnectionType::Wireless;
        }

        // Move to the next state immediately
        if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless) {
            FSM_MOVE_STATE(INIT_HAL);
        } else { // EType::Wired
            FSM_MOVE_STATE(CONNECTED);
        }

        skip_select = true;
        break;
    }
    // Backhaul Link exists
    case EState::CONNECTED: {
        auto db = AgentDB::get();

        bool wired_backhaul =
            db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wired;

        // In certification mode we want to wait till dev_set_config is received (wired backhaul)
        // or start_wps_registration (wireless backhaul).
        if (db->device_conf.certification_mode && wired_backhaul &&
            !db->device_conf.local_controller) {
            if (m_is_in_reset_state && m_selected_backhaul.empty()) {
                break;
            }
        }

        // Retry finalization without reassociating an otherwise healthy backhaul.
        const auto now = std::chrono::steady_clock::now();
        if (now < m_backhaul_connect_retry_at) {
            break;
        }
        if (!handle_backhaul_connect()) {
            m_backhaul_connect_retry_at = now + std::chrono::seconds(1);
            break;
        }
        m_backhaul_connect_retry_at = {};
        stop_on_failure_attempts    = configuration_stop_on_failure_attempts;

        LOG(DEBUG) << "clearing blacklist";
        ap_blacklist.clear();

        /**
         * According to the 1905.1 specification section 8.2.1.1 - A 1905.1 management entity shall
         * transmit a topology discovery message every 60 seconds or if an "implementation-specific"
         * event occurs (e.g., device initialized or an interface is connected).
         * Sending "AGENT_DEVICE_INITIALIZED" event will trigger sending of topology discovery
         * message.
         */
        m_topology_task_initialized = true;
        m_task_pool.send_event(eTaskType::TOPOLOGY, TopologyTask::eEvent::AGENT_DEVICE_INITIALIZED);

        // This snippet is commented out since the only place that use it, is also commented out.
        // An event-driven solution will be implemented as part of the task:
        // [TASK] Dynamic switching between wired and wireless
        // https://github.com/prplfoundation/prplMesh/issues/866
        // auto db = AgentDB::get();

        // if (!db->device_conf.local_gw()) {
        //     if (db->ethernet.wan.iface_name.empty()) {
        //         LOG(WARNING) << "WAN interface is empty on Repeater platform configuration!";
        //     }
        //     eth_link_poll_timer = std::chrono::steady_clock::now();
        //     m_eth_link_up       = beerocks::net::network_utils::linux_iface_is_up_and_running(
        //         db->ethernet.wan.iface_name);
        // }
        FSM_MOVE_STATE(OPERATIONAL);
        break;
    }
    // Backhaul manager is OPERATIONAL!
    case EState::OPERATIONAL: {
        // If the agent is operational through wireless backhaul, keep looking for a wired
        // controller path at a low rate. This lets a later cable plug-in move the agent back to
        // preferred wired onboarding without interrupting the current wireless connection first.
        maybe_send_wired_controller_probe();

        /*
        * TODO
        * This code segment is commented out since wireless-backhaul is not yet supported and
        * the current implementation causes high CPU load on steady-state.
        * The high CPU load is due to a call to linux_iface_is_up_and_running() performed every
        * second to check if the wired interface changed its state. The implementation of the above
        * polls the interface flags using ioctl() which is very costly (~120 milliseconds).
        *
        * An event-driven solution will be implemented as part of the task:
        * [TASK] Dynamic switching between wired and wireless
        * https://github.com/prplfoundation/prplMesh/issues/866
        */
        // /**
        //  * Get current time. It is later used to compute elapsed time since some start time and
        //  * check if a timeout has expired to perform periodic actions.
        //  */
        // auto db = AgentDB::get();
        //
        // auto now = std::chrono::steady_clock::now();
        //
        // if (!db->device_conf.local_gw()) {
        //     if (db->ethernet.wan.iface_name.empty()) {
        //         LOG(WARNING) << "WAN interface is empty on Repeater platform configuration!";
        //     }
        // int time_elapsed_ms =
        //     std::chrono::duration_cast<std::chrono::milliseconds>(now - eth_link_poll_timer)
        //         .count();
        // //pooling eth link status every second to notice if there been a change.
        // if (time_elapsed_ms > POLL_TIMER_TIMEOUT_MS) {

        //     eth_link_poll_timer = now;
        //     bool eth_link_up = beerocks::net::network_utils::linux_iface_is_up_and_running(db->ethernet.wan.iface_name);
        //     if (eth_link_up != m_eth_link_up) {
        //         m_eth_link_up = beerocks::net::network_utils::linux_iface_is_up_and_running(db->ethernet.wan.iface_name);
        //         FSM_MOVE_STATE(RESTART);
        //     }
        // }
        // }
        break;
    }
    case EState::RESTART: {

        LOG(DEBUG) << "Restarting ...";

        if (m_remove_platform_manager_client) {
            m_platform_manager_client.reset();
            m_remove_platform_manager_client = false;
        }
        // Before clear_radio_handlers() and the bSTA HAL reset below.
        stop_owned_dpp_chirp("restart");

        for (auto &radio_info : m_radios_info) {
            {
                auto db    = AgentDB::get();
                auto radio = db->radio(radio_info->sta_iface);
                if (!radio) {
                    continue;
                }
                // Clear the backhaul interface MAC before tearing down HAL outside the lock.
                radio->back.iface_mac = beerocks::net::network_utils::ZERO_MAC;
            }

            clear_radio_handlers(radio_info);

            if (radio_info->sta_wlan_hal) {
                radio_info->sta_wlan_hal.reset();
            }
        }

        handle_backhaul_disconnect(); //send disconnect to all connected slaves

        // wait again for enable from each slave before proceeding to attach
        pending_slave_sta_ifaces.clear();
        pending_slave_sta_ifaces = slave_sta_ifaces;

        if (configuration_stop_on_failure_attempts && !stop_on_failure_attempts) {
            LOG(ERROR) << "Reached to max stop on failure attempts!";
            platform_notify_error(bpl::eErrorCode::BH_STOPPED, "backhaul manager stopped");
            FSM_MOVE_STATE(STOPPED);
        } else {
            FSM_MOVE_STATE(INIT);
        }

        ap_blacklist.clear();

        break;
    }
    case EState::STOPPED: {
        break;
    }
    default: {
        LOG(ERROR) << "Undefined state: " << int(m_eFSMState);
        return false;
    }
    }

    return (true);
}

bool BackhaulManager::backhaul_fsm_wireless(bool &skip_select)
{
    // While wireless onboarding is waiting/scanning/associating, the already configured transport
    // can still receive 1905 traffic from wired candidates. Periodic AP-Autoconfiguration Search
    // probes give us a clear signal when a controller becomes reachable on wire.
    maybe_send_wired_controller_probe();

    switch (m_eFSMState) {
    case EState::INIT_HAL: {
        skip_select = true;
        for (auto &radio_info : m_radios_info) {
            clear_radio_handlers(radio_info);
        }
        state_time_stamp_timeout =
            std::chrono::steady_clock::now() + std::chrono::seconds(WPA_ATTACH_TIMEOUT_SECONDS);
        FSM_MOVE_STATE(WPA_ATTACH);
        break;
    }
    case EState::WPA_ATTACH: {

        bool success = true;

        const auto multi_ap_profile = AgentDB::get()->device_conf.multi_ap_profile;

        for (auto &radio_info : m_radios_info) {
            std::string iface = radio_info->sta_iface;
            if (radio_info->sta_iface.empty())
                continue;

            LOG(DEBUG) << FSM_CURR_STATE_STR << " iface: " << radio_info->sta_iface;

            // Create a HAL instance if doesn't exists
            if (!radio_info->sta_wlan_hal) {

                bwl::hal_conf_t hal_conf;

                if (!beerocks::bpl::bpl_cfg_get_wpa_supplicant_ctrl_path(radio_info->sta_iface,
                                                                         hal_conf.wpa_ctrl_path)) {
                    LOG(ERROR) << "Couldn't get hostapd control path";
                    return false;
                }

                if (beerocks::bpl::cfg_get_management_mode() == BPL_MGMT_MODE_MULTIAP_AGENT) {
                    hal_conf.is_repeater = true;
                }

                hal_conf.multi_ap_profile = static_cast<uint8_t>(multi_ap_profile);
                LOG(DEBUG) << "Set MultiAPProfile=" << hal_conf.multi_ap_profile;

                using namespace std::placeholders; // for `_1`
                radio_info->sta_wlan_hal = bwl::sta_wlan_hal_create(
                    radio_info->sta_iface,
                    std::bind(&BackhaulManager::hal_event_handler, this, _1, radio_info->sta_iface),
                    hal_conf);
                LOG_IF(!radio_info->sta_wlan_hal, FATAL) << "Failed creating HAL instance!";
            } else {
                LOG(DEBUG) << "STA HAL exists...";
            }

            // Attach in BLOCKING mode
            auto attach_state = radio_info->sta_wlan_hal->attach(true);
            if (attach_state == bwl::HALState::Operational) {
#if defined(USE_PRPLMESH_WHM)
                // A known reattach invalidates the old supplicant bootstrap ID.
                radio_info->dpp_attachment_generation = ++m_dpp_attachment_generation;
                // The HAL constructor just wrote the EndPoint (Enable, MultiAPProfile).
                radio_info->dpp_chirp_not_before =
                    std::chrono::steady_clock::now() +
                    std::chrono::seconds(DPP_CHIRP_EP_SETTLE_SECONDS);
#endif
                // Internal Events
                int int_events_fd = radio_info->sta_wlan_hal->get_int_events_fd();
                if (int_events_fd >= 0) {
                    beerocks::EventLoop::EventHandlers int_events_handlers{
                        .name = "sta_hal_int_events",
                        .on_read =
                            [radio_info](int fd, EventLoop &loop) {
                                radio_info->sta_wlan_hal->process_int_events();
                                return true;
                            },
                        .on_write = nullptr,
                        .on_disconnect =
                            [radio_info](int fd, EventLoop &loop) {
                                LOG(ERROR) << "sta_hal_int_events disconnected! on fd " << fd;
                                radio_info->sta_hal_int_events =
                                    beerocks::net::FileDescriptor::invalid_descriptor;
                                return false;
                            },
                        .on_error =
                            [radio_info](int fd, EventLoop &loop) {
                                LOG(ERROR) << "sta_hal_int_events error! on fd " << fd;
                                radio_info->sta_hal_int_events =
                                    beerocks::net::FileDescriptor::invalid_descriptor;
                                return false;
                            },
                    };

                    if (!m_event_loop->register_handlers(int_events_fd, int_events_handlers)) {
                        LOG(ERROR) << "Unable to register handlers for internal events queue!";
                        return false;
                    }

                    LOG(DEBUG) << "Internal events queue with fd = " << int_events_fd;
                    radio_info->sta_hal_int_events = int_events_fd;
                } else {
                    LOG(WARNING) << "Invalid event file descriptors - "
                                 << "Internal = " << int_events_fd;
                    success = false;
                    break;
                }
                // External events
                int ext_event_fd_max           = -1;
                radio_info->sta_hal_ext_events = radio_info->sta_wlan_hal->get_ext_events_fds();
                if (radio_info->sta_hal_ext_events.empty()) {
                    ext_event_fd_max = 0;
                } else {
                    beerocks::EventLoop::EventHandlers ext_events_handlers{
                        .name = "sta_hal_ext_events",
                        .on_read =
                            [radio_info](int fd, EventLoop &loop) {
                                if (!radio_info->sta_wlan_hal->process_ext_events(fd)) {
                                    LOG(ERROR) << "process_ext_events(" << fd << ") failed!";
                                    return false;
                                }
                                return true;
                            },
                        .on_write = nullptr,
                        .on_disconnect =
                            [radio_info](int fd, EventLoop &loop) {
                                LOG(ERROR) << "sta_hal_ext_events disconnected! on fd " << fd;
                                auto it = std::find(radio_info->sta_hal_ext_events.begin(),
                                                    radio_info->sta_hal_ext_events.end(), fd);
                                if (it != radio_info->sta_hal_ext_events.end()) {
                                    *it = beerocks::net::FileDescriptor::invalid_descriptor;
                                }
                                return false;
                            },
                        .on_error =
                            [radio_info](int fd, EventLoop &loop) {
                                LOG(ERROR) << "sta_hal_ext_events error! on fd " << fd;
                                auto it = std::find(radio_info->sta_hal_ext_events.begin(),
                                                    radio_info->sta_hal_ext_events.end(), fd);
                                if (it != radio_info->sta_hal_ext_events.end()) {
                                    *it = beerocks::net::FileDescriptor::invalid_descriptor;
                                }
                                return false;
                            },
                    };
                    for (auto &ext_event_fd : radio_info->sta_hal_ext_events) {
                        if (ext_event_fd > 0) {
                            if (!m_event_loop->register_handlers(ext_event_fd,
                                                                 ext_events_handlers)) {
                                LOG(ERROR) << "Unable to register handlers for external event fd "
                                           << ext_event_fd;
                                return false;
                            } else if (ext_event_fd < 0) {
                                ext_event_fd = beerocks::net::FileDescriptor::invalid_descriptor;
                            }
                            LOG(DEBUG) << "External events queue with fd = " << ext_event_fd;
                        }
                        ext_event_fd_max = std::max(ext_event_fd_max, ext_event_fd);
                    }
                }
                if (ext_event_fd_max == 0) {
                    LOG(DEBUG) << "No external event FD is available, periodic polling will be "
                                  "done instead.";
                } else if (ext_event_fd_max < 0) {
                    LOG(ERROR) << "Invalid external event file descriptors: " << ext_event_fd_max;
                    return false;
                }

                /**
                 * This code was disabled as part of the effort to pass certification flow
                 * (PR #1469), and broke wireless backhaul flow.
                 * If a connected backhaul interface has been discovered, the backhaul fsm was set
                 * to MASTER_DISCOVERY state, otherwise to INITIATE_SCAN.
                 */

                // if (!roam_flag && soc->sta_wlan_hal->is_connected()) {
                //     if (!soc->sta_wlan_hal->update_status()) {
                //         LOG(ERROR) << "failed to update sta status";
                //         success = false;
                //         break;
                //     }
                //     connected                        = true;
                //     db->backhaul.selected_iface_name = iface;
                //     db->backhaul.connection_type   = AgentDB::sBackhaul::eConnectionType::Wireless;
                //     selected_bssid                 = soc->sta_wlan_hal->get_bssid();
                //     selected_bssid_channel         = soc->sta_wlan_hal->get_channel();
                //     soc->slave_is_backhaul_manager = true;
                //     break;
                // }

                const auto backhaul_mac =
                    tlvf::mac_from_string(radio_info->sta_wlan_hal->get_wireless_backhaul_mac());
                auto db    = AgentDB::get();
                auto radio = db->radio(radio_info->sta_iface);
                if (!radio) {
                    LOG(DEBUG) << "Radio of iface " << radio_info->sta_iface
                               << " does not exist on the db";
                    continue;
                }
                // Update the backhaul interface mac.
                radio->back.iface_mac = backhaul_mac;

            } else if (attach_state == bwl::HALState::Failed) {
                // Delete the HAL instance
                radio_info->sta_wlan_hal.reset();
                success = false;
                break;
            }
        }

        if (!success) {
            if (std::chrono::steady_clock::now() > state_time_stamp_timeout) {
                LOG(ERROR) << "attach wpa timeout";
                platform_notify_error(bpl::eErrorCode::BH_TIMEOUT_ATTACHING_TO_WPA_SUPPLICANT, "");
                stop_on_failure_attempts--;
                FSM_MOVE_STATE(RESTART);
            } else {
                UTILS_SLEEP_MSEC(1000);
            }
            break;
        }

        state_attempts = 0;     // for next state
        reassociation  = false; // allow one reassociate() call in WAIT_WPS

        state_time_stamp_timeout =
            std::chrono::steady_clock::now() + std::chrono::seconds(STATE_WAIT_WPS_TIMEOUT_SECONDS);
        FSM_MOVE_STATE(WAIT_WPS);
        break;
    }
    // Wait for WPS command
    case EState::WAIT_WPS: {
        auto db = AgentDB::get();
        // A DPP chirp pass, the pause before the next pass and a chirp-triggered exchange have
        // bounded deadlines; the restart waits for them, see dpp_chirp_holds_wait_wps().
        if (!db->device_conf.local_gw &&
            std::chrono::steady_clock::now() > state_time_stamp_timeout &&
            !dpp_chirp_holds_wait_wps(state_time_stamp_timeout)) {
            LOG(ERROR) << STATE_WAIT_WPS_TIMEOUT_SECONDS
                       << " seconds has passed on state WAIT_WPS, move state to RESTART!";
            FSM_MOVE_STATE(RESTART);
        }

        // If we're still in WAIT_WPS and haven't yet kicked off a reassociate,
        // do it on the first connected STA we find.
        if (!reassociation) {
            for (auto &radio_info : m_radios_info) {
                std::string iface = radio_info->sta_iface;
                if (radio_info->sta_iface.empty()) {
                    continue;
                }
                if (!roam_flag && radio_info->sta_wlan_hal->is_connected()) {
                    for (const auto &sta_iface : slave_sta_ifaces) {
                        auto sta_iface_hal = get_wireless_hal(sta_iface);
                        if (!sta_iface_hal) {
                            break;
                        }
                        if (sta_iface_hal->reassociate()) {
                            // reassociate() will return true only when we pushed Event::Connected.
                            // no need to repeat.
                            reassociation = true;
                            break; // exit slave_sta_ifaces loop
                        }
                    }
                }
                if (reassociation) {
                    break; // exit m_radios_info loop
                }
            }
        }

        // Timeout handling above may already have moved the FSM to RESTART.
        if (FSM_IS_IN_STATE(WAIT_WPS)) {
            prepare_dpp_enrollee();
            run_dpp_auto_chirp();
#if defined(USE_PRPLMESH_WHM)
            if (m_dpp_chirp.restart_bsta) {
                // Unusable DPP configuration: re-attach the bSTA, see run_dpp_auto_chirp().
                m_dpp_chirp.restart_bsta = false;
                FSM_MOVE_STATE(RESTART);
            }
#endif
        }
        break;
    }
    case EState::INITIATE_SCAN: {

        hidden_ssid            = false;
        selected_bssid_channel = {0, beerocks::FREQ_AUTO};
        selected_bssid.clear();

        if (state_attempts > MAX_FAILED_SCAN_ATTEMPTS && !roam_flag) {
            LOG(DEBUG)
                << "exceeded maximum failed scan attempts, attempting hidden ssid connection";
            hidden_ssid              = true;
            pending_slave_sta_ifaces = slave_sta_ifaces;

            FSM_MOVE_STATE(WIRELESS_CONFIG_4ADDR_MODE);
            break;
        }

        if ((state_attempts > MAX_FAILED_ROAM_SCAN_ATTEMPTS) && roam_flag) {
            LOG(DEBUG) << "exceeded MAX_FAILED_ROAM_SCAN_ATTEMPTS";
            roam_flag                   = false;
            roam_selected_bssid_channel = {0, eFreqType::FREQ_AUTO};
            roam_selected_bssid.clear();
            state_attempts = 0;
            FSM_MOVE_STATE(RESTART);
            break;
        }
        eFreqType preferred_band;
        std::map<std::string, eFreqType> radio_bands;
        {
            auto db        = AgentDB::get();
            preferred_band = db->device_conf.back_radio.backhaul_preferred_radio_band;
            for (const auto &info : m_radios_info) {
                auto radio = db->radio(info->hostap_iface);
                if (radio) {
                    radio_bands.emplace(info->hostap_iface, radio->wifi_channel.get_freq_type());
                }
            }
        }

        bool preferred_band_is_available = false;

        // Check if backhaul preferred band is supported (supporting radio is available)
        if (preferred_band == beerocks::eFreqType::FREQ_AUTO) {
            preferred_band_is_available = true;
        } else {
            for (const auto &radios_info : m_radios_info) {
                if (radios_info->sta_iface.empty())
                    continue;
                if (!radios_info->sta_wlan_hal) {
                    LOG(WARNING) << "Sta_hal of " << radios_info->sta_iface << " is null";
                    continue;
                }
                auto radio = radio_bands.find(radios_info->hostap_iface);
                if (radio == radio_bands.end()) {
                    continue;
                }
                if (preferred_band == radio->second) {
                    preferred_band_is_available = true;
                }
            }
        }

        LOG_IF(!preferred_band_is_available, DEBUG) << "Preferred backhaul band is not available";

        bool success        = true;
        bool scan_triggered = false;

        for (const auto &radios_info : m_radios_info) {
            if (radios_info->sta_iface.empty())
                continue;

            if (!radios_info->sta_wlan_hal) {
                LOG(WARNING) << "Sta_hal of " << radios_info->sta_iface << " is null";
                continue;
            }

            auto radio = radio_bands.find(radios_info->hostap_iface);
            if (radio == radio_bands.end()) {
                continue;
            }

            if (preferred_band_is_available && preferred_band != beerocks::eFreqType::FREQ_AUTO &&
                preferred_band != radio->second) {
                LOG(DEBUG) << "slave iface=" << radios_info->sta_iface
                           << " is not of the preferred backhaul band";
                continue;
            }

            pending_slave_sta_ifaces.insert(radios_info->sta_iface);

            if (!radios_info->sta_wlan_hal->initiate_scan()) {
                LOG(ERROR) << "initiate_scan for iface " << radios_info->sta_iface << " failed!";
                platform_notify_error(bpl::eErrorCode::BH_SCAN_FAILED_TO_INITIATE_SCAN,
                                      "iface='" + radios_info->sta_iface + "'");
                success = false;
                break;
            }
            scan_triggered = true;
            LOG(INFO) << "wait for scan results on iface " << radios_info->sta_iface;
        }

        if (!success || !scan_triggered) {
            LOG_IF(!scan_triggered, DEBUG) << "no sta hal is available for scan";
            FSM_MOVE_STATE(RESTART);
        } else {
            FSM_MOVE_STATE(WAIT_FOR_SCAN_RESULTS);
            skip_select              = true;
            state_time_stamp_timeout = std::chrono::steady_clock::now() +
                                       std::chrono::seconds(WAIT_FOR_SCAN_RESULTS_TIMEOUT_SECONDS);
        }
        break;
    }
    case EState::WAIT_FOR_SCAN_RESULTS: {
        if (std::chrono::steady_clock::now() > state_time_stamp_timeout) {
            LOG(DEBUG) << "scan timed out";
            auto db = AgentDB::get();
            platform_notify_error(bpl::eErrorCode::BH_SCAN_TIMEOUT,
                                  "SSID='" + db->device_conf.back_radio.ssid + "'");

            state_attempts++;
            FSM_MOVE_STATE(INITIATE_SCAN);
            break;
        }

        skip_select = false;
        break;
    }
    case EState::WIRELESS_CONFIG_4ADDR_MODE: {

        // Disconnect is necessary before changing 4addr mode, to make sure wpa_supplicant is not using the iface
        if (hidden_ssid) {
            for (auto &radios_info : m_radios_info) {
                if (!radios_info->sta_wlan_hal || radios_info->sta_iface.empty())
                    continue;
                std::string iface = radios_info->sta_iface;
                radios_info->sta_wlan_hal->disconnect();
                radios_info->sta_wlan_hal->set_4addr_mode(true);
            }
        } else {
            auto active_hal = get_wireless_hal();
            active_hal->disconnect();
            active_hal->set_4addr_mode(true);
        }
        FSM_MOVE_STATE(WIRELESS_ASSOCIATE_4ADDR);
        skip_select = true;
        break;
    }
    case EState::WIRELESS_ASSOCIATE_4ADDR: {

        // Get the HAL for the connected interface
        auto active_hal = get_wireless_hal();

        if (roam_flag) {
            selected_bssid         = roam_selected_bssid;
            selected_bssid_channel = roam_selected_bssid_channel;
            if (!active_hal->roam(tlvf::mac_from_string(selected_bssid), selected_bssid_channel)) {
                platform_notify_error(bpl::eErrorCode::BH_ROAMING,
                                      "BSSID='" + selected_bssid + "'");
                stop_on_failure_attempts--;
                FSM_MOVE_STATE(RESTART);
                break;
            }
        }

        if (hidden_ssid) {
            std::string iface;

            for (auto it = pending_slave_sta_ifaces.cbegin();
                 it != pending_slave_sta_ifaces.end();) {
                iface          = *it;
                auto iface_hal = get_wireless_hal(iface);

                if (!iface_hal) {
                    LOG(ERROR) << "Slave for iface " << iface << " not found!";
                    break;
                }

                iface_hal->refresh_radio_info();

                if (son::wireless_utils::which_freq_type(
                        iface_hal->get_radio_info().frequency_band) == beerocks::FREQ_24G &&
                    pending_slave_sta_ifaces.size() > 1) {
                    ++it;
                    LOG(DEBUG) << "skipping 2.4GHz iface " << iface
                               << " while other ifaces are available";
                    continue;
                }

                it = pending_slave_sta_ifaces.erase(it);
                break;
            }

            {
                auto db                          = AgentDB::get();
                db->backhaul.selected_iface_name = std::move(iface);
            }
            active_hal = get_wireless_hal();
        }

        AgentDB::sDeviceConf::sBackRadio credentials;
        std::string selected_iface;
        {
            auto db        = AgentDB::get();
            credentials    = db->device_conf.back_radio;
            selected_iface = db->backhaul.selected_iface_name;
        }
        if (active_hal->connect(credentials.ssid, credentials.pass, credentials.security_type,
                                credentials.mem_only_psk, selected_bssid, selected_bssid_channel,
                                hidden_ssid)) {
            LOG(DEBUG) << "successful call to active_hal->connect(), bssid=" << selected_bssid
                       << ", channel=" << selected_bssid_channel.first
                       << ", freq type=" << selected_bssid_channel.second
                       << ", iface=" << selected_iface;
        } else {
            LOG(ERROR) << "connect command failed for iface " << selected_iface;
            FSM_MOVE_STATE(INITIATE_SCAN);
            break;
        }

        FSM_MOVE_STATE(WIRELESS_ASSOCIATE_4ADDR_WAIT);
        state_attempts           = 0;
        skip_select              = true;
        state_time_stamp_timeout = std::chrono::steady_clock::now() +
                                   std::chrono::seconds(MAX_WIRELESS_ASSOCIATE_TIMEOUT_SECONDS);
        break;
    }
    case EState::WIRELESS_ASSOCIATE_4ADDR_WAIT: {

        auto db  = AgentDB::get();
        auto now = std::chrono::steady_clock::now();
        if (now > state_time_stamp_timeout) {
            LOG(ERROR) << "associate wait timeout";
            if (hidden_ssid) {
                if (pending_slave_sta_ifaces.empty()) {
                    LOG(ERROR) << "hidden ssid association failed for all ifaces";
                    platform_notify_error(
                        bpl::eErrorCode::BH_SCAN_EXCEEDED_MAXIMUM_FAILED_SCAN_ATTEMPTS,
                        "attempts=" + std::to_string(MAX_FAILED_SCAN_ATTEMPTS) + ", SSID='" +
                            db->device_conf.back_radio.ssid + "'");
                } else {
                    FSM_MOVE_STATE(WIRELESS_ASSOCIATE_4ADDR);
                    break;
                }
            } else {

                if (roam_flag) {
                    FSM_MOVE_STATE(RESTART);
                    roam_flag = false;
                    break;
                }

                stop_on_failure_attempts--;
                platform_notify_error(bpl::eErrorCode::BH_ASSOCIATE_4ADDR_TIMEOUT,
                                      "SSID='" + db->device_conf.back_radio.ssid + "', iface='" +
                                          db->backhaul.selected_iface_name + "'");

                if (!selected_bssid.empty()) {
                    ap_blacklist_entry &entry = ap_blacklist[selected_bssid];
                    entry.timestamp           = now;
                    entry.attempts++;
                    LOG(DEBUG) << "updating bssid " << selected_bssid
                               << " blacklist entry, attempts=" << entry.attempts;
                }
                roam_flag = false;
            }
            FSM_MOVE_STATE(INITIATE_SCAN);
        }
        break;
    }
    case EState::WIRELESS_WAIT_FOR_RECONNECT: {
        auto now = std::chrono::steady_clock::now();
        if (now > state_time_stamp_timeout) {
            LOG(DEBUG) << "reconnect wait timed out";
            // The teardown obligation was recorded when the established backhaul was lost. Keep
            // it set while leaving the reconnect grace state so a later RESTART tears down the
            // fronthaul BSSs.

            // increment attempts count in blacklist
            if (!selected_bssid.empty()) {
                auto &entry     = ap_blacklist[selected_bssid];
                entry.timestamp = now;
                entry.attempts++;
                LOG(DEBUG) << "updating bssid " << selected_bssid
                           << " blacklist entry, attempts=" << entry.attempts
                           << ", max_allowed attempts=" << AP_BLACK_LIST_FAILED_ATTEMPTS_THRESHOLD;
            }

            FSM_MOVE_STATE(INITIATE_SCAN);
        }
        break;
    }
    default: {
        LOG(ERROR) << "backhaul_fsm_wireless() Invalid state: " << int(m_eFSMState);
        return false;
    }
    }
    return (true);
}

bwl::WiFiSec BackhaulManager::wsc_to_bwl_authentication(WSC::eWscAuth authtype)
{
    switch (authtype) {
    case WSC::eWscAuth::WSC_AUTH_WPAPSK:
        if (authtype & WSC::eWscAuth::WSC_AUTH_WPA2PSK) {
            return bwl::WiFiSec::WPA_WPA2_PSK;
        }
        return bwl::WiFiSec::WPA_PSK;
    case WSC::eWscAuth::WSC_AUTH_WPA2PSK:
        if (authtype & WSC::eWscAuth::WSC_AUTH_SAE) {
            return bwl::WiFiSec::WPA2_WPA3_PSK;
        }
        return bwl::WiFiSec::WPA2_PSK;
    case WSC::eWscAuth::WSC_AUTH_WPA:
        if (authtype & WSC::eWscAuth::WSC_AUTH_WPA2) {
            return bwl::WiFiSec::WPA_WPA2_ENTERPRISE;
        }
        return bwl::WiFiSec::WPA_ENTERPRISE;
    case WSC::eWscAuth::WSC_AUTH_WPA2:
        if (authtype & WSC::eWscAuth::WSC_AUTH_SAE) {
            return bwl::WiFiSec::OWE;
        }
        return bwl::WiFiSec::WPA2_ENTERPRISE;
    case WSC::eWscAuth::WSC_AUTH_SAE:
        return bwl::WiFiSec::WPA3_PSK;
    case WSC::eWscAuth::WSC_AUTH_OPEN:
        return bwl::WiFiSec::None;
    case WSC::eWscAuth::WSC_AUTH_INVALID:
        return bwl::WiFiSec::Invalid;
    default:
        return bwl::WiFiSec::Invalid;
    }
}

bool BackhaulManager::handle_slave_backhaul_message(int fd, ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto beerocks_header = message_com::parse_intel_vs_message(cmdu_rx);
    if (!beerocks_header) {
        LOG(WARNING) << "Not a beerocks vendor specific message";
        return true;
    }

    // Validate BACKHAUL action
    if (beerocks_header->action() != beerocks_message::ACTION_BACKHAUL) {
        LOG(ERROR) << "Invalid message action received: action=" << int(beerocks_header->action())
                   << ", action_op=" << int(beerocks_header->action_op());
        return false;
    }

    // Handle messages
    switch (beerocks_header->action_op()) {
    case beerocks_message::ACTION_BACKHAUL_REGISTER_REQUEST: {

        m_agent_fd      = fd;
        auto agent_name = std::string("agent");
        LOG(DEBUG) << "Assigning FD (" << fd << ") to " << agent_name;
        m_cmdu_server->set_client_name(fd, agent_name);

        if (!m_agent_ucc_listener && m_ucc_server) {
            m_agent_ucc_listener =
                std::make_unique<agent_ucc_listener>(*this, cert_cmdu_tx, std::move(m_ucc_server));
            if (!m_agent_ucc_listener) {
                LOG(ERROR) << "failed creating agent_ucc_listener";
                return false;
            }

            // Install handlers for WFA-CA commands
            beerocks::beerocks_ucc_listener::CommandHandlers handlers;
            handlers.on_dev_reset_default =
                [&](int fd, const std::unordered_map<std::string, std::string> &params) {
                    handle_dev_reset_default(fd, params);
                };
            handlers.on_dev_set_config =
                [&](const std::unordered_map<std::string, std::string> &params,
                    std::string &err_string) { return handle_dev_set_config(params, err_string); };
            m_agent_ucc_listener->set_handlers(handlers);
        }

        LOG(DEBUG) << "Received ACTION_BACKHAUL_REGISTER_REQUEST";

        auto register_response =
            message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_REGISTER_RESPONSE>(
                cmdu_tx);

        if (register_response == nullptr) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        send_cmdu(fd, cmdu_tx);
        LOG(DEBUG) << "Sent ACTION_BACKHAUL_REGISTER_RESPONSE";
        break;
    }

    case beerocks_message::ACTION_BACKHAUL_ENABLE: {

        LOG(DEBUG) << "Received ACTION_BACKHAUL_ENABLE";

        auto db = AgentDB::get();

        // Adding only radios which does not exist in the backhaul m_radios_info list.
        // This allows to keep the backhaul connection if exists and report "connected" to the Agent
        // immediately.
        for (auto radio : db->get_radios_list()) {
            if (!radio) {
                continue;
            }

            auto found =
                std::find_if(m_radios_info.begin(), m_radios_info.end(),
                             [&](const std::shared_ptr<sRadioInfo> &radio_info) {
                                 if ((!radio->front.iface_name.empty() &&
                                      radio_info->hostap_iface == radio->front.iface_name) ||
                                     (!radio_info->sta_iface.empty() &&
                                      radio_info->sta_iface == radio->back.iface_name)) {
                                     return true;
                                 }
                                 return false;
                             });

            LOG(DEBUG) << "Radio found=" << (found != m_radios_info.end());

            auto radio_info = std::shared_ptr<sRadioInfo>();
            if (found == m_radios_info.end()) {
                // If a radio hasn't been found in the radios_info lists then add it.
                radio_info                  = std::make_shared<sRadioInfo>();
                radio_info->hostap_iface    = radio->front.iface_name;
                radio_info->sta_iface       = radio->back.iface_name;
                radio_info->primary_channel = radio->wifi_channel.get_channel();

                LOG(DEBUG) << "Pushing new Radio";
                m_radios_info.push_back(radio_info);
            } else {
                radio_info = *found;
                LOG(DEBUG) << "Updating new Radio";
            }

            radio_info->radio_mac = radio->front.iface_mac;
        }

        // Notify channel scan task that all ap_manager processes have joined.
        m_task_pool.send_event(eTaskType::CHANNEL_SCAN,
                               ChannelScanTask::eEvent::BACKHAUL_MANAGER_ENABLE);

        if (m_eFSMState >= EState::CONNECTED) {
        }

        // If we're already connected, send a notification to the slave
        if (FSM_IS_IN_STATE(OPERATIONAL)) {

            // Send a connection notification to the Agent right away.
            FSM_MOVE_STATE(CONNECTED);
            break;
        }

        if (db->device_conf.local_gw) {
            FSM_MOVE_STATE(ENABLED);
            break;
        }

        if (db->device_conf.back_radio.backhaul_preferred_radio_band ==
            beerocks::eFreqType::FREQ_UNKNOWN) {
            LOG(DEBUG) << "Unknown backhaul preferred radio band, setting to auto";
            m_sConfig.backhaul_preferred_radio_band = beerocks::eFreqType::FREQ_AUTO;
        } else {
            m_sConfig.backhaul_preferred_radio_band =
                db->device_conf.back_radio.backhaul_preferred_radio_band;
        }

        // Change mixed state to WPA2
        if (db->device_conf.back_radio.security_type == bwl::WiFiSec::WPA_WPA2_PSK) {
            db->device_conf.back_radio.security_type = bwl::WiFiSec::WPA2_PSK;
        }

        LOG(DEBUG) << "Agent is ready, proceeding" << std::endl
                   << "SSID: " << db->device_conf.back_radio.ssid << ", Pass: ****"
                   << ", Security: " << db->device_conf.back_radio.security_type
                   << ", Bridge: " << db->bridge.iface_name
                   << ", Wired: " << db->ethernet.wan.iface_name;

        FSM_MOVE_STATE(ENABLED);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_UPDATE_STOP_ON_FAILURE_ATTEMPTS_REQUEST: {
        LOG(DEBUG) << "Received ACTION_BACKHAUL_UPDATE_STOP_ON_FAILURE_ATTEMPTS_REQUEST";
        auto request_in = beerocks_header->addClass<
            beerocks_message::cACTION_BACKHAUL_UPDATE_STOP_ON_FAILURE_ATTEMPTS_REQUEST>();
        if (!request_in) {
            LOG(ERROR)
                << "addClass cACTION_BACKHAUL_UPDATE_STOP_ON_FAILURE_ATTEMPTS_REQUEST failed";
            return false;
        }
        configuration_stop_on_failure_attempts = request_in->attempts();
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_REQUEST: {
        LOG(DEBUG) << "ACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_REQUEST";

        auto request =
            beerocks_header
                ->addClass<beerocks_message::cACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_REQUEST>();
        if (!request) {
            LOG(ERROR) << "addClass cACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_REQUEST failed";
            return false;
        }
        std::string sta_mac = tlvf::mac_to_string(request->params().mac);
        bool ap_busy        = false;
        bool bwl_error      = false;
        if (unassociated_rssi_measurement_header_id == -1) {
            auto response = message_com::create_vs_message<
                beerocks_message::cACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE>(
                cmdu_tx, beerocks_header->id());
            if (response == nullptr) {
                LOG(ERROR) << "Failed building "
                              "ACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE message!";
                break;
            }
            response->mac() = tlvf::mac_from_string(sta_mac);
            send_cmdu(m_agent_fd, cmdu_tx);
            LOG(DEBUG) << "send ACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE, sta_mac = "
                       << sta_mac;
            if (get_wireless_hal()->unassoc_rssi_measurement(
                    sta_mac, request->params().channel,
                    (beerocks::eWiFiBandwidth)request->params().bandwidth,
                    request->params().vht_center_frequency, request->params().measurement_delay,
                    request->params().mon_ping_burst_pkt_num)) {
            } else {
                bwl_error = true;
                LOG(ERROR) << "unassociated_sta_rssi_measurement failed!";
            }

            unassociated_rssi_measurement_header_id = beerocks_header->id();
            LOG(DEBUG) << "CLIENT_RX_RSSI_MEASUREMENT_REQUEST, mac = " << sta_mac
                       << " channel = " << int(request->params().channel) << " bandwidth="
                       << beerocks::utils::convert_bandwidth_to_string(
                              (beerocks::eWiFiBandwidth)request->params().bandwidth);
        } else {
            ap_busy = true;
            LOG(WARNING)
                << "busy!, send response to retry CLIENT_RX_RSSI_MEASUREMENT_REQUEST, mac = "
                << sta_mac;
        }

        if (ap_busy || bwl_error) {
            auto response = message_com::create_vs_message<
                beerocks_message::cACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE>(
                cmdu_tx, beerocks_header->id());
            if (response == nullptr) {
                LOG(ERROR) << "Failed building ACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE "
                              "message!";
                break;
            }
            response->params().result.mac = request->params().mac;
            response->params().rx_rssi    = beerocks::RSSI_INVALID;
            response->params().rx_snr     = beerocks::SNR_INVALID;
            response->params().rx_packets = -1;
            send_cmdu(m_agent_fd, cmdu_tx);
        }
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_ZWDFS_RADIO_DETECTED: {
        auto msg_in =
            beerocks_header->addClass<beerocks_message::cACTION_BACKHAUL_ZWDFS_RADIO_DETECTED>();
        if (!msg_in) {
            LOG(ERROR) << "addClass cACTION_BACKHAUL_ZWDFS_RADIO_DETECTED failed";
            return false;
        }

        auto front_iface_name = msg_in->front_iface_name_str();

        LOG(DEBUG) << "Received ACTION_BACKHAUL_ZWDFS_RADIO_DETECTED from front_radio="
                   << front_iface_name;

        auto removed_it = std::remove_if(m_radios_info.begin(), m_radios_info.end(),
                                         [&](const std::shared_ptr<sRadioInfo> &radio_info) {
                                             return radio_info->hostap_iface == front_iface_name;
                                         });

        m_radios_info.erase(removed_it, m_radios_info.end());

        // Notify channel selection task on zwdfs radio re-connect
        m_task_pool.send_event(eTaskType::CHANNEL_SELECTION,
                               ChannelSelectionTask::eEvent::AP_ENABLED, &front_iface_name);

        break;
    }
    case beerocks_message::ACTION_BACKHAUL_AP_DISABLED_NOTIFICATION: {
        auto msg_in = beerocks_header
                          ->addClass<beerocks_message::cACTION_BACKHAUL_AP_DISABLED_NOTIFICATION>();
        if (!msg_in) {
            LOG(ERROR) << "addClass cACTION_BACKHAUL_AP_DISABLED_NOTIFICATION failed";
            return false;
        }

        // TODO: Remove when moving channel selection task to Agent context as part of PPM-1680.
        auto front_iface_name = msg_in->iface_str();
        // notify channel selection task on radio disconnect
        m_task_pool.send_event(eTaskType::CHANNEL_SELECTION,
                               ChannelSelectionTask::eEvent::AP_DISABLED, &front_iface_name);

        break;
    }
    case beerocks_message::ACTION_BACKHAUL_DISCONNECT_COMMAND: {

        LOG(DEBUG) << "ACTION_BACKHAUL_DISCONNECT_COMMAND is received, when active state is "
                   << FSM_CURR_STATE_STR;

        // ControllerConnectivityTask sends this command after Controller recovery has failed. It
        // is authoritative in every Backhaul FSM state, including STOPPED. Enter RESTART so the
        // Agent receives a disconnected notification with fronthaul teardown requested; the
        // normal retry policy may return the Backhaul Manager to STOPPED afterward.
        m_teardown_fronthaul_on_disconnect = true;
        if (!FSM_IS_IN_STATE(RESTART)) {
            FSM_MOVE_STATE(RESTART);
        }
        break;
    }

    case beerocks_message::ACTION_BACKHAUL_RECONNECT_COMMAND: {
        LOG(DEBUG) << "ACTION_BACKHAUL_RECONNECT_COMMAND is received, when active state is "
                   << FSM_CURR_STATE_STR;

        auto db = AgentDB::get();

        // ControllerConnectivityTask sends this after Controller connectivity over the current
        // backhaul has timed out and a stored wireless link is available. Keep the fronthaul up
        // during the bounded recovery attempt. A link association clears this per-attempt flag,
        // while ControllerConnectivityTask keeps the recovery deadline until Controller discovery.
        m_teardown_fronthaul_on_disconnect = true;

        if (db->backhaul.connection_type == AgentDB::sBackhaul::eConnectionType::Wireless) {
            FSM_MOVE_STATE(INIT_HAL);
        } else {
            FSM_MOVE_STATE(RESTART);
        }
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST: {
        LOG(TRACE) << "received ACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST";
        auto request =
            beerocks_header
                ->addClass<beerocks_message::cACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST>();
        if (!request) {
            LOG(ERROR) << "addClass ACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST failed";
            return false;
        }

        const sMacAddr &radio_mac = request->radio_mac();

        LOG(DEBUG) << "handle cACTION_BACKHAUL_WIFI_CREDENTIALS_UPDATE_REQUEST for bsta "
                   << radio_mac;
        auto sta_wlan_hal = get_wireless_hal(radio_mac);
        if (!sta_wlan_hal) {
            return false;
        }

        son::wireless_utils::sBssInfoConf bss_info_conf;
        auto config_data = request->wifi_credentials();
        if (!config_data) {
            LOG(ERROR) << "getting config data entry has failed!";
            return false;
        }

        bwl::WiFiSec sec = wsc_to_bwl_authentication(config_data->authentication_type_attr().data);
        if (sec == bwl::WiFiSec::Invalid) {
            LOG(ERROR) << "Failed to get a valid WiFi security protocol";
            return false;
        }

        // This parameter is unused in connect function for a STA, which is our case.
        // We just create a valid parameter for compilation purpose.
        std::pair<uint8_t, beerocks::eFreqType> channel =
            std::make_pair(0, beerocks::eFreqType::FREQ_24G);
        sta_wlan_hal->connect(config_data->ssid_str(), config_data->network_key_str(), sec, false,
                              tlvf::mac_to_string(config_data->bssid_attr().data), channel, false);
        break;
    }
    case beerocks_message::ACTION_BACKHAUL_MLD_UPDATE_REQUEST: {
        auto request =
            beerocks_header->addClass<beerocks_message::cACTION_BACKHAUL_MLD_UPDATE_REQUEST>();
        if (!request) {
            LOG(ERROR) << "addClass ACTION_BACKHAUL_MLD_UPDATE_REQUEST failed";
            return false;
        }

        const sMacAddr &radio_mac = request->radio_mac();

        LOG(DEBUG) << "handle ACTION_BACKHAUL_MLD_UPDATE_REQUEST for bsta on radio " << radio_mac;
        auto sta_wlan_hal = get_wireless_hal(radio_mac);
        if (!sta_wlan_hal) {
            LOG(ERROR) << "Failed to get wireless hal for radio " << radio_mac;
            return false;
        }

        if (!sta_wlan_hal->update_mld_unit(request->mld_unit())) {
            LOG(ERROR) << "Failed to update MLD Unit";
            return false;
        }

        // Only update mode if unit update succeeded
        if (!sta_wlan_hal->update_mld_mode(request->mld_mode())) {
            LOG(ERROR) << "Failed to update MLD Mode";
            return false;
        }

        break;
    }
    case beerocks_message::ACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT: {
        LOG(TRACE) << "received ACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT";
        auto request =
            beerocks_header
                ->addClass<beerocks_message::cACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT>();
        if (!request) {
            LOG(ERROR) << "addClass ACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT failed";
            return false;
        }

        const sMacAddr &radio_mac = request->radio_mac();

        LOG(DEBUG) << "handle ACTION_BACKHAUL_WIFI_ENABLE_DISABLE_ENDPOINT for bsta on radio "
                   << radio_mac;
        auto sta_wlan_hal = get_wireless_hal(radio_mac);
        if (!sta_wlan_hal) {
            LOG(ERROR) << "Failed to get wireless hal for radio " << radio_mac;
            return false;
        }

        sta_wlan_hal->enable_disable_ep(static_cast<bool>(request->enable()));

        break;
    }
    case beerocks_message::ACTION_BACKHAUL_WIRED_ONBOARDING_FAILED: {
        LOG(WARNING) << "Wired onboarding failed, falling back to wireless backhaul";

        // Keep this flag set across the BackhaulManager restart so ENABLED falls through to the
        // wireless path instead of selecting the same wired candidate again.
        m_skip_wired_backhaul = true;

        if (FSM_IS_IN_STATE(CONNECTED) || FSM_IS_IN_STATE(OPERATIONAL)) {
            FSM_MOVE_STATE(RESTART);
        }

        break;
    }
    case beerocks_message::ACTION_BACKHAUL_WIRED_CONTROLLER_DETECTED: {
        auto request =
            beerocks_header
                ->addClass<beerocks_message::cACTION_BACKHAUL_WIRED_CONTROLLER_DETECTED>();
        if (!request) {
            LOG(ERROR) << "addClass cACTION_BACKHAUL_WIRED_CONTROLLER_DETECTED failed";
            return false;
        }

        // AP-Autoconfiguration responses are consumed by the agent task. This action forwards the
        // response ingress interface so BackhaulManager can switch back to wired only when the
        // controller was actually reached through a configured wired candidate.
        handle_wired_controller_detected(request->iface_index());

        break;
    }
    default: {
        bool handled =
            m_task_pool.handle_cmdu(cmdu_rx, 0, sMacAddr(), sMacAddr(), fd, beerocks_header);
        if (!handled) {
            LOG(ERROR) << "Unhandled message received from the Agent: "
                       << int(beerocks_header->action_op());
            return false;
        }
        return true;
    }
    }

    return true;
}

bool BackhaulManager::handle_1905_1_message(ieee1905_1::CmduMessageRx &cmdu_rx,
                                            uint32_t iface_index, const sMacAddr &dst_mac,
                                            const sMacAddr &src_mac)
{
    /*
     * return values:
     * true if the message was handled by the backhaul manager
     * false if the message needs to be forwarded by the calling function
     */
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RENEW_MESSAGE: {
        auto db = AgentDB::get();
        if (src_mac != db->controller_info.bridge_mac) {
            LOG(INFO) << "current controller_bridge_mac=" << db->controller_info.bridge_mac
                      << " but renew came from src_mac=" << src_mac << ", ignoring";
            return true;
        }
        // According to IEEE 1905.1, there should be a separate renew per frequency band. However,
        // Multi-AP overrides this and says that all radios have to restart WSC when a renew is
        // received. The actual handling is done in the slaves, so forward it to the slaves by
        // returning false.
        return false;
    }
    case ieee1905_1::eMessageType::BACKHAUL_STEERING_REQUEST_MESSAGE: {
        return handle_backhaul_steering_request(cmdu_rx, src_mac, iface_index);
    }
    case ieee1905_1::eMessageType::VENDOR_SPECIFIC_MESSAGE: {
        // We should not handle vendor specific messages here, return false so the message will
        // be forwarded and will not be passed to the task_pool.
        return false;
    }
    default: {
        // TODO add a warning once all vendor specific flows are replaced with EasyMesh
        // flows, since we won't expect a 1905 message not handled in this function
        return m_task_pool.handle_cmdu(cmdu_rx, iface_index, dst_mac, src_mac,
                                       beerocks::net::FileDescriptor::invalid_descriptor);
    }
    }
}

bool BackhaulManager::handle_slave_1905_1_message(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                  uint32_t iface_index, const sMacAddr &dst_mac,
                                                  const sMacAddr &src_mac)
{
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::FAILED_CONNECTION_MESSAGE: {
        return handle_slave_failed_connection_message(cmdu_rx, src_mac);
    }
    default: {
        bool handled = m_task_pool.handle_cmdu(cmdu_rx, iface_index, dst_mac, src_mac,
                                               beerocks::net::FileDescriptor::invalid_descriptor);
        if (!handled) {
            LOG(DEBUG) << "Unhandled 1905 message " << std::hex << int(cmdu_rx.getMessageType())
                       << ", forwarding to controller...";

            auto db = AgentDB::get();
            if (db->controller_info.bridge_mac == beerocks::net::network_utils::ZERO_MAC) {
                LOG(DEBUG) << "Controller MAC unknown. Dropping message.";
                return false;
            }

            // Send the CMDU to the broker
            return forward_cmdu_to_broker(cmdu_rx, db->controller_info.bridge_mac, db->bridge.mac,
                                          db->bridge.iface_name);
        }

        return true;
    }
    }
}

bool BackhaulManager::send_slaves_enable()
{
    auto iface_hal = get_wireless_hal();
    auto db        = AgentDB::get();
    for (const auto &radio_info : m_radios_info) {
        auto notification =
            message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_ENABLE_APS_REQUEST>(
                cmdu_tx);

        if (notification == nullptr) {
            LOG(ERROR) << "Failed building message!";
            return false;
        }

        notification->set_iface(radio_info->hostap_iface);

        // enable wireless backhaul interface on the selected channel
        if (radio_info->sta_iface == db->backhaul.selected_iface_name) {
            notification->channel() = iface_hal->get_channel();
            // Set default bw 0 (20Mhz) to cover most cases.
            // Since channel operates in 20Mhz center_channel is the same as the main channel.
            // Need to figure out how to get bw parameter of the selected channel (PPM-643).
            notification->bandwidth()      = eWiFiBandwidth::BANDWIDTH_20;
            notification->center_channel() = notification->channel();
        }
        // Uninitialized CMDU parameters remain zero.
        // Channel zero is used to trigger ACS on radio which does not have BH link
        // TODO: This flow is valid only for MxL platforms (PPM-1928)

        LOG(DEBUG) << "Send enable to radio " << radio_info->hostap_iface
                   << ", channel = " << int(notification->channel())
                   << ", center_channel = " << int(notification->center_channel());

        send_cmdu(m_agent_fd, cmdu_tx);
    }

    if (!apply_qos_management_settings()) {
        LOG(ERROR) << "Failed applying QoS management settings";
        return false;
    }

    return true;
}

bool BackhaulManager::send_slaves_tear_down()
{
    auto msg =
        message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_RADIO_TEAR_DOWN_REQUEST>(
            cmdu_tx);
    if (!msg) {
        LOG(ERROR) << "Failed building cACTION_BACKHAUL_RADIO_TEAR_DOWN_REQUEST";
        return false;
    }
    if (!send_cmdu(m_agent_fd, cmdu_tx)) {
        LOG(ERROR) << "Failed to send cACTION_BACKHAUL_RADIO_TEAR_DOWN_REQUEST";
        return false;
    }

    return true;
}

bool BackhaulManager::hal_event_handler(bwl::base_wlan_hal::hal_event_ptr_t event_ptr,
                                        std::string iface)
{
    if (!event_ptr) {
        LOG(ERROR) << "Invalid event!";
        return false;
    }

    // TODO: TEMP!
    LOG(DEBUG) << "Got event " << int(event_ptr->first) << " from iface " << iface;

    // AP Event & Data
    typedef bwl::sta_wlan_hal::Event Event;
    auto event = (Event)(event_ptr->first);
    auto data  = event_ptr->second.get();

    switch (event) {

    case Event::Primary_VLAN_ID_Changed: {
        auto msg = static_cast<bwl::sACTION_BACKHAUL_PRIMARY_VLAN_ID_CHANGED_NOTIFICATION *>(data);
        if (!msg) {
            LOG(ERROR) << "Primary VLAN ID changed notification not found";
            return false;
        }

        auto db = AgentDB::get();
        if (iface != db->backhaul.selected_iface_name) {
            LOG(DEBUG) << "Ignoring Primary VLAN ID change on inactive iface " << iface;
            break;
        }
        if (!db->traffic_separation.is_enabled) {
            LOG(DEBUG) << "Ignoring Primary VLAN ID change while Traffic Separation policy is "
                          "explicitly disabled";
            break;
        }
        if (db->traffic_separation.primary_vlan_id == msg->multi_ap_primary_vlan_id) {
            break;
        }

        LOG(INFO) << "Multi-AP Primary VLAN ID changed on iface " << iface << ": "
                  << db->traffic_separation.primary_vlan_id << " -> "
                  << msg->multi_ap_primary_vlan_id;
        db->traffic_separation.primary_vlan_id = msg->multi_ap_primary_vlan_id;

        auto request = message_com::create_vs_message<
            beerocks_message::cACTION_BACKHAUL_APPLY_VLAN_POLICY_REQUEST>(cmdu_tx);
        if (!request || !send_cmdu(m_agent_fd, cmdu_tx)) {
            LOG(ERROR) << "Failed requesting VLAN policy application after Primary VLAN ID change";
            return false;
        }
        break;
    }
    case Event::Connected: {
#if defined(USE_PRPLMESH_WHM)
        // Any backhaul connection ends the first-boot DPP chirp campaign for this process.
        if (m_dpp_chirp.state != eDppChirpState::DONE) {
            LOG(INFO) << "DPP auto-chirp DONE: backhaul connected on iface=" << iface;
            m_dpp_chirp.state = eDppChirpState::DONE;
        }
        m_dpp_chirp.restart_bsta = false;
#endif

        auto iface_hal = get_wireless_hal(iface);
        if (!iface_hal) {
            LOG(ERROR) << "Slave for iface " << iface << " not found!";
            break;
        }
        auto bssid = tlvf::mac_from_string(iface_hal->get_bssid());

        LOG(DEBUG) << "WPA EVENT_CONNECTED on iface=" << iface;
        LOG(DEBUG) << "successfully connected to bssid=" << bssid
                   << " on channel=" << (iface_hal->get_channel()) << " on iface=" << iface;

        const bool certification_mode = AgentDB::get()->device_conf.certification_mode;
        if (certification_mode) {
            /* When the station is connected we wanted to enable
               3addr multicast packets entering the system.
            */
            iface_hal->set_3addr_mcast(true);
        }

        // refresh_radio_info() reads the radio through WBAPI and takes AMX, so it must not run
        // inside the AgentDB scope below. Refresh the radios and count the 5 GHz bSTA interfaces
        // here; the hidden-SSID band checks below use the result.
        int sta_iface_count_5ghz = 0;
        if (FSM_IS_IN_STATE(WIRELESS_ASSOCIATE_4ADDR_WAIT) && hidden_ssid) {
            iface_hal->refresh_radio_info();
            for (const auto &sta_iface : slave_sta_ifaces) {
                auto hal = get_wireless_hal(sta_iface);
                if (!hal) {
                    break;
                }
                hal->refresh_radio_info();
                if (son::wireless_utils::which_freq_type(hal->get_radio_info().frequency_band) ==
                    beerocks::FREQ_5G) {
                    ++sta_iface_count_5ghz;
                }
            }
        }
        auto db = AgentDB::get();
        if (iface == db->backhaul.selected_iface_name && !hidden_ssid) {
            //this is generally not supposed to happen
            LOG(WARNING) << "event iface=" << iface
                         << ", selected iface=" << db->backhaul.selected_iface_name
                         << ", hidden_ssid=" << hidden_ssid;
        }

        // Try adding wireless backhaul STA interface to the bridge in case there is no
        // entity (hostapd) that adds it automaticaly.
        auto bridge        = db->bridge.iface_name;
        auto bridge_ifaces = beerocks::net::network_utils::linux_get_iface_list_from_bridge(bridge);
        if (!beerocks::net::network_utils::linux_add_iface_to_bridge(bridge, iface)) {
            LOG(INFO) << "The wireless interface " << iface << " is already in the bridge";
        }

        // This event may come as a result of enabling the backhaul, but also as a result
        // of steering. *Only* in case it was the result of steering, we need to send a steering
        // response.
        if ((m_backhaul_steering_bssid != beerocks::net::network_utils::ZERO_MAC) &&
            (m_backhaul_steering_bssid == bssid)) {

            m_backhaul_steering_bssid = beerocks::net::network_utils::ZERO_MAC;
            m_timer_manager->remove_timer(m_backhaul_steering_timer);

            if (!create_backhaul_steering_response(wfa_map::tlvErrorCode::eReasonCode::RESERVED,
                                                   bssid)) {
                LOG(ERROR) << "Failed to build Backhaul Steering Response message";
                return false;
            }

            // During a roam, transport may still be rebuilding its bridge interface socket. Send
            // the response directly through the newly connected backhaul interface instead of
            // relying on the transport-selected bridge path.
            LOG(DEBUG) << "Sending BACKHAUL_STA_STEERING_RESPONSE_MESSAGE on iface " << iface;
            if (!send_cmdu_to_broker(cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac, iface,
                                     beerocks::transport::messages::CmduTxMessage::IF_TYPE_NET)) {
                LOG(ERROR) << "Failed to send Backhaul Steering Response on iface " << iface;
                return false;
            }
        }

        // TODO: Need to unite WAIT_WPS and WIRELESS_ASSOCIATE_4ADDR_WAIT handling
        if (FSM_IS_IN_STATE(WAIT_WPS) || FSM_IS_IN_STATE(WIRELESS_ASSOCIATE_4ADDR_WAIT) ||
            FSM_IS_IN_STATE(WIRELESS_WAIT_FOR_RECONNECT)) {
            auto msg = static_cast<bwl::sACTION_BACKHAUL_CONNECTED_NOTIFICATION *>(data);
            if (!msg) {
                LOG(ERROR) << "ACTION_BACKHAUL_CONNECTED_NOTIFICATION not found on Connected event";
                return false;
            }
            LOG(INFO) << "Multi-AP-Profile: " << msg->multi_ap_profile
                      << ", Multi-AP Primary VLAN ID: " << msg->multi_ap_primary_vlan_id;

            if (db->bsta_mld_configuration) {
                db->bsta_mld_configuration->ap_mld_mac          = msg->ap_mld_mac_addr;
                db->bsta_mld_configuration->mld_config.mld_mac  = msg->bsta_mld_mac_addr;
                db->bsta_mld_configuration->mld_config.mld_ssid = iface_hal->get_ssid();

                LOG(DEBUG) << "bsta info values added to the DB: "
                           << " mld ssid: " << db->bsta_mld_configuration->mld_config.mld_ssid
                           << " bsta_mld_mac: " << db->bsta_mld_configuration->mld_config.mld_mac
                           << " ap_mld_mac: " << db->bsta_mld_configuration->ap_mld_mac;
            }

            if (!db->traffic_separation.is_enabled) {
                LOG(DEBUG) << "Ignoring connected backhaul Primary VLAN ID while Traffic "
                              "Separation policy is explicitly disabled";
            } else {
                db->traffic_separation.primary_vlan_id = msg->multi_ap_primary_vlan_id;
            }
            db->backhaul.backhaul_bss_multi_ap_profile = msg->multi_ap_profile;

            auto request = message_com::create_vs_message<
                beerocks_message::cACTION_BACKHAUL_APPLY_VLAN_POLICY_REQUEST>(cmdu_tx);

            // Send the message to one of the son_slaves.
            send_cmdu(m_agent_fd, cmdu_tx);
        }

        if (FSM_IS_IN_STATE(WAIT_WPS)) {
            db->backhaul.selected_iface_name = iface;
            db->backhaul.connection_type     = AgentDB::sBackhaul::eConnectionType::Wireless;
            LOG(DEBUG) << "WPS scan completed successfully on iface = " << iface
                       << ", enabling all APs";

            // Send slave enable the AP's
            send_slaves_enable();
            FSM_MOVE_STATE(CONNECTED);
        }
        if (FSM_IS_IN_STATE(WIRELESS_ASSOCIATE_4ADDR_WAIT)) {
            LOG(DEBUG) << "successful connect on iface=" << iface;
            if (hidden_ssid) {
                const auto &bwl_radio_info = iface_hal->get_radio_info();
                for (const auto &radio_info : m_radios_info) {
                    if (radio_info->sta_iface == iface) {
                        auto radio = db->radio(iface);
                        if (!radio) {
                            continue;
                        }
                        /* prevent low filter radio from connecting to high band in any case */
                        if (son::wireless_utils::which_freq_type(bwl_radio_info.frequency_band) ==
                                beerocks::FREQ_5G &&
                            radio->sta_iface_filter_low &&
                            !son::wireless_utils::is_low_subband(bwl_radio_info.channel)) {
                            LOG(DEBUG) << "iface " << iface
                                       << " is connected on low 5G band with filter, aborting";
                            FSM_MOVE_STATE(WIRELESS_CONFIG_4ADDR_MODE);
                            return true;
                        }
                        /* prevent unfiltered ("high") radio from connecting to low band, unless we have only 2 radios */
                        if (son::wireless_utils::which_freq_type(bwl_radio_info.frequency_band) ==
                                beerocks::FREQ_5G &&
                            !radio->sta_iface_filter_low &&
                            son::wireless_utils::is_low_subband(bwl_radio_info.channel) &&
                            sta_iface_count_5ghz > 1) {
                            LOG(DEBUG) << "iface " << iface
                                       << " is connected on low 5G band with filter, aborting";
                            FSM_MOVE_STATE(WIRELESS_CONFIG_4ADDR_MODE);
                            return true;
                        }
                    }
                }
            }
            roam_flag      = false;
            state_attempts = 0;

            // Send slaves to enable the AP's
            send_slaves_enable();

            FSM_MOVE_STATE(CONNECTED);
        } else if (FSM_IS_IN_STATE(WIRELESS_WAIT_FOR_RECONNECT)) {
            LOG(DEBUG) << "reconnected successfully, continuing";

            m_teardown_fronthaul_on_disconnect = false;

            // Finish an interrupted CONNECTED state before becoming operational. Otherwise a
            // quick reconnect can skip the notification that starts Agent AP autoconfiguration.
            if (m_reconnect_pending_connection ||
                (db->device_conf.local_controller && !db->device_conf.local_gw)) {
                FSM_MOVE_STATE(CONNECTED);
            } else {
                FSM_MOVE_STATE(OPERATIONAL);
            }
            m_reconnect_pending_connection = false;
        }
    } break;

    case Event::Disconnected: {
        if (FSM_IS_IN_STATE(WAIT_WPS)) {
            return true;
        }
        auto db = AgentDB::get();
        if (db->device_conf.certification_mode) {
            /* When the station is disconnected we wanted to disable
               3addr multicast packets entering the system.
            */
            auto iface_hal = get_wireless_hal(iface);
            if (iface_hal) {
                iface_hal->set_3addr_mcast(false);
            }
        }
        if (iface == db->backhaul.selected_iface_name) {
            if (FSM_IS_IN_STATE(OPERATIONAL) || FSM_IS_IN_STATE(CONNECTED)) {
                m_reconnect_pending_connection = FSM_IS_IN_STATE(CONNECTED);

                // If this event comes as a result of a steering request, then do not consider it
                // as an error.
                if (m_backhaul_steering_bssid == beerocks::net::network_utils::ZERO_MAC) {
                    platform_notify_error(bpl::eErrorCode::BH_DISCONNECTED,
                                          "Backhaul disconnected on operational state");
                    stop_on_failure_attempts--;
                }

                state_time_stamp_timeout =
                    std::chrono::steady_clock::now() +
                    std::chrono::seconds(WIRELESS_WAIT_FOR_RECONNECT_TIMEOUT);

                // Record the loss of an established backhaul before entering the reconnect grace
                // state. A successful reconnect clears this flag, while any hard failure or
                // restart during the grace period propagates the teardown request to the Agent.
                m_teardown_fronthaul_on_disconnect = true;
                FSM_MOVE_STATE(WIRELESS_WAIT_FOR_RECONNECT);
            } else if (FSM_IS_IN_STATE(WIRELESS_ASSOCIATE_4ADDR_WAIT)) {
                if (!data) {
                    LOG(ERROR) << "Disconnected event without data!";
                    return false;
                }
                roam_flag = false;
                auto msg =
                    static_cast<bwl::sACTION_BACKHAUL_DISCONNECT_REASON_NOTIFICATION *>(data);
                if (msg->disconnect_reason == uint32_t(DEAUTH_REASON_PASSPHRASE_MISMACH)) {
                    //enter bssid to black_list trigger timer
                    auto local_time_stamp = std::chrono::steady_clock::now();
                    auto local_bssid      = tlvf::mac_to_string(msg->bssid);
                    LOG(DEBUG) << "insert bssid = " << local_bssid << " to backhaul blacklist";
                    ap_blacklist_entry entry;
                    entry.timestamp           = local_time_stamp;
                    entry.attempts            = AP_BLACK_LIST_FAILED_ATTEMPTS_THRESHOLD;
                    ap_blacklist[local_bssid] = entry;
                    platform_notify_error(bpl::eErrorCode::BH_ASSOCIATE_4ADDR_FAILURE,
                                          "SSID='" + db->device_conf.back_radio.ssid +
                                              "', BSSID='" + local_bssid + "', DEAUTH_REASON='" +
                                              std::to_string(msg->disconnect_reason));
                    stop_on_failure_attempts--;
                    FSM_MOVE_STATE(INITIATE_SCAN);
                }

            } else {
                platform_notify_error(bpl::eErrorCode::BH_DISCONNECTED,
                                      "Backhaul disconnected non operational state");
                stop_on_failure_attempts--;
                FSM_MOVE_STATE(RESTART);
            }
        }

    } break;

    case Event::Terminating: {

        LOG(DEBUG) << "wpa_supplicant terminated, restarting";
        platform_notify_error(bpl::eErrorCode::BH_WPA_SUPPLICANT_TERMINATED,
                              "wpa_supplicant terminated");
        stop_on_failure_attempts--;
        if (FSM_IS_IN_STATE(OPERATIONAL) || FSM_IS_IN_STATE(CONNECTED)) {
            m_teardown_fronthaul_on_disconnect = true;
        }
        FSM_MOVE_STATE(RESTART);

    } break;

    case Event::ScanResults: {
        if (FSM_IS_IN_STATE(WAIT_WPS)) {
            return true;
        }
        if (FSM_IS_IN_STATE(OPERATIONAL) &&
            m_backhaul_steering_bssid != beerocks::net::network_utils::ZERO_MAC) {

            LOG(DEBUG) << "Received scan results while a steering bssid is set.";

            auto active_hal = get_wireless_hal();
            if (!active_hal) {
                LOG(ERROR) << "Couldn't get active HAL";
                return false;
            }

            LOG(DEBUG) << "Steering to BSSID " << m_backhaul_steering_bssid
                       << ", channel=" << m_backhaul_steering_channel.first
                       << ", freq type=" << m_backhaul_steering_channel.second;
            auto associate =
                active_hal->roam(m_backhaul_steering_bssid, m_backhaul_steering_channel);
            if (!associate) {
                LOG(ERROR) << "Couldn't associate active HAL with bssid: "
                           << m_backhaul_steering_bssid;

                auto response = create_backhaul_steering_response(
                    wfa_map::tlvErrorCode::eReasonCode::
                        BACKHAUL_STEERING_REQUEST_REJECTED_TARGET_BSS_SIGNAL_NOT_SUITABLE,
                    m_backhaul_steering_bssid);

                if (!response) {
                    LOG(ERROR) << "Failed to build Backhaul Steering Response message.";
                    return false;
                }

                auto db = AgentDB::get();
                send_cmdu_to_broker(cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);

                // Steering operation has failed so cancel it to avoid sending a second reply when
                // timer expires.
                cancel_backhaul_steering_operation();

                return false;
            }
            // Resetting m_backhaul_steering_bssid is done by a timer.
            // Sending the steering response is done when receiving
            // the CONNECTED event.
            return true;
        }
        if (!FSM_IS_IN_STATE(WAIT_FOR_SCAN_RESULTS)) {
            LOG(DEBUG) << "not waiting for scan results, ignoring event";
            return true;
        }

        LOG(DEBUG) << "scan results available for iface " << iface;
        pending_slave_sta_ifaces.erase(iface);

        if (pending_slave_sta_ifaces.empty()) {
            LOG(DEBUG) << "scan results ready";
            get_scan_measurement();
            if (!select_bssid()) {
                LOG(DEBUG) << "couldn't find a suitable BSSID";
                FSM_MOVE_STATE(INITIATE_SCAN);
                state_attempts++;
                return false;
            } else {
                FSM_MOVE_STATE(WIRELESS_CONFIG_4ADDR_MODE);
            }
        }

    } break;

    case Event::ChannelSwitch: {

    } break;

    case Event::STA_Unassoc_RSSI: {

        if (!data) {
            LOG(ERROR) << "STA_Unassoc_RSSI without data!";
            return false;
        }

        auto msg = static_cast<bwl::sACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE *>(data);

        LOG(DEBUG) << "ACTION_CONTROL_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE for mac "
                   << msg->params.result.mac << " id = " << unassociated_rssi_measurement_header_id;

        if (unassociated_rssi_measurement_header_id > -1) {
            auto response = message_com::create_vs_message<
                beerocks_message::cACTION_BACKHAUL_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE>(cmdu_tx);

            if (response == nullptr) {
                LOG(ERROR) << "Failed building message!";
                break;
            }
            response->params().result.mac        = msg->params.result.mac;
            response->params().result.channel    = msg->params.result.channel;
            response->params().result.rssi       = msg->params.result.rssi;
            response->params().rx_phy_rate_100kb = msg->params.rx_phy_rate_100kb;
            response->params().tx_phy_rate_100kb = msg->params.tx_phy_rate_100kb;
            response->params().rx_rssi           = msg->params.rx_rssi;
            response->params().rx_snr            = msg->params.rx_snr;
            response->params().rx_packets        = msg->params.rx_packets;
            response->params().src_module        = msg->params.src_module;

            send_cmdu(m_agent_fd, cmdu_tx);
        } else {
            LOG(ERROR) << "sta_unassociated_rssi_measurement_header_id == -1";
        }
    } break;
    case Event::Affiliated_Link_Connected: {
        auto msg = static_cast<bwl::sACTION_BACKHAUL_UPDATE_MLD_MAC_NOTIFICATION *>(data);
        auto db  = AgentDB::get();
        if (msg && db->bsta_mld_configuration) {

            // SSID, AP and bSTA MLD MAC are updated in case of Connected Event Comes before MLD Config
            if (db->bsta_mld_configuration->mld_config.mld_ssid.empty()) {
                auto iface_hal = get_wireless_hal(iface);
                if (iface_hal) {
                    db->bsta_mld_configuration->mld_config.mld_ssid = iface_hal->get_ssid();
                }
            }
            if (msg->ap_mld_mac_address != beerocks::net::network_utils::ZERO_MAC) {
                db->bsta_mld_configuration->ap_mld_mac = msg->ap_mld_mac_address;
            }
            if (msg->bsta_mld_mac_address != beerocks::net::network_utils::ZERO_MAC) {
                db->bsta_mld_configuration->mld_config.mld_mac = msg->bsta_mld_mac_address;
            }

            auto it = db->bsta_mld_configuration->affiliated_bstas.find(msg->ruid);
            if (it == db->bsta_mld_configuration->affiliated_bstas.end()) {
                LOG(ERROR) << "RUID: " << msg->ruid << "not found in bSTA MLD Config";
                return false;
            }
            it->second.mac_addr = msg->affiliated_mac_address;
            LOG(DEBUG) << "Updated DB with affilited mac: " << it->second.mac_addr
                       << "SSID: " << db->bsta_mld_configuration->mld_config.mld_ssid
                       << "ap_mld_mac: " << db->bsta_mld_configuration->ap_mld_mac
                       << "bsta_mld_mac: " << db->bsta_mld_configuration->mld_config.mld_mac;

            m_task_pool.send_event(eTaskType::TOPOLOGY,
                                   TopologyTask::eEvent::BSTA_MLD_AFFILIATED_LINK_CHANGED);
        } else {
            LOG(ERROR) << "Affiliated_Link_Connected empty message or bSTA configuration";
        }
    } break;
    case Event::Dpp_Enrollee_Event: {
#if defined(USE_PRPLMESH_WHM)
        auto msg = static_cast<bwl::sta_dpp::sEnrolleeEvent *>(data);
        if (msg) {
            handle_dpp_enrollee_event(iface, msg->type, msg->freq);
        }
#endif
    } break;
    case Event::Dpp_Cce_Scan_Done: {
#if defined(USE_PRPLMESH_WHM)
        auto msg = static_cast<bwl::sta_dpp::sCceScanDone *>(data);
        if (msg) {
            handle_dpp_cce_scan_done(iface, msg->ok);
        }
#endif
    } break;
    // Unhandled events
    default: {
        LOG(ERROR) << "Unhandled event: " << int(event);
        return false;
    }
    }

    return true;
}

bool BackhaulManager::select_bssid()
{
    int max_rssi_24     = beerocks::RSSI_INVALID;
    int max_rssi_5_best = beerocks::RSSI_INVALID;
    int max_rssi_5_high = beerocks::RSSI_INVALID;
    int max_rssi_5_low  = beerocks::RSSI_INVALID;
    std::string best_bssid_5, best_bssid_5_high, best_bssid_5_low, best_bssid_24;
    int best_bssid_channel_5 = 0, best_bssid_channel_5_high = 0, best_bssid_channel_5_low = 0,
        best_bssid_channel_24 = 0;
    std::string best_24_sta_iface, best_5_high_sta_iface, best_5_low_sta_iface, best_5_sta_iface;

    // Support up to 256 scan results
    std::vector<bwl::sScanResult> scan_results;

    std::string ssid;
    sMacAddr preferred_bssid;
    std::map<std::string, bool> low_band_filters;
    {
        auto db         = AgentDB::get();
        ssid            = db->device_conf.back_radio.ssid;
        preferred_bssid = db->backhaul.preferred_bssid;
        for (const auto &info : m_radios_info) {
            auto radio = db->radio(info->sta_iface);
            if (radio) {
                low_band_filters.emplace(info->sta_iface, radio->sta_iface_filter_low);
            }
        }
    }
    const auto select_iface = [](const std::string &iface) {
        auto db                          = AgentDB::get();
        db->backhaul.selected_iface_name = iface;
    };

    LOG(DEBUG) << "select_bssid: SSID = " << ssid;

    for (const auto &radio_info : m_radios_info) {

        if (radio_info->sta_iface.empty() || !radio_info->sta_wlan_hal) {
            LOG(DEBUG) << "skipping empty iface";
            continue;
        }

        std::string &iface = radio_info->sta_iface;

        LOG(DEBUG) << "select_bssid: iface  = " << iface;
        int num_of_results = radio_info->sta_wlan_hal->get_scan_results(ssid, scan_results);
        LOG(DEBUG) << "Scan Results: " << num_of_results;

        for (auto &scan_result : scan_results) {

            auto bssid = tlvf::mac_to_string(scan_result.bssid);
            LOG(DEBUG) << "select_bssid: bssid = " << bssid
                       << ", channel = " << int(scan_result.channel) << " iface = " << iface
                       << ", rssi=" << int(scan_result.rssi);

            auto ap_blacklist_it = ap_blacklist.find(bssid);
            if (ap_blacklist_it != ap_blacklist.end()) {
                ap_blacklist_entry &entry = ap_blacklist_it->second;
                if (std::chrono::steady_clock::now() >
                    (entry.timestamp + std::chrono::seconds(AP_BLACK_LIST_TIMEOUT_SECONDS))) {
                    LOG(DEBUG) << " bssid = " << bssid
                               << " aged and removed from backhaul blacklist";
                    ap_blacklist.erase(bssid);
                } else if (entry.attempts >= AP_BLACK_LIST_FAILED_ATTEMPTS_THRESHOLD) {
                    LOG(DEBUG) << " bssid = " << bssid << " is blacklisted, skipping";
                    continue;
                }
            }
            if (roam_flag) {
                if ((bssid == roam_selected_bssid) &&
                    (scan_result.channel == roam_selected_bssid_channel.first &&
                     scan_result.freq_type == roam_selected_bssid_channel.second)) {
                    LOG(DEBUG) << "roaming flag on  - found bssid match = " << roam_selected_bssid
                               << " roam_selected_bssid_channel = "
                               << int(roam_selected_bssid_channel.first)
                               << " freq type = " << roam_selected_bssid_channel.second;
                    select_iface(iface);
                    return true;
                }
            } else if ((preferred_bssid != beerocks::net::network_utils::ZERO_MAC) &&
                       (tlvf::mac_from_string(bssid) == preferred_bssid)) {
                LOG(DEBUG) << "preferred bssid - found bssid match = " << bssid;
                selected_bssid_channel = {scan_result.channel, scan_result.freq_type};
                selected_bssid         = std::move(bssid);
                select_iface(iface);
                return true;
            } else if (scan_result.freq_type == eFreqType::FREQ_5G) {
                auto radio = low_band_filters.find(radio_info->sta_iface);
                if (radio == low_band_filters.end()) {
                    return false;
                }
                if (radio->second && son::wireless_utils::which_subband(scan_result.channel) ==
                                         beerocks::LOW_SUBBAND) {
                    // iface with low filter - best low
                    if (scan_result.rssi > max_rssi_5_low) {
                        max_rssi_5_low           = scan_result.rssi;
                        best_bssid_5_low         = bssid;
                        best_bssid_channel_5_low = scan_result.channel;
                        best_5_low_sta_iface     = iface;
                    }

                } else if (!radio->second && son::wireless_utils::which_subband(
                                                 scan_result.channel) == beerocks::HIGH_SUBBAND) {
                    // iface without low filter (high filter or bypass) - best high
                    if (scan_result.rssi > max_rssi_5_high) {
                        max_rssi_5_high           = scan_result.rssi;
                        best_bssid_5_high         = bssid;
                        best_bssid_channel_5_high = scan_result.channel;
                        best_5_high_sta_iface     = iface;
                    }
                }

                if (scan_result.rssi > max_rssi_5_best) {
                    // best 5G (low/high)
                    max_rssi_5_best      = scan_result.rssi;
                    best_bssid_5         = bssid;
                    best_bssid_channel_5 = scan_result.channel;
                    best_5_sta_iface     = iface;
                }

            } else if (scan_result.freq_type == eFreqType::FREQ_24G) {
                // best 2.4G
                if (scan_result.rssi > max_rssi_24) {
                    max_rssi_24           = scan_result.rssi;
                    best_bssid_24         = bssid;
                    best_bssid_channel_24 = scan_result.channel;
                    best_24_sta_iface     = iface;
                }
            } else {
                LOG(WARNING) << "scan results for 6ghz band: NOT YET IMPLEMENTED";
            }
        }
    }

    if (!best_bssid_24.empty()) {
        LOG(DEBUG) << "BEST - 2.4Ghz          - " << best_24_sta_iface
                   << " - BSSID: " << best_bssid_24 << ", Channel: " << int(best_bssid_channel_24)
                   << ", RSSI: " << int(max_rssi_24);
    } else {
        LOG(DEBUG) << "BEST - 2.4Ghz          - Not Found!";
    }

    if (!best_bssid_5_low.empty()) {
        LOG(DEBUG) << "BEST - 5Ghz (Low)      - " << best_5_low_sta_iface
                   << " - BSSID: " << best_bssid_5_low
                   << ", Channel: " << int(best_bssid_channel_5_low)
                   << ", RSSI: " << int(max_rssi_5_low);
    } else {
        LOG(DEBUG) << "BEST - 5Ghz (Low)      - Not Found!";
    }

    if (!best_bssid_5_high.empty()) {
        LOG(DEBUG) << "BEST - 5Ghz (High)     - " << best_5_high_sta_iface
                   << " - BSSID: " << best_bssid_5_high
                   << ", Channel: " << int(best_bssid_channel_5_high)
                   << ", RSSI: " << int(max_rssi_5_high);
    } else {
        LOG(DEBUG) << "BEST - 5Ghz (High)     - Not Found!";
    }

    if (!best_bssid_5.empty()) {
        LOG(DEBUG) << "BEST - 5Ghz (Absolute) - " << best_5_sta_iface
                   << " - BSSID: " << best_bssid_5 << ", Channel: " << int(best_bssid_channel_5)
                   << ", RSSI: " << int(max_rssi_5_best);
    } else {
        LOG(DEBUG) << "BEST - 5Ghz (Absolute) - Not Found!";
    }

    if (max_rssi_5_high != beerocks::RSSI_INVALID &&
        (best_5_sta_iface == best_5_low_sta_iface || best_5_low_sta_iface.empty()) &&
        son::wireless_utils::which_subband(best_bssid_channel_5) == beerocks::HIGH_SUBBAND) {

        max_rssi_5_best      = max_rssi_5_high;
        best_bssid_5         = best_bssid_5_high;
        best_bssid_channel_5 = best_bssid_channel_5_high;
        best_5_sta_iface     = best_5_high_sta_iface;

    } else if (max_rssi_5_low != beerocks::RSSI_INVALID &&
               (best_5_sta_iface == best_5_high_sta_iface || best_5_high_sta_iface.empty()) &&
               son::wireless_utils::which_subband(best_bssid_channel_5) == beerocks::LOW_SUBBAND) {

        max_rssi_5_best      = max_rssi_5_low;
        best_bssid_5         = best_bssid_5_low;
        best_bssid_channel_5 = best_bssid_channel_5_low;
        best_5_sta_iface     = best_5_low_sta_iface;
    }

    if (!best_bssid_5.empty()) {
        LOG(DEBUG) << "Selected 5Ghz - " << best_5_sta_iface << " - BSSID: " << best_bssid_5
                   << ", Channel: " << int(best_bssid_channel_5)
                   << ", RSSI: " << int(max_rssi_5_best);
    } else {
        LOG(DEBUG) << "Selected 5Ghz - Not Found!";
    }

    // Select the base backhaul interface
    if (((max_rssi_24 == beerocks::RSSI_INVALID) && (max_rssi_5_best == beerocks::RSSI_INVALID)) ||
        roam_flag) {
        // TODO: ???
        return false;
    } else if (max_rssi_24 == beerocks::RSSI_INVALID) {
        selected_bssid         = std::move(best_bssid_5);
        selected_bssid_channel = {best_bssid_channel_5, eFreqType::FREQ_5G};
        select_iface(best_5_sta_iface);
    } else if (max_rssi_5_best == beerocks::RSSI_INVALID) {
        selected_bssid         = std::move(best_bssid_24);
        selected_bssid_channel = {best_bssid_channel_24, eFreqType::FREQ_24G};
        select_iface(best_24_sta_iface);
    } else if ((max_rssi_5_best > RSSI_THRESHOLD_5GHZ)) {
        selected_bssid         = std::move(best_bssid_5);
        selected_bssid_channel = {best_bssid_channel_5, eFreqType::FREQ_5G};
        select_iface(best_5_sta_iface);
    } else if (max_rssi_24 < max_rssi_5_best + RSSI_BAND_DELTA_THRESHOLD) {
        selected_bssid         = std::move(best_bssid_5);
        selected_bssid_channel = {best_bssid_channel_5, eFreqType::FREQ_5G};
        select_iface(best_5_sta_iface);
    } else {
        selected_bssid         = std::move(best_bssid_24);
        selected_bssid_channel = {best_bssid_channel_24, eFreqType::FREQ_24G};
        select_iface(best_24_sta_iface);
    }

    if (!get_wireless_hal()) {
        LOG(ERROR) << "Slave for interface " << AgentDB::get()->backhaul.selected_iface_name
                   << " NOT found!";
        return false;
    }

    return true;
}

void BackhaulManager::get_scan_measurement()
{
    // Support up to 256 scan results
    std::vector<bwl::sScanResult> scan_results;
    // Own the SSID snapshot: HAL calls below must run after releasing AgentDB.
    const std::string ssid = AgentDB::get()->device_conf.back_radio.ssid;

    LOG(DEBUG) << "get_scan_measurement: SSID = " << ssid;
    scan_measurement_list.clear();
    for (auto &radio_info : m_radios_info) {

        if (radio_info->sta_iface.empty()) {
            LOG(DEBUG) << "skipping empty iface";
            continue;
        }
        if (!radio_info->sta_wlan_hal) {
            continue;
        }

        std::string &iface = radio_info->sta_iface;
        LOG(DEBUG) << "get_scan_measurement: iface  = " << iface;
        int num_of_results = radio_info->sta_wlan_hal->get_scan_results(ssid, scan_results);
        LOG(DEBUG) << "Scan Results: " << int(num_of_results);
        if (num_of_results < 0) {
            LOG(ERROR) << "get_scan_results failed!";
            return;
        } else if (num_of_results == 0) {
            continue;
        }

        for (auto &scan_result : scan_results) {

            auto bssid = tlvf::mac_to_string(scan_result.bssid);
            LOG(DEBUG) << "get_scan_measurement: bssid = " << bssid
                       << ", channel = " << int(scan_result.channel) << " iface = " << iface;

            auto it = scan_measurement_list.find(bssid);
            if (it != scan_measurement_list.end()) {
                //updating rssi if stronger
                if (scan_result.rssi > it->second.rssi) {
                    LOG(DEBUG) << "updating scan rssi for bssid = " << bssid
                               << " channel = " << int(scan_result.channel)
                               << " rssi = " << int(it->second.rssi) << " to -> "
                               << int(scan_result.rssi);
                    it->second.rssi = scan_result.rssi;
                }
            } else {
                //insert new entry
                beerocks::net::sScanResult scan_measurement;

                scan_measurement.mac         = scan_result.bssid;
                scan_measurement.channel     = scan_result.channel;
                scan_measurement.rssi        = scan_result.rssi;
                scan_measurement_list[bssid] = scan_measurement;
                LOG(DEBUG) << "insert scan to list bssid = " << bssid
                           << " channel = " << int(scan_result.channel)
                           << " rssi = " << int(scan_result.rssi);
            }
        }
    }
}

std::shared_ptr<bwl::sta_wlan_hal> BackhaulManager::get_wireless_hal(const std::string &iface)
{
    // If the iface argument is empty, use the selected wireless interface
    const std::string *iface_ptr = &iface;
    auto db                      = AgentDB::get();
    if (iface.empty()) {
        iface_ptr = &db->backhaul.selected_iface_name;
    }

    for (auto &radio_info : m_radios_info) {
        if (radio_info->sta_iface == *iface_ptr) {
            return radio_info->sta_wlan_hal;
        }
    }
    return {};
}

std::shared_ptr<bwl::sta_wlan_hal> BackhaulManager::get_wireless_hal(const sMacAddr &radio_mac)
{
    auto radio_it = std::find_if(
        m_radios_info.begin(), m_radios_info.end(),
        [&radio_mac](const auto &radio_info) { return radio_info->radio_mac == radio_mac; });

    if (radio_it == m_radios_info.end()) {
        LOG(ERROR) << "Invalid radio " << radio_mac;
        return nullptr;
    }

    return (*radio_it)->sta_wlan_hal;
}

bool BackhaulManager::handle_slave_failed_connection_message(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                             const sMacAddr &src_mac)
{
    // TODO: need to move this function to the link metrics task after the task will be moved to the
    // Agent context. PPM-1681.
    auto db = AgentDB::get();
    if (!db->link_metrics_policy.report_unsuccessful_associations) {
        // do nothing, no need to report
        return true;
    }

    db->link_metrics_policy.number_of_reports_in_last_minute++;

    // Calculate if reporting is needed
    auto now = std::chrono::steady_clock::now();
    auto elapsed_time_m =
        std::chrono::duration_cast<std::chrono::minutes>(
            now - db->link_metrics_policy.failed_association_last_reporting_time_point)
            .count();

    // When we receive the first failed connection,
    // store the time to failed_association_last_reporting_time_point
    if (db->link_metrics_policy.failed_association_last_reporting_time_point ==
        std::chrono::steady_clock::time_point::min()) {
        db->link_metrics_policy.failed_association_last_reporting_time_point = now;
    }

    // Start the counting from the beginning if the last report was more then a minute ago also sets
    // the last reporting time to now.
    if (elapsed_time_m >= 1) {
        db->link_metrics_policy.number_of_reports_in_last_minute             = 0;
        db->link_metrics_policy.failed_association_last_reporting_time_point = now;
    }

    if (db->link_metrics_policy.number_of_reports_in_last_minute >
        db->link_metrics_policy.failed_associations_maximum_reporting_rate) {
        // we exceeded the maximum reports allowed
        // do nothing, no need to report
        LOG(WARNING)
            << "received failed connection, but exceeded the maximum number of reports in a minute:"
            << db->link_metrics_policy.failed_associations_maximum_reporting_rate;
        return true;
    }

    const auto mid = cmdu_rx.getMessageId();
    LOG(DEBUG) << "Sending FAILED_CONNECTION_MESSAGE, mid=" << std::hex << int(mid);

    return forward_cmdu_to_broker(cmdu_rx, db->controller_info.bridge_mac, db->bridge.mac,
                                  db->bridge.iface_name);
}

bool BackhaulManager::handle_backhaul_steering_request(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                       const sMacAddr &src_mac,
                                                       uint32_t iface_index)
{
    const auto mid = cmdu_rx.getMessageId();
    LOG(DEBUG) << "Received BACKHAUL_STA_STEERING message, mid=" << std::hex << mid;

    auto bh_sta_steering_req = cmdu_rx.getClass<wfa_map::tlvBackhaulSteeringRequest>();
    if (!bh_sta_steering_req) {
        LOG(WARNING) << "Failed cmdu_rx.getClass<wfa_map::tlvBackhaulSteeringRequest>(), mid="
                     << std::hex << mid;
        return false;
    }

    // build ACK message CMDU
    auto cmdu_tx_header = cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE);
    if (!cmdu_tx_header) {
        LOG(ERROR) << "cmdu creation of type ACK_MESSAGE, has failed";
        return false;
    }

    const auto bridge_mac         = AgentDB::get()->bridge.mac;
    const auto ingress_iface      = beerocks::net::network_utils::linux_get_iface_name(iface_index);
    const auto ingress_iface_type = ingress_iface.empty()
                                        ? beerocks::transport::messages::CmduTxMessage::IF_TYPE_NONE
                                        : beerocks::transport::messages::CmduTxMessage::IF_TYPE_NET;

    if (iface_index != 0 && ingress_iface.empty()) {
        LOG(WARNING) << "Unable to resolve Backhaul Steering Request ingress iface_index="
                     << iface_index << "; using transport-selected response path";
    }

    auto send_to_originator = [&](const char *message_name) {
        LOG(DEBUG) << "Sending " << message_name
                   << (ingress_iface.empty() ? " using transport-selected path"
                                             : " on ingress iface " + ingress_iface);
        if (send_cmdu_to_broker(cmdu_tx, src_mac, bridge_mac, ingress_iface, ingress_iface_type)) {
            return true;
        }

        LOG(ERROR) << "Failed to send " << message_name;
        return false;
    };

    if (!send_to_originator("ACK message to the Backhaul Steering Request originator")) {
        return false;
    }

    auto channel    = bh_sta_steering_req->target_channel_number();
    auto oper_class = bh_sta_steering_req->operating_class();
    auto bssid      = bh_sta_steering_req->target_bssid();

    auto is_valid_channel = son::wireless_utils::is_channel_in_operating_class(oper_class, channel);

    if (!is_valid_channel) {
        LOG(WARNING) << "Unable to steer to BSSID " << bssid
                     << ": Invalid channel number (oper_class=" << oper_class
                     << ", channel=" << channel << ")";

        auto response = create_backhaul_steering_response(
            wfa_map::tlvErrorCode::eReasonCode::
                BACKHAUL_STEERING_REQUEST_REJECTED_CANNOT_OPERATE_ON_CHANNEL_SPECIFIED,
            bssid);

        if (!response) {
            LOG(ERROR) << "Failed to build Backhaul Steering Response message.";
            return false;
        }

        if (!send_to_originator("Backhaul Steering Response")) {
            return false;
        }

        return false;
    }

    /*
        TODO: BACKHAUL_STA_STEERING can be accepted in wired backhaul too.
              Code below is incorrect in that case.
    */
    auto active_hal = get_wireless_hal();
    if (!active_hal) {
        LOG(ERROR) << "Couldn't get active HAL";
        return false;
    }

    // If current BSSID is the same as the specified target BSSID, then do not steer and send a
    // response immediately.
    if (tlvf::mac_from_string(active_hal->get_bssid()) == bssid) {
        LOG(WARNING) << "Current BSSID matches target BSSID " << bssid << ". No steering required.";

        auto response =
            create_backhaul_steering_response(wfa_map::tlvErrorCode::eReasonCode::RESERVED, bssid);

        if (!response) {
            LOG(ERROR) << "Failed to build Backhaul Steering Response message.";
            return false;
        }

        if (!send_to_originator("Backhaul Steering Response")) {
            return false;
        }

        return true;
    }

    auto freq_type = son::wireless_utils::which_freq_op_cls(oper_class);
    if (freq_type == beerocks::FREQ_UNKNOWN) {
        LOG(ERROR) << "Unknown frequency type. must be 2.4GHz, 5GHz or 6GHz";
        return false;
    }

    // Trigger (asynchronously) a scan of the target BSSID on the target channel.
    // The steering itself will be done when the scan results are received.
    // If this function call fails for some reason (for example because a scan was already in
    // progress - We don't know if the supplicant returns a failure or not in that case), there is
    // still the possibility that we receive scan results and do the steering. Thus do not send a
    // Backhaul Steering Response message with "error" result code if this function fails nor return
    // false, just log a warning and let the execution continue. If we do not steer after the
    // timeout elapses, a response will anyway be sent to the controller.
    auto scan_result = active_hal->scan_bss(bssid, channel, freq_type);
    if (!scan_result) {
        LOG(WARNING) << "Failed to scan for the target BSSID: " << bssid << " on channel "
                     << channel << ".";
    }

    // If a timer exists already, it means that there is a steering on-going. What are we supposed
    // to do in such a case? Send the response for the first request immediately? Or send only a
    // response for the second request?
    // This doesn't seem to be specified. Thus, what we do here is OK: only send a response for the
    // second request.
    if (m_backhaul_steering_timer != beerocks::net::FileDescriptor::invalid_descriptor) {
        cancel_backhaul_steering_operation();
    }

    // We should only send a Backhaul Steering Response message with "success" result code if we
    // succeed to associate with the specified BSSID within 10 seconds.
    // Set the channel and BSSID of the target BSS so we can use them later.
    m_backhaul_steering_bssid   = bssid;
    m_backhaul_steering_channel = {channel, freq_type};

    // Create a timer to check if this Backhaul Steering Request times out.
    m_backhaul_steering_timer = m_timer_manager->add_timer(
        "Backhaul Steering Timeout", backhaul_steering_timeout, std::chrono::milliseconds::zero(),
        [this, bssid](int fd, beerocks::EventLoop &loop) {
            cancel_backhaul_steering_operation();

            // We'll end up in this situation only if an attempt to scan and associate was made, but
            // we didn't manage to actually connect within 10 seconds, so that's probably indicative
            // of bad reception.
            // There is no suitable reason code for "timeout" so "target BSS signal not suitable" is
            // used as it seems to be the more appropriate of all the reason codes available.
            create_backhaul_steering_response(
                wfa_map::tlvErrorCode::eReasonCode::
                    BACKHAUL_STEERING_REQUEST_REJECTED_TARGET_BSS_SIGNAL_NOT_SUITABLE,
                bssid);

            LOG(DEBUG)
                << "Steering request timed out. Sending BACKHAUL_STA_STEERING_RESPONSE_MESSAGE";
            auto db = AgentDB::get();
            send_cmdu_to_broker(cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);
            return true;
        });
    if (m_backhaul_steering_timer == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Failed to create the backhaul steering request timeout timer";
        return false;
    }
    LOG(DEBUG) << "Backhaul steering request timeout timer created with fd = "
               << m_backhaul_steering_timer;
    return true;
}

bool BackhaulManager::create_backhaul_steering_response(
    wfa_map::tlvErrorCode::eReasonCode error_code, const sMacAddr &target_bssid)
{
    auto cmdu_tx_header =
        cmdu_tx.create(0, ieee1905_1::eMessageType::BACKHAUL_STEERING_RESPONSE_MESSAGE);
    if (!cmdu_tx_header) {
        LOG(ERROR) << "Failed to create Backhaul Steering Response message";
        return false;
    }

    auto bh_steering_resp_tlv = cmdu_tx.addClass<wfa_map::tlvBackhaulSteeringResponse>();
    if (!bh_steering_resp_tlv) {
        LOG(ERROR) << "Couldn't addClass<wfa_map::tlvBackhaulSteeringResponse>";
        return false;
    }

    auto active_hal = get_wireless_hal();
    if (!active_hal) {
        LOG(ERROR) << "Couldn't get active HAL";
        return false;
    }

    auto interface = active_hal->get_iface_name();

    auto db = AgentDB::get();

    auto radio = db->radio(interface);
    if (!radio) {
        return false;
    }

    sMacAddr sta_mac = radio->back.iface_mac;

    LOG(DEBUG) << "Interface: " << interface << " MAC: " << sta_mac
               << " Target BSSID: " << target_bssid;

    bh_steering_resp_tlv->target_bssid()         = target_bssid;
    bh_steering_resp_tlv->backhaul_station_mac() = sta_mac;

    if (!error_code) {
        bh_steering_resp_tlv->result_code() =
            wfa_map::tlvBackhaulSteeringResponse::eResultCode::SUCCESS;
    } else {
        bh_steering_resp_tlv->result_code() =
            wfa_map::tlvBackhaulSteeringResponse::eResultCode::FAILURE;

        auto error_code_tlv = cmdu_tx.addClass<wfa_map::tlvErrorCode>();
        if (!bh_steering_resp_tlv) {
            LOG(ERROR) << "Couldn't addClass<wfa_map::tlvErrorCode>";
            return false;
        }

        error_code_tlv->reason_code() = error_code;
    }

    return true;
}

void BackhaulManager::cancel_backhaul_steering_operation()
{
    m_backhaul_steering_bssid   = beerocks::net::network_utils::ZERO_MAC;
    m_backhaul_steering_channel = {0, eFreqType::FREQ_UNKNOWN};

    m_timer_manager->remove_timer(m_backhaul_steering_timer);
}

std::string BackhaulManager::freq_to_radio_mac(eFreqType freq) const
{
    auto db = AgentDB::get();
    for (const auto radio : db->get_radios_list()) {
        if (!radio) {
            continue;
        }
        if (radio->wifi_channel.get_freq_type() == freq) {
            return tlvf::mac_to_string(radio->front.iface_mac);
        }
    }

    LOG(ERROR) << "Radio not found for freq " << int(freq);
    return {};
}

bool BackhaulManager::start_wps_pbc_ap(const sMacAddr &radio_mac)
{
    // Find target radio
    auto it = std::find_if(
        m_radios_info.begin(), m_radios_info.end(),
        [&](std::shared_ptr<sRadioInfo> radio_info) { return radio_info->radio_mac == radio_mac; });
    if (it == m_radios_info.end()) {
        LOG(ERROR) << "couldn't find slave for radio mac " << radio_mac;
        return false;
    }

    // Store the socket to the slave managing the requested radio
    auto &radio_info = *it;
    // WPS PBC registration on AP interface
    auto msg =
        message_com::create_vs_message<beerocks_message::cACTION_BACKHAUL_START_WPS_PBC_REQUEST>(
            cmdu_tx);
    if (!msg) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    msg->set_iface(radio_info->hostap_iface);
    LOG(DEBUG) << "Start WPS PBC registration on interface " << radio_info->hostap_iface;
    return send_cmdu(m_agent_fd, cmdu_tx);
}

bool BackhaulManager::start_wps_pbc_ep(const sMacAddr &radio_mac)
{
    // WPS PBC registration on STA interface
    auto sta_wlan_hal = get_wireless_hal(radio_mac);
    if (!sta_wlan_hal) {
        LOG(ERROR) << "Failed to get backhaul STA hal";
        return false;
    }

    if (!sta_wlan_hal->start_wps_pbc()) {
        LOG(ERROR) << "Failed to start wps";
        return false;
    }
    return true;
}

bool BackhaulManager::start_wps_pbc_sta()
{
    // WPS PBC registration on STA interface
    auto sta_wlan_hal = get_selected_backhaul_sta_wlan_hal();
    if (!sta_wlan_hal) {
        LOG(ERROR) << "Failed to get backhaul STA hal";
        return false;
    }

    if (!sta_wlan_hal->start_wps_pbc()) {
        LOG(ERROR) << "Failed to start wps";
        return false;
    }
    return true;
}

bool BackhaulManager::start_wps_pbc(const sMacAddr &radio_mac)
{
    if (m_eFSMState == EState::OPERATIONAL) {
        LOG(INFO) << "WPS PBC: AP/fronthaul path (agent is operational)";
        return start_wps_pbc_ap(radio_mac);
    }
    LOG(INFO) << "WPS PBC: bSTA path (agent not operational)";
    return start_wps_pbc_sta();
}

bool BackhaulManager::start_wps_pbc_ep_freq(eFreqType freq)
{
    auto radio_mac_str = freq_to_radio_mac(freq);
    if (radio_mac_str.empty()) {
        LOG(ERROR) << "Failed to get radio";
        return false;
    }

    auto radio_mac = tlvf::mac_from_string(radio_mac_str);

    if (start_wps_pbc_ep(radio_mac)) {
        LOG(INFO) << "WPS PBC endpoint on " << radio_mac;
        return true;
    }
    LOG(WARNING) << "WPS PBC: no fronthaul BSS accepted PBC in the radio: " << radio_mac;

    return false;
}

bool BackhaulManager::initiate_wps_pbc_auto()
{
    bool ap_configured;
    std::vector<sMacAddr> ap_radios;
    {
        auto db       = AgentDB::get();
        ap_configured = db->statuses.ap_autoconfiguration_completed;
        for (const auto radio : db->get_radios_list()) {
            if (radio && radio->wifi_channel.get_freq_type() != eFreqType::FREQ_6G) {
                ap_radios.push_back(radio->front.iface_mac);
            }
        }
    }
    const bool backhaul_operational = (m_eFSMState == EState::OPERATIONAL);

    // ap_autoconfiguration_completed is a configuration status and can stay true after the
    // backhaul link is lost. Use the live BackhaulManager FSM as the connectivity gate so WPS
    // auto falls back to bSTA onboarding while the backhaul is reconnecting.
    if (backhaul_operational && ap_configured) {
        bool result = false;
        for (const auto &radio_mac : ap_radios) {
            if (start_wps_pbc_ap(radio_mac)) {
                LOG(INFO) << "WPS PBC AP/fronthaul path (agent is operational) on radio: "
                          << radio_mac;
                result = true;
            }
        }
        return result;
    }

    LOG(INFO) << "WPS PBC auto: using bSTA path, backhaul_operational=" << backhaul_operational
              << ", ap_configured=" << ap_configured;

    if (start_wps_pbc_ep_freq(eFreqType::FREQ_5G)) { //Default frequency for WPS PBC is 5G
        LOG(INFO) << "WPS PBC bSTA path (agent not operational) on FREQ_5G";
        return true;
    }

    if (start_wps_pbc_ep_freq(eFreqType::FREQ_24G)) {
        LOG(INFO) << "WPS PBC bSTA path (agent not operational) on FREQ_24G";
        return true;
    }

    LOG(ERROR) << "WPS PBC: failed to trigger";

    return false;
}

bool BackhaulManager::set_mbo_assoc_disallow(const sMacAddr &radio_mac, const sMacAddr &bssid,
                                             bool enable)
{
    auto it = std::find_if(
        m_radios_info.begin(), m_radios_info.end(),
        [&](std::shared_ptr<sRadioInfo> radio_info) { return radio_info->radio_mac == radio_mac; });
    if (it == m_radios_info.end()) {
        LOG(ERROR) << "couldn't find slave for radio mac " << radio_mac;
        return false;
    }

    // Store the socket to the slave managing the requested radio
    const auto &radio_info = *it;

    auto msg = message_com::create_vs_message<
        beerocks_message::cACTION_BACKHAUL_SET_ASSOC_DISALLOW_REQUEST>(cmdu_tx);
    if (!msg) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    msg->enable() = enable;
    msg->bssid()  = bssid;

    // Filling the radio mac. This is temporary until UCC listener will be moved to agent (PPM-1678)
    auto action_header         = message_com::get_beerocks_header(cmdu_tx)->actionhdr();
    action_header->radio_mac() = radio_mac;

    LOG(DEBUG) << "Set MBO ASSOC_DISALLOW on interface " << radio_info->hostap_iface << " to "
               << enable;
    send_cmdu(m_agent_fd, cmdu_tx);

    if (!cmdu_tx.create(0, ieee1905_1::eMessageType::ASSOCIATION_STATUS_NOTIFICATION_MESSAGE)) {
        LOG(ERROR) << "Failed building message!";
        return false;
    }

    auto profile2_association_status_notification_tlv =
        cmdu_tx.addClass<wfa_map::tlvProfile2AssociationStatusNotification>();
    if (!profile2_association_status_notification_tlv) {
        LOG(ERROR) << "addClass failed";
        return false;
    }

    profile2_association_status_notification_tlv->alloc_bssid_status_list();
    auto bssid_status_tuple = profile2_association_status_notification_tlv->bssid_status_list(0);

    if (!std::get<0>(bssid_status_tuple)) {
        LOG(ERROR) << "getting bssid status has failed!";
        return false;
    }

    auto &bssid_status = std::get<1>(bssid_status_tuple);

    bssid_status.bssid = bssid;
    bssid_status.association_allowance_status =
        enable ? wfa_map::tlvProfile2AssociationStatusNotification::eAssociationAllowanceStatus::
                     NO_MORE_ASSOCIATIONS_ALLOWED
               : wfa_map::tlvProfile2AssociationStatusNotification::eAssociationAllowanceStatus::
                     ASSOCIATIONS_ALLOWED;

    auto db = AgentDB::get();
    send_cmdu_to_broker(cmdu_tx, db->controller_info.bridge_mac, db->bridge.mac);

    return true;
}

std::shared_ptr<bwl::sta_wlan_hal> BackhaulManager::get_selected_backhaul_sta_wlan_hal()
{
    // If backhaul is wired or not set
    if (m_selected_backhaul.empty() || m_selected_backhaul == DEV_SET_ETH) {
        LOG(DEBUG) << "Empty or wired backhaul";
        return nullptr;
    }
    auto backhaulStr          = tlvf::mac_from_string(m_selected_backhaul);
    auto selected_backhaul_it = std::find_if(m_radios_info.begin(), m_radios_info.end(),
                                             [&](const std::shared_ptr<sRadioInfo> &radio_info) {
                                                 return backhaulStr == radio_info->radio_mac;
                                             });
    if (selected_backhaul_it == m_radios_info.end()) {
        LOG(ERROR) << "Invalid backhaul";
        return nullptr;
    }
    return (*selected_backhaul_it)->sta_wlan_hal;
}

void BackhaulManager::handle_dev_reset_default(
    int fd, const std::unordered_map<std::string, std::string> &params)
{
    const auto &program     = params.at("program");
    const bool same_program = AgentDB::get()->device_conf.certification_program == program;

    // Certification tests will do "dev_reset_default" multiple times without "dev_set_config" in
    // between. In that case, do nothing but reply.
    if (same_program && m_is_in_reset_state) {
        // Send back second reply to UCC client.
        m_agent_ucc_listener->send_reply(fd);
        return;
    }

    // Get the HAL for the connected wireless interface and, if any, disconnect the interface
    auto active_hal = get_wireless_hal();
    if (active_hal) {
        active_hal->set_3addr_mcast(false);
        if (!active_hal->disconnect()) {
            LOG(ERROR) << "Failed to disconnect the active wireless backhaul while handling "
                          "dev_reset_default";
            m_agent_ucc_listener->send_reply(
                fd, beerocks::beerocks_ucc_listener::command_failed_error_string);
            return;
        }
    }

    // Clear persistent radio state.
    for (auto &radio_info : m_radios_info) {
        if (!radio_info->sta_wlan_hal) {
            continue;
        }

        LOG(INFO) << "Setting Invalid MLDUnit for EndPoint on Radio " << radio_info->hostap_iface;
        radio_info->sta_wlan_hal->update_mld_unit(DISABLED_MLDUNIT);

        if (!radio_info->sta_wlan_hal->clear_persistent_profiles()) {
            LOG(ERROR) << "Failed to clear persistent profiles for " << radio_info->hostap_iface;
            m_agent_ucc_listener->send_reply(
                fd, beerocks::beerocks_ucc_listener::command_failed_error_string);
            return;
        }

        LOG(TRACE) << "Clearing non associated devices for radio " << radio_info->hostap_iface;
        radio_info->sta_wlan_hal->clear_non_associated_devices();
    }

    std::string bridge, eth_iface;
    {
        auto db = AgentDB::get();
        for (const auto &radio : db->get_radios_list()) {
            LOG(DEBUG) << "Clearing Channel Scan results of " << radio->front.iface_mac;
            radio->channel_scan_results.clear();
        }

        // Add wired interface to the bridge
        // It will be removed later on (dev_set_config) in case of wireless backhaul connection is needed.
        bridge    = db->bridge.iface_name;
        eth_iface = db->ethernet.wan.iface_name;

        if (program == supported_programs[0]) {
            // If certification program is map, set the multi_ap_profile to Profile 1.
            db->device_conf.multi_ap_profile =
                wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1;
        } else if (program == supported_programs[1]) {
            // If certification program is mapr2, set the multi_ap_profile to Profile 2.
            db->device_conf.multi_ap_profile =
                wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_2;
        } else if (program == supported_programs[2]) {
            // If certification program is mapr3, set the multi_ap_profile to Profile 3.
            db->device_conf.multi_ap_profile =
                wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_3;
        } else if (program == supported_programs[3] || program == supported_programs[4] ||
                   program == supported_programs[5]) {
            // If certification program is mapr4/5/6, set the multi_ap_profile to Profile 4.
            db->device_conf.multi_ap_profile =
                wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_1_AS_OF_R4;
        }

        db->device_conf.certification_program               = program;
        db->controller_info.early_ap_capability_report_sent = false;
        db->steering_policy.btm_steering_disallowed.clear();
    }
    auto bridge_ifaces = beerocks::net::network_utils::linux_get_iface_list_from_bridge(bridge);

    //check if wired interface is enabled or try to enable it.
    if (!beerocks::net::network_utils::linux_iface_is_up_and_running(eth_iface)) {
        LOG(INFO) << "The wired interface " << eth_iface << " is not up, lets try to enable it";
        beerocks::net::network_utils::set_interface_state(eth_iface, true);

        int try_cnt = 0;
        while (try_cnt < MAX_ETH_FAILED_ATTEMPTS) {
            if (beerocks::net::network_utils::linux_iface_is_up_and_running(eth_iface)) {
                break;
            }
            UTILS_SLEEP_MSEC(500);
            try_cnt++;
        }
        if (try_cnt >= MAX_ETH_FAILED_ATTEMPTS - 1) {
            LOG(ERROR) << "The wired interface is not yet running after 7 sec";
            m_agent_ucc_listener->send_reply(
                fd, beerocks::beerocks_ucc_listener::command_failed_error_string);
            return;
        }
    }

    if (std::find(bridge_ifaces.begin(), bridge_ifaces.end(), eth_iface) != bridge_ifaces.end()) {
        LOG(INFO) << "The wired interface is already in the bridge";
    } else {
        if (!beerocks::net::network_utils::linux_add_iface_to_bridge(bridge, eth_iface)) {
            LOG(ERROR) << "Failed to add iface '" << eth_iface << "' to bridge '" << bridge
                       << "' !";
            m_agent_ucc_listener->send_reply(
                fd, beerocks::beerocks_ucc_listener::command_failed_error_string);
            return;
        }
    }

    m_dev_reset_default_timer = m_timer_manager->add_timer(
        "Dev Reset Default",
        std::chrono::duration_cast<std::chrono::milliseconds>(dev_reset_default_timeout),
        std::chrono::milliseconds::zero(), [&](int fd, beerocks::EventLoop &loop) {
            m_timer_manager->remove_timer(m_dev_reset_default_timer);

            LOG(DEBUG) << "dev_reset_default timed out";

            m_agent_ucc_listener->send_reply(m_dev_reset_default_fd, "Timeout");

            return true;
        });
    if (m_dev_reset_default_timer == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(ERROR) << "Failed to create the dev_reset_default timeout timer";
        m_agent_ucc_listener->send_reply(
            fd, beerocks::beerocks_ucc_listener::command_failed_error_string);
        return;
    }

    m_dev_reset_default_fd        = fd;
    m_selected_backhaul           = "";
    m_is_in_reset_state           = true;
    m_dev_reset_default_completed = false;
}

bool BackhaulManager::handle_dev_set_config(
    const std::unordered_map<std::string, std::string> &params, std::string &err_string)
{
    if (params.find(dev_set_config_bss_info_param) != params.end()) {
        err_string = "parameter 'bss_info' is not relevant to the agent";
        return false;
    }

    auto parse_enable_value = [&](const std::string &param_name, const std::string &param_value,
                                  bool &enabled) {
        auto value = param_value;
        std::transform(value.begin(), value.end(), value.begin(), ::tolower);

        if (value == "enable") {
            enabled = true;
            return true;
        }

        if (value == "disable") {
            enabled = false;
            return true;
        }

        err_string = "parameter '" + param_name + "' has invalid value '" + param_value + "'";
        return false;
    };

    auto mscs_enable_it = params.find(dev_set_config_mscs_param);
    auto scs_enable_it  = params.find(dev_set_config_scs_param);
    auto backhaul_it    = params.find(dev_set_config_backhaul_param);
    const bool has_qos_management_config =
        mscs_enable_it != params.end() || scs_enable_it != params.end();

    if (mscs_enable_it != params.end()) {
        if (!parse_enable_value(mscs_enable_it->first, mscs_enable_it->second,
                                m_qos_management_settings.mscs_enable)) {
            return false;
        }
        LOG(DEBUG) << "Received MSCS Enable configuration: "
                   << (m_qos_management_settings.mscs_enable ? "enabled" : "disabled");
    }

    if (scs_enable_it != params.end()) {
        if (!parse_enable_value(scs_enable_it->first, scs_enable_it->second,
                                m_qos_management_settings.scs_enable)) {
            return false;
        }
        LOG(DEBUG) << "Received SCS Enable configuration: "
                   << (m_qos_management_settings.scs_enable ? "enabled" : "disabled");
    }

    if (has_qos_management_config) {
        m_qos_management_settings.valid = true;
        if (!m_is_in_reset_state && !apply_qos_management_settings()) {
            err_string = "failed applying QoS management settings";
            return false;
        }
    }

    if (backhaul_it == params.end() && has_qos_management_config) {
        return true;
    }

    if (!m_is_in_reset_state) {
        err_string = "Command not expected at this moment";
        return false;
    }

    if (backhaul_it == params.end()) {
        err_string = "parameter 'backhaul' is missing";
        return false;
    }

    // Get the selected backhaul specified in received command.
    auto backhaul = backhaul_it->second;
    std::transform(backhaul.begin(), backhaul.end(), backhaul.begin(), ::tolower);
    if (backhaul == DEV_SET_ETH) {
        // wired backhaul connection.
        m_selected_backhaul = DEV_SET_ETH;
    } else {
        // wireless backhaul connection.
        // backhaul param must be a radio UID, in hex, starting with 0x
        sMacAddr backhaul_radio_uid = net::network_utils::ZERO_MAC;
        const std::string hex_prefix{"0x"};
        const size_t radio_uid_size = hex_prefix.size() + 2 * sizeof(backhaul_radio_uid.oct);
        if ((backhaul.substr(0, 2) != hex_prefix) || (backhaul.size() != radio_uid_size) ||
            backhaul.find_first_not_of("0123456789abcdef", 2) != std::string::npos) {
            err_string = "parameter 'backhaul' is not 'eth' nor MAC address";
            return false;
        }
        for (size_t idx = 0; idx < sizeof(backhaul_radio_uid.oct); idx++) {
            backhaul_radio_uid.oct[idx] = std::stoul(backhaul.substr(2 + 2 * idx, 2), 0, 16);
        }
        m_selected_backhaul = tlvf::mac_to_string(backhaul_radio_uid);

        // remove wired (ethernet) interface from the bridge
        auto db            = AgentDB::get();
        auto bridge        = db->bridge.iface_name;
        auto bridge_ifaces = beerocks::net::network_utils::linux_get_iface_list_from_bridge(bridge);
        auto eth_iface     = db->ethernet.wan.iface_name;
        if (std::find(bridge_ifaces.begin(), bridge_ifaces.end(), eth_iface) !=
            bridge_ifaces.end()) {
            if (!beerocks::net::network_utils::linux_remove_iface_from_bridge(bridge, eth_iface)) {
                LOG(ERROR) << "Failed to remove interface '" << eth_iface << "' from bridge '"
                           << bridge << "' !";
                return false;
            }
        } else {
            LOG(INFO) << "Interface '" << eth_iface << "' not found in bridge '" << bridge << "' !";
        }

        // Disable wired interface for wireless backhaul connection.
        // It will be enabled back if in case we want to establish wired bh connection.
        beerocks::net::network_utils::set_interface_state(eth_iface, false);

        UTILS_SLEEP_MSEC(1000);
        if (beerocks::net::network_utils::linux_iface_is_up_and_running(eth_iface)) {
            LOG(ERROR) << "The wired interface is not yet down after 1 sec";
            return false;
        }
    }

    // Signal to backhaul manager that it can continue onboarding.
    m_is_in_reset_state = false;

    if (!apply_qos_management_settings()) {
        err_string = "failed applying QoS management settings";
        return false;
    }

    return true;
}

bool BackhaulManager::apply_qos_management_settings()
{
    if (!m_qos_management_settings.valid) {
        return true;
    }

    if (m_agent_fd == beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(DEBUG) << "Agent is not connected, deferring QoS management settings";
        return true;
    }

    auto db = AgentDB::get();
    for (const auto radio : db->get_radios_list()) {
        if (!radio || radio->front.iface_mac == beerocks::net::network_utils::ZERO_MAC) {
            continue;
        }

        auto msg = message_com::create_vs_message<
            beerocks_message::cACTION_CONTROL_BSS_SET_QOS_MANAGEMENT_REQUEST>(cmdu_tx);
        if (!msg) {
            LOG(ERROR) << "Failed building ACTION_CONTROL_BSS_SET_QOS_MANAGEMENT_REQUEST";
            return false;
        }

        msg->bssid()       = beerocks::net::network_utils::ZERO_MAC;
        msg->mscs_enable() = m_qos_management_settings.mscs_enable;
        msg->scs_enable()  = m_qos_management_settings.scs_enable;

        auto action_header         = message_com::get_beerocks_header(cmdu_tx)->actionhdr();
        action_header->radio_mac() = radio->front.iface_mac;

        if (!send_cmdu(m_agent_fd, cmdu_tx)) {
            LOG(ERROR) << "Failed sending QoS management settings for radio "
                       << radio->front.iface_mac;
            return false;
        }
    }

    return true;
}

void BackhaulManager::clear_radio_handlers(
    const std::shared_ptr<beerocks::BackhaulManager::sRadioInfo> &radio_info)
{
    for (auto &fd : radio_info->sta_hal_ext_events) {
        LOG(DEBUG) << "Removing handlers for external events. Fd: " << fd;
        if (fd > 0) {
            m_event_loop->remove_handlers(fd);
        }
    }

    radio_info->sta_hal_ext_events.clear();

    if (radio_info->sta_hal_int_events != beerocks::net::FileDescriptor::invalid_descriptor) {
        LOG(DEBUG) << "Removing handlers for internal events. Fd: "
                   << radio_info->sta_hal_int_events;
        m_event_loop->remove_handlers(radio_info->sta_hal_int_events);
        radio_info->sta_hal_int_events = beerocks::net::FileDescriptor::invalid_descriptor;
    }
}
} // namespace beerocks
