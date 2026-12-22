/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */
#ifndef CONTROLLER_TASK_SON_ACTIONS_STUB_H
#define CONTROLLER_TASK_SON_ACTIONS_STUB_H

#include <tlvf/CmduMessageTx.h>
#include <tlvf/common/sMacAddr.h>
#include <tlvf/ieee_1905_1/eMessageType.h>

extern sMacAddr g_last_dest;
extern ieee1905_1::eMessageType g_last_type;
extern uint16_t g_last_mid;
extern int g_send_count;
extern bool g_send_ok;

void reset_controller_task_send_stub();

#endif
