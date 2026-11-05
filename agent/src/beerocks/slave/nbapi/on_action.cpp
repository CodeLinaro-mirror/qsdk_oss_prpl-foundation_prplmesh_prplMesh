/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "on_action.h"

#include "../helpers/pbc_initiation_action.h"

#include <cstdlib>
#include <string>

using namespace beerocks;
namespace prplmesh {
namespace agent {
namespace actions {

static WpsAutoCb g_wps_auto_cb = nullptr;

void set_wps_callback(WpsAutoCb auto_cb) { g_wps_auto_cb = std::move(auto_cb); }

static PbcNotifyControllerCb g_pbc_notify_controller_cb = nullptr;

void set_pbc_notify_controller_callback(PbcNotifyControllerCb cb)
{
    g_pbc_notify_controller_cb = std::move(cb);
}

// Actions

/**
 * @brief WPS Push Button Connect (PBC) NBAPI action handler.
 *
 * The optional argument Action overrides the parameter PBCInitiationAction for this call only.
 * An Action or a PBCInitiationAction value that is not valid gives amxd_status_invalid_value,
 * and no onboarding action is taken.
 *
 * - TriggerLocal: runs WPS PBC on this Agent (AP vs bSTA decided internally) and returns its
 *   result.
 * - NotifyController: hands the press to the BackhaulManager thread and returns at once with
 *   the value true. The result of the press (path, WPS start, Request send) is only logged there.
 *
 * Example:
 *   ubus call X_PRPLWARE-COM_Agent.WPS InitiateWPSPBC '{}'
 *   ubus call X_PRPLWARE-COM_Agent.WPS InitiateWPSPBC '{"Action":"TriggerLocal"}'
 */
amxd_status_t initiate_wps_pbc(amxd_object_t *object, amxd_function_t *func, amxc_var_t *args,
                               amxc_var_t *ret)
{
    std::string argument;
    bool has_argument  = false;
    const auto arg_var = GET_ARG(args, "Action");
    if (arg_var && amxc_var_type_of(arg_var) != AMXC_VAR_ID_NULL) {
        const char *arg_cstr = amxc_var_constcast(cstring_t, arg_var);
        if (!arg_cstr) {
            LOG(ERROR) << "WPS PBC press: Action is not a string, no onboarding action";
            return amxd_status_invalid_value;
        }
        argument     = arg_cstr;
        has_argument = true;
    }

    std::string parameter;
    if (object) {
        char *param_cstr = amxd_object_get_value(cstring_t, object, "PBCInitiationAction", nullptr);
        if (param_cstr) {
            parameter = param_cstr;
            free(param_cstr);
        }
    }

    beerocks::ePbcInitiationAction action;
    bool from_argument = false;
    if (!beerocks::resolve_pbc_initiation_action(has_argument ? &argument : nullptr, parameter,
                                                 action, from_argument)) {
        LOG(ERROR) << "WPS PBC press: invalid "
                   << (from_argument ? "Action argument '" + argument + "'"
                                     : "PBCInitiationAction '" + parameter + "'")
                   << ", no onboarding action";
        return amxd_status_invalid_value;
    }

    LOG(INFO) << "WPS PBC press: action=" << beerocks::pbc_initiation_action_to_string(action)
              << ", source=" << (from_argument ? "argument" : "parameter");

    if (action == beerocks::ePbcInitiationAction::TriggerLocal) {
        if (!g_wps_auto_cb) {
            LOG(ERROR) << "WPS PBC: callback not set";
            return amxd_status_not_supported;
        }
        const bool ok = g_wps_auto_cb();
        return ok ? amxd_status_ok : amxd_status_unknown_error;
    }

    if (!g_pbc_notify_controller_cb) {
        LOG(ERROR) << "WPS PBC press: NotifyController callback not set";
        return amxd_status_not_supported;
    }
    if (!g_pbc_notify_controller_cb()) {
        return amxd_status_unknown_error;
    }
    amxc_var_set(bool, ret, true);
    return amxd_status_ok;
}

std::vector<beerocks::nbapi::sFunctions> get_func_list(void)
{
    const std::vector<beerocks::nbapi::sFunctions> functions_list = {
        {"initiate_wps_pbc", AGENT_ROOT_DM ".WPS.InitiateWPSPBC", initiate_wps_pbc}};
    return functions_list;
}

} // namespace actions
} // namespace agent
} // namespace prplmesh
