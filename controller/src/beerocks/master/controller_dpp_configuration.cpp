/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "controller_dpp_configuration.h"

#include "controller_dpp_csign.h"
#include "db/agent.h"
#include "dpp/dpp_akm.h"

#include <bcl/beerocks_string_utils.h>
#include <bcl/son/son_wireless_utils.h>
#include <easylogging++.h>

#include <algorithm>
#include <sstream>

namespace son {
namespace controller_dpp {
namespace {

// std::string (not char[]) so map lookups do not build a temporary key on every call.
const std::string k_dpp_controller_keys_section = "dpp_controller_keys";
const std::string k_dpp_pp_key                  = "pp_key";
const std::string k_dpp_group_id                = "group_id";

/**
 * @brief Decode a hex string into raw bytes.
 *
 * @param[in] hex Hex string; empty decodes to an empty string.
 * @param[out] plain Decoded bytes; cleared first.
 * @return true on success, false if @a hex has odd length or a non-hex character.
 */
bool hex_string_to_plain_string(const std::string &hex, std::string &plain)
{
    plain.clear();
    if (hex.empty()) {
        return true;
    }
    if ((hex.size() % 2) != 0 || !beerocks::string_utils::has_only_hex_digits(hex)) {
        return false;
    }
    plain = beerocks::string_utils::hex_to_bytes<std::string>(hex);
    return true;
}

/**
 * @brief Encode raw bytes as a hex string.
 *
 * @param[in] plain Bytes to encode (e.g. an SSID).
 * @return Hex string of @a plain.
 */
std::string plain_string_to_hex(const std::string &plain)
{
    return beerocks::string_utils::bytes_to_hex_string(
        reinterpret_cast<const uint8_t *>(plain.data()), plain.size());
}

/**
 * @brief Map the WSC authentication type of a configured BSS to a DPP AKM.
 *
 * @param[in] bss_info Configured BSS.
 * @return "psk+sae", "sae", "psk" or "open"; empty for invalid, pure DPP or unknown types.
 */
std::string dpp_akm_from_bss_info(const wireless_utils::sBssInfoConf &bss_info)
{
    // INVALID is 0xffff, not a supported combination of PSK and SAE bits.
    if (bss_info.authentication_type == WSC::eWscAuth::WSC_AUTH_INVALID) {
        return {};
    }
    // WSC auth is a bitmask (e.g. WPA3-Personal-Transition = WPA2PSK|SAE). Do not
    // switch on the combined value — that misses transition and falls through empty.
    const auto auth          = static_cast<uint16_t>(bss_info.authentication_type);
    constexpr uint16_t k_psk = static_cast<uint16_t>(WSC::eWscAuth::WSC_AUTH_WPA2PSK) |
                               static_cast<uint16_t>(WSC::eWscAuth::WSC_AUTH_WPAPSK);
    constexpr uint16_t k_sae = static_cast<uint16_t>(WSC::eWscAuth::WSC_AUTH_SAE) |
                               static_cast<uint16_t>(WSC::eWscAuth::WSC_AUTH_SAE_AKM24);
    constexpr uint16_t k_open = static_cast<uint16_t>(WSC::eWscAuth::WSC_AUTH_OPEN);
    constexpr uint16_t k_rsn  = static_cast<uint16_t>(WSC::eWscAuth::WSC_AUTH_RSN);

    const bool has_psk = (auth & k_psk) != 0;
    const bool has_sae = (auth & k_sae) != 0;
    const bool wpa3_compat =
        (auth & k_rsn) != 0 &&
        bss_info.additional_auth == wireless_utils::eAdditionalAuth::WPA3_PERSONAL_COMPATIBILITY;

    if ((has_psk && has_sae) || wpa3_compat) {
        return "psk+sae";
    }
    if (has_sae) {
        return "sae";
    }
    if (has_psk) {
        return "psk";
    }
    if ((auth & k_open) != 0 && (auth & ~(k_open)) == 0) {
        return "open";
    }
    // Pure DPP / unknown — leave empty; callers must not invent "dpp" over a PSK key.
    return {};
}

/**
 * @brief Get the AKM to publish for a requested bSTAList AKM.
 *
 * bSTAList akm may be an AKM suite selector list (Wi-Fi Easy Connect v3.0 section 4.3.5).
 * Publish the symbolic form that fill_psk_or_passphrase() and protocol version 1 Enrollees
 * understand.
 *
 * @param[in] requested_akm AKM from the Configuration Request.
 * @return Symbolic AKM, or @a requested_akm unchanged when it has no known AKM family.
 */
std::string config_object_akm_from_request(const std::string &requested_akm)
{
    auto symbolic = son::controller_dpp::dpp_akm_to_symbolic(requested_akm);
    return symbolic.empty() ? requested_akm : symbolic;
}

/**
 * @brief Check whether a configured BSS advertises its SSID.
 *
 * @param[in] bss_info Configured BSS.
 * @return false if the SSID is hidden, true otherwise.
 */
bool ssid_is_advertised(const wireless_utils::sBssInfoConf &bss_info)
{
    return bss_info.hidden_ssid != WSC::eWscVendorExtHiddenSsid::ENABLED;
}

/**
 * @brief Remove a token from a '+'-separated AKM string.
 *
 * @param[in] akm AKM string, e.g. "psk+sae".
 * @param[in] token Token to remove (exact match).
 * @return @a akm without @a token and without empty tokens.
 */
std::string drop_akm_token(const std::string &akm, const std::string &token)
{
    std::string out;
    std::string part;
    std::istringstream in(akm);
    while (std::getline(in, part, '+')) {
        if (part.empty() || part == token) {
            continue;
        }
        if (!out.empty()) {
            out += '+';
        }
        out += part;
    }
    return out;
}

/**
 * @brief Fill the passphrase or raw PSK of a Configuration Object from a configured BSS.
 *
 * Raw 64-hex PSK goes out only as psk_hex, but hostapd needs "pass" for SAE: PSK+SAE
 * drops "sae" from the AKM; SAE without PSK is rejected (the hex is not a known SAE
 * password).
 *
 * @param[in] selected Configured BSS providing the network key.
 * @param[in,out] akm AKM to publish; "sae" may be dropped as described above.
 * @param[out] passphrase Set to the network key when it is used as a passphrase.
 * @param[out] psk_hex Set to the network key when it is a raw 64-hex PSK.
 * @param[out] error Reason for the failure; set only on failure.
 * @return true on success (also when the BSS has no network key), false if a raw PSK is
 *         configured for an SAE-only AKM.
 */
bool fill_psk_or_passphrase(const wireless_utils::sBssInfoConf &selected, std::string &akm,
                            std::string &passphrase, std::string &psk_hex, std::string &error)
{
    if (selected.network_key.empty()) {
        return true;
    }
    const bool is_hex_psk = (selected.network_key.size() == 64) &&
                            beerocks::string_utils::has_only_hex_digits(selected.network_key);
    const bool has_psk = akm.find("psk") != std::string::npos;
    const bool has_sae = akm.find("sae") != std::string::npos;
    if (is_hex_psk && has_sae) {
        if (!has_psk) {
            error = "Configured BSS key is a raw 64-hex PSK but AKM '" + akm +
                    "' requires an SAE passphrase";
            return false;
        }
        const auto downgraded = drop_akm_token(akm, "sae");
        LOG(WARNING) << "DPP: raw 64-hex PSK cannot be used for SAE; publishing akm '" << downgraded
                     << "' instead of '" << akm << "'";
        akm = downgraded;
    }
    if (is_hex_psk && has_psk) {
        psk_hex = selected.network_key;
    } else if (has_psk || has_sae) {
        passphrase = selected.network_key;
    }
    return true;
}

/**
 * @brief Load the optional pp_key and group_id from [dpp_controller_keys] in the DPP store.
 *
 * @param[in] database Controller database providing the DPP store.
 * @param[out] pp_key_hex Privacy protection key as hex; empty when not stored.
 * @param[out] group_id Connector groupId; empty when not stored.
 */
void load_optional_controller_key_params(const db &database, std::string &pp_key_hex,
                                         std::string &group_id)
{
    pp_key_hex.clear();
    group_id.clear();

    db::DppStoreSections sections;
    if (!database.get_dpp_store_sections(sections)) {
        return;
    }
    auto sec_it = sections.find(k_dpp_controller_keys_section);
    if (sec_it == sections.end()) {
        return;
    }
    auto pp_it = sec_it->second.find(k_dpp_pp_key);
    if (pp_it != sec_it->second.end()) {
        pp_key_hex = pp_it->second;
    }
    auto group_it = sec_it->second.find(k_dpp_group_id);
    if (group_it != sec_it->second.end()) {
        group_id = group_it->second;
    }
}

/**
 * @brief Check whether a netRole is in the requested role list.
 *
 * @param[in] roles netRoles parsed from the Configuration Request.
 * @param[in] role netRole to look for.
 * @return true if @a role is in @a roles, false otherwise.
 */
bool role_requested(const std::vector<std::string> &roles, const std::string &role)
{
    return std::find(roles.begin(), roles.end(), role) != roles.end();
}

} // namespace

bool get_dpp_backhaul_sta_configuration(db &database, const std::shared_ptr<Agent> &agent,
                                        const std::string &ssid_hex,
                                        const std::string &requested_backhaul_akm,
                                        DppBackhaulStaConfiguration &configuration,
                                        std::string &error)
{
    configuration = {};
    error.clear();

    if (!agent) {
        error = "Agent entry not found for DPP backhaul STA configuration";
        return false;
    }

    std::string requested_ssid;
    if (!hex_string_to_plain_string(ssid_hex, requested_ssid)) {
        error = "Invalid DPP onboarding SSID hex";
        return false;
    }

    // Return a pointer (no out-parameter side effects) so static analysis can see
    // that selected is non-null after the failure returns below.
    auto pick_backhaul_bss = [&](const std::list<wireless_utils::sBssInfoConf> &candidates)
        -> const wireless_utils::sBssInfoConf * {
        const wireless_utils::sBssInfoConf *fallback = nullptr;
        for (const auto &candidate : candidates) {
            if (!candidate.backhaul) {
                continue;
            }
            if (!requested_ssid.empty() && !candidate.ssid.empty() &&
                candidate.ssid != requested_ssid) {
                continue;
            }
            if (!fallback) {
                fallback = &candidate;
            }
            if (!candidate.ssid.empty()) {
                return &candidate;
            }
        }
        return fallback;
    };

    const wireless_utils::sBssInfoConf *selected = nullptr;
    for (const auto &radio_entry : agent->radios) {
        if (!radio_entry.second) {
            continue;
        }
        selected =
            pick_backhaul_bss(database.get_configured_bss_info(radio_entry.second->radio_uid));
        if (selected) {
            break;
        }
    }
    if (!selected) {
        selected = pick_backhaul_bss(database.get_bss_info_configuration(agent->al_mac));
    }
    if (!selected) {
        selected = pick_backhaul_bss(database.get_bss_info_configuration());
    }
    if (!selected) {
        if (requested_ssid.empty() && requested_backhaul_akm.empty()) {
            error = "No configured backhaul BSS available for DPP mapBackhaulSta object";
            return false;
        }
        configuration.ssid = std::move(requested_ssid);
        configuration.akm  = config_object_akm_from_request(requested_backhaul_akm);
        return true;
    }

    if (!selected->ssid.empty()) {
        configuration.ssid = selected->ssid;
    } else {
        configuration.ssid = std::move(requested_ssid);
    }
    configuration.akm = dpp_akm_from_bss_info(*selected);
    if (!son::controller_dpp::dpp_akm_is_compatible(configuration.akm, requested_backhaul_akm)) {
        error = "Configured backhaul AKM is not compatible with DPP Configuration Request";
        return false;
    }
    if (configuration.akm.empty()) {
        configuration.akm = config_object_akm_from_request(requested_backhaul_akm);
    }
    if (configuration.akm.empty()) {
        // BSS has a passphrase but no mappable WSC AKM - do not publish akm "dpp".
        if (!selected->network_key.empty()) {
            error = "Configured backhaul BSS authentication cannot be mapped for DPP "
                    "mapBackhaulSta (expected PSK, SAE, or PSK+SAE)";
            return false;
        }
        configuration.akm = "dpp";
    }

    // Copy on purpose: fill_psk_or_passphrase() may narrow configuration.akm.
    const std::string configured_akm = configuration.akm;
    if (!fill_psk_or_passphrase(*selected, configuration.akm, configuration.passphrase,
                                configuration.psk_hex, error)) {
        return false;
    }
    // Credential filling can narrow the AKM (e.g. a raw PSK drops SAE); recheck what is published.
    if (!son::controller_dpp::dpp_akm_is_compatible(configuration.akm, requested_backhaul_akm)) {
        error = "Effective backhaul AKM '" + configuration.akm + "' (configured '" +
                configured_akm + "') is not compatible with DPP Configuration Request";
        return false;
    }
    configuration.ssid_advertisement_valid = true;
    configuration.ssid_advertisement       = ssid_is_advertised(*selected);
    return true;
}

bool get_dpp_sta_configuration(db &database, const std::shared_ptr<Agent> &agent,
                               const std::string &ssid_hex, DppStaConfiguration &configuration,
                               std::string &error)
{
    configuration = {};
    error.clear();

    if (!agent) {
        error = "Agent entry not found for DPP STA configuration";
        return false;
    }

    std::string requested_ssid;
    if (!hex_string_to_plain_string(ssid_hex, requested_ssid)) {
        error = "Invalid DPP onboarding SSID hex";
        return false;
    }

    // netRole=sta must use fronthaul BSS only (never backhaul credentials).
    // Return a pointer so selected is clearly non-null after the failure return below.
    auto pick_fronthaul_bss = [&](const std::list<wireless_utils::sBssInfoConf> &candidates)
        -> const wireless_utils::sBssInfoConf * {
        const wireless_utils::sBssInfoConf *fallback = nullptr;
        for (const auto &candidate : candidates) {
            if (!candidate.fronthaul) {
                continue;
            }
            if (!candidate.ssid.empty() && !requested_ssid.empty() &&
                candidate.ssid == requested_ssid) {
                return &candidate;
            }
            if (!fallback) {
                fallback = &candidate;
            }
        }
        return fallback;
    };

    const wireless_utils::sBssInfoConf *selected = nullptr;
    for (const auto &radio_entry : agent->radios) {
        if (!radio_entry.second) {
            continue;
        }
        selected =
            pick_fronthaul_bss(database.get_configured_bss_info(radio_entry.second->radio_uid));
        if (selected) {
            break;
        }
    }
    if (!selected) {
        selected = pick_fronthaul_bss(database.get_bss_info_configuration(agent->al_mac));
    }
    if (!selected) {
        selected = pick_fronthaul_bss(database.get_bss_info_configuration());
    }
    if (!selected) {
        error = "No configured fronthaul BSS available for DPP sta object";
        return false;
    }
    configuration.ssid = !selected->ssid.empty() ? selected->ssid : requested_ssid;
    if (configuration.ssid.empty()) {
        error = "Configured fronthaul BSS has empty SSID for DPP sta object";
        return false;
    }

    configuration.akm = dpp_akm_from_bss_info(*selected);
    if (configuration.akm == "open") {
        error = "Configured fronthaul BSS uses open authentication; DPP sta object requires "
                "DPP, PSK, SAE, or PSK+SAE credentials";
        return false;
    }
    if (configuration.akm.empty()) {
        // Transition / unknown enums used to fall through here and become "dpp" while
        // the AP still had a PSK/SAE passphrase — Enrollee then never associated.
        if (!selected->network_key.empty()) {
            error = "Configured fronthaul BSS authentication cannot be mapped for DPP sta "
                    "(expected PSK, SAE, or PSK+SAE)";
            return false;
        }
        configuration.akm = "dpp";
    }

    if (!fill_psk_or_passphrase(*selected, configuration.akm, configuration.passphrase,
                                configuration.psk_hex, error)) {
        return false;
    }
    configuration.ssid_advertisement_valid = true;
    configuration.ssid_advertisement       = ssid_is_advertised(*selected);
    return true;
}

namespace {

/**
 * @brief Parse the Enrollee Configuration Request into the requested netRoles and bSTAList
 *        AKM.
 *
 * Malformed or role-less requests fail here, before any keystore access.
 *
 * @param[in] configuration_request_json Configuration Request object (JSON).
 * @param[out] requested_roles Requested netRoles.
 * @param[out] requested_backhaul_akm bSTAList AKM; empty when not requested.
 * @param[out] error Reason for the failure; set only on failure.
 * @return true if the request parsed and has at least one netRole, false otherwise.
 */
bool parse_policy_request(const std::string &configuration_request_json,
                          std::vector<std::string> &requested_roles,
                          std::string &requested_backhaul_akm, std::string &error)
{
    // bSTA_Maximum_Links / RadioList are not requested: only single-link backhaul is supported.
    if (!parse_dpp_config_request_objects(configuration_request_json, requested_roles,
                                          &requested_backhaul_akm, nullptr, nullptr)) {
        error = "Failed parsing DPP Configuration Request object";
        return false;
    }

    std::ostringstream parsed_roles;
    for (size_t i = 0; i < requested_roles.size(); ++i) {
        if (i != 0) {
            parsed_roles << ',';
        }
        parsed_roles << requested_roles[i];
    }
    LOG(INFO) << "DPP Configuration Request parsed roles=" << parsed_roles.str()
              << " bSTAList akm=" << requested_backhaul_akm;
    if (son::controller_dpp::dpp_akm_has_easymesh_decimal_alias(requested_backhaul_akm)) {
        LOG(WARNING) << "DPP: bSTAList akm uses unassigned selector 000FAC24, treated as "
                        "SAE-EXT-KEY (000FAC18) as in Wi-Fi EasyMesh v6.1 Figure 9";
    }

    if (requested_roles.empty()) {
        // Fallback when the request JSON is a single object already unwrapped to netRole.
        if (!configuration_request_json.empty()) {
            error = "DPP Configuration Request contained no netRole";
            return false;
        }
        error = "Empty DPP Configuration Request";
        return false;
    }
    return true;
}

/** Output of one policy build; built locally and handed to the caller only on success. */
struct DppPolicyResult {
    std::vector<std::string> config_objects;
    bool send_conn_status = false;
};

/**
 * @brief Build the Configuration Objects for the parsed roles with already-loaded signing
 *        keys.
 *
 * A "sta"-only request gets a fronthaul sta object. Otherwise a mapAgent object is built
 * when requested, and a mapBackhaulSta object when "mapBackhaulSta" or "sta" is requested.
 *
 * @param[in] database Controller database holding the BSS policy.
 * @param[in,out] session Configurator session that builds the Connector payloads.
 * @param[in] agent_mac AL MAC of the Agent (Enrollee or Proxy) whose BSS policy is used.
 * @param[in] requested_roles netRoles from parse_policy_request().
 * @param[in] requested_backhaul_akm bSTAList AKM from parse_policy_request().
 * @param[in] csign_key Configurator C-sign private key.
 * @param[in] pp_key_hex Optional privacy protection key (empty when unused).
 * @param[in] group_id Optional connector groupId.
 * @param[out] result Built objects; send_conn_status is true when a mapBackhaulSta object
 *         was built. May be partly filled on failure.
 * @param[out] error Reason for the failure; set only on failure.
 * @return true if at least one Configuration Object was built, false otherwise.
 */
bool build_policy_objects(db &database, DppConfiguratorSession &session, const sMacAddr &agent_mac,
                          const std::vector<std::string> &requested_roles,
                          const std::string &requested_backhaul_akm, DppKey *csign_key,
                          const std::string &pp_key_hex, const std::string &group_id,
                          DppPolicyResult &result, std::string &error)
{
    auto agent = database.m_agents.get(agent_mac);

    auto build_object = [&](const std::string &net_role, const std::string &ssid_hex,
                            const DppConfigurationObjectOptions &options,
                            std::string &object_json) -> bool {
        std::string connector_payload;
        if (!session.build_connector_payload(net_role, group_id, 0, connector_payload, error)) {
            return false;
        }
        return build_dpp_configuration_object(csign_key, pp_key_hex, connector_payload, ssid_hex,
                                              net_role, group_id, options, object_json, error);
    };

    const bool want_sta_only = role_requested(requested_roles, "sta") &&
                               !role_requested(requested_roles, "mapAgent") &&
                               !role_requested(requested_roles, "mapBackhaulSta");

    if (want_sta_only) {
        if (!agent) {
            error = "Proxy/Enrollee Agent not found for DPP sta configuration";
            return false;
        }
        DppStaConfiguration sta_config;
        if (!get_dpp_sta_configuration(database, agent, {}, sta_config, error)) {
            return false;
        }

        DppConfigurationObjectOptions sta_options;
        sta_options.include_discovery        = true;
        sta_options.include_net_role         = true;
        sta_options.net_role                 = "sta";
        sta_options.akm                      = !sta_config.akm.empty() ? sta_config.akm : "dpp";
        sta_options.passphrase               = sta_config.passphrase;
        sta_options.psk_hex                  = sta_config.psk_hex;
        sta_options.security_ies_hex         = sta_config.security_ies_hex;
        sta_options.ssid_advertisement_valid = sta_config.ssid_advertisement_valid;
        sta_options.ssid_advertisement       = sta_config.ssid_advertisement;

        std::string object_json;
        if (!build_object("sta", plain_string_to_hex(sta_config.ssid), sta_options, object_json)) {
            return false;
        }
        result.config_objects.push_back(std::move(object_json));
        result.send_conn_status = false;
        return true;
    }

    // Multi-AP Agent path: mapAgent (+ mapBackhaulSta when requested).
    if (!role_requested(requested_roles, "mapAgent") &&
        !role_requested(requested_roles, "mapBackhaulSta") &&
        !role_requested(requested_roles, "sta")) {
        error = "Unsupported DPP Configuration Request netRole set";
        return false;
    }

    // Emit mapAgent only when the Enrollee requested it (not for bSTAList-only).
    if (role_requested(requested_roles, "mapAgent")) {
        DppConfigurationObjectOptions map_agent_options;
        map_agent_options.include_discovery            = false;
        map_agent_options.include_net_role             = true;
        map_agent_options.net_role                     = "mapAgent";
        map_agent_options.include_df_counter_threshold = true;
        map_agent_options.df_counter_threshold         = 3;

        std::string map_agent_object;
        if (!build_object("mapAgent", {}, map_agent_options, map_agent_object)) {
            return false;
        }
        result.config_objects.push_back(std::move(map_agent_object));
    }

    const bool want_backhaul_sta =
        role_requested(requested_roles, "mapBackhaulSta") || role_requested(requested_roles, "sta");
    if (want_backhaul_sta) {
        if (!agent) {
            error = "Proxy/Enrollee Agent not found for DPP mapBackhaulSta configuration";
            return false;
        }
        DppBackhaulStaConfiguration backhaul_config;
        if (!get_dpp_backhaul_sta_configuration(database, agent, {}, requested_backhaul_akm,
                                                backhaul_config, error)) {
            return false;
        }

        DppConfigurationObjectOptions bsta_options;
        bsta_options.include_discovery = true;
        bsta_options.include_net_role  = true;
        bsta_options.net_role          = "mapBackhaulSta";
        // Wi-Fi bSTA enrollee (no mapAgent): wpa_supplicant expects wi-fi_tech=infra.
        if (!role_requested(requested_roles, "mapAgent")) {
            bsta_options.wifi_tech = "infra";
        }
        bsta_options.akm =
            !backhaul_config.akm.empty() ? backhaul_config.akm : requested_backhaul_akm;
        bsta_options.passphrase               = backhaul_config.passphrase;
        bsta_options.psk_hex                  = backhaul_config.psk_hex;
        bsta_options.security_ies_hex         = backhaul_config.security_ies_hex;
        bsta_options.ssid_advertisement_valid = backhaul_config.ssid_advertisement_valid;
        bsta_options.ssid_advertisement       = backhaul_config.ssid_advertisement;

        std::string bsta_object;
        if (!build_object("mapBackhaulSta", plain_string_to_hex(backhaul_config.ssid), bsta_options,
                          bsta_object)) {
            return false;
        }
        result.config_objects.push_back(std::move(bsta_object));
        result.send_conn_status = true;
    }

    if (result.config_objects.empty()) {
        error = "No DPP Configuration Objects built from Controller BSS policy";
        return false;
    }
    return true;
}

} // namespace

bool build_dpp_configuration_objects_from_policy(db &database, DppConfiguratorSession &session,
                                                 const sMacAddr &agent_mac,
                                                 const std::string &configuration_request_json,
                                                 std::vector<std::string> &config_objects,
                                                 bool &send_conn_status, std::string &error)
{
    config_objects.clear();
    send_conn_status = false;
    error.clear();

    std::vector<std::string> requested_roles;
    std::string requested_backhaul_akm;
    if (!parse_policy_request(configuration_request_json, requested_roles, requested_backhaul_akm,
                              error)) {
        return false;
    }

    DppKeyPtr csign_key;
    if (!load_dpp_configurator_csign_key(database, csign_key, error)) {
        return false;
    }

    std::string pp_key_hex;
    std::string group_id;
    load_optional_controller_key_params(database, pp_key_hex, group_id);

    // Failed builds leave the caller's outputs empty (no mapAgent object before a bSTA error).
    DppPolicyResult result;
    if (!build_policy_objects(database, session, agent_mac, requested_roles, requested_backhaul_akm,
                              csign_key.get(), pp_key_hex, group_id, result, error)) {
        return false;
    }
    config_objects   = std::move(result.config_objects);
    send_conn_status = result.send_conn_status;
    return true;
}

bool build_dpp_configuration_objects_from_policy(db &database, DppConfiguratorSession &session,
                                                 const sMacAddr &agent_mac,
                                                 const std::string &configuration_request_json,
                                                 DppKey *csign_key, const std::string &pp_key_hex,
                                                 const std::string &group_id,
                                                 std::vector<std::string> &config_objects,
                                                 bool &send_conn_status, std::string &error)
{
    config_objects.clear();
    send_conn_status = false;
    error.clear();

    std::vector<std::string> requested_roles;
    std::string requested_backhaul_akm;
    if (!parse_policy_request(configuration_request_json, requested_roles, requested_backhaul_akm,
                              error)) {
        return false;
    }
    if (!csign_key) {
        error = "Missing DPP Configurator C-sign key";
        return false;
    }

    // Failed builds leave the caller's outputs empty (no mapAgent object before a bSTA error).
    DppPolicyResult result;
    if (!build_policy_objects(database, session, agent_mac, requested_roles, requested_backhaul_akm,
                              csign_key, pp_key_hex, group_id, result, error)) {
        return false;
    }
    config_objects   = std::move(result.config_objects);
    send_conn_status = result.send_conn_status;
    return true;
}

} // namespace controller_dpp
} // namespace son
