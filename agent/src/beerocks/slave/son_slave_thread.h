/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _SON_SLAVE_THREAD_H
#define _SON_SLAVE_THREAD_H

#include "agent_db.h"
#include "agent_info_publisher.h"
#include "helpers/fronthaul_bss_teardown.h"
#include "tasks/dpp_agent_task.h"
#include "tasks/service_prioritization_task.h"
#include "tasks/task_pool.h"

#include <bcl/beerocks_backport.h>
#include <bcl/beerocks_cmdu_client.h>
#include <bcl/beerocks_cmdu_client_factory.h>
#include <bcl/beerocks_cmdu_server.h>
#include <bcl/beerocks_eventloop_thread.h>
#include <bcl/beerocks_logging.h>
#include <bcl/beerocks_timer_manager.h>
#include <bcl/network/sockets_impl.h>
#include <btl/broker_client.h>
#include <btl/broker_client_factory.h>
#include <bwl/slave_wlan_hal.h>

#include <beerocks/tlvf/beerocks_header.h>
#include <tlvf/wfa_map/tlvChannelPreference.h>
#include "agent_sensing.h"

#include <atomic>
#include <set>

// Forward decleration
namespace beerocks_message {
class cChannelList;
class cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION;
class cACTION_APMANAGER_WDS_IFACE_NOTIFICATION;
} // namespace beerocks_message

namespace beerocks {
namespace bpl {
enum class eErrorCode;
}

/**
 * @brief Main thread of the Agent.
 *
 * Handles the CMDUs from the Controller and the backhaul manager, runs the Agent tasks in
 * m_task_pool and owns m_dpp_agent_task, for which it implements DppAgentTaskContext.
 */
class slave_thread final : public EventLoopThread, public DppAgentTaskContext {

public:
    struct sAgentConfig {
        // Common configuration from Agent configuration file.
        std::string temp_path;
        std::string vendor;
        std::string model;
        uint16_t ucc_listener_port;
        std::string bridge_iface;
        int stop_on_failure_attempts;
        std::string backhaul_preferred_bssid;

        // Radio configuration
        struct sRadioConfig {
            std::string backhaul_wireless_iface;
            int hostap_ant_gain;
            bool enable_repeater_mode;
            eIfaceType hostap_iface_type;

            // This parameter does not exist on the configuration file.
            // Need to check if it still needded. Meanwhile keep it. PPM-1550.
            bool backhaul_wireless_iface_filter_low;
        };

        // key: fronthaul interface name
        std::unordered_map<std::string, sRadioConfig> radios;
    };

    slave_thread(sAgentConfig conf, logging &logger_);
    virtual ~slave_thread();

    /**
     * @brief Request a runtime change of Configuration.EnableDPPOnboarding.
     *
     * Thread safe: may be called from the NBAPI (main) thread. The Agent thread applies the
     * value at its next FSM iteration (see apply_pending_dpp_onboarding_change()).
     *
     * @param[in] enable New EnableDPPOnboarding value.
     */
    void request_dpp_onboarding_change(bool enable);

    /**
     * @brief Initialize the Agent.
     *
     * @return true on success and false otherwise.
     */
    bool thread_init() override;

    /**
     * @brief Sends given CMDU message through the specified socket connection.
     *
     * @param fd File descriptor of the connected socket.
     * @param cmdu_tx CMDU message to send.
     * @return true on success and false otherwise.
     */
    bool send_cmdu(int fd, ieee1905_1::CmduMessageTx &cmdu_tx);

    /**
     * @brief Forwards given received CMDU message through the specified socket connection.
     *
     * @param fd File descriptor of the connected socket.
     * @param cmdu_rx Received CMDU message to forward.
     * @return true on success and false otherwise.
     */
    bool forward_cmdu_to_uds(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Forwards given received CMDU message to the broker server for dispatching which
     * eventually will be sent to the Controller.
     *
     * @param cmdu_rx Received CMDU message to forward.
     * @return true on success and false otherwise.
     */
    bool forward_cmdu_to_controller(ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Sends ACK CMDU to controller
     *
     * @param cmdu CMDU message to send.
     * @param mid The message id to attach to the ACK
     * @return true on success and false otherwise.
     */
    bool send_ack_to_controller(ieee1905_1::CmduMessageTx &cmdu_tx, uint32_t mid);

    /**
     * @brief Update the vaps in the Agent DB.
     * @param iface The interface to use to find the radio in the DB.
     * @param vaps the array of VAPs to use for the update.
     * @return true on success, false on failure.
     */
    bool update_vaps_info(const std::string &iface, const beerocks_message::sVapInfo vaps[]);

    /**
     * @brief Update the vap types in the Agent DB.
     * @param iface The interface to use to find the radio in the DB.
     * @param vap_types the array of VAP types to use for the update.
     * @return true on success, false on failure.
     */
    bool update_vaps_type(const std::string &iface, const beerocks_message::sVapType vap_types[]);

    /**
     * @brief Update the VAP MLD units in the Agent DB.
     * @param iface The interface to use to find the radio in the DB.
     * @param vap_mld_units The array of VAP MLD units to use for the update.
     * @return true on success, false on failure.
     */
    bool update_vaps_mld_units(const std::string &iface,
                               const beerocks_message::sVapMldUnit vap_mld_units[]);

    /**
     * @brief Add and fill agent_ap_mld_configuration tlv.
     *
     * @return true on success, otherwise false.
     */
    static bool add_agent_ap_mld_configuration_tlv(ieee1905_1::CmduMessageTx &cmdu_tx);

    /**
     * @brief Add and fill backhaul_sta_mld_configuration tlv.
     *
     * @param cmdu_tx CMDU message to send.
     * @return true on success, otherwise false.
     */
    static bool add_backhaul_sta_mld_configuration_tlv(ieee1905_1::CmduMessageTx &cmdu_tx);

    /**
    * @brief Adds an EHT Operations TLV
    *
    * TLV is added to message only if radio on given interface supports EHT capabilities.
    * See section 17.2.103 of Wi-Fi EasyMesh Specification for details.
    *
    * @param cmdu_tx CMDU message.
    *
    * @return True on success and false otherwise.
    */
    static bool add_eht_operations_tlv(ieee1905_1::CmduMessageTx &cmdu_tx);

    enum eEvent : uint8_t {
        CONTROLLER_DISCOVERED,
        CONTROLLER_EARLY_AP_CAPABILITY,
        WIRED_ONBOARDING_FAILED,
        WIRED_CONTROLLER_DETECTED,
    };
    bool send_event(eEvent event, uint32_t iface_index = 0);

private:
    /**
     * @brief Handles received CMDU message.
     *
     * @param fd File descriptor of the socket connection the CMDU was received through.
     * @param cmdu_rx Received CMDU to be handled.
     * @return true on success and false otherwise.
     */
    bool handle_cmdu(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Sends CMDU to transport for dispatching.
     *
     * @param cmdu CMDU message to send.
     * @param dst_mac Destination MAC address.
     * @param src_mac Source MAC address.
     * @param iface_name Name of the network interface to use (set to empty string to send on all
     * available interfaces).
     * @return true on success and false otherwise.
     */
    bool send_cmdu_to_broker(ieee1905_1::CmduMessageTx &cmdu, const sMacAddr &dst_mac,
                             const sMacAddr &src_mac, const std::string &iface_name = "");

    /**
     * @brief Return true when the boot-time agent profile should enable TS handling.
     */
    bool is_traffic_separation_supported() const;

    /**
     * @brief Handles CMDU message received from broker.
     *
     * This handler is slightly different than the handler for CMDU messages received from other
     * processes as it checks the source and destination MAC addresses set by the original sender.
     * It also filters out messages that are not addressed to the controller.
     *
     * @param iface_index Index of the network interface that the CMDU message was received on.
     * @param dst_mac Destination MAC address.
     * @param src_mac Source MAC address.
     * @param cmdu_rx Received CMDU to be handled.
     * @return true on success and false otherwise.
     */
    bool handle_cmdu_from_broker(uint32_t iface_index, const sMacAddr &dst_mac,
                                 const sMacAddr &src_mac, ieee1905_1::CmduMessageRx &cmdu_rx);

    void on_thread_stop() override;

    /**
     * @brief Handles the client-disconnected event in the CMDU server.
     *
     * @param fd File descriptor of the socket that got disconnected.
     */
    void handle_client_disconnected(int fd);

    bool handle_cmdu_control_message(int fd, std::shared_ptr<beerocks_header> beerocks_header);
    bool handle_cmdu_backhaul_manager_message(int fd,
                                              std::shared_ptr<beerocks_header> beerocks_header);
    bool handle_cmdu_platform_manager_message(int fd,
                                              std::shared_ptr<beerocks_header> beerocks_header);
    bool handle_cmdu_ap_manager_message(const std::string &fronthaul_iface, int fd,
                                        ieee1905_1::CmduMessageRx &cmdu_rx,
                                        std::shared_ptr<beerocks_header> beerocks_header);
    bool handle_cmdu_monitor_message(const std::string &fronthaul_iface, int fd,
                                     std::shared_ptr<beerocks_header> beerocks_header);
    bool handle_cmdu_control_ieee1905_1_message(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_cmdu_ap_manager_ieee1905_1_message(const std::string &fronthaul_iface, int fd,
                                                   ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_cmdu_monitor_ieee1905_1_message(const std::string &fronthaul_iface, int fd,
                                                ieee1905_1::CmduMessageRx &cmdu_rx);

    bool fsm_all();
    bool agent_fsm();
    void agent_reset();

    /**
     * @brief Sends BSS teardown requests to the fronthaul AP managers.
     *
     * @param report_completion Request and track AP-manager completion responses. Completion is
     *        asynchronous and handled by the Agent event loop.
     * @param radio_iface If empty, process all radios. Otherwise, process only this radio.
     * @return true if all applicable requests were built and sent successfully, false otherwise.
     *         When completion reporting is requested, this return value does not include the
     *         asynchronous HAL result.
     */
    bool send_fronthaul_bss_teardown(bool report_completion         = false,
                                     const std::string &radio_iface = {});
    void stop_slave_thread();
    void fronthaul_start(const std::string &fronthaul_iface);
    void fronthaul_stop(const std::string &fronthaul_iface);
    void log_son_config(const std::string &fronthaul_iface);
    void platform_notify_error(bpl::eErrorCode code, const std::string &error_data);
    bool monitor_heartbeat_check(const std::string &fronthaul_iface);
    bool ap_manager_heartbeat_check(const std::string &fronthaul_iface);

    /**
     * @brief Dispatch a relay HAL event to m_dpp_agent_task.
     *
     * Handles the DPP frame, chirp, presence and relay client connected/disconnected events.
     *
     * @param[in] event_ptr Event from m_slave_wlan_hal.
     * @return false for a null event or an unhandled event type, true otherwise.
     */
    bool hal_event_handler(bwl::base_wlan_hal::hal_event_ptr_t event_ptr);

    /**
     * @brief Add the relay HAL event file descriptors to the event loop.
     *
     * Read, disconnect and error on any of them schedule a relay recovery (see
     * schedule_dpp_relay_recovery()). There is no polling fallback.
     *
     * @return false if no external event fd is valid or a registration failed.
     */
    bool register_event_handlers();

    /**
     * @brief Add one relay HAL external event file descriptor to the event loop.
     *
     * @param[in] fd External event file descriptor.
     * @return false if the registration failed.
     */
    bool register_ext_events_handlers(int fd);

    /** @brief Remove the relay HAL file descriptors from the event loop and reset them. */
    void clear_event_handlers();
    /**
     * @brief Start the DPP-over-TCP relay. The caller guarantees STATE_OPERATIONAL.
     * @return true if the relay is active after the call, false if disabled or failed.
     */
    bool start_dpp_tcp_relay_server();
    /**
     * @brief Check the DPP relay every 2 s in STATE_OPERATIONAL and restart it when needed.
     *
     * The restart goes through start_dpp_tcp_relay_server(), which applies the WHM and
     * configuration gates.
     */
    void maintain_dpp_tcp_relay();

    /**
     * @brief Recover the DPP relay after a relay HAL file descriptor failed.
     *
     * Called from the HAL callbacks: removes the fd watches now, notifies m_dpp_agent_task
     * and retries in 2 s. The HAL object stays alive until the callback stack unwinds.
     */
    void schedule_dpp_relay_recovery();

    bool m_dpp_relay_recovery_pending = false; ///< Recreate the relay at the next check.
    std::chrono::steady_clock::time_point m_dpp_relay_check_at{}; ///< Earliest next check.

    /**
     * @brief Stop the DPP-over-TCP relay (no-op when it is not armed).
     * @param[in] reason Logged reason of the stop.
     */
    void stop_dpp_tcp_relay_server(const std::string &reason);

    /**
     * @brief Apply a pending EnableDPPOnboarding change in the Agent thread: update
     * device_conf, start (OPERATIONAL only) or stop the relay, and announce the new
     * capability bit once auto-configuration has completed.
     */
    void apply_pending_dpp_onboarding_change();

    /** EnableDPPOnboarding change requested by the NBAPI thread, not yet applied. */
    enum class eDppOnboardingRequest : uint8_t { NONE, DISABLE, ENABLE };

    /** Pending EnableDPPOnboarding request set by the NBAPI thread. */
    std::atomic<eDppOnboardingRequest> m_pending_dpp_onboarding{eDppOnboardingRequest::NONE};

public:
    /**
     * @brief Checks if there is a link to the Multi-AP Controller.
     *
     * @return true if there is a link to the Controller, otherwise false.
     */
    bool link_to_controller();

    /**
     * @brief Sends a CMDU directly to the specified destination MAC through the broker.
     *
     * The local bridge MAC is used as the source MAC address.
     *
     * @param dst_mac Destination MAC address.
     * @param cmdu_tx CMDU message to send.
     * @return true on success and false otherwise.
     */
    bool send_cmdu_to_mac(const sMacAddr &dst_mac, ieee1905_1::CmduMessageTx &cmdu_tx);

    bool send_cmdu_to_controller(const std::string &fronthaul_iface,
                                 ieee1905_1::CmduMessageTx &cmdu_tx);

    inline int get_ap_manager_fd(const std::string &fronthaul_iface)
    {
        return m_radio_managers[fronthaul_iface].ap_manager_fd;
    }

    inline int get_monitor_fd(const std::string &fronthaul_iface)
    {
        return m_radio_managers[fronthaul_iface].monitor_fd;
    }

    inline const CmduClient *get_backhaul_manager_cmdu_client()
    {
        return m_backhaul_manager_client.get();
    }

    inline const CmduClient *get_platform_manager_cmdu_client()
    {
        return m_platform_manager_client.get();
    }

    inline const sAgentConfig &get_agent_conf() { return config; }

    inline bool task_pool_try_send_event(eTaskType task_type, uint8_t event)
    {
        return m_task_pool.try_send_event(task_type, event);
    }

    inline bool task_pool_try_send_event(eTaskType task_type, uint8_t event, const void *event_obj)
    {
        return m_task_pool.try_send_event(task_type, event, event_obj);
    }

    inline void task_pool_send_event(eTaskType task_type, uint8_t event)
    {
        m_task_pool.send_event(task_type, event);
    }

    inline void task_pool_send_event(eTaskType task_type, uint8_t event, const void *event_obj)
    {
        m_task_pool.send_event(task_type, event, event_obj);
    }

    void update_mlo_wds_ifaces(const sMacAddr &bssid, const std::string &source,
                               bool retrigger = false);

    void fsm_stop();

    bwl::agent_sensing *get_agent_sensing()
    {
        if (!m_agent_sensing) {
            m_agent_sensing = std::make_unique<bwl::agent_sensing>();
        }
        return m_agent_sensing.get();
    }

private:
    /**
     * Buffer to hold CMDU to be transmitted.
     */
    uint8_t m_tx_buffer[message::MESSAGE_BUFFER_LENGTH];

    /**
     * CMDU to be transmitted.
     */
    ieee1905_1::CmduMessageTx cmdu_tx;

    /**
     * Timer manager to help using application timers.
     */
    std::shared_ptr<TimerManager> m_timer_manager;

    /**
     * File descriptor of the timer to run the Finite State Machine.
     */
    int m_fsm_timer = net::FileDescriptor::invalid_descriptor;

    /**
     * File descriptor of the timer to run internal tasks periodically.
     */
    int m_tasks_timer = net::FileDescriptor::invalid_descriptor;

    /**
     * Factory to create broker client instances connected to broker server.
     * Broker client instances are used to exchange CMDU messages with remote processes running in
     * other devices in the network via the broker server running in the transport process.
     */
    std::unique_ptr<btl::BrokerClientFactory> m_broker_client_factory;

    /**
     * Factory to create CMDU client instances connected to CMDU server running in platform manager.
     */
    std::unique_ptr<CmduClientFactory> m_platform_manager_cmdu_client_factory;

    /**
     * Factory to create CMDU client instances connected to CMDU server running in backhaul manager.
     */
    std::unique_ptr<CmduClientFactory> m_backhaul_manager_cmdu_client_factory;

    /**
     * CMDU server address used by CmduServer `m_cmdu_server`.
     */
    std::shared_ptr<net::UdsAddress> m_cmdu_server_uds_address;

    /**
     * @note There is a difference in the use of a client socket the Agent holds to another server
     * (Broker/Backhaul Manager/Platform Manager) and clients that are connected to the Agent CMDU
     * server (AP Manager/Monitor).
     * On a client we hold, we need to use the internal client object function send()/forward(),
     * whereas, for clients that are connected to the Agent, the Agent only hold their file
     * descriptor so for sending them a CMDU, need to use m_cmdu_server send_cmdu()/forward_cmdu()
     * which this class have wrapper function for.
     */

    /**
     * CMDU server to exchange CMDU messages with clients through socket connections.
     */
    std::unique_ptr<CmduServer> m_cmdu_server;

    /**
     * CMDU client connected to the the CMDU server running in platform manager.
     * This object is dynamically created using the CMDU client factory for the platform manager
     * provided in class constructor.
     */
    std::unique_ptr<CmduClient> m_platform_manager_client;

    /**
     * CMDU client connected to the the CMDU server running in backhaul manager.
     * This object is dynamically created using the CMDU client factory for the backhaul manager
     * provided in class constructor.
     */
    std::unique_ptr<CmduClient> m_backhaul_manager_client;

    std::unique_ptr<bwl::agent_sensing> m_agent_sensing;

    bool m_is_backhaul_disconnected = false;
    int m_agent_resets_counter      = 0;
    FronthaulBssTeardown m_fronthaul_bss_teardown;
    bool m_reset_after_fronthaul_bss_teardown = false;
    // Stable interface names retain failed work across AP-manager socket/process replacement.
    std::set<std::string> m_pending_fronthaul_bss_teardown_retries;
    // Subset attempted in the current post-reset replay, used for bounded final failure handling.
    std::set<std::string> m_current_fronthaul_bss_teardown_retries;

    TaskPool m_task_pool;

    // Global FSM members:
    AgentInfoPublisher m_agent_state;

    /**
     * @brief Publish the Agent.Info state from the FSM timer.
     *
     * The FSM and the tasks change the Agent state and the Controller connectivity while holding
     * AgentDB, where AgentDM must not be used. Publish the latest values once these scopes have
     * been released. Values changed within one FSM period are published once. A failed write is
     * retried on the next tick.
     */
    void publish_agent_info();

    std::chrono::steady_clock::time_point m_agent_state_timer_sec =
        std::chrono::steady_clock::time_point::min();

    bool m_stopped = false;

public:
    struct sManagedRadio {
        int stop_on_failure_attempts;
        bool configuration_in_progress = false;
        bool fronthaul_started         = false;
        int monitor_fd                 = net::FileDescriptor::invalid_descriptor;
        int ap_manager_fd              = net::FileDescriptor::invalid_descriptor;
        std::chrono::steady_clock::time_point monitor_last_seen;
        std::chrono::steady_clock::time_point ap_manager_last_seen;
        int monitor_retries_counter    = 0;
        int ap_manager_retries_counter = 0;

        int last_reported_backhaul_rssi = RSSI_INVALID;

        std::string dm_instance;
    };

    class cRadioManagers {
        // Regular interfaces list.
        // Key: fronthaul iface name
        std::map<std::string, sManagedRadio> m_radio_managers;
        std::unique_ptr<std::pair<std::string, sManagedRadio>> m_zwdfs_radio_manager;

        sManagedRadio &get_radio_context(const std::string &fronthaul_iface)
        {
            auto zwdfs = m_zwdfs_radio_manager && m_zwdfs_radio_manager->first == fronthaul_iface;

            auto it = m_radio_managers.find(fronthaul_iface);
            if (!zwdfs && it == m_radio_managers.end()) {
                LOG(DEBUG) << "Added new interface to radio managers: " << fronthaul_iface;
                // Insert empty new element
                it = m_radio_managers.emplace(fronthaul_iface, sManagedRadio{}).first;
            }

            return zwdfs ? m_zwdfs_radio_manager->second : it->second;
        }

    public:
        sManagedRadio &operator[](const std::string &fronthaul_iface)
        {
            return get_radio_context(fronthaul_iface);
        }

        std::string get_radio_iface_from_fd(int fd)
        {
            if (fd == net::FileDescriptor::invalid_descriptor) {
                return {};
            }
            for (auto &radio : get()) {
                auto &radio_manager = radio.second;
                if (fd == radio_manager.ap_manager_fd || fd == radio_manager.monitor_fd) {
                    return radio.first; // interface name
                }
            }
            const auto &zwdfs_radio = get_zwdfs();
            if (!zwdfs_radio) {
                return {};
            }
            const auto &radio_manager = zwdfs_radio->second;
            if (fd == radio_manager.ap_manager_fd || fd == radio_manager.monitor_fd) {
                return zwdfs_radio->first; // interface name
            }
            return {};
        }

        std::map<std::string, sManagedRadio> &get() { return m_radio_managers; }
        std::unique_ptr<std::pair<std::string, sManagedRadio>> &get_zwdfs()
        {
            return m_zwdfs_radio_manager;
        }

        void set_zwdfs(std::map<std::string, sManagedRadio>::iterator &it)
        {
            m_zwdfs_radio_manager  = std::make_unique<std::pair<std::string, sManagedRadio>>();
            *m_zwdfs_radio_manager = std::move(*it);
            m_radio_managers.erase(it);
        }

        /**
         * @brief Preform an operation in context of each radio.
         *
         * @param operation An operation function that receives as input arguments the radio
         * manager context and its fronthaul interface name.
         * @return true if the operation succeeds in all radios, otherwise false.
         */
        bool do_on_each_radio_manager(
            std::function<bool(sManagedRadio &radio_manager, const std::string &fronthaul_iface)>
                operation)
        {
            auto success = true;
            for (auto &radio : get()) {
                success &= operation(radio.second, radio.first);
            }
            auto &zwdfs_radio = get_zwdfs();
            if (!zwdfs_radio) {
                return success;
            }
            success &= operation(zwdfs_radio->second, zwdfs_radio->first);
            return success;
        };
    } m_radio_managers;

    /**
     * Broker client to exchange CMDU messages with broker server running in transport process.
     */
    std::shared_ptr<btl::BrokerClient> m_broker_client;

    std::shared_ptr<ServicePrioritizationTask> m_service_prioritization_task_configurator;

    /** @brief DPP relay HAL, created by start_dpp_tcp_relay_server(). */
    std::shared_ptr<bwl::slave_wlan_hal> m_slave_wlan_hal;
    /** @brief External event file descriptors of m_slave_wlan_hal. */
    std::vector<int> slave_hal_ext_events = {beerocks::net::FileDescriptor::invalid_descriptor};
    /** @brief Internal event file descriptor of m_slave_wlan_hal. */
    int slave_hal_int_events = beerocks::net::FileDescriptor::invalid_descriptor;

    /**
     * @brief DppAgentTaskContext: send a DPP CMDU to the Controller.
     *
     * @param[in] cmdu_tx CMDU to send.
     * @return true on success, false otherwise.
     */
    bool send_dpp_cmdu_to_controller(ieee1905_1::CmduMessageTx &cmdu_tx) override;

    /**
     * @brief DppAgentTaskContext: send a frame to hostapd via the DPP-over-TCP relay owned
     * by m_slave_wlan_hal (see bwl::slave_wlan_hal::dpp_send_frame()).
     *
     * @param[in] tcp_type  TCP type byte of the frame.
     * @param[in] frame     Frame body.
     * @param[in] frame_len Length of the frame body in bytes.
     * @return false if the relay HAL is not started or the send failed, true otherwise.
     */
    bool send_dpp_frame_to_hostapd(uint8_t tcp_type, const uint8_t *frame,
                                   size_t frame_len) override;

    /**
     * @brief DppAgentTaskContext: Controller AL MAC from the Agent database.
     *
     * @return the Controller bridge MAC, or ZERO_MAC while it is unknown.
     */
    sMacAddr get_dpp_controller_mac() const override;

    /**
     * @brief DPP Agent Task — relays DPP frames to/from hostapd via the DPP-over-TCP relay
     * owned in-process by m_slave_wlan_hal.
     */
    std::shared_ptr<DppAgentTask> m_dpp_agent_task;

private:
    /**
     * @brief check if there was an error in the constructor
     *
     * @return false if no errors occurred in the constructor, true otherwise
     */
    bool m_constructor_failed = false;

    sAgentConfig config;

    logging &logger;

    struct sPendingWdsIfaceNotification {
        sMacAddr bssid = net::network_utils::ZERO_MAC;
        std::string iface_name;
    };

    std::unordered_map<sMacAddr, sPendingWdsIfaceNotification> m_pending_wds_iface_notifications;

    using sClientDisconnection = beerocks_message::sClientDisconnectionParams;

    struct sPendingMloDisconnection {
        sClientDisconnection notification;
        std::string fronthaul_iface;
        int validation_timer_fd = net::FileDescriptor::invalid_descriptor;
    };

    std::unordered_map<sMacAddr, sPendingMloDisconnection> m_pending_mlo_disconnections;

    /**
     * @brief Reset a Fronthaul by disconnecting a socket to one of its threads.
     *
     * @details When disconnecting a socket to one of the Fronthaul threads, the disconnect handler
     * will disconnect the other one too, and call to agent_reset(). The choice which one to
     * disconnect is arbitrary.
     *
     * @param parameter A radio manager struct containing the fronthaul threads socket file
     * descriptors.
     */
    inline void fronthaul_reset(const sManagedRadio &radio_manager) const
    {
        if (m_fronthaul_bss_teardown.active()) {
            return;
        }
        m_cmdu_server->disconnect(radio_manager.ap_manager_fd);
    }

    bool send_operating_channel_report(const std::string &fronthaul_iface);
    bool handle_ap_metrics_query(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_monitor_ap_metrics_response(const std::string &fronthaul_iface, int fd,
                                            ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_client_association_request(ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_1905_higher_layer_data_message(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_client_steering_request(ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_beacon_metrics_query(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_ack_message(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_unassoc_sta_link_metric_query(int fd, ieee1905_1::CmduMessageRx &cmdu_rx);

    bool read_platform_configuration();

    /**
    * @brief Remove one affiliated STA link from an associated MLO client entry.
    *
    * @param[in,out] mld_info Associated STA MLD state in AgentDB::associated_sta_mlds.
    * @param[in] sta_mld_mac STA MLD MAC (used for logging; key of the parent map entry).
    * @param[in] affiliated_sta_mac MAC of the affiliated STA link to remove.
    * @param[in] bssid BSSID of the affiliated link to remove.
    * @return true always. If no matching link exists, logs a warning and returns true
    *         (idempotent REMOVE).
    */
    bool affiliated_link_remove(AgentDB::sAssociatedStaMld &mld_info, const sMacAddr &sta_mld_mac,
                                const sMacAddr &affiliated_sta_mac, const sMacAddr &bssid);

    /**
    * @brief Add an affiliated STA link to an associated MLO client entry.
    *
    * @param mld_info Associated STA MLD state to update.
    * @param sta_mld_mac STA MLD MAC (for logging).
    * @param affiliated_sta_mac Affiliated STA MAC of the link to add.
    * @param bssid BSSID of the link to add.
    * @return true (no-op if the link already exists).
    */
    bool affiliated_link_add(AgentDB::sAssociatedStaMld &mld_info, const sMacAddr &sta_mld_mac,
                             const sMacAddr &affiliated_sta_mac, const sMacAddr &bssid);

    /**
    * @brief Handle affiliated link ADD/REMOVE when the STA MLD is not in AgentDB.
    *
    * @param sta_mld_mac STA MLD MAC from the notification.
    * @param action ADD or REMOVE (@ref bwl::AFFILIATED_LINK_ACTION_ADD / REMOVE).
    * @return true (idempotent for missing client).
    */
    bool affiliated_link_change_missing_client(const sMacAddr &sta_mld_mac, uint8_t action);

    /**
     * @brief Process client association information from notification and store in database.
     * Handles both MLO and legacy (non-MLO) clients internally.
     *
     * @param notification_in Pointer to the client associated notification
     * @return true on success, false on failure
     */
    bool process_client_association(
        const std::shared_ptr<beerocks_message::cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION>
            notification_in);
    bool set_client_wds_iface(AgentDB::sRadio &radio, const sMacAddr &client_mac,
                              const sMacAddr &bssid, const std::string &wds_iface_name);
    void notify_new_wds_iface(const std::string &wds_iface_name);
    void notify_clear_wds_iface(const std::string &wds_iface_name);
    void clear_mlo_client_wds_iface(AgentDB::sAssociatedStaMld &mld_info,
                                    const sMacAddr &sta_mld_mac, const sMacAddr &primary_bssid);
    void set_mlo_client_wds_iface(AgentDB::sAssociatedStaMld &mld_info, const sMacAddr &sta_mld_mac,
                                  const sMacAddr &primary_bssid, const std::string &wds_iface_name);
    bool handle_client_wds_iface_notification(
        const std::shared_ptr<beerocks_message::cACTION_APMANAGER_WDS_IFACE_NOTIFICATION>
            notification_in);
    bool defer_mlo_client_disconnection(const sClientDisconnection &notification,
                                        const std::string &fronthaul_iface);
    bool process_client_disconnection(const sClientDisconnection &notification,
                                      const std::string &fronthaul_iface);

    /**
     * @brief Save channel list into AgentDB from beerocks_message::cChannelList class.
     *
     * @param channel_list_class A shared pointer to channel_list_class.
     */
    void fill_channel_list_to_agent_db(
        const std::string &fronthaul_iface,
        const std::shared_ptr<beerocks_message::cChannelList> &channel_list_class);

    /**
     * @brief save channel switch parameters in the agent DB
     *
     * Save majority of sApChannelSwitch parameters in the agent DB.
     * Discard `switch_reason` and `is_dfs_channel` because they are not used in unified agent.
     */
    void save_channel_params_to_db(const std::string &fronthaul_iface,
                                   beerocks_message::sApChannelSwitch params);

    /**
     * @brief save cac capabilities in the agent DB
     */
    void save_cac_capabilities_params_to_db(const std::string &fronthaul_iface);

    /**
     * @brief Get the channel preference.
     *
     * @pre The channel operating class and the preference operating class have to match.
     * @param channel A channel to check.
     * @param preference The preference of the channel.
     * @param preference_channels_list The preference channels list given by the Controller.
     * @return NON_OPERABLE if channel is restricted, channel preference otherwise.
     */
    wfa_map::cPreferenceOperatingClasses::ePreference
    get_channel_preference(beerocks::WifiChannel channel,
                           const AgentDB::sChannelPreference &preference,
                           const std::set<uint8_t> &preference_channels_list);
};

} // namespace beerocks

#endif
