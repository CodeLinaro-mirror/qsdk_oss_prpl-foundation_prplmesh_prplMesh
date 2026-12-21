/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_onboarding_task.h"

#include "dpp_protocol_task.h"

#include "../controller.h"
#include "../db/db.h"

#include <bcl/beerocks_utils.h>

#include <algorithm>
#include <easylogging++.h>

namespace {

constexpr int k_poll_interval_ms = 1000;
constexpr int k_event_timeout_ms = 30000;

/**
 * @brief Take the reason string passed with a task event.
 *
 * @param[in] obj Heap-allocated std::string, or nullptr. Ownership is taken and it is deleted.
 * @return The reason text, or an empty string when obj is nullptr.
 */
std::string take_reason(void *obj)
{
    if (!obj) {
        return {};
    }

    auto *reason_ptr   = static_cast<std::string *>(obj);
    std::string reason = *reason_ptr;
    delete reason_ptr;
    return reason;
}

} // namespace

namespace son {

dpp_onboarding_task::dpp_onboarding_task(db &database_,
                                         std::shared_ptr<dpp_protocol_task> protocol_task_)
    : task("dpp_onboarding_task"), database(database_), m_protocol_task(std::move(protocol_task_))
{
}

std::string dpp_onboarding_task::consume_reason(void *obj) { return take_reason(obj); }

void dpp_onboarding_task::set_cce_advertised(bool advertise)
{
    // Desired state is tracked even if the indication cannot be sent now; agents get it from
    // their next AP Capability Report (send_cce_to_agent).
    cce_advertised       = advertise;
    auto *controller_ctx = database.get_controller_ctx();
    if (!controller_ctx) {
        TASK_LOG(ERROR) << "No controller context for DPP CCE Indication "
                        << (advertise ? "ENABLE" : "DISABLE");
        return;
    }

    TASK_LOG(INFO) << "Sending DPP CCE Indication " << (advertise ? "ENABLE" : "DISABLE");
    controller_ctx->send_dpp_cce_indication(advertise);
}

void dpp_onboarding_task::reconcile_cce_policy()
{
    // EnableDPPCCE on (default): CCE is desired from the start, so an Enrollee can find a CCE
    // BSS before its URI is stored (EasyMesh 5.3.1 recommends keeping it advertised).
    // EnableDPPCCE off: CCE is desired only while a URI is stored.
    // Either way, an Agent with a Wi-Fi backhaul keeps it on all Agents (EasyMesh 5.3.10.2).
    // When none of these holds (e.g. EnableDPPCCE set to false at runtime), it is withdrawn.
    const bool desired = database.settings_enable_dpp_cce() || database.has_dpp_bootstrap_info() ||
                         wifi_backhaul_requires_cce();
    if (desired != cce_advertised) {
        set_cce_advertised(desired);
    }
}

bool dpp_onboarding_task::wifi_backhaul_requires_cce()
{
    const auto now = std::chrono::steady_clock::now();
    for (const auto &agent_entry : database.m_agents) {
        const auto &agent = agent_entry.second;
        if (agent && !agent->is_gateway &&
            beerocks::utils::is_device_wireless(agent->backhaul.backhaul_iface_type)) {
            wifi_backhaul_last_seen = now;
            wifi_backhaul_seen      = true;
            return true;
        }
    }
    if (wifi_backhaul_seen && now - wifi_backhaul_last_seen >= wifi_backhaul_hold) {
        wifi_backhaul_seen = false;
    }
    return wifi_backhaul_seen;
}

void dpp_onboarding_task::send_cce_to_agent(const sMacAddr &al_mac)
{
    const bool was_advertised = cce_advertised;
    reconcile_cce_policy();
    // A state change already queued an all-agent indication that includes this agent.
    if (cce_advertised != was_advertised) {
        return;
    }
    auto *controller_ctx = database.get_controller_ctx();
    if (!controller_ctx) {
        TASK_LOG(ERROR) << "No controller context for DPP CCE Indication to agent " << al_mac;
        return;
    }
    // Also send DISABLE: an agent advertises the CCE by default until told otherwise.
    TASK_LOG(DEBUG) << "Sending DPP CCE Indication " << (cce_advertised ? "ENABLE" : "DISABLE")
                    << " to agent " << al_mac;
    controller_ctx->send_dpp_cce_indication_to_agent(al_mac, cce_advertised);
}

void dpp_onboarding_task::reset_active_session()
{
    expect_conn_status = false;
    if (m_protocol_task) {
        m_protocol_task->reset_session();
    }
}

void dpp_onboarding_task::restart_for_bootstrap_trigger(const std::string &reason)
{
    if (!reason.empty()) {
        TASK_LOG(INFO) << reason;
    }

    // Drop active Configurator state and sync the URI store now. A resync deferred
    // to the next work() would reset again a session started by a chirp received in between.
    last_bootstrap_fingerprint = std::string(1, '\0');
    sync_bootstrap_uri();
    wait_for(0);
}

void dpp_onboarding_task::finish_success()
{
    TASK_LOG(INFO) << "DPP onboarding completed successfully";
    reset_active_session();
    state         = State::IDLE;
    failure_count = 0;
    last_failure_reason.clear();
    // Allow the next pending URI or a later URI clear/replace to start immediately.
    clear_pending_events();
    // The CCE stays enabled after onboarding: EasyMesh 5.3.1 recommends keeping it advertised
    // so bSTAs and DPP STAs can (re)configure. Only reconcile_cce_policy() withdraws it.
    wait_for(k_poll_interval_ms);
}

void dpp_onboarding_task::finish_failure(const std::string &reason)
{
    auto failure_reason = reason.empty() ? std::string("DPP onboarding failed") : reason;
    failure_count++;
    last_failure_reason = failure_reason;
    TASK_LOG(WARNING) << failure_reason;
    reset_active_session();
    state = State::IDLE;
    clear_pending_events();
    // CCE stays desired after failure;
    // agents that rejoin get ENABLE from their AP Capability Report (controller.cpp).
    // No backoff here: the next attempt starts when dpp_protocol_task matches a chirp and
    // reports AUTH_STARTED, so a delay in this task would not throttle anything.
    wait_for(k_poll_interval_ms);
}

void dpp_onboarding_task::enter_wait_auth()
{
    state              = State::WAIT_AUTH;
    expect_conn_status = false;
    clear_pending_events();
    wait_for_event(AUTH_SUCCESS);
    wait_for_event(AUTH_INIT_FAILED);
    wait_for_event(CONF_SENT);
    wait_for_event(CONF_RECEIVED);
    wait_for_event(CONF_FAILED);
    wait_for_event(FAIL);
    wait_for_event(BOOTSTRAP_TRIGGERED);
    set_events_timeout(k_event_timeout_ms);
    TASK_LOG(INFO) << "Waiting for DPP Authentication (Controller Configurator / Proxied Encap)";
}

bool dpp_onboarding_task::sync_bootstrap_uri()
{
    const std::string fingerprint = database.calculate_dpp_bootstrap_map_fingerprint();

    if (fingerprint == last_bootstrap_fingerprint) {
        return false;
    }

    if (fingerprint.empty()) {
        TASK_LOG(INFO) << "DPP bootstrap URI store cleared";
        reset_active_session();
        last_bootstrap_fingerprint.clear();
        failure_count = 0;
        last_failure_reason.clear();
        clear_pending_events();
        reconcile_cce_policy();
        state = State::IDLE;
        return true;
    }

    // One onboarding session at a time; stored URIs are onboarded one after another.
    const size_t uri_count = database.get_dpp_bootstrap_info_count();
    if (uri_count > 1) {
        TASK_LOG(INFO) << "DPP bootstrap store holds " << uri_count
                       << " URIs; onboarding one Enrollee at a time";
    }

    last_bootstrap_fingerprint = fingerprint;

    // Only a removed or replaced URI of the active session invalidates it. Adding or changing
    // an unrelated entry must not abort an Authentication in flight.
    if (!m_protocol_task || !m_protocol_task->matched_bootstrap_lost()) {
        TASK_LOG(INFO) << "DPP bootstrap URI store updated; active session (if any) not affected";
        reconcile_cce_policy();
        return false;
    }

    TASK_LOG(INFO) << "DPP bootstrap URI of the active session removed or replaced; "
                      "resetting session";
    reset_active_session();
    failure_count = 0;
    last_failure_reason.clear();
    clear_pending_events();
    // URI changes and Wi-Fi-backhaul observations share one CCE policy owner.
    reconcile_cce_policy();
    state = State::IDLE;
    return true;
}

void dpp_onboarding_task::work()
{
    reconcile_cce_policy();

    // URI replace / clear must abort wait states and reset protocol session.
    if (state != State::IDLE) {
        const std::string fingerprint = database.calculate_dpp_bootstrap_map_fingerprint();
        if (fingerprint != last_bootstrap_fingerprint) {
            if (sync_bootstrap_uri()) {
                // Session was reset: stay IDLE until the next Authentication Request.
                wait_for(k_poll_interval_ms);
                return;
            }
        }
    }

    switch (state) {
    case State::IDLE: {
        sync_bootstrap_uri();

        const std::string fingerprint = database.calculate_dpp_bootstrap_map_fingerprint();
        if (fingerprint.empty()) {
            reset_active_session();
            last_bootstrap_fingerprint.clear();
            failure_count = 0;
            last_failure_reason.clear();
            wait_for(k_poll_interval_ms);
            return;
        }

        last_bootstrap_fingerprint = fingerprint;

        // Per entry: idle while every stored URI is onboarded. dpp_protocol_task sets the flag
        // on Configuration Result OK and clears it when an absent Enrollee chirps again.
        // A pending URI alone is not a failure: stay IDLE until dpp_protocol_task starts
        // Authentication on a chirp match and reports AUTH_STARTED (handle_event() then enters
        // WAIT_AUTH and arms the timeout from the request).
        wait_for(k_poll_interval_ms);
        return;
    }
    case State::WAIT_AUTH:
    case State::WAIT_CONF:
    case State::WAIT_CONN_STATUS:
        wait_for(k_poll_interval_ms);
        return;
    }
}

void dpp_onboarding_task::handle_event(int event_type, void *obj)
{
    auto reason = consume_reason(obj);
    switch (event_type) {
    case WIFI_BACKHAUL_OBSERVED:
        TASK_LOG(DEBUG) << "Wi-Fi backhaul observed; CCE stays enabled on all Agents while it "
                           "lasts (EasyMesh 5.3.10.2)";
        // Do not reset the protocol session, pending events, retry or authentication deadline.
        reconcile_cce_policy();
        break;
    case AUTH_SUCCESS:
        TASK_LOG(INFO) << "DPP authentication success";
        failure_count = 0;
        last_failure_reason.clear();
        if (state == State::WAIT_AUTH) {
            state = State::WAIT_CONF;
            clear_pending_events();
            wait_for_event(CONF_SENT);
            wait_for_event(CONF_RECEIVED);
            wait_for_event(CONF_FAILED);
            wait_for_event(FAIL);
            wait_for_event(BOOTSTRAP_TRIGGERED);
            set_events_timeout(k_event_timeout_ms);
        }
        break;
    case CONF_SENT:
        if (reason.find("wait_conn_status=1") != std::string::npos) {
            expect_conn_status = true;
        }
        TASK_LOG(INFO) << "DPP configuration response sent wait_conn_status="
                       << (expect_conn_status ? 1 : 0);
        break;
    case CONF_RECEIVED:
        // EasyMesh 5.3.4: Configuration Result with STATUS_OK means the Enrollee was
        // successfully onboarded. A requested Connection Status Result is optional; it is only
        // requested on Direct Encap sessions (it cannot be delivered through the hostapd DPP
        // relay on proxied sessions), so do not wait for it.
        if (expect_conn_status || reason.find("wait_conn_status=1") != std::string::npos) {
            TASK_LOG(INFO)
                << "DPP configuration result OK; not waiting for connection status result";
        }
        finish_success();
        break;
    case CONN_STATUS_OK:
        TASK_LOG(INFO) << "DPP connection status result OK";
        finish_success();
        break;
    case CONN_STATUS_FAILED:
        finish_failure(reason.empty() ? "DPP connection status failed" : reason);
        break;
    case AUTH_INIT_FAILED:
    case CONF_FAILED:
    case FAIL:
        finish_failure(reason.empty() ? "DPP onboarding failed" : reason);
        break;
    case BOOTSTRAP_TRIGGERED:
        restart_for_bootstrap_trigger(reason.empty() ? "DPP bootstrapping trigger updated"
                                                     : reason);
        break;
    case AUTH_STARTED:
        // Time the Authentication wait from this request: a request restarted by a later chirp
        // must not inherit the deadline armed when WAIT_AUTH was first entered. A new Request
        // in WAIT_CONF / WAIT_CONN_STATUS means the earlier session was replaced, so its waits
        // are stale too.
        enter_wait_auth();
        break;
    default:
        break;
    }
}

void dpp_onboarding_task::handle_events_timeout(std::multiset<int> pending_events)
{
    (void)pending_events;
    // A wait armed before the task went back to IDLE: there is no session to fail.
    if (state == State::IDLE) {
        TASK_LOG(DEBUG) << "Ignoring DPP onboarding events timeout in IDLE";
        clear_pending_events();
        wait_for(k_poll_interval_ms);
        return;
    }
    if (state == State::WAIT_CONN_STATUS) {
        finish_failure("DPP onboarding timed out waiting for connection status result");
        return;
    }

    finish_failure("DPP onboarding timed out waiting for events");
}

void dpp_onboarding_task::handle_task_end() { reset_active_session(); }

} // namespace son
