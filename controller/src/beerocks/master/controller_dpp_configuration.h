/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _CONTROLLER_DPP_CONFIGURATION_H_
#define _CONTROLLER_DPP_CONFIGURATION_H_

#include "controller_dpp_protocol.h"
#include "db/db.h"

#include <memory>
#include <string>
#include <vector>

namespace son {
namespace controller_dpp {

/** @brief Backhaul BSS credentials for a netRole=mapBackhaulSta Configuration Object. */
struct DppBackhaulStaConfiguration {
    std::string ssid;
    std::string akm;
    std::string passphrase;
    std::string psk_hex;
    std::string security_ies_hex;
    bool ssid_advertisement_valid = false;
    bool ssid_advertisement       = true;
};

/** @brief Fronthaul BSS credentials for a netRole=sta Configuration Object. */
struct DppStaConfiguration {
    std::string ssid;
    std::string akm;
    std::string passphrase;
    std::string psk_hex;
    std::string security_ies_hex;
    bool ssid_advertisement_valid = false;
    bool ssid_advertisement       = true;
};

/**
 * @brief Select backhaul BSS credentials from Controller BSS policy
 *        (get_configured_bss_info / get_bss_info_configuration).
 *
 * Candidates are searched per radio, then per Agent, then globally. Backhaul BSSs with a
 * different SSID than @a ssid_hex are skipped and SSID-bearing entries are preferred. If no
 * backhaul BSS is configured, the requested SSID and AKM are used without credentials
 * (this fails when both are empty).
 *
 * @param[in] database Controller database holding the BSS policy.
 * @param[in] agent Agent whose radios are searched; null fails.
 * @param[in] ssid_hex Requested SSID as hex; empty matches any SSID.
 * @param[in] requested_backhaul_akm bSTAList AKM from the Configuration Request; empty is
 *         not a constraint.
 * @param[out] configuration Selected credentials; reset first.
 * @param[out] error Reason for the failure; cleared first.
 * @return true on success, false if @a agent is null, @a ssid_hex is invalid, no BSS is
 *         available, or the AKM cannot be mapped or is not compatible with the request.
 */
bool get_dpp_backhaul_sta_configuration(db &database, const std::shared_ptr<Agent> &agent,
                                        const std::string &ssid_hex,
                                        const std::string &requested_backhaul_akm,
                                        DppBackhaulStaConfiguration &configuration,
                                        std::string &error);

/**
 * @brief Select fronthaul BSS credentials for netRole=sta (no backhaul creds).
 *
 * Candidates are searched per radio, then per Agent, then globally. A fronthaul BSS whose
 * SSID matches @a ssid_hex is preferred; otherwise the first fronthaul BSS is used.
 *
 * @param[in] database Controller database holding the BSS policy.
 * @param[in] agent Agent whose radios are searched; null fails.
 * @param[in] ssid_hex Requested SSID as hex; may be empty.
 * @param[out] configuration Selected credentials; reset first.
 * @param[out] error Reason for the failure; cleared first.
 * @return true on success, false if @a agent is null, @a ssid_hex is invalid, no fronthaul
 *         BSS is found, the SSID is empty, or the BSS is open or has an unmappable AKM.
 */
bool get_dpp_sta_configuration(db &database, const std::shared_ptr<Agent> &agent,
                               const std::string &ssid_hex, DppStaConfiguration &configuration,
                               std::string &error);

/**
 * @brief Build Configuration Object JSON list from Controller BSS policy.
 *
 * Roles:
 *   - mapAgent: when requested in the Config Request
 *   - mapBackhaulSta: when requested in the Config Request (or nested bSTAList)
 *   - sta: infrastructure STA path using fronthaul BSS only
 *
 * Signing uses DPP Configurator C-sign from the DPP keystore (0016) and
 * build_dpp_configuration_object / build_connector_payload (0004).
 * Optional keystore fields pp_key / group_id from [dpp_controller_keys] are used when present.
 *
 * Backhaul selection: the first configured backhaul BSS (per-radio, then per-Agent, then
 * global; SSID-bearing entries preferred) is authoritative. If its AKM is not compatible with
 * the requested bSTA AKM the build fails; other candidates are not tried. bSTA_Maximum_Links and
 * RadioList are not applied: a single-link mapBackhaulSta object is always produced.
 * On failure config_objects is empty and send_conn_status is false.
 *
 * @param[in] database Controller database holding the BSS policy and DPP keystore.
 * @param[in,out] session Configurator session that builds the Connector payloads.
 * @param[in] agent_mac AL MAC of the Agent (Enrollee or Proxy) whose BSS policy is used.
 * @param[in] configuration_request_json Configuration Request object (JSON).
 * @param[out] config_objects Signed Configuration Object JSON strings; empty on failure.
 * @param[out] send_conn_status true when a mapBackhaulSta object was built; false on
 *         failure.
 * @param[out] error Reason for the failure; cleared first.
 * @return true if at least one Configuration Object was built, false otherwise.
 */
bool build_dpp_configuration_objects_from_policy(db &database, DppConfiguratorSession &session,
                                                 const sMacAddr &agent_mac,
                                                 const std::string &configuration_request_json,
                                                 std::vector<std::string> &config_objects,
                                                 bool &send_conn_status, std::string &error);

/**
 * @brief Same as above, with caller-supplied Configurator signing keys instead of the keystore.
 *
 * Request parsing, role selection and BSS policy are identical; only key loading differs.
 * Used by unit tests to exercise the full policy outcome without a DPP keystore.
 *
 * @param[in] database Controller database holding the BSS policy.
 * @param[in,out] session Configurator session that builds the Connector payloads.
 * @param[in] agent_mac AL MAC of the Agent (Enrollee or Proxy) whose BSS policy is used.
 * @param[in] configuration_request_json Configuration Request object (JSON).
 * @param[in] csign_key Configurator C-sign private key (must not be null).
 * @param[in] pp_key_hex Optional privacy protection key (empty when unused).
 * @param[in] group_id Optional connector groupId (empty -> "*").
 * @param[out] config_objects Signed Configuration Object JSON strings; empty on failure.
 * @param[out] send_conn_status true when a mapBackhaulSta object was built; false on
 *         failure.
 * @param[out] error Reason for the failure; cleared first.
 * @return true if at least one Configuration Object was built, false otherwise.
 */
bool build_dpp_configuration_objects_from_policy(db &database, DppConfiguratorSession &session,
                                                 const sMacAddr &agent_mac,
                                                 const std::string &configuration_request_json,
                                                 DppKey *csign_key, const std::string &pp_key_hex,
                                                 const std::string &group_id,
                                                 std::vector<std::string> &config_objects,
                                                 bool &send_conn_status, std::string &error);

} // namespace controller_dpp
} // namespace son

#endif // _CONTROLLER_DPP_CONFIGURATION_H_
