/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "controller_task_son_actions_stub.h"
#include "../son_actions.h"

sMacAddr g_last_dest{};
ieee1905_1::eMessageType g_last_type{};
uint16_t g_last_mid = 0;
int g_send_count    = 0;
bool g_send_ok      = true;

void reset_controller_task_send_stub()
{
    g_last_dest  = {};
    g_last_type  = {};
    g_last_mid   = 0;
    g_send_count = 0;
    g_send_ok    = true;
}

namespace son {

bool son_actions::send_cmdu_to_agent(const sMacAddr &dest_mac, ieee1905_1::CmduMessageTx &cmdu_tx,
                                     db &, const std::string &)
{
    g_last_dest = dest_mac;
    g_last_type = cmdu_tx.getMessageType();
    g_last_mid  = cmdu_tx.getMessageId();
    ++g_send_count;
    return g_send_ok;
}

} // namespace son
