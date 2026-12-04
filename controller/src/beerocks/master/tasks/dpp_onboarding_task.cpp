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

#include <algorithm>
#include <easylogging++.h>

namespace {

constexpr int k_poll_interval_ms      = 1000;
constexpr int k_retry_delay_ms        = 5000;
constexpr int k_retry_delay_max_ms    = 60000;
constexpr int k_retry_backoff_max_exp = 4;
constexpr int k_event_timeout_ms      = 30000;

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
    : task("dpp_onboarding_task"), database(database_), m_protocol_task(std::move(protocol_task_)),
      next_retry_time(std::chrono::steady_clock::now())
{
}

std::string dpp_onboarding_task::consume_reason(void *obj) { return take_reason(obj); }

void dpp_onboarding_task::enable_cce()
{
    // Desired state is tracked even if the indication cannot be sent now; agents get it from
    // their next AP Capability Report (send_cce_to_agent).
    cce_advertised       = true;
    auto *controller_ctx = database.get_controller_ctx();
    if (!controller_ctx) {
        TASK_LOG(ERROR) << "No controller context for DPP CCE Indication enable";
        return;
    }

    TASK_LOG(DEBUG) << "Sending DPP CCE Indication ENABLE";
    controller_ctx->send_dpp_cce_indication(true);
}

void dpp_onboarding_task::reconcile_cce_policy()
{
    // The CCE is desired for the whole Controller lifetime, independent of pending URIs and
    // of the backhaul type: an Enrollee can find a CCE BSS before its URI is stored, and
    // EasyMesh 5.3.1 recommends keeping it advertised. It is never withdrawn.
    if (!cce_advertised) {
        enable_cce();
    }
}

void dpp_onboarding_task::send_cce_to_agent(const sMacAddr &al_mac)
{
    const bool was_advertised = cce_advertised;
    reconcile_cce_policy();
    // A fresh enable already queued an all-agent ENABLE that includes this agent.
    if (!was_advertised) {
        return;
    }
    auto *controller_ctx = database.get_controller_ctx();
    if (!controller_ctx) {
        TASK_LOG(ERROR) << "No controller context for DPP CCE Indication to agent " << al_mac;
        return;
    }
    TASK_LOG(DEBUG) << "Sending DPP CCE Indication ENABLE to agent " << al_mac;
    controller_ctx->send_dpp_cce_indication_to_agent(al_mac, true);
}

void dpp_onboarding_task::reset_active_session()
{
    expect_conn_status = false;
    if (m_protocol_task) {
        m_protocol_task->reset_session();
    }
}

void dpp_onboarding_task::schedule_retry(std::chrono::steady_clock::time_point now)
{
    const int exp      = std::min(failure_count, k_retry_backoff_max_exp);
    const int delay_ms = std::min(k_retry_delay_ms * (1 << exp), k_retry_delay_max_ms);
    next_retry_time    = now + std::chrono::milliseconds(delay_ms);
    wait_for(delay_ms);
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
    next_retry_time = std::chrono::steady_clock::now();
    clear_pending_events();
    // The CCE stays enabled after onboarding: EasyMesh 5.3.1 recommends keeping it advertised
    // so bSTAs and DPP STAs can (re)configure. It is never withdrawn.
    wait_for(k_poll_interval_ms);
}

void dpp_onboarding_task::finish_failure(const std::string &reason, bool retry)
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
    if (retry) {
        schedule_retry(std::chrono::steady_clock::now());
    } else {
        wait_for(k_poll_interval_ms);
    }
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
        next_retry_time = std::chrono::steady_clock::now();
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

    // URI replace / update abandons the prior Configurator session so a new Enrollee
    // (or replaced URI, stored as not onboarded) can onboard.
    TASK_LOG(INFO) << "DPP bootstrap URI store updated (fingerprint changed); resetting session";
    reset_active_session();
    last_bootstrap_fingerprint = fingerprint;
    failure_count              = 0;
    last_failure_reason.clear();
    next_retry_time = std::chrono::steady_clock::now();
    clear_pending_events();
    // URI changes and Wi-Fi-backhaul observations share one CCE policy owner.
    reconcile_cce_policy();
    state = State::IDLE;
    return true;
}

void dpp_onboarding_task::work()
{
    auto now = std::chrono::steady_clock::now();
    reconcile_cce_policy();

    // URI replace / clear must abort wait states and reset protocol session.
    if (state != State::IDLE) {
        const std::string fingerprint = database.calculate_dpp_bootstrap_map_fingerprint();
        if (fingerprint != last_bootstrap_fingerprint) {
            sync_bootstrap_uri();
            if (database.has_pending_dpp_bootstrap_info()) {
                // Immediately wait for Auth on a pending URI (do not leave a gap in IDLE).
                enter_wait_auth();
                return;
            }
            wait_for(k_poll_interval_ms);
            return;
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
            next_retry_time = std::chrono::steady_clock::now();
            wait_for(k_poll_interval_ms);
            return;
        }

        last_bootstrap_fingerprint = fingerprint;

        // Per entry: idle while every stored URI is onboarded. dpp_protocol_task sets the flag
        // on Configuration Result OK and clears it when an absent Enrollee chirps again.
        if (!database.has_pending_dpp_bootstrap_info()) {
            wait_for(k_poll_interval_ms);
            return;
        }

        if (now < next_retry_time) {
            wait_for(k_poll_interval_ms);
            return;
        }

        // Protocol task starts Auth on chirp match; onboarding only waits.
        enter_wait_auth();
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
        if (!wifi_backhaul_observed) {
            TASK_LOG(INFO)
                << "Wi-Fi backhaul observed; CCE stays enabled for the Controller lifetime";
            wifi_backhaul_observed = true;
        }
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
        finish_failure(reason.empty() ? "DPP connection status failed" : reason, true);
        break;
    case AUTH_INIT_FAILED:
    case CONF_FAILED:
    case FAIL:
        finish_failure(reason.empty() ? "DPP onboarding failed" : reason, true);
        break;
    case BOOTSTRAP_TRIGGERED:
        restart_for_bootstrap_trigger(reason.empty() ? "DPP bootstrapping trigger updated"
                                                     : reason);
        break;
    case AUTH_STARTED:
        // Time the Authentication wait from this request: a request restarted by a later chirp
        // must not inherit the deadline armed when WAIT_AUTH was first entered.
        if (state == State::IDLE || state == State::WAIT_AUTH) {
            enter_wait_auth();
        }
        break;
    default:
        break;
    }
}

void dpp_onboarding_task::handle_events_timeout(std::multiset<int> pending_events)
{
    (void)pending_events;
    if (state == State::WAIT_CONN_STATUS) {
        finish_failure("DPP onboarding timed out waiting for connection status result", true);
        return;
    }

    finish_failure("DPP onboarding timed out waiting for events", true);
}

void dpp_onboarding_task::handle_task_end() { reset_active_session(); }

} // namespace son
