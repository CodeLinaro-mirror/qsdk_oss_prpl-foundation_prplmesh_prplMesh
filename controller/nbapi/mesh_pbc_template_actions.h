/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef MESH_PBC_TEMPLATE_ACTIONS_H
#define MESH_PBC_TEMPLATE_ACTIONS_H

#include "ambiorix_impl.h"

#include <string>
#include <vector>

namespace prplmesh {
namespace controller {
namespace actions {

/**
 * @brief Resolve a reference to an instance of a Templates table.
 *
 * Accepts only the canonical instance form, with the native prefix
 * ("X_PRPLWARE-COM_Templates.<table>.<i>") or the public TR-181 prefix
 * ("Device.WiFi.Templates.<table>.<i>"), where <i> is the decimal instance index.
 * Alias, search-path and trailing-dot forms are rejected.
 *
 * @param reference Reference value as written by the operator.
 * @param table_name Name of the Templates table, for example "SSCTemplate".
 * @return The referenced instance, or nullptr if the reference does not resolve
 * to an instance of that table.
 */
amxd_object_t *mesh_pbc_resolve_templates_reference(const std::string &reference,
                                                    const std::string &table_name);

std::vector<beerocks::nbapi::sActionsCallback> get_mesh_pbc_template_actions_list(void);

} // namespace actions
} // namespace controller
} // namespace prplmesh

#endif // MESH_PBC_TEMPLATE_ACTIONS_H
