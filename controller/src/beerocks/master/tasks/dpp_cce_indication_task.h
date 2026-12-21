/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 Tata Elxsi
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_CCE_INDICATION_TASK_H_
#define _DPP_CCE_INDICATION_TASK_H_

#include "../db/db.h"
#include "task.h"
#include "task_pool.h"

#include <bcl/network/network_utils.h>
#include <tlvf/wfa_map/tlvDppCceIndication.h>

#include <cstdint>
#include <vector>

namespace son {

/**
 * @brief Sends DPP CCE Indication (Multi-AP) to agents that advertise DPP onboarding support.
 *
 * Builds one DPP_CCE_INDICATION_MESSAGE with tlvDppCceIndication and transmits it to each
 * connected agent whose database entry has dpp_onboarding_support set, or only to
 * target_al_mac when it is not ZERO_MAC.
 *
 * Agents whose send fails are retried once after k_retry_delay_ms. The retry is skipped when a
 * newer CCE Indication task with the opposite value was created in the meantime, so a stale
 * ENABLE cannot override a later DISABLE (or the reverse).
 */
class dpp_cce_indication_task : public task {
public:
    /**
     * @brief Create a task that sends one DPP CCE Indication value.
     *
     * Records this task as the most recent one (sequence and value) so older pending retries
     * with the opposite value are dropped.
     *
     * @param[in] database_ Controller database used to find target agents and send CMDUs.
     * @param[in] cmdu_tx_ Shared CMDU buffer; the message is rebuilt in it for every send.
     * @param[in] advertise_cee_ ENABLE or DISABLE value to put in tlvDppCceIndication.
     * @param[in] task_name Task name used by the task pool and in logs.
     * @param[in] target_al_mac AL MAC of the single agent to send to; ZERO_MAC sends to every
     * connected agent with DPP onboarding support.
     */
    dpp_cce_indication_task(db &database_, ieee1905_1::CmduMessageTx &cmdu_tx_,
                            wfa_map::tlvDppCceIndication::eAdvertiseCee advertise_cee_,
                            const std::string &task_name  = std::string("dpp_cce_indication_task"),
                            const sMacAddr &target_al_mac = beerocks::net::network_utils::ZERO_MAC);
    ~dpp_cce_indication_task() override = default;

protected:
    /**
     * @brief Send the indication to the target agents once, then retry the failed ones once
     * after k_retry_delay_ms.
     *
     * A single target_al_mac is sent to without checking DPP onboarding support. On retry,
     * agents that are no longer connected or lack DPP onboarding support are skipped, and the
     * whole retry is dropped if a newer task with the opposite value exists. Finishes the task
     * after the first pass when nothing failed, otherwise after the retry.
     */
    void work() override;

private:
    db &m_database;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;
    wfa_map::tlvDppCceIndication::eAdvertiseCee m_advertise_cee;
    bool m_completed = false;
    sMacAddr m_target_al_mac;
    bool m_retry_pending = false;
    std::vector<sMacAddr> m_retry_agents;
    uint64_t m_seq = 0;

    static constexpr int k_retry_delay_ms = 5000;
    // Sequence and value of the most recently created task, used to drop superseded retries.
    static uint64_t s_latest_seq;
    static wfa_map::tlvDppCceIndication::eAdvertiseCee s_latest_advertise;

    /**
     * @brief Build a DPP_CCE_INDICATION_MESSAGE with the task value and send it to one agent.
     *
     * @param[in] al_mac AL MAC address of the destination agent.
     * @return true if the CMDU was built and sent, false otherwise.
     */
    bool send_to_agent(const sMacAddr &al_mac);
};

} // namespace son

#endif // _DPP_CCE_INDICATION_TASK_H_
