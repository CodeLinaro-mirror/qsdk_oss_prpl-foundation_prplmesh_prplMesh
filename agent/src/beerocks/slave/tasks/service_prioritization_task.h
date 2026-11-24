/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _SERVICE_PRIORITIZATION_TASK_H_
#define _SERVICE_PRIORITIZATION_TASK_H_

#include "task.h"

#include <bpl/bpl.h>
#include <bpl/bpl_service_prio_utils.h>
#include <tlvf/CmduMessageTx.h>

#include <chrono>
#include <string>
#include <unordered_map>

namespace beerocks {

// Forward declaration for BackhaulManager context saving
class slave_thread;

class ServicePrioritizationTask : public Task {
public:
    ServicePrioritizationTask(slave_thread &btl_ctx, ieee1905_1::CmduMessageTx &cmdu_tx);

    bool handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                     const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                     std::shared_ptr<beerocks_header> beerocks_header) override;
    void work() override;
    void handle_event(uint8_t event_enum_value, const void *event_obj) override;
    bool clear_configuration();

    enum eEvent : uint8_t {
        QOS_NEW_WDS_IFACE   = 0,
        QOS_CLEAR_WDS_IFACE = 1,
    };

private:
    struct sPendingWdsIfaceState {
        std::chrono::steady_clock::time_point not_before;
        std::chrono::steady_clock::time_point deadline;
    };

    void handle_service_prioritization_request(ieee1905_1::CmduMessageRx &cmdu_rx,
                                               const sMacAddr &src_mac);

    /**
     * @brief Forward QoS management descriptor TLVs to the owning AP manager.
     *
     * @param cmdu_rx Service Prioritization Request CMDU.
     * @param mid Service Prioritization Request MID.
     * @return true on success, false otherwise.
     */
    bool handle_qos_management_descriptors(ieee1905_1::CmduMessageRx &cmdu_rx, uint16_t mid);

    /**
     * @brief Handles Vendor Specific messages.
     *
     * @param[in] cmdu_rx Received CMDU.
     * @param[in] src_mac MAC address of the message sender.
     * @param[in] fd File descriptor of the socket connection with the slave that sent the message.
     * @param[in] beerocks_header Shared pointer to beerocks header.
     * @return true, if the message has been handled, otherwise false.
     */
    bool handle_vendor_specific(ieee1905_1::CmduMessageRx &cmdu_rx, const sMacAddr &src_mac, int fd,
                                std::shared_ptr<beerocks_header> beerocks_header);

    /**
     * @brief Sends an Error Response with Profile-2 Error Code 0x0B for a QoS management
     * descriptor the AP manager could not apply.
     *
     * @param[in] cmdu_rx Received CMDU.
     * @param[in] fd File descriptor of the AP manager that sent the message.
     * @param[in] beerocks_header Shared pointer to beerocks header.
     */
    void
    handle_vs_qos_management_descriptor_failure(ieee1905_1::CmduMessageRx &cmdu_rx, int fd,
                                                std::shared_ptr<beerocks_header> beerocks_header);

    void handle_slave_channel_selection_response(ieee1905_1::CmduMessageRx &cmdu_rx,
                                                 const sMacAddr &src_mac);

    /**
    * @brief Sends notification to HostAP/Driver about the current service prioritization config
    *
    * @return true if config applied or handled properly, otherwise false.
    * */
    bool send_service_prio_config(const beerocks_message::sServicePrioConfig &request);

    void gather_iface_details(std::list<bpl::ServicePrioritizationUtils::sInterfaceTagInfo> *);

    void run_at(std::chrono::steady_clock::time_point due);
    void request_wds_retry(const std::string &iface_name,
                           std::chrono::steady_clock::time_point not_before,
                           std::chrono::steady_clock::time_point deadline);
    void clear_scheduled_work();
    bool should_run_now() const;
    bool handle_new_wds_iface(const std::string &iface_name);
    bool handle_clear_wds_iface(const std::string &iface_name);
    bool retry_pending_wds_ifaces();

    bool qos_apply_active_rule();
    bool qos_flush_setup();
    bool qos_setup_single_value_map(uint8_t pcp);
    bool qos_setup_dscp_map();
    bool qos_setup_up_map();

    slave_thread &m_btl_ctx;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;

    std::shared_ptr<beerocks::bpl::ServicePrioritizationUtils> service_prio_utils;

    bool m_pending = false;
    std::chrono::steady_clock::time_point m_next_run{std::chrono::steady_clock::time_point::min()};
    std::unordered_map<std::string, sPendingWdsIfaceState> m_pending_wds_ifaces;

    enum : uint8_t { QOS_USE_DSCP_MAP = 0x08, QOS_USE_UP = 0x09 };

    static constexpr int DEBOUNCE_MS          = 200;
    static constexpr int WDS_SETTLE_MS        = 500;
    static constexpr int WDS_RETRY_TIMEOUT_MS = 2000;
};

} // namespace beerocks

#endif // _SERVICE_PRIORITIZATION_TASK_H_
