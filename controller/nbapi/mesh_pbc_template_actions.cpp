/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "mesh_pbc_template_actions.h"
#include "nbapi_utils.h"
#include "templates_actions.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <sstream>

namespace prplmesh {
namespace controller {
namespace actions {

namespace {
constexpr char TR181_TEMPLATES_PREFIX[]  = "Device.WiFi.Templates.";
constexpr char MESH_PBC_TEMPLATE_TABLE[] = "X_PRPLWARE-COM_MeshPBCTemplate";
constexpr char MESH_PBC_UUID_E_PARAM[]   = "X_PRPLWARE-COM_MeshPBCUUID_E";
constexpr char SSC_TEMPLATE_TABLE[]      = "SSCTemplate";
constexpr char SSC_TEMPLATE_REFS_PARAM[] = "SSCTemplateReferences";
} // namespace

static std::string mesh_pbc_uuid_e_path(void)
{
    return std::string(TEMPLATES_ROOT_DM) + ".Network." + MESH_PBC_UUID_E_PARAM;
}

/**
 * @return false if the list has an empty entry (for example "WPS,,DPP" or "WPS,") or an
 * entry with leading or trailing whitespace.
 */
static bool mesh_pbc_split_csv(const std::string &csv, std::vector<std::string> &out)
{
    out.clear();
    if (csv.empty()) {
        return true;
    }

    std::istringstream iss(csv + ",");
    std::string entry;
    while (std::getline(iss, entry, ',')) {
        if (entry.empty() || std::isspace(static_cast<unsigned char>(entry.front())) ||
            std::isspace(static_cast<unsigned char>(entry.back()))) {
            return false;
        }
        out.push_back(entry);
    }
    return true;
}

/**
 * @brief Runs the default type validation, then gets the new value from the arguments.
 */
static amxd_status_t mesh_pbc_validate_get_string(amxd_object_t *object, amxd_param_t *param,
                                                  amxd_action_t reason,
                                                  const amxc_var_t *const args,
                                                  amxc_var_t *const retval, void *priv,
                                                  std::string &value)
{
    amxd_status_t status = amxd_action_param_validate(object, param, reason, args, retval, priv);
    if (status != amxd_status_ok) {
        return status;
    }

    char *new_value = amxc_var_dyncast(cstring_t, args);
    value.assign(new_value ? new_value : "");
    free(new_value);
    return amxd_status_ok;
}

amxd_object_t *mesh_pbc_resolve_templates_reference(const std::string &reference,
                                                    const std::string &table_name)
{
    const std::string native_prefix = std::string(TEMPLATES_ROOT_DM) + ".";
    const std::string tr181_prefix  = TR181_TEMPLATES_PREFIX;
    std::string relative_path;
    if (reference.compare(0, native_prefix.size(), native_prefix) == 0) {
        relative_path = reference.substr(native_prefix.size());
    } else if (reference.compare(0, tr181_prefix.size(), tr181_prefix) == 0) {
        relative_path = reference.substr(tr181_prefix.size());
    } else {
        return nullptr;
    }

    const std::string table_prefix = table_name + ".";
    if (relative_path.compare(0, table_prefix.size(), table_prefix) != 0) {
        return nullptr;
    }
    const std::string index = relative_path.substr(table_prefix.size());
    if (index.empty() || index[0] == '0' || index.size() > 10 ||
        !std::all_of(index.begin(), index.end(),
                     [](unsigned char c) { return std::isdigit(c) != 0; })) {
        return nullptr;
    }
    const std::string path = native_prefix + relative_path;

    auto dm                 = beerocks::nbapi::Amxrt::getDatamodel();
    amxd_object_t *table    = amxd_dm_findf(dm, "%s.%s", TEMPLATES_ROOT_DM, table_name.c_str());
    amxd_object_t *instance = amxd_dm_findf(dm, "%s", path.c_str());
    if (!table || !instance || amxd_object_get_type(instance) != amxd_object_instance ||
        amxd_object_get_parent(instance) != table) {
        return nullptr;
    }
    return instance;
}

static std::string mesh_pbc_instance_path(const char *table_name, amxd_object_t *instance)
{
    return std::string(TEMPLATES_ROOT_DM) + "." + table_name + "." +
           std::to_string(amxd_object_get_index(instance));
}

/**
 * @brief Resolve each entry of a value of SSCTemplateReferences.
 *
 * @param[in] csv The value.
 * @param[out] ssc_templates The SSCTemplate instances, in the order of the entries. An entry
 * that is not valid is not in the list.
 * @param[out] error The cause of the first entry that is not valid.
 * @return false if the list has an empty entry, an entry with leading or trailing whitespace,
 * or an entry that is not the path of an SSCTemplate instance.
 */
static bool mesh_pbc_resolve_ssc_template_list(const std::string &csv,
                                               std::vector<amxd_object_t *> &ssc_templates,
                                               std::string &error)
{
    ssc_templates.clear();
    std::vector<std::string> entries;
    if (!mesh_pbc_split_csv(csv, entries)) {
        error = "\"" + csv + "\" has an empty entry or an entry with spaces";
        return false;
    }
    bool valid = true;
    for (const auto &entry : entries) {
        amxd_object_t *ssc_template =
            mesh_pbc_resolve_templates_reference(entry, SSC_TEMPLATE_TABLE);
        if (!ssc_template) {
            if (valid) {
                error = "\"" + entry + "\" is not an " + SSC_TEMPLATE_TABLE + " instance";
            }
            valid = false;
            continue;
        }
        ssc_templates.push_back(ssc_template);
    }
    return valid;
}

/**
 * @return The SSCTemplate instances that the SSCTemplateReferences of a template instance
 * lists. Entries that are not valid are ignored.
 */
static std::vector<amxd_object_t *> mesh_pbc_get_ssc_templates(amxd_object_t *mesh_pbc_template)
{
    std::vector<amxd_object_t *> ssc_templates;
    std::string error;
    mesh_pbc_resolve_ssc_template_list(get_param_string(mesh_pbc_template, SSC_TEMPLATE_REFS_PARAM),
                                       ssc_templates, error);
    return ssc_templates;
}

/**
 * @brief Validate X_PRPLWARE-COM_MeshPBCTemplate.{i}.SSCTemplateReferences.
 *
 * Accepts "" or a list in which each entry is the path of an SSCTemplate instance. The rule
 * that at most one enabled template lists an SSCTemplate instance is checked by
 * validate_mesh_pbc_template_overlap(), after all values of the write are set.
 */
static amxd_status_t validate_mesh_pbc_ssc_template_references(amxd_object_t *object,
                                                               amxd_param_t *param,
                                                               amxd_action_t reason,
                                                               const amxc_var_t *const args,
                                                               amxc_var_t *const retval, void *priv)
{
    std::string value;
    amxd_status_t status =
        mesh_pbc_validate_get_string(object, param, reason, args, retval, priv, value);
    if (status != amxd_status_ok) {
        return status;
    }
    std::vector<amxd_object_t *> ssc_templates;
    std::string error;
    if (!mesh_pbc_resolve_ssc_template_list(value, ssc_templates, error)) {
        LOG(WARNING) << SSC_TEMPLATE_REFS_PARAM << " rejected: " << error;
        return amxd_status_invalid_value;
    }
    return amxd_status_ok;
}

/**
 * @brief Validate an X_PRPLWARE-COM_MeshPBCTemplate instance: at most one enabled template
 * lists the same SSCTemplate instance.
 *
 * The data model runs this action after it set all values of a write or of an instance add,
 * so the check uses the new values of Enable and SSCTemplateReferences in any order. A
 * disabled instance always passes. The entries are compared as instances, so two paths with
 * a different prefix name one instance.
 */
static amxd_status_t validate_mesh_pbc_template_overlap(amxd_object_t *object, amxd_param_t *param,
                                                        amxd_action_t reason,
                                                        const amxc_var_t *const args,
                                                        amxc_var_t *const retval, void *priv)
{
    if (reason != action_object_validate) {
        return amxd_status_function_not_implemented;
    }
    if (!object || amxd_object_get_type(object) != amxd_object_instance ||
        !get_param_bool(object, "Enable")) {
        return amxd_status_ok;
    }
    const auto own = mesh_pbc_get_ssc_templates(object);
    if (own.empty()) {
        return amxd_status_ok;
    }
    amxd_object_t *table = amxd_object_get_parent(object);
    amxd_object_for_each(instance, it, table)
    {
        amxd_object_t *other = amxc_container_of(it, amxd_object_t, it);
        if (other == object || !get_param_bool(other, "Enable")) {
            continue;
        }
        for (amxd_object_t *ssc_template : mesh_pbc_get_ssc_templates(other)) {
            if (std::find(own.begin(), own.end(), ssc_template) != own.end()) {
                LOG(WARNING) << mesh_pbc_instance_path(MESH_PBC_TEMPLATE_TABLE, object)
                             << " rejected: "
                             << mesh_pbc_instance_path(SSC_TEMPLATE_TABLE, ssc_template)
                             << " is also listed by the enabled template "
                             << mesh_pbc_instance_path(MESH_PBC_TEMPLATE_TABLE, other);
                return amxd_status_invalid_value;
            }
        }
    }
    return amxd_status_ok;
}

/**
 * @return true if the value is a UUID in the canonical 8-4-4-4-12 hexadecimal form; else
 * false, with the cause in error.
 */
static bool mesh_pbc_check_uuid_e(const std::string &value, std::string &error)
{
    constexpr size_t uuid_length = 36;
    bool valid                   = (value.size() == uuid_length);
    for (size_t i = 0; valid && i < uuid_length; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            valid = (value[i] == '-');
        } else {
            valid = (std::isxdigit(static_cast<unsigned char>(value[i])) != 0);
        }
    }
    if (!valid) {
        error = "\"" + value + "\" is not a canonical UUID";
    }
    return valid;
}

/**
 * @brief Validate Templates.Network.X_PRPLWARE-COM_MeshPBCUUID_E.
 *
 * Same rule as the pwhm validator of WiFi.AccessPoint.{i}.WPS.UUID: accept the current value,
 * otherwise only a UUID in the canonical 8-4-4-4-12 hexadecimal form. So a write of "" fails
 * once a value is set. The current value is accepted so that the default "" loads: the parser
 * validates each value at the end of its definition. The value is also checked while the
 * saved data model loads: a saved value that is not a UUID stops the load.
 */
static amxd_status_t validate_mesh_pbc_uuid_e(amxd_object_t *object, amxd_param_t *param,
                                              amxd_action_t reason, const amxc_var_t *const args,
                                              amxc_var_t *const retval, void *priv)
{
    std::string value;
    amxd_status_t status =
        mesh_pbc_validate_get_string(object, param, reason, args, retval, priv, value);
    if (status != amxd_status_ok) {
        return status;
    }

    char *current        = amxc_var_dyncast(cstring_t, &param->value);
    const bool unchanged = (value == (current ? current : ""));
    free(current);
    std::string error;
    if (unchanged || mesh_pbc_check_uuid_e(value, error)) {
        return amxd_status_ok;
    }
    LOG(WARNING) << MESH_PBC_UUID_E_PARAM << " rejected: " << error;
    return amxd_status_invalid_value;
}

/**
 * @return The value 0 to 15, or -1 if the character is not a hexadecimal digit.
 */
static int mesh_pbc_hex_digit_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/**
 * @brief The octets are in the order of the hexadecimal digits. The dashes are ignored.
 *
 * @return false if the UUID does not have exactly 32 hexadecimal digits, otherwise true.
 */
static bool mesh_pbc_uuid_to_octets(const std::string &uuid, std::array<uint8_t, 16> &octets)
{
    std::string digits;
    for (const char c : uuid) {
        if (c != '-') {
            digits.push_back(c);
        }
    }
    if (digits.size() != 2 * octets.size()) {
        return false;
    }
    for (size_t i = 0; i < octets.size(); i++) {
        const int high = mesh_pbc_hex_digit_value(digits[2 * i]);
        const int low  = mesh_pbc_hex_digit_value(digits[2 * i + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        octets[i] = static_cast<uint8_t>((high << 4) | low);
    }
    return true;
}

/**
 * @return true if the value is a canonical UUID; false if it is "" or not valid, with the cause
 * in reason. The reason names the parameter.
 */
static bool mesh_pbc_get_mesh_uuid_e(amxd_object_t *network, std::string &uuid_e,
                                     std::string &reason)
{
    const std::string path = mesh_pbc_uuid_e_path();
    uuid_e                 = network ? get_param_string(network, MESH_PBC_UUID_E_PARAM) : "";
    std::string error;
    if (uuid_e.empty()) {
        reason = path + " is empty";
        return false;
    }
    if (!mesh_pbc_check_uuid_e(uuid_e, error)) {
        reason = path + " is not valid: " + error;
        return false;
    }
    return true;
}

eMeshPbcBssConfigResult mesh_pbc_get_bss_config(const std::string &ssc_template_ref,
                                                sMeshPbcBssConfig &config, std::string &reason)
{
    if (ssc_template_ref.empty()) {
        reason = "the BSS is not staged from an SSCTemplate";
        return eMeshPbcBssConfigResult::SKIP;
    }

    auto dm                = beerocks::nbapi::Amxrt::getDatamodel();
    amxd_object_t *network = amxd_dm_findf(dm, "%s.Network", TEMPLATES_ROOT_DM);
    if (!network || !get_param_bool(network, "Enable")) {
        reason = "Templates.Network.Enable is false";
        return eMeshPbcBssConfigResult::SKIP;
    }

    amxd_object_t *ssc_template =
        mesh_pbc_resolve_templates_reference(ssc_template_ref, SSC_TEMPLATE_TABLE);
    if (!ssc_template) {
        reason = "\"" + ssc_template_ref + "\" is not an " + SSC_TEMPLATE_TABLE + " instance";
        return eMeshPbcBssConfigResult::INVALID;
    }
    const std::string ssc_path  = mesh_pbc_instance_path(SSC_TEMPLATE_TABLE, ssc_template);
    const std::string haul_type = get_param_string(ssc_template, "HaulType");
    if (haul_type != "Fronthaul") {
        reason = ssc_path + ".HaulType is \"" + haul_type + "\", not \"Fronthaul\"";
        return eMeshPbcBssConfigResult::SKIP;
    }

    std::vector<amxd_object_t *> enabled_templates;
    bool listed_by_disabled = false;
    amxd_object_t *table = amxd_dm_findf(dm, "%s.%s", TEMPLATES_ROOT_DM, MESH_PBC_TEMPLATE_TABLE);
    if (table) {
        amxd_object_for_each(instance, it, table)
        {
            amxd_object_t *candidate = amxc_container_of(it, amxd_object_t, it);
            const auto listed        = mesh_pbc_get_ssc_templates(candidate);
            if (std::find(listed.begin(), listed.end(), ssc_template) == listed.end()) {
                continue;
            }
            if (get_param_bool(candidate, "Enable")) {
                enabled_templates.push_back(candidate);
            } else {
                listed_by_disabled = true;
            }
        }
    }
    if (enabled_templates.empty()) {
        reason =
            listed_by_disabled
                ? ssc_path + " is listed only by disabled " + MESH_PBC_TEMPLATE_TABLE + " instances"
                : std::string("no ") + MESH_PBC_TEMPLATE_TABLE + " instance lists " + ssc_path;
        return eMeshPbcBssConfigResult::SKIP;
    }
    if (enabled_templates.size() > 1) {
        reason = ssc_path + " is listed by " + std::to_string(enabled_templates.size()) +
                 " enabled " + MESH_PBC_TEMPLATE_TABLE + " instances:";
        for (amxd_object_t *enabled : enabled_templates) {
            reason += " " + mesh_pbc_instance_path(MESH_PBC_TEMPLATE_TABLE, enabled);
        }
        return eMeshPbcBssConfigResult::INVALID;
    }
    amxd_object_t *mesh_pbc_template = enabled_templates.front();
    const std::string path = mesh_pbc_instance_path(MESH_PBC_TEMPLATE_TABLE, mesh_pbc_template);

    // libamxd does not run the validator of an instance add with PBCTemplateID "", because the
    // value equals the default.
    if (get_param_string(mesh_pbc_template, "PBCTemplateID").empty()) {
        reason = path + ".PBCTemplateID is empty";
        return eMeshPbcBssConfigResult::INVALID;
    }
    const std::string method = get_param_string(mesh_pbc_template, "PushButtonMethod");
    std::vector<std::string> methods;
    if (!mesh_pbc_split_csv(method, methods) ||
        std::find(methods.begin(), methods.end(), "WPS") == methods.end()) {
        reason = path + ".PushButtonMethod \"" + method + "\" does not contain \"WPS\"";
        return eMeshPbcBssConfigResult::INVALID;
    }

    const uint32_t listen_duration = get_param_uint32(mesh_pbc_template, "ListenDuration");

    amxd_object_t *wps = amxd_object_get_child(mesh_pbc_template, "WPS");
    if (!wps) {
        reason = path + ".WPS is not found";
        return eMeshPbcBssConfigResult::INVALID;
    }
    std::string uuid_e;
    if (!mesh_pbc_get_mesh_uuid_e(network, uuid_e, reason)) {
        return eMeshPbcBssConfigResult::INVALID;
    }

    const uint32_t device_password_id = get_param_uint32(wps, "DevicePasswordID");

    constexpr uint16_t device_password_id_push_button = 0x0004;
    config                                            = {};
    config.template_path                              = path;
    config.listen_duration                            = static_cast<uint16_t>(listen_duration);
    config.uuid_e_text                                = uuid_e;
    config.device_password_id                         = static_cast<uint16_t>(device_password_id);
    if (!mesh_pbc_uuid_to_octets(uuid_e, config.uuid_e)) {
        reason =
            mesh_pbc_uuid_e_path() + " is not valid: \"" + uuid_e + "\" is not a canonical UUID";
        return eMeshPbcBssConfigResult::INVALID;
    }
    if (config.device_password_id != device_password_id_push_button) {
        constexpr size_t device_password_max_length = 32;
        const std::string device_password           = get_param_string(wps, "DevicePassword");
        if (device_password.size() > device_password_max_length) {
            reason = path + ".WPS.DevicePassword has " + std::to_string(device_password.size()) +
                     " octets, more than " + std::to_string(device_password_max_length);
            return eMeshPbcBssConfigResult::INVALID;
        }
        config.device_password         = device_password;
        config.device_password_missing = config.device_password.empty();
    }
    return eMeshPbcBssConfigResult::FOUND;
}

static void event_mesh_pbc_template_configuration_changed(const char *const sig_name,
                                                          const amxc_var_t *const data,
                                                          void *const priv)
{
    if (!templates_events_enabled()) {
        return;
    }
    if (!amxd_dm_signal_get_object(beerocks::nbapi::Amxrt::getDatamodel(), data)) {
        LOG(WARNING) << "Failed to get " << TEMPLATES_ROOT_DM << "." << MESH_PBC_TEMPLATE_TABLE
                     << " instance from signal";
        return;
    }
    LOG(DEBUG) << "event_mesh_pbc_template_configuration_changed";
    templates_request_apply();
}

static void event_mesh_pbc_template_instance_changed(const char *const sig_name,
                                                     const amxc_var_t *const data, void *const priv)
{
    if (!templates_events_enabled()) {
        return;
    }
    if (!amxd_dm_signal_get_object(beerocks::nbapi::Amxrt::getDatamodel(), data)) {
        LOG(WARNING) << "Failed to get " << TEMPLATES_ROOT_DM << "." << MESH_PBC_TEMPLATE_TABLE
                     << " from instance signal";
        return;
    }
    LOG(DEBUG) << "event_mesh_pbc_template_instance_changed";
    templates_request_apply();
}

/**
 * @brief Removes the entries that are not an SSCTemplate instance from SSCTemplateReferences.
 *
 * Runs after each delete of an SSCTemplate instance. A saved list with an entry that is not an
 * SSCTemplate instance does not load, because each entry is validated. Each list keeps only
 * the entries that still name an existing SSCTemplate instance, so the write is valid also
 * when several instances were deleted before the events are handled. A list that cannot be
 * split is cleared.
 */
static void event_mesh_pbc_ssc_template_removed(const char *const sig_name,
                                                const amxc_var_t *const data, void *const priv)
{
    auto dm              = beerocks::nbapi::Amxrt::getDatamodel();
    amxd_object_t *table = amxd_dm_findf(dm, "%s.%s", TEMPLATES_ROOT_DM, MESH_PBC_TEMPLATE_TABLE);
    if (!table) {
        return;
    }
    amxd_object_for_each(instance, it, table)
    {
        amxd_object_t *mesh_pbc_template = amxc_container_of(it, amxd_object_t, it);
        const std::string list = get_param_string(mesh_pbc_template, SSC_TEMPLATE_REFS_PARAM);
        std::vector<std::string> entries;
        const bool split = mesh_pbc_split_csv(list, entries);
        std::string kept;
        std::string removed;
        for (const auto &entry : entries) {
            if (split && mesh_pbc_resolve_templates_reference(entry, SSC_TEMPLATE_TABLE)) {
                kept += (kept.empty() ? "" : ",") + entry;
            } else {
                removed += (removed.empty() ? "" : ",") + entry;
            }
        }
        if (split && removed.empty()) {
            continue;
        }
        if (!split) {
            kept.clear();
            removed = list;
        }
        amxd_trans_t transaction;
        if (amxd_trans_init(&transaction) != amxd_status_ok) {
            LOG(ERROR) << "Failed to initialize the transaction for " << SSC_TEMPLATE_REFS_PARAM;
            continue;
        }
        amxd_trans_select_object(&transaction, mesh_pbc_template);
        amxd_trans_set_value(cstring_t, &transaction, SSC_TEMPLATE_REFS_PARAM, kept.c_str());
        const amxd_status_t status = amxd_trans_apply(&transaction, dm);
        amxd_trans_clean(&transaction);
        const std::string path = mesh_pbc_instance_path(MESH_PBC_TEMPLATE_TABLE, mesh_pbc_template);
        if (status != amxd_status_ok) {
            LOG(ERROR) << "Failed to remove \"" << removed << "\" from " << path << "."
                       << SSC_TEMPLATE_REFS_PARAM << ": " << amxd_status_string(status);
            continue;
        }
        LOG(INFO) << path << "." << SSC_TEMPLATE_REFS_PARAM << ": removed \"" << removed
                  << "\", not an SSCTemplate instance";
    }
}

std::vector<beerocks::nbapi::sEvents> get_mesh_pbc_template_events_list(void)
{
    return {
        {"event_mesh_pbc_template_configuration_changed",
         event_mesh_pbc_template_configuration_changed},
        {"event_mesh_pbc_template_instance_changed", event_mesh_pbc_template_instance_changed},
        {"event_mesh_pbc_ssc_template_removed", event_mesh_pbc_ssc_template_removed},
    };
}

std::vector<beerocks::nbapi::sActionsCallback> get_mesh_pbc_template_actions_list(void)
{
    return {
        {"validate_mesh_pbc_uuid_e", validate_mesh_pbc_uuid_e},
        {"validate_mesh_pbc_ssc_template_references", validate_mesh_pbc_ssc_template_references},
        {"validate_mesh_pbc_template_overlap", validate_mesh_pbc_template_overlap},
    };
}

} // namespace actions
} // namespace controller
} // namespace prplmesh
