/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef MAPF_COMMON_AMXB_CONFIG_H_
#define MAPF_COMMON_AMXB_CONFIG_H_

namespace beerocks {

/**
 * @brief Tell whether amxrt owns the libamxb configuration of this process.
 *
 * libamxb and its backends keep a single pointer to the last configuration set with
 * amxb_set_config(). When amxrt runs, that must stay the amxrt one: the USP backend reads
 * its identity and registrations from there on every reconnect.
 *
 * Defined in mapfcommon so NBAPI and WBAPI use the same flag. Access it under AmxGuard.
 */
bool &amxrt_owns_amxb_config();

} // namespace beerocks

#endif // MAPF_COMMON_AMXB_CONFIG_H_
