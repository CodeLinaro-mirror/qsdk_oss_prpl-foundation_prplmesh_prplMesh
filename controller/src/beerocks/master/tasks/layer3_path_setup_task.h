/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */
#ifndef _LAYER3_PATH_SETUP_TASK_H_
#define _LAYER3_PATH_SETUP_TASK_H_

#include "../db/db.h"
#include "task.h"
#include "task_pool.h"

#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>

namespace son {

class layer3_path_setup_task : public task {
public:
    layer3_path_setup_task(db &database, ieee1905_1::CmduMessageTx &cmdu_tx, task_pool &tasks,
                        const std::string &dest_ip, uint16_t dest_port, bool add_path,
                        const sMacAddr &agent_mac,bool use_udp,
                        const std::string &task_name = std::string("layer3_path_setup_task"));
    virtual ~layer3_path_setup_task() {}

    /** Parse LAYER3_PATH_SETUP_RESPONSE_MESSAGE; reply with ACK. Called from Controller. */
    static bool handle_layer3_path_setup_response(db &database,
                                                ieee1905_1::CmduMessageTx &cmdu_tx,
                                                const sMacAddr &src_mac,
                                                ieee1905_1::CmduMessageRx &cmdu_rx);

protected:
    virtual void work() override;

private:
    db &m_database;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;
    task_pool &m_tasks;
    const std::string m_dest_ip;
    const uint16_t m_dest_port;
    const bool m_add_path;
    const bool m_use_udp;
    const sMacAddr m_agent_mac;
};

} // namespace son

#endif // _LAYER3_PATH_SETUP_TASK_H_
