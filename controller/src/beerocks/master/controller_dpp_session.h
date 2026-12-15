/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _CONTROLLER_DPP_SESSION_H_
#define _CONTROLLER_DPP_SESSION_H_

#include <bcl/network/network_utils.h>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace son {
namespace controller_dpp {

/**
 * @brief Progress of the current Controller DPP session with one Enrollee.
 *
 * Tracks the Proxy Agent, chirp, Authentication/Configuration/Connection Status steps and
 * the proxied Configuration Response replay cache. Reset when the session ends.
 */
struct SessionState {
    sMacAddr proxy_agent                = beerocks::net::network_utils::ZERO_MAC;
    sMacAddr last_chirp_enrollee        = beerocks::net::network_utils::ZERO_MAC;
    bool last_chirp_enrollee_valid      = false;
    bool authentication_confirm_sent    = false;
    bool configuration_request_received = false;
    std::string configuration_request_json;
    std::string requested_net_role;
    bool configuration_result_received     = false;
    uint8_t configuration_result_status    = 0;
    bool connection_status_result_received = false;
    uint8_t connection_status_result       = 0;
    std::vector<std::string> pending_configuration_objects;
    bool pending_send_conn_status    = false;
    bool configuration_response_sent = false;
    /** True when this session uses DIRECT_ENCAP_DPP_MESSAGE (logical Ethernet). */
    bool use_direct_encap = false;
    /**
     * True once a valid Authentication Response has fixed the Proxy Agent. Until then the
     * Authentication Request is pending at every DPP-capable Agent (EasyMesh v6.1 section
     * 5.3.4), so the Response may come through any of them.
     */
    bool proxy_agent_pinned = false;
    /** When this session's Authentication Request was sent (chirp guard stale check). */
    std::chrono::steady_clock::time_point auth_request_sent_at{};
    /**
     * Proxied Configuration Response replay cache. Key: Enrollee MAC + exact GAS
     * Configuration Request bytes (includes the GAS dialog token). Cleared with the session
     * (end, abort, URI change, new Authentication).
     */
    bool config_response_cached      = false;
    sMacAddr config_request_enrollee = beerocks::net::network_utils::ZERO_MAC;
    std::vector<uint8_t> config_request_frame;
    sMacAddr config_response_dest = beerocks::net::network_utils::ZERO_MAC;
    std::vector<uint8_t> config_response_frame;

    /**
     * Authentication Confirm replay cache. Key: exact bytes of the accepted Authentication
     * Response. An Enrollee that misses the Confirm retransmits that Response; the cached
     * Confirm is then resent. Cleared with the session (end, abort, new Authentication).
     */
    std::vector<uint8_t> auth_response_frame;
    sMacAddr auth_confirm_dest = beerocks::net::network_utils::ZERO_MAC;
    std::vector<uint8_t> auth_confirm_frame;
};

} // namespace controller_dpp
} // namespace son

#endif // _CONTROLLER_DPP_SESSION_H_
