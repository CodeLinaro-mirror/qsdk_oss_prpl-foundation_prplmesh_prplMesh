/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <mapf/common/amxb_config.h>

namespace beerocks {

bool &amxrt_owns_amxb_config()
{
    static bool owned = false;
    return owned;
}

} // namespace beerocks
