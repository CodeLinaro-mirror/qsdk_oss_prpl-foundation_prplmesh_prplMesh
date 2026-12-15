/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_PROTOCOL_TASK_H_
#define _DPP_PROTOCOL_TASK_H_

#include "../controller_dpp_protocol.h"
#include "../controller_dpp_session.h"
#include "../db/db.h"
#include "task.h"
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace son {

class task_pool;
class DppProtocolTaskTestPeer;

/**
 * @brief Controller DPP Configurator protocol task.
 *
 * Handles Chirp Notification, Proxied Encap DPP and Direct Encap DPP messages: matches
 * chirps to bootstrap URIs, runs DPP Authentication and Configuration with the Enrollee,
 * and reports progress to dpp_onboarding_task.
 */
class dpp_protocol_task : public task {
    // Unit-test access to the Authentication Response timer (dpp_protocol_task_test).
    friend class DppProtocolTaskTestPeer;

public:
    /**
     * @brief Construct the task with no DPP session.
     *
     * @param[in] database_ Controller database: Agents, bootstrapping URIs and stations.
     * @param[in] cmdu_tx_ Shared CMDU TX buffer used to build every message this task sends.
     */
    dpp_protocol_task(db &database_, ieee1905_1::CmduMessageTx &cmdu_tx_);

    /**
     * @brief Dispatch a CMDU to the DPP handler for its message type.
     *
     * Handles CHIRP_NOTIFICATION_MESSAGE, PROXIED_ENCAP_DPP_MESSAGE and
     * DIRECT_ENCAP_DPP_MESSAGE.
     *
     * @param[in] src_mac AL MAC of the sending Agent.
     * @param[in] cmdu_rx Received CMDU.
     * @return The result of the handler; false for any other message type.
     */
    bool handle_ieee1905_1_msg(const sMacAddr &src_mac,
                               ieee1905_1::CmduMessageRx &cmdu_rx) override;

    /** @brief No periodic work: the task runs only on received CMDUs and API calls. */
    void work() override {}

    /**
     * @brief Build a DPP Authentication Request for the matched bootstrapping URI and send it
     *        to the session Agent.
     *
     * Proxied session: PROXIED_ENCAP_DPP_MESSAGE to every connected DPP-capable Agent
     * (EasyMesh v6.1 section 5.3.4), with a DPP Chirp Value TLV when the URI has a chirp hash
     * or public key hash. The chirp Agent must be DPP-capable. Direct Encap session:
     * DIRECT_ENCAP_DPP_MESSAGE. Clears the per-request session state first and starts the
     * Authentication Response timer used by chirp_blocked_by_active_session(). Pushes
     * AUTH_STARTED on success and AUTH_INIT_FAILED on failure (except when no URI is matched).
     *
     * @return true if the request was sent (to at least one Agent when proxied); false if no
     *         URI is matched, the request cannot be built, the session Agent is unknown or
     *         lacks DPP support, or sending fails.
     */
    bool send_dpp_authentication_request();

    /**
     * @brief Send a proxied Authentication Request to every connected DPP-capable Agent.
     *
     * Each Agent gets its own unicast copy (the unicast leg of the EasyMesh v6.1 section 15.1
     * reliable multicast). No relayed multicast copy is sent: the prplMesh transport
     * de-duplicates on source, destination and MID, so an Agent that got both copies would
     * pass the Authentication Request to the Enrollee twice.
     *
     * @param[in] message Authentication Request, Enrollee MAC and chirp hash.
     * @return Number of Agents the request was sent to.
     */
    size_t send_auth_request_to_all_agents(const db::sProxiedEncapDppMessage &message);

    /**
     * @brief Mark the Multi-AP Agent for Direct Encap onboarding (logical Ethernet).
     *
     * Does not send Authentication Request; call start_direct_encap_onboarding()
     * or send_dpp_authentication_request() after bootstrap is matched.
     *
     * @note Direct Encap production trigger is out of scope for PPM-4079 / FEAT-68
     * Phase 1 (proxied chirp path only). APIs are retained for a later FEAT.
     *
     * @param[in] agent_mac AL MAC of the Agent; must be known and support DPP onboarding.
     * @return true if the Agent was set; false for ZERO_MAC or an unknown or non-DPP Agent.
     */
    bool set_direct_encap_onboarding_agent(const sMacAddr &agent_mac);

    /**
     * @brief Start Direct Encap onboarding: resolve bootstrap, send Auth Request
     *        as DIRECT_ENCAP_DPP_MESSAGE (tlvDppMessage only; no chirp TLV).
     *
     * Bootstrap resolution (existing db APIs):
     *   1. get_dpp_bootstrap_info_by_mac(agent_mac)
     *   2. else get_sole_dpp_bootstrap_info() when exactly one URI is provisioned
     *
     * @note Not wired to a controller production trigger in this MR (see
     * set_direct_encap_onboarding_agent()).
     *
     * @param[in] agent_mac AL MAC of the Agent; also the MAC used to look up the URI.
     * @return true if the Authentication Request was sent; false if the Agent is rejected, no
     *         URI is found (the Direct Encap selection is then cleared) or
     *         send_dpp_authentication_request() fails.
     */
    bool start_direct_encap_onboarding(const sMacAddr &agent_mac);

    /**
     * @brief Current protocol state retained for dpp_onboarding_task.
     *
     * @return Reference to the session state; reset_session() clears it.
     */
    const controller_dpp::SessionState &session_state() const { return m_session; }

    /**
     * @brief Clear session + Configurator crypto state (URI replace / success / fail cleanup).
     *
     * If a proxied Authentication Request was sent, the Agents are first told to drop it
     * (send_chirp_hash_clear()).
     */
    void reset_session();

    /**
     * @brief Tell whether the URI of the active session was removed or replaced.
     *
     * @return true if a session is active (a URI was matched) and its entry is gone from the
     *         store or now has a different public key; false when no session is active or the
     *         entry is unchanged.
     */
    bool matched_bootstrap_lost() const;

    /**
     * @brief Wire progress events into dpp_onboarding_task via task_pool::push_event.
     *
     * Until this is called, progress events are dropped.
     *
     * @param[in] pool Task pool that delivers the events; must outlive this task.
     * @param[in] onboarding_task_id Task ID of dpp_onboarding_task; events are dropped while
     *            it is negative.
     */
    void configure_onboarding_notifier(task_pool &pool, int onboarding_task_id);

    /**
     * @brief Optionally stage Config Object JSON blobs for the next GAS Configuration Request.
     *
     * If empty on Config Request RX, objects are built automatically from Controller BSS
     * policy (mapAgent / mapBackhaulSta / sta) using C-sign from the DPP keystore.
     * Staged objects override the policy builder when present. They are used for one
     * Configuration Response and cleared once it is sent.
     *
     * @param[in] config_object_jsons Configuration Object JSON strings, one per object.
     * @param[in] send_conn_status Request a Connection Status Result from the Enrollee; currently
     *            ignored on both Proxied and Direct Encap sessions (see
     *            send_dpp_configuration_response()).
     */
    void set_pending_configuration_objects(std::vector<std::string> config_object_jsons,
                                           bool send_conn_status = false);

    /**
     * @brief Build a DPP Configuration Response and send it to the session Enrollee.
     *
     * Proxied session: GAS Configuration Response in PROXIED_ENCAP_DPP_MESSAGE through the
     * Proxy Agent; the frame is kept so a retransmitted Configuration Request can be answered
     * with the same response. Direct Encap session: non-GAS Configuration Response in
     * DIRECT_ENCAP_DPP_MESSAGE. On success the staged objects are cleared and CONF_SENT is
     * pushed; if building or sending fails, CONF_FAILED is pushed.
     *
     * @param[in] config_object_jsons Configuration Object JSON strings; must not be empty.
     * @param[in] send_conn_status Request a Connection Status Result. Forced to false on
     *            proxied sessions: hostapd closes the relay after the Configuration Result, so
     *            the Connection Status Result cannot reach the Controller. Forced to false on
     *            Direct Encap sessions: an Enrollee onboarded over Ethernet does not send one
     *            (EasyMesh 5.3.5).
     * @return true if the response was sent; false if no Agent is active, no objects are
     *         given, or building or sending fails.
     */
    bool send_dpp_configuration_response(const std::vector<std::string> &config_object_jsons,
                                         bool send_conn_status = false);

private:
    /**
     * @brief Handle a Chirp Notification: match its hash to a bootstrapping URI and start a
     *        session through the sending Agent.
     *
     * The first DPP Chirp Value TLV that matches a URI and passes the checks starts the
     * session. An onboarded URI is used again only when its Enrollee is not connected
     * (onboarded_enrollee_absent()); chirp_blocked_by_active_session() protects a session in
     * progress. Unmatched hashes are passed to log_unmatched_chirp().
     *
     * @param[in] src_mac AL MAC of the sending Agent; becomes the session Proxy Agent.
     * @param[in] cmdu_rx Received CHIRP_NOTIFICATION_MESSAGE.
     * @return false if the message has no DPP Chirp Value TLV or the Authentication Request
     *         fails; true otherwise, also when no TLV starts a session.
     */
    bool handle_cmdu_1905_chirp_notification(const sMacAddr &src_mac,
                                             ieee1905_1::CmduMessageRx &cmdu_rx);
    /**
     * @brief Handle a PROXIED_ENCAP_DPP_MESSAGE carrying a DPP frame from the Enrollee.
     *
     * Messages from unknown or non-DPP Agents and echoes of the Controller's own downlink
     * messages (co-located Agent) are not acknowledged. Every other message gets a 1905 Ack
     * first (EasyMesh v6.1 section 5.3.4) and is then accepted only from the session Proxy
     * Agent for the session Enrollee. Handles the Authentication Response (sends the
     * Authentication Confirm), the GAS Configuration Request (sends a staged or policy-built
     * Configuration Response, or replays the cached one), the Configuration Result and the
     * Connection Status Result, and pushes the matching event to dpp_onboarding_task.
     *
     * @param[in] src_mac AL MAC of the sending Agent.
     * @param[in] cmdu_rx Received PROXIED_ENCAP_DPP_MESSAGE.
     * @return true if the frame was handled, including an own echo, a duplicate Authentication
     *         Response, and a result frame with a failure status; false if the message is
     *         rejected or processing fails.
     */
    bool handle_cmdu_1905_proxied_encap_dpp(const sMacAddr &src_mac,
                                            ieee1905_1::CmduMessageRx &cmdu_rx);
    /**
     * @brief Handle a DIRECT_ENCAP_DPP_MESSAGE from the Agent of the Direct Encap session.
     *
     * Handles the Authentication Response (sends the Authentication Confirm), the non-GAS
     * Configuration Request (netRole mapAgent only), the Configuration Result and the
     * Connection Status Result, and pushes the matching event to dpp_onboarding_task.
     *
     * @param[in] src_mac AL MAC of the sending Agent.
     * @param[in] cmdu_rx Received DIRECT_ENCAP_DPP_MESSAGE.
     * @return true if the frame was handled, including a result frame with a failure status;
     *         false if no Direct Encap session with this Agent is active, the frame is not
     *         supported or processing fails.
     */
    bool handle_cmdu_1905_direct_encap_dpp(const sMacAddr &src_mac,
                                           ieee1905_1::CmduMessageRx &cmdu_rx);
    /**
     * @brief Send a DPP Authentication Confirm to the session Agent.
     *
     * @param[in] enrollee_mac Enrollee MAC for the 1905 Encap DPP TLV (proxied sessions only).
     * @param[in] auth_confirm_frame Authentication Confirm frame built by the Configurator.
     * @return true if sent; false if no Agent is active, the frame is empty or sending fails.
     */
    bool send_dpp_authentication_confirm(const sMacAddr &enrollee_mac,
                                         std::vector<uint8_t> auth_confirm_frame);
    /**
     * @brief Send a DPP frame to an Agent in a PROXIED_ENCAP_DPP_MESSAGE.
     *
     * Adds a 1905 Encap DPP TLV, with the Enrollee MAC unless it is ZERO_MAC, and a DPP Chirp
     * Value TLV when @p message carries a valid chirp hash.
     *
     * @param[in] agent_mac AL MAC of the Proxy Agent.
     * @param[in] message Frame, frame type, GAS flag, Enrollee MAC and optional chirp hash.
     * @note Requires the Agent-side relay of downlink PROXIED_ENCAP_DPP_MESSAGE (ApManager)
     *       to be merged; the current Agent only handles DIRECT_ENCAP_DPP_MESSAGE there.
     * @return true if the CMDU was sent; false if @p agent_mac is ZERO_MAC, the frame is
     *         empty, or building or sending the CMDU fails.
     */
    bool send_proxied_encap_dpp_to_agent(const sMacAddr &agent_mac,
                                         const db::sProxiedEncapDppMessage &message);
    /**
     * @brief Send a DPP frame to an Agent in a DIRECT_ENCAP_DPP_MESSAGE (DPP Message TLV only).
     *
     * @param[in] agent_mac AL MAC of the Agent.
     * @param[in] message DPP frame to send.
     * @return true if the CMDU was sent; false if @p agent_mac is ZERO_MAC, the frame is
     *         empty, or building or sending the CMDU fails.
     */
    bool send_direct_encap_dpp_to_agent(const sMacAddr &agent_mac,
                                        const db::sDirectEncapDppMessage &message);
    /**
     * @brief Send a 1905 ACK_MESSAGE (EasyMesh v6.1 section 17.1.32) with @a mid to @a dest_mac.
     *
     * @param[in] dest_mac AL MAC of the Agent that sent the acknowledged message.
     * @param[in] mid Message ID of the acknowledged message.
     * @return true if sent; false if building or sending the CMDU fails.
     */
    bool send_1905_ack(const sMacAddr &dest_mac, uint16_t mid);

    /**
     * @brief Tell the Agents to drop the stored Authentication Request of the last proxied
     *        session.
     *
     * Sends a CHIRP_NOTIFICATION_MESSAGE with a DPP Chirp Value TLV, Hash Validity = 0, the
     * hash of the Authentication Request and its Enrollee MAC (when known) to every connected
     * DPP-capable Agent. On receipt a Proxy Agent stops comparing the hash and may discard
     * the request (EasyMesh v6.1 section 5.3.4). Optional for onboarding (the spec NOTE only
     * describes it), sent so that Agents do not keep an Authentication Request for an
     * Enrollee that is onboarded or abandoned. Does nothing when no proxied Authentication
     * Request with a chirp hash is outstanding. Best effort: send failures are only logged.
     */
    void send_chirp_hash_clear();

    /**
     * @brief Chirp guard: one DPP session at a time, first Proxy Agent wins.
     *
     * An Enrollee chirp is usually heard by several Agents (for example the Controller's
     * co-located Agent and a daisy-chained Agent), so the same URI arrives in several
     * Chirp Notifications within milliseconds. Restarting the session for each of them
     * sends a second Authentication Request with a new nonce through another Proxy Agent;
     * the Enrollee answers only the first one and the exchange fails.
     *
     * @param[in] src_mac AL MAC of the Agent that sent the chirp (used for logging).
     * @param[in] info Bootstrapping entry the chirp matched.
     *
     * @return true if the chirp must be ignored because a session is in progress. A
     * session that got no Authentication Response within five seconds (Wi-Fi Easy Connect
     * v3.0 section 6.3.1.2) is taken over by the next chirp (returns false).
     */
    bool chirp_blocked_by_active_session(const sMacAddr &src_mac,
                                         const db::sDppBootstrappingInfo &info) const;
    /**
     * @brief Bootstrapping entry of the current session, looked up by alias.
     * @return nullptr when no session is active or the URI was removed or replaced.
     */
    const db::sDppBootstrappingInfo *matched_bootstrap() const;
    /**
     * @brief URI M: (Enrollee MAC) of the current session entry.
     * @return The MAC, or ZERO_MAC when no entry is matched or the entry has no MAC.
     */
    sMacAddr matched_bootstrap_mac() const;
    /**
     * @brief Remember the session entry by alias and public key (no pointer into the db).
     * @param[in] info Bootstrapping entry selected for the session.
     */
    void set_matched_bootstrap(const db::sDppBootstrappingInfo &info);
    /**
     * @brief Replay the cached Configuration Response for a retransmitted GAS Configuration
     * Request (same Enrollee, identical request bytes) of the current session.
     *
     * @param[in] enrollee_mac Enrollee MAC of the received request.
     * @param[in] request Received GAS Configuration Request frame.
     * @return true if the request was a retransmission and was handled (also when sending the
     *         replay fails, which is only logged); false if it must be processed as new.
     */
    bool replay_cached_configuration_response(const sMacAddr &enrollee_mac,
                                              const std::vector<uint8_t> &request);
    /**
     * @brief Replay the cached Authentication Confirm for a retransmitted Authentication
     * Response (identical bytes) while the Enrollee has not yet sent a Configuration Request.
     *
     * @param[in] auth_response Received Authentication Response frame.
     * @return true if the frame was a retransmission and was handled (also when sending the
     *         replay fails, which is only logged); false if it must be processed as new.
     */
    bool replay_cached_authentication_confirm(const std::vector<uint8_t> &auth_response);
    /**
     * @brief Decide whether an already onboarded bootstrapping entry is onboarded again.
     *
     * The Enrollee MAC is taken from the Chirp Notification, else from the URI M: field,
     * else from the onboarding session. The entry is onboarded again only when that MAC is
     * not a connected station in the current topology (backhaul lost, re-chirping).
     *
     * When no Enrollee MAC is known, presence cannot be checked: the chirp is ignored only for
     * a limited time after the Configuration Result (see k_onboarded_no_mac_ignore in the
     * .cpp), then the entry is onboarded again.
     *
     * @param[in] info Onboarded bootstrapping entry the chirp matched.
     * @param[in] chirp_enrollee Enrollee MAC from the Chirp Notification, ZERO_MAC if absent.
     * @param[out] enrollee_mac MAC that was checked (ZERO_MAC when none is known).
     * @return true if a new session must be started.
     */
    bool onboarded_enrollee_absent(const db::sDppBootstrappingInfo &info,
                                   const sMacAddr &chirp_enrollee, sMacAddr &enrollee_mac);
    /**
     * @brief Enrollee MAC of the current session.
     * @return The Configuration Response destination, else the chirp Enrollee MAC, else
     *         ZERO_MAC.
     */
    sMacAddr session_enrollee_mac() const;
    /** @brief Mark the matched bootstrapping entry onboarded and record its Enrollee MAC. */
    void mark_matched_bootstrap_onboarded();
    /**
     * @brief Push a progress event to dpp_onboarding_task.
     *
     * Does nothing until configure_onboarding_notifier() has been called.
     *
     * @param[in] event_type dpp_onboarding_task event, for example AUTH_SUCCESS or CONF_FAILED.
     * @param[in] reason Text passed with the event (a failure reason or "wait_conn_status=1");
     *            the event has no payload when it is empty.
     */
    void push_dpp_onboarding_task_event(int event_type, const std::string &reason = {});
    /**
     * @brief Log a Chirp Notification whose hash matches no bootstrapping URI.
     *
     * An Enrollee chirps every few seconds until it is onboarded and every Proxy Agent that
     * hears it sends a Chirp Notification (EasyMesh v6.1 section 5.3.4), so the same unknown
     * hash arrives many times a minute. The first one per hash is logged as a warning with
     * the bootstrapping table, repeats at debug level, and a summary with the repeat count
     * once per minute. Logging only: every notification is still processed.
     *
     * @param[in] src_mac AL MAC of the Agent that sent the notification.
     * @param[in] hash_hex Received hash as a hex string; key of the repeat tracking.
     * @param[in] hash_len Received hash length in bytes.
     */
    void log_unmatched_chirp(const sMacAddr &src_mac, const std::string &hash_hex, size_t hash_len);
    db &m_database;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;
    controller_dpp::DppConfiguratorSession m_configurator;
    controller_dpp::SessionState m_session;
    // Session URI by alias + public key: a pointer into the bootstrap store would dangle when
    // the entry is removed or replaced during the session.
    std::string m_matched_alias;
    std::string m_matched_public_key;
    task_pool *m_task_pool            = nullptr;
    int m_dpp_onboarding_task_id      = -1;
    bool m_active_request_conn_status = false;

    /**
     * Chirp hash and Enrollee MAC of the last proxied Authentication Request sent to the
     * Agents; cleared by send_chirp_hash_clear(). Kept outside m_session because
     * reset_session() clears m_session.
     */
    std::vector<uint8_t> m_sent_chirp_hash;
    sMacAddr m_sent_chirp_enrollee{}; // ZERO_MAC: Enrollee MAC unknown

    /** Log state of one unmatched chirp hash (see log_unmatched_chirp()). */
    struct sUnmatchedChirp {
        uint32_t repeats = 0; ///< Notifications since the last report.
        std::chrono::steady_clock::time_point last_report;
        std::chrono::steady_clock::time_point last_seen;
        size_t bootstrap_entries = 0; ///< URI count at the last table dump.
    };
    /** Unmatched chirp hashes by hex string; kept across DPP sessions. */
    std::unordered_map<std::string, sUnmatchedChirp> m_unmatched_chirps;
};

} // namespace son

#endif // _DPP_PROTOCOL_TASK_H_
