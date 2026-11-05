/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */
#ifndef PBC_INITIATION_ACTION_H
#define PBC_INITIATION_ACTION_H

#include <string>

namespace beerocks {

/**
 * @brief What a push-button press on the Agent does (X_PRPLWARE-COM_Agent.WPS.PBCInitiationAction
 * and the Action argument of InitiateWPSPBC()).
 */
enum class ePbcInitiationAction {
    /** Send a Multi-AP Push-Button Request message to the Controller. */
    NotifyController,
    /** Start WPS PBC on this Agent only. */
    TriggerLocal,
};

/**
 * @brief The path that a push-button press takes on the Agent.
 */
enum class ePbcPressPath {
    /** One Multi-AP Push-Button Request message to the Controller, no local WPS. */
    Request,
    /** WPS PBC on the fronthaul BSSs of the Agent. */
    LocalWps,
    /** WPS PBC on the backhaul station (onboarding of the Agent). */
    Bsta,
};

/**
 * @brief Gives the data model value of an action.
 */
inline const char *pbc_initiation_action_to_string(ePbcInitiationAction action)
{
    return action == ePbcInitiationAction::TriggerLocal ? "TriggerLocal" : "NotifyController";
}

/**
 * @brief Reads an action from its data model value.
 *
 * @param value The data model value. Only "NotifyController" and "TriggerLocal" are valid.
 * @param[out] action The action. Not changed when the value is not valid.
 * @return true when the value is valid, false otherwise.
 */
inline bool pbc_initiation_action_from_string(const std::string &value,
                                              ePbcInitiationAction &action)
{
    if (value == "NotifyController") {
        action = ePbcInitiationAction::NotifyController;
        return true;
    }
    if (value == "TriggerLocal") {
        action = ePbcInitiationAction::TriggerLocal;
        return true;
    }
    return false;
}

/**
 * @brief Gives the log text of a path.
 */
inline const char *pbc_press_path_to_string(ePbcPressPath path)
{
    switch (path) {
    case ePbcPressPath::Request:
        return "Request";
    case ePbcPressPath::LocalWps:
        return "local WPS";
    case ePbcPressPath::Bsta:
        return "bSTA";
    }
    return "unknown";
}

/**
 * @brief Gives the effective action of one InitiateWPSPBC() call.
 *
 * The Action argument, when it is given, overrides the PBCInitiationAction parameter for this
 * call only. An argument or a parameter value that is not valid gives no action, so that the
 * call takes no onboarding action.
 *
 * @param argument The Action argument of the call, or nullptr when the call has none.
 * @param parameter The value of the PBCInitiationAction parameter.
 * @param[out] action The effective action.
 * @param[out] from_argument true when the action comes from the argument, false when it comes
 * from the parameter.
 * @return true when the effective action is valid, false otherwise.
 */
inline bool resolve_pbc_initiation_action(const std::string *argument, const std::string &parameter,
                                          ePbcInitiationAction &action, bool &from_argument)
{
    from_argument = (argument != nullptr);
    return pbc_initiation_action_from_string(from_argument ? *argument : parameter, action);
}

/**
 * @brief Chooses the path of a push-button press.
 *
 * - Agent not onboarded (backhaul not operational, or AP autoconfiguration not complete): the
 *   backhaul station, for each action, as initiate_wps_pbc_auto() does.
 * - TriggerLocal: the fronthaul BSSs.
 * - NotifyController without the Multi-AP Push-Button Onboarding Support bit of the Controller:
 *   the fronthaul BSSs.
 * - NotifyController with that bit: one Request to the Controller.
 *
 * @param action The effective action.
 * @param backhaul_operational true when the backhaul is operational.
 * @param ap_configured true when the AP autoconfiguration is complete.
 * @param controller_support The Multi-AP Push-Button Onboarding Support bit of the last
 * Controller Capability TLV.
 * @return The path.
 */
inline ePbcPressPath choose_pbc_press_path(ePbcInitiationAction action, bool backhaul_operational,
                                           bool ap_configured, bool controller_support)
{
    if (!backhaul_operational || !ap_configured) {
        return ePbcPressPath::Bsta;
    }
    if (action == ePbcInitiationAction::TriggerLocal || !controller_support) {
        return ePbcPressPath::LocalWps;
    }
    return ePbcPressPath::Request;
}

} // namespace beerocks

#endif // PBC_INITIATION_ACTION_H
