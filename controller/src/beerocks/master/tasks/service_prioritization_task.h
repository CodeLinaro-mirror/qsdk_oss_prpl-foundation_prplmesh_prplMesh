/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2025 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _SERVICE_PRIORITIZATION_TASK_H_
#define _SERVICE_PRIORITIZATION_TASK_H_

#include "task.h"

#include <db/db.h>

namespace son {

class service_prioritization_task : public task {

public:
    service_prioritization_task(db &database_, ieee1905_1::CmduMessageTx &cmdu_tx_,
                                const std::string &task_name_ = std::string());
    virtual ~service_prioritization_task() {}

    bool handle_ieee1905_1_msg(const sMacAddr &src_mac,
                               ieee1905_1::CmduMessageRx &cmdu_rx) override;

protected:
    void work() override{};

private:
    /**
     * @brief Handle QoS Management Notification messages from an Agent.
     *
     * @param src_mac Source Agent AL MAC address.
     * @param cmdu_rx Received CMDU.
     * @return true on success, false otherwise.
     */
    bool handle_cmdu_1905_qos_management_notification_message(const sMacAddr &src_mac,
                                                              ieee1905_1::CmduMessageRx &cmdu_rx);

    /**
     * @brief Handle Error Response messages from an Agent.
     *
     * A QMID reported with Profile-2 Error Code 0x0B is no longer valid, so its descriptor is
     * removed (EasyMesh 20.2.1).
     *
     * @param src_mac Source Agent AL MAC address.
     * @param cmdu_rx Received CMDU.
     * @return true if the message reports a QoS management descriptor, false otherwise.
     */
    bool handle_cmdu_1905_error_response_message(const sMacAddr &src_mac,
                                                 ieee1905_1::CmduMessageRx &cmdu_rx);

private:
    db &m_db;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;
};

} // namespace son

#endif // _SERVICE_PRIORITIZATION_TASK_H_
