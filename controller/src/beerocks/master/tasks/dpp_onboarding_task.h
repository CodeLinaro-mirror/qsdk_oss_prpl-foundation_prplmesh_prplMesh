/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_ONBOARDING_TASK_H_
#define _DPP_ONBOARDING_TASK_H_

#include "task.h"

#include <tlvf/common/sMacAddr.h>

#include <chrono>
#include <memory>
#include <string>

namespace son {

class db;
class dpp_protocol_task;

/**
 * @brief FEAT-68 Controller-as-Configurator onboarding orchestration.
 *
 * Owns URI sync against the bootstrap store, CCE ENABLE, wait states
 * for Authentication / Configuration / Connection Status, and success/failure
 * cleanup. URI replace resets the protocol session and re-enters Auth
 * wait; cleanup after success/clear allows a second onboarding.
 * Does not drive Agent-side DPP_CONFIGURATOR_ADD; Auth/Config run in
 * dpp_protocol_task over Proxied/Direct Encap.
 */
class dpp_onboarding_task : public task {
public:
    /**
     * @brief Construct the onboarding task.
     *
     * @param[in] database_ Controller database holding the DPP bootstrap URI store and the
     * controller context used to send CCE Indications.
     * @param[in] protocol_task_ DPP protocol task whose session is reset on URI change, success,
     * failure and task end. May be null.
     */
    dpp_onboarding_task(db &database_, std::shared_ptr<dpp_protocol_task> protocol_task_);

    /** @brief Events pushed to this task, mostly by dpp_protocol_task. */
    enum eEventType {
        AUTH_SUCCESS = 1,
        AUTH_INIT_FAILED,
        CONF_SENT,
        CONF_RECEIVED,
        CONF_FAILED,
        CONN_STATUS_OK,
        CONN_STATUS_FAILED,
        FAIL,
        BOOTSTRAP_TRIGGERED,
        // dpp_protocol_task sent a (first or restarted) DPP Authentication Request.
        AUTH_STARTED,
        // Validated Wi-Fi backhaul evidence; does not restart onboarding.
        WIFI_BACKHAUL_OBSERVED
    };

    /**
     * @brief Desired CCE state: enabled from the first work() when EnableDPPCCE is set (default), otherwise from the first stored URI.
     *
     * Stays set after a failed or timed-out session and after onboarding (EasyMesh 5.3.1
     * recommends keeping the CCE advertised). URI clear does not disable it.
     * This is not on-air confirmation.
     *
     * @return true once the CCE has been enabled (from the first work()), false before.
     */
    bool is_cce_desired() const { return cce_advertised; }

    /**
     * @brief Reconcile CCE policy, then send ENABLE to one agent if CCE was already advertised.
     * A fresh enable broadcasts to all eligible agents, so no targeted copy is sent.
     *
     * @param[in] al_mac AL MAC address of the agent to send the ENABLE to.
     */
    void send_cce_to_agent(const sMacAddr &al_mac);

protected:
    /**
     * @brief Periodic step: keep the CCE enabled, follow URI store changes and wait for
     * Authentication
     *
     * A pending URI does not move the task out of IDLE. Authentication is started by
     * dpp_protocol_task on a chirp match and reported with AUTH_STARTED, which enters
     * WAIT_AUTH. Removing or replacing the URI of the active session aborts it; other URI
     * changes do not. Polls every second.
     */
    void work() override;
    /**
     * @brief Advance the onboarding state machine on an event from dpp_protocol_task.
     *
     * Configuration Result OK (CONF_RECEIVED) or CONN_STATUS_OK ends the session successfully;
     * failure events end it and return to IDLE; BOOTSTRAP_TRIGGERED resyncs the URI store.
     *
     * @param[in] event_type One of eEventType.
     * @param[in] obj Heap-allocated std::string reason, or nullptr. It is taken and deleted.
     */
    void handle_event(int event_type, void *obj) override;
    /**
     * @brief Fail the session when no awaited event arrives within 30 s of an Authentication
     * Request (WAIT_AUTH/WAIT_CONF/WAIT_CONN_STATUS).
     *
     * @param[in] pending_events Events still awaited (unused).
     */
    void handle_events_timeout(std::multiset<int> pending_events) override;
    /**
     * @brief Reset the protocol session when the task ends.
     */
    void handle_task_end() override;

private:
    /** @brief Onboarding state: idle, or waiting for Auth, Configuration or Conn Status. */
    enum class State { IDLE, WAIT_AUTH, WAIT_CONF, WAIT_CONN_STATUS };

    /**
     * @brief Compare the bootstrap URI store fingerprint with the last one seen. Reset the
     * session, pending events and failure state and go to IDLE only when the store was cleared
     * or the URI of the active session was removed or replaced; other changes keep the session.
     *
     * @return true if the session was reset, false if the store is unchanged or the active
     *         session is not affected.
     */
    bool sync_bootstrap_uri();
    /**
     * @brief Enable the CCE if it is not already desired and EnableDPPCCE is set, a URI is
     * stored or an Agent with a Wi-Fi backhaul was seen (EasyMesh 5.3.10.2). It is never
     * withdrawn.
     */
    void reconcile_cce_policy();
    /**
     * @brief Mark the CCE as desired and broadcast a DPP CCE Indication ENABLE to all agents.
     *
     * The desired flag is set even when there is no controller context to send it.
     */
    void enable_cce();
    /**
     * @brief Stop expecting a Connection Status Result and reset the protocol task session.
     */
    void reset_active_session();
    /**
     * @brief Resync the URI store now after a bootstrapping trigger and run work() again at once.
     *
     * @param[in] reason Text to log; nothing is logged when empty.
     */
    void restart_for_bootstrap_trigger(const std::string &reason);
    /**
     * @brief Enter WAIT_AUTH (on AUTH_STARTED): wait for Authentication, Configuration, failure
     * or bootstrap trigger events, with a 30 s timeout counted from the request.
     */
    void enter_wait_auth();
    /**
     * @brief End the session as onboarded: reset it, clear the failure count and let the next
     * pending URI start immediately. The CCE stays enabled.
     */
    void finish_success();
    /**
     * @brief End the session as failed: count the failure, reset the session and go to IDLE.
     * There is no backoff; the next attempt starts with the next matching chirp.
     *
     * @param[in] reason Failure text to log and keep; "DPP onboarding failed" when empty.
     */
    void finish_failure(const std::string &reason);
    /**
     * @brief Take the reason string passed with an event.
     *
     * @param[in] obj Heap-allocated std::string, or nullptr. It is deleted.
     * @return The reason text, or an empty string when obj is nullptr.
     */
    static std::string consume_reason(void *obj);

    db &database;
    std::shared_ptr<dpp_protocol_task> m_protocol_task;
    State state = State::IDLE;
    std::string last_bootstrap_fingerprint;
    // Set on the first Agent seen with a Wi-Fi backhaul; never cleared. Forces the CCE on
    // even when EnableDPPCCE is false (EasyMesh 5.3.10.2).
    bool wifi_backhaul_observed = false;
    // Desired state, not confirmation that any agent is advertising on air.
    bool cce_advertised     = false;
    bool expect_conn_status = false;
    int failure_count       = 0;
    std::string last_failure_reason;
};

} // namespace son

#endif // _DPP_ONBOARDING_TASK_H_
