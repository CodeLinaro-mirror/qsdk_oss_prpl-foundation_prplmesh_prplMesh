/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_protocol_task.h"
#include "dpp_onboarding_task.h"
#include "task_pool.h"

#include "../controller_dpp_configuration.h"
#include "../db/db.h"
#include "../son_actions.h"

#include <algorithm>
#include <bcl/beerocks_string_utils.h>
#include <bcl/network/network_utils.h>
#include <chrono>
#include <easylogging++.h>
#include <tlvf/wfa_map/tlv1905EncapDpp.h>
#include <tlvf/wfa_map/tlvDppChirpValue.h>
#include <tlvf/wfa_map/tlvDppMessage.h>

namespace son {

namespace {
// Wi-Fi Alliance EasyConnect DPP STATUS_OK.
constexpr uint8_t k_dpp_status_ok = 0;
// DPP Public Action Connection Status Result. Same value as 0004 dpp_internal
// k_dpp_connection_status_result. Not present in 0001 eFrameType, so dispatch
// uses uint8_t (see switch below) to avoid -Wswitch on the TLV enum.
constexpr uint8_t k_dpp_connection_status_result = 12;

// Retry policy for a chirp received while a DPP Authentication Request is unanswered, based on
// Wi-Fi Easy Connect v3.0 section 6.3.1.2: the Initiator waits five seconds for the Authentication
// Response, then waits for a new Presence Announcement. Before that, a chirp is ignored (typically
// a copy relayed by another Proxy Agent); after it, the next chirp restarts the exchange. Arrival
// time cannot tell a delayed relayed copy from a new announcement. The timer starts when the
// Controller sends the request, before the Proxy Agent transmits it, so the on-air wait is
// slightly shorter than five seconds.
constexpr auto k_dpp_auth_response_timeout = std::chrono::seconds(5);

/** Repeated Chirp Notifications with an unmatched hash are summarised once per interval. */
constexpr auto k_unmatched_chirp_report_interval = std::chrono::seconds(60);
/** An unmatched hash not seen for this long is reported as new again. */
constexpr auto k_unmatched_chirp_forget = std::chrono::minutes(10);
/** Unmatched hashes tracked for logging; the least recently seen one is dropped. */
constexpr size_t k_unmatched_chirp_max = 16;

/**
 * An onboarded URI whose Enrollee MAC is unknown (no chirp MAC, no URI M:, no session MAC) cannot
 * be checked for presence. Chirps for it are ignored only this long after the Configuration
 * Result (late duplicate chirps); after that the Enrollee is onboarded again.
 */
constexpr auto k_onboarded_no_mac_ignore = std::chrono::seconds(60);

/**
 * @brief Hex of the first bytes of a buffer, for logging.
 *
 * @param[in] p Buffer; may be null.
 * @param[in] len Buffer length in bytes.
 * @return Hex of at most the first 12 bytes, or "<empty>" when @a p is null or @a len is 0.
 */
std::string dpp_prefix_hex(const uint8_t *p, size_t len)
{
    if (!p || len == 0) {
        return "<empty>";
    }
    constexpr size_t k_prefix = 12;
    return beerocks::string_utils::bytes_to_hex_string(p, std::min(k_prefix, len));
}

// GAS Action codes (IEEE 802.11 Table 9-307) from Easy Connect v3.0 Tables 61 and 63.
constexpr uint8_t k_gas_initial_response  = 0x0B;
constexpr uint8_t k_gas_comeback_response = 0x0D;

/**
 * @brief Check whether a 1905 Encap DPP TLV is our own downlink frame echoed back.
 *
 * Controller+Agent on one device (shared AL MAC): the 1905 local bus delivers our own
 * downlink PROXIED_ENCAP back to us. A Proxy Agent never sends these uplink: Auth
 * Request/Confirm (Easy Connect Table 35 types 0/2) are Controller->Enrollee only, and a
 * GAS Initial/Comeback Response is the Configurator's own Configuration Response.
 *
 * @param[in] encap Received 1905 Encap DPP TLV.
 * @return true for DPP Authentication Request/Confirm and for GAS Initial/Comeback
 *         Response frames with the DPP frame indicator set, false otherwise.
 */
bool is_own_downlink_echo(wfa_map::tlv1905EncapDpp &encap)
{
    using eFrameType      = wfa_map::tlv1905EncapDpp::eFrameType;
    const auto frame_type = static_cast<uint8_t>(encap.frame_type());
    if (frame_type == static_cast<uint8_t>(eFrameType::DPP_AUTHENTICATION_REQUEST) ||
        frame_type == static_cast<uint8_t>(eFrameType::DPP_AUTHENTICATION_CONFIRM)) {
        return true;
    }
    if (frame_type != static_cast<uint8_t>(eFrameType::DPP_GAS_FRAME) ||
        !encap.frame_flags().dpp_frame_indicator || encap.encapsulated_frame_length() == 0) {
        return false;
    }
    const uint8_t *frame = encap.encapsulated_frame();
    return frame && (frame[0] == k_gas_initial_response || frame[0] == k_gas_comeback_response);
}
} // namespace

dpp_protocol_task::dpp_protocol_task(db &database_, ieee1905_1::CmduMessageTx &cmdu_tx_)
    : task("dpp_protocol_task"), m_database(database_), m_cmdu_tx(cmdu_tx_)
{
}

void dpp_protocol_task::configure_onboarding_notifier(task_pool &pool, int onboarding_task_id)
{
    m_task_pool              = &pool;
    m_dpp_onboarding_task_id = onboarding_task_id;
}

void dpp_protocol_task::push_dpp_onboarding_task_event(int event_type, const std::string &reason)
{
    if (!m_task_pool || m_dpp_onboarding_task_id < 0) {
        return;
    }

    if (reason.empty()) {
        m_task_pool->push_event(m_dpp_onboarding_task_id, event_type);
        return;
    }

    m_task_pool->push_event(m_dpp_onboarding_task_id, event_type, new std::string(reason));
}

bool dpp_protocol_task::chirp_blocked_by_active_session(const sMacAddr &src_mac,
                                                        const db::sDppBootstrappingInfo &info) const
{
    // No exchange in flight: the first acceptable chirp starts one. reset_session() (success,
    // failure, timeout, URI change) clears m_configurator and the matched URI. A session whose
    // URI was removed or replaced meanwhile has nothing left to protect.
    if (!m_configurator.authentication_started() || !matched_bootstrap()) {
        return false;
    }

    // EC v3.0 section 6.3.1.2: without an Authentication Response within
    // k_dpp_auth_response_timeout, the next Presence Announcement restarts the session.
    // Once authenticated the session is kept until the onboarding task ends it.
    if (!m_configurator.authentication_success() && !m_session.use_direct_encap) {
        const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - m_session.auth_request_sent_at);
        if (waited >= k_dpp_auth_response_timeout) {
            LOG(WARNING) << "DPP: no Authentication Response through Proxy Agent "
                         << m_session.proxy_agent << " after " << waited.count()
                         << " ms; restarting for alias=" << info.alias << " through " << src_mac;
            return false;
        }
    }

    if (m_matched_alias == info.alias) {
        LOG(INFO) << "Ignoring DPP chirp from agent " << src_mac
                  << ": bootstrapping URI alias=" << info.alias
                  << " already in progress through Proxy Agent " << m_session.proxy_agent;
    } else {
        // Not queued: the Enrollee keeps chirping and is served after this session ends.
        LOG(INFO) << "Ignoring DPP chirp from agent " << src_mac << " for alias=" << info.alias
                  << " until the session for alias=" << m_matched_alias << " through Proxy Agent "
                  << m_session.proxy_agent << " ends";
    }
    return true;
}

const db::sDppBootstrappingInfo *dpp_protocol_task::matched_bootstrap() const
{
    if (m_matched_alias.empty()) {
        return nullptr;
    }
    // Looked up on every use: the URI can be removed or replaced (ProvisionedDPP, CAPI) while
    // the session is active.
    const auto *info = m_database.get_dpp_bootstrap_info(m_matched_alias);
    if (!info || info->public_key != m_matched_public_key) {
        return nullptr;
    }
    return info;
}

sMacAddr dpp_protocol_task::matched_bootstrap_mac() const
{
    const auto *info = matched_bootstrap();
    return info ? info->mac : beerocks::net::network_utils::ZERO_MAC;
}

void dpp_protocol_task::set_matched_bootstrap(const db::sDppBootstrappingInfo &info)
{
    m_matched_alias      = info.alias;
    m_matched_public_key = info.public_key;
}

void dpp_protocol_task::reset_session()
{
    send_chirp_hash_clear();
    m_matched_alias.clear();
    m_matched_public_key.clear();
    m_active_request_conn_status = false;
    m_configurator.reset();
    m_session = {};
    LOG(DEBUG) << "DPP protocol session reset";
}

bool dpp_protocol_task::matched_bootstrap_lost() const
{
    return !m_matched_alias.empty() && !matched_bootstrap();
}

bool dpp_protocol_task::handle_ieee1905_1_msg(const sMacAddr &src_mac,
                                              ieee1905_1::CmduMessageRx &cmdu_rx)
{
    switch (cmdu_rx.getMessageType()) {
    case ieee1905_1::eMessageType::CHIRP_NOTIFICATION_MESSAGE:
        return handle_cmdu_1905_chirp_notification(src_mac, cmdu_rx);
    case ieee1905_1::eMessageType::PROXIED_ENCAP_DPP_MESSAGE:
        return handle_cmdu_1905_proxied_encap_dpp(src_mac, cmdu_rx);
    case ieee1905_1::eMessageType::DIRECT_ENCAP_DPP_MESSAGE:
        return handle_cmdu_1905_direct_encap_dpp(src_mac, cmdu_rx);
    default:
        return false;
    }
}

bool dpp_protocol_task::handle_cmdu_1905_proxied_encap_dpp(const sMacAddr &src_mac,
                                                           ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto agent = m_database.m_agents.get(src_mac);
    if (!agent || !agent->dpp_onboarding_support) {
        LOG(WARNING) << "PROXIED_ENCAP_DPP_MESSAGE from unknown or non-DPP Agent " << src_mac;
        return false;
    }

    // Drop our own echo first, so it is neither acked nor processed as an uplink frame.
    auto encap = cmdu_rx.getClass<wfa_map::tlv1905EncapDpp>();
    if (encap && is_own_downlink_echo(*encap)) {
        LOG(DEBUG) << "DPP: ignoring own downlink echo, tlv_frame_type="
                   << int(static_cast<uint8_t>(encap->frame_type()));
        return true;
    }

    // EasyMesh v6.1 section 5.3.4: ack every received Proxied Encap DPP message within one
    // second, before processing it (also when it is rejected below).
    send_1905_ack(src_mac, cmdu_rx.getMessageId());

    // EasyMesh v6.1 section 5.3.4: the Authentication Request went to every Agent, so the
    // Authentication Response may come through any of them. Once one is accepted, the session
    // uses only that Proxy Agent.
    const bool any_agent_auth_response =
        !m_session.proxy_agent_pinned && encap &&
        static_cast<uint8_t>(encap->frame_type()) ==
            static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_RESPONSE);
    if (m_session.proxy_agent == beerocks::net::network_utils::ZERO_MAC ||
        (src_mac != m_session.proxy_agent && !any_agent_auth_response)) {
        LOG(WARNING) << "PROXIED_ENCAP_DPP_MESSAGE from Agent " << src_mac
                     << " does not match active Proxy Agent " << m_session.proxy_agent;
        return false;
    }

    if (m_session.use_direct_encap) {
        LOG(WARNING) << "Ignoring PROXIED_ENCAP_DPP_MESSAGE while Direct Encap session is active";
        return false;
    }
    if (!encap) {
        LOG(ERROR) << "PROXIED_ENCAP_DPP_MESSAGE missing 1905 Encap DPP TLV";
        return false;
    }

    const auto frame_len  = encap->encapsulated_frame_length();
    const auto frame_data = encap->encapsulated_frame();
    if (!frame_data || frame_len == 0) {
        LOG(ERROR) << "PROXIED_ENCAP_DPP_MESSAGE contains an empty DPP frame";
        return false;
    }
    std::vector<uint8_t> frame(frame_data, frame_data + frame_len);

    sMacAddr enrollee_mac = m_session.last_chirp_enrollee;
    // Stored in the session only once the frame is accepted (see learn_enrollee below).
    bool learned_enrollee = false;
    if (encap->frame_flags().enrollee_mac_address_present) {
        auto received_enrollee = encap->dest_sta_mac();
        if (!received_enrollee) {
            LOG(ERROR) << "1905 Encap DPP TLV sets Enrollee MAC present without a MAC";
            return false;
        }
        if (m_session.last_chirp_enrollee_valid &&
            *received_enrollee != m_session.last_chirp_enrollee) {
            LOG(WARNING) << "PROXIED_ENCAP_DPP_MESSAGE Enrollee "
                         << tlvf::mac_to_string(*received_enrollee)
                         << " does not match active Enrollee "
                         << tlvf::mac_to_string(m_session.last_chirp_enrollee);
            return false;
        }
        enrollee_mac     = *received_enrollee;
        learned_enrollee = !m_session.last_chirp_enrollee_valid;
    } else if (!m_session.last_chirp_enrollee_valid) {
        // Chirp TLV and uplink often omit STA MAC (TCP Presence has no SA).
        // Fall back to URI M: from the matched bootstrap, same as Auth Request TX.
        const sMacAddr uri_mac = matched_bootstrap_mac();
        if (uri_mac != beerocks::net::network_utils::ZERO_MAC) {
            enrollee_mac     = uri_mac;
            learned_enrollee = true;
            LOG(DEBUG) << "DPP: uplink PROXIED_ENCAP has no Enrollee MAC; using URI M: "
                       << tlvf::mac_to_string(enrollee_mac);
        } else {
            // Enrollee MAC Address Present = 0 is valid (TCP relay has no SA) and URI M: is
            // optional. The Auth Request already went out without a MAC and the sender is
            // pinned to the Proxy Agent above, so continue with an unknown Enrollee: replies
            // are sent with Enrollee MAC Address Present = 0.
            if (!m_configurator.authentication_started() || !matched_bootstrap()) {
                LOG(ERROR) << "PROXIED_ENCAP_DPP_MESSAGE has no Enrollee MAC and no active "
                              "session";
                return false;
            }
            enrollee_mac = beerocks::net::network_utils::ZERO_MAC;
            LOG(DEBUG) << "DPP: uplink PROXIED_ENCAP has no Enrollee MAC and URI has no M:; "
                          "continuing with unknown Enrollee";
        }
    }

    // Cast to uint8_t: Connection Status Result (12) is a DPP Public Action
    // type used by 0004 unwrap APIs but is not a named 0001 eFrameType value.
    const auto frame_type = static_cast<uint8_t>(encap->frame_type());
    const bool is_gas     = encap->frame_flags().dpp_frame_indicator != 0;
    LOG(DEBUG) << "DPP: uplink PROXIED_ENCAP from " << src_mac
               << " tlv_frame_type=" << static_cast<unsigned>(frame_type) << " gas=" << is_gas
               << " len=" << frame_len << " prefix=" << dpp_prefix_hex(frame_data, frame_len)
               << " enrollee=" << tlvf::mac_to_string(enrollee_mac);
    std::string error;
    auto learn_enrollee = [&]() {
        if (learned_enrollee) {
            m_session.last_chirp_enrollee       = enrollee_mac;
            m_session.last_chirp_enrollee_valid = true;
        }
    };
    // Until an Authentication Response is accepted, any Agent may carry one, and it may be a
    // stray frame: it must not set the session Enrollee before it is validated.
    if (frame_type !=
        static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_RESPONSE)) {
        learn_enrollee();
    }

    switch (frame_type) {
    case static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_RESPONSE): {
        if (is_gas) {
            LOG(ERROR) << "DPP Authentication Response marked as GAS";
            return false;
        }

        // A byte-identical copy of the accepted Response is trusted to reveal the Enrollee.
        if (!m_session.auth_response_frame.empty() && frame == m_session.auth_response_frame) {
            learn_enrollee();
        }
        // Enrollee retransmits the Response when it missed our Confirm: resend that Confirm.
        if (replay_cached_authentication_confirm(frame)) {
            return true;
        }

        std::vector<uint8_t> auth_confirm;
        if (!m_configurator.handle_authentication_response(frame, auth_confirm, error)) {
            // Duplicate Auth Response after success is expected on TCP relay; do not fail session.
            if (m_configurator.authentication_success() &&
                error.find("already complete") != std::string::npos) {
                LOG(INFO) << "Ignoring duplicate DPP Authentication Response after success";
                return true;
            }
            // A Response that does not answer our Request (late Response to a replaced
            // Request, another Enrollee, forged) leaves the session untouched: drop it and
            // keep waiting for the Enrollee's Response, through whichever Agent carries it.
            if (m_configurator.awaiting_authentication_response()) {
                LOG(WARNING) << "Dropping DPP Authentication Response from Agent " << src_mac
                             << ": " << error;
                return false;
            }
            LOG(WARNING) << "Failed processing DPP Authentication Response: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED, error);
            return false;
        }

        if (!m_session.proxy_agent_pinned) {
            if (src_mac != m_session.proxy_agent) {
                LOG(INFO) << "DPP Authentication Response came through Agent " << src_mac
                          << ", not the chirp Agent " << m_session.proxy_agent
                          << "; using it as Proxy Agent";
            }
            m_session.proxy_agent        = src_mac;
            m_session.proxy_agent_pinned = true;
        }
        learn_enrollee();

        if (!send_dpp_authentication_confirm(enrollee_mac, auth_confirm)) {
            LOG(ERROR) << "Failed sending DPP Authentication Confirm through Proxy Agent "
                       << src_mac;
            push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED,
                                           "Failed sending DPP Authentication Confirm");
            return false;
        }

        m_session.authentication_confirm_sent = true;
        m_session.auth_response_frame         = std::move(frame);
        m_session.auth_confirm_dest           = enrollee_mac;
        m_session.auth_confirm_frame          = std::move(auth_confirm);
        LOG(DEBUG) << "DPP Authentication Response validated and Authentication Confirm sent";
        push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_SUCCESS);
        return true;
    }
    case static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_GAS_FRAME): {
        if (!is_gas) {
            LOG(ERROR) << "DPP GAS frame missing GAS frame indicator";
            return false;
        }

        // An Enrollee retransmits the same GAS Configuration Request when the Response was
        // lost. Replay the cached Response; do not build a new one.
        if (replay_cached_configuration_response(enrollee_mac, frame)) {
            return true;
        }

        std::string request_json;
        std::string net_role;
        if (!m_configurator.unwrap_gas_configuration_request(frame, request_json, net_role,
                                                             error)) {
            LOG(WARNING) << "Failed processing DPP GAS Configuration Request: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
            return false;
        }

        m_session.configuration_request_json     = std::move(request_json);
        m_session.requested_net_role             = std::move(net_role);
        m_session.configuration_request_received = true;
        LOG(INFO) << "DPP Configuration Request received for netRole="
                  << m_session.requested_net_role;

        if (!m_session.pending_configuration_objects.empty()) {
            if (!send_dpp_configuration_response(m_session.pending_configuration_objects,
                                                 m_session.pending_send_conn_status)) {
                LOG(WARNING) << "Failed sending staged DPP Configuration Response";
                return false;
            }
        } else {
            // Build Config Objects from Controller BSS policy.
            std::vector<std::string> policy_objects;
            bool send_conn_status = false;
            if (!controller_dpp::build_dpp_configuration_objects_from_policy(
                    m_database, m_configurator, m_session.proxy_agent,
                    m_session.configuration_request_json, policy_objects, send_conn_status,
                    error)) {
                LOG(WARNING) << "Failed building DPP Configuration Objects from BSS policy: "
                             << error;
                push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
                return false;
            }
            if (!send_dpp_configuration_response(policy_objects, send_conn_status)) {
                LOG(WARNING) << "Failed sending policy DPP Configuration Response";
                return false;
            }
        }

        m_session.config_request_enrollee = enrollee_mac;
        m_session.config_request_frame    = std::move(frame);
        m_session.config_response_cached  = !m_session.config_response_frame.empty();
        return true;
    }
    case static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_CONFIGURATION_RESULT): {
        if (is_gas) {
            LOG(ERROR) << "DPP Configuration Result marked as GAS";
            return false;
        }

        uint8_t status = 0;
        if (!m_configurator.unwrap_configuration_result(frame, status, error)) {
            LOG(WARNING) << "Failed processing DPP Configuration Result: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
            return false;
        }

        m_session.configuration_result_status = status;

        m_session.configuration_result_received = true;
        LOG(INFO) << "DPP Configuration Result received with status=" << int(status);
        if (status != k_dpp_status_ok) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED,
                                           "DPP Configuration Result status=" +
                                               std::to_string(status));
            return true;
        }
        // Remember this URI is onboarded so late duplicate chirps are ignored.
        mark_matched_bootstrap_onboarded();
        if (m_active_request_conn_status) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_RECEIVED,
                                           "wait_conn_status=1");
        } else {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_RECEIVED);
        }
        return true;
    }
    case k_dpp_connection_status_result: {
        if (is_gas) {
            LOG(ERROR) << "DPP Connection Status Result marked as GAS";
            return false;
        }

        uint8_t result = 0;
        if (!m_configurator.unwrap_connection_status_result(frame, result, error)) {
            LOG(WARNING) << "Failed processing DPP Connection Status Result: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONN_STATUS_FAILED, error);
            return false;
        }

        m_session.connection_status_result          = result;
        m_session.connection_status_result_received = true;
        LOG(INFO) << "DPP Connection Status Result received with result=" << int(result);
        if (result != k_dpp_status_ok) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONN_STATUS_FAILED,
                                           "DPP Connection Status Result=" +
                                               std::to_string(result));
        } else {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONN_STATUS_OK);
        }
        return true;
    }
    default:
        LOG(WARNING) << "Unsupported proxied DPP frame type " << int(frame_type);
        return false;
    }
}

bool dpp_protocol_task::handle_cmdu_1905_direct_encap_dpp(const sMacAddr &src_mac,
                                                          ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto agent = m_database.m_agents.get(src_mac);
    if (!agent || !agent->dpp_onboarding_support) {
        LOG(WARNING) << "DIRECT_ENCAP_DPP_MESSAGE from unknown or non-DPP Agent " << src_mac;
        return false;
    }

    if (!m_session.use_direct_encap ||
        m_session.proxy_agent == beerocks::net::network_utils::ZERO_MAC ||
        src_mac != m_session.proxy_agent) {
        LOG(WARNING) << "DIRECT_ENCAP_DPP_MESSAGE from Agent " << src_mac
                     << " does not match active Direct Encap Agent " << m_session.proxy_agent;
        return false;
    }

    auto dpp_msg_tlv = cmdu_rx.getClass<wfa_map::tlvDppMessage>();
    if (!dpp_msg_tlv) {
        LOG(ERROR) << "DIRECT_ENCAP_DPP_MESSAGE missing DPP Message TLV";
        return false;
    }

    const auto frame_len   = dpp_msg_tlv->dpp_frame_length();
    const auto *frame_data = dpp_msg_tlv->dpp_frame();
    if (!frame_data || frame_len == 0) {
        LOG(ERROR) << "DIRECT_ENCAP_DPP_MESSAGE contains an empty DPP frame";
        return false;
    }
    std::vector<uint8_t> frame(frame_data, frame_data + frame_len);

    uint8_t frame_type          = 0;
    size_t attrs_offset         = 0;
    const bool is_public_action = controller_dpp::find_dpp_public_action_attributes(
        frame.data(), frame.size(), frame_type, attrs_offset);
    (void)attrs_offset;

    std::string error;

    // Authentication Response (DPP Public Action).
    if (is_public_action &&
        frame_type == static_cast<uint8_t>(
                          wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_RESPONSE)) {
        if (!m_configurator.authentication_started()) {
            LOG(WARNING) << "Direct DPP Authentication Response without started authentication";
            return false;
        }

        if (replay_cached_authentication_confirm(frame)) {
            return true;
        }

        std::vector<uint8_t> auth_confirm;
        if (!m_configurator.handle_authentication_response(frame, auth_confirm, error)) {
            if (m_configurator.authentication_success() &&
                error.find("already complete") != std::string::npos) {
                LOG(INFO) << "Ignoring duplicate direct DPP Authentication Response after success";
                return true;
            }
            LOG(WARNING) << "Failed processing direct DPP Authentication Response: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED, error);
            return false;
        }

        const sMacAddr enrollee_mac = m_session.last_chirp_enrollee_valid
                                          ? m_session.last_chirp_enrollee
                                          : matched_bootstrap_mac();

        if (!send_dpp_authentication_confirm(enrollee_mac, auth_confirm)) {
            LOG(ERROR) << "Failed sending direct DPP Authentication Confirm to Agent " << src_mac;
            push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED,
                                           "Failed sending DPP Authentication Confirm");
            return false;
        }

        m_session.auth_response_frame = std::move(frame);
        m_session.auth_confirm_dest   = enrollee_mac;
        m_session.auth_confirm_frame  = std::move(auth_confirm);
        LOG(INFO) << "Direct DPP Authentication Confirm sent to Agent " << src_mac;
        push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_SUCCESS);
        return true;
    }

    // Configuration Result / Connection Status Result (DPP Public Action).
    if (is_public_action &&
        frame_type ==
            static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_CONFIGURATION_RESULT)) {
        uint8_t status = 0;
        if (!m_configurator.unwrap_configuration_result(frame, status, error)) {
            LOG(WARNING) << "Failed processing direct DPP Configuration Result: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
            return false;
        }

        m_session.configuration_result_status   = status;
        m_session.configuration_result_received = true;
        LOG(INFO) << "Direct DPP Configuration Result received with status=" << int(status);

        if (status != k_dpp_status_ok) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED,
                                           "DPP Configuration Result status=" +
                                               std::to_string(status));
            return true;
        }

        // Remember this URI is onboarded so late duplicate chirps are ignored.
        mark_matched_bootstrap_onboarded();
        if (m_active_request_conn_status) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_RECEIVED,
                                           "wait_conn_status=1");
        } else {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_RECEIVED);
        }
        return true;
    }

    if (is_public_action && frame_type == k_dpp_connection_status_result) {
        uint8_t result = 0;
        if (!m_configurator.unwrap_connection_status_result(frame, result, error)) {
            LOG(WARNING) << "Failed processing direct DPP Connection Status Result: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONN_STATUS_FAILED, error);
            return false;
        }

        m_session.connection_status_result          = result;
        m_session.connection_status_result_received = true;
        LOG(INFO) << "Direct DPP Connection Status Result received with result=" << int(result);

        if (result != k_dpp_status_ok) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONN_STATUS_FAILED,
                                           "DPP Connection Status Result=" +
                                               std::to_string(result));
        } else {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONN_STATUS_OK);
        }
        return true;
    }

    // Configuration Request over Direct Encap is a non-GAS DPP Configuration Request
    // (logical Ethernet / mapAgent). Proxied Wi-Fi STA path continues to use GAS.
    if (!is_public_action && m_configurator.authentication_success()) {
        std::string request_json;
        std::string net_role;
        if (!m_configurator.unwrap_configuration_request(frame, request_json, net_role, error)) {
            LOG(WARNING) << "Failed processing direct DPP Configuration Request: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
            return false;
        }

        /*
         * DIRECT_ENCAP_DPP is Controller <-> Multi-AP Agent over 1905. A non-Multi-AP
         * Wi-Fi station (netRole=sta) uses the Proxied GAS path. Keep Direct mapAgent-only.
         */
        if (net_role != "mapAgent") {
            error = "Direct DPP Configuration Request netRole is not mapAgent";
            LOG(WARNING) << error << ": " << net_role;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
            return false;
        }

        m_session.configuration_request_json     = std::move(request_json);
        m_session.requested_net_role             = std::move(net_role);
        m_session.configuration_request_received = true;
        LOG(INFO) << "Direct DPP Configuration Request received for netRole="
                  << m_session.requested_net_role;

        if (!m_session.pending_configuration_objects.empty()) {
            if (!send_dpp_configuration_response(m_session.pending_configuration_objects,
                                                 m_session.pending_send_conn_status)) {
                LOG(WARNING) << "Failed sending staged direct DPP Configuration Response";
                return false;
            }
        } else {
            std::vector<std::string> policy_objects;
            bool send_conn_status = false;
            if (!controller_dpp::build_dpp_configuration_objects_from_policy(
                    m_database, m_configurator, m_session.proxy_agent,
                    m_session.configuration_request_json, policy_objects, send_conn_status,
                    error)) {
                LOG(WARNING) << "Failed building DPP Configuration Objects from BSS policy: "
                             << error;
                push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
                return false;
            }
            if (!send_dpp_configuration_response(policy_objects, send_conn_status)) {
                LOG(WARNING) << "Failed sending policy direct DPP Configuration Response";
                return false;
            }
        }
        return true;
    }

    LOG(WARNING) << "Unsupported direct DPP frame"
                 << (is_public_action ? (" type=" + std::to_string(frame_type))
                                      : " (non-public-action)");
    return false;
}

bool dpp_protocol_task::handle_cmdu_1905_chirp_notification(const sMacAddr &src_mac,
                                                            ieee1905_1::CmduMessageRx &cmdu_rx)
{
    auto chirp_tlvs = cmdu_rx.getClassList<wfa_map::tlvDppChirpValue>();
    if (chirp_tlvs.empty()) {
        LOG(ERROR) << "CHIRP_NOTIFICATION_MESSAGE missing DPP chirp value TLV";
        return false;
    }

    bool any_match = false;
    for (const auto &chirp_tlv : chirp_tlvs) {
        if (!chirp_tlv) {
            continue;
        }

        if (!chirp_tlv->flags().hash_validity) {
            // A clear request (send_chirp_hash_clear()); on a Controller+Agent device our own
            // arrives here too. Only an Agent acts on it.
            LOG(DEBUG) << "DPP: ignoring Chirp Value TLV with Hash Validity=0 from " << src_mac;
            continue;
        }

        const auto hash_len = chirp_tlv->hash_length();
        if (hash_len == 0 || !chirp_tlv->hash()) {
            LOG(WARNING) << "DPP chirp notification missing hash value";
            continue;
        }

        std::string received_hex;
        const auto *matched_info =
            m_database.dpp_chirp_hash_matches(chirp_tlv->hash(), hash_len, received_hex);
        if (!matched_info) {
            log_unmatched_chirp(src_mac, received_hex, hash_len);
            continue;
        }
        if (!m_unmatched_chirps.empty()) {
            // A URI matches now: report a later mismatch of this hash as new.
            m_unmatched_chirps.erase(
                beerocks::string_utils::bytes_to_hex_string(chirp_tlv->hash(), hash_len));
        }

        bool onboard_again    = false;
        sMacAddr enrollee_mac = beerocks::net::network_utils::ZERO_MAC;
        if (matched_info->onboarded) {
            sMacAddr chirp_enrollee = beerocks::net::network_utils::ZERO_MAC;
            if (chirp_tlv->flags().enrollee_mac_address_present && chirp_tlv->dest_sta_mac()) {
                chirp_enrollee = *chirp_tlv->dest_sta_mac();
            }
            if (!onboarded_enrollee_absent(*matched_info, chirp_enrollee, enrollee_mac)) {
                LOG(INFO) << "Ignoring DPP chirp from agent " << src_mac
                          << ": bootstrapping URI alias=" << matched_info->alias
                          << " already onboarded"
                          << ((enrollee_mac == beerocks::net::network_utils::ZERO_MAC)
                                  ? std::string(" (no Enrollee MAC known)")
                                  : " (Enrollee " + tlvf::mac_to_string(enrollee_mac) +
                                        " connected)");
                continue;
            }
            onboard_again = true;
        }
        if (chirp_blocked_by_active_session(src_mac, *matched_info)) {
            continue;
        }
        if (onboard_again) {
            // The Enrollee lost its backhaul (e.g. supplicant restart) and chirps again.
            // Cleared only for a chirp that starts a session (after the guard above).
            LOG(INFO) << "DPP chirp from agent " << src_mac
                      << ": onboarded URI alias=" << matched_info->alias << " Enrollee "
                      << tlvf::mac_to_string(enrollee_mac)
                      << " is not connected in the topology, onboarding again";
            if (auto *info = m_database.get_dpp_bootstrap_info(matched_info->alias)) {
                info->onboarded = false;
            }
        }

        any_match = true;
        set_matched_bootstrap(*matched_info);
        m_session.proxy_agent      = src_mac;
        m_session.use_direct_encap = false;

        if (chirp_tlv->flags().enrollee_mac_address_present && chirp_tlv->dest_sta_mac()) {
            m_session.last_chirp_enrollee       = *chirp_tlv->dest_sta_mac();
            m_session.last_chirp_enrollee_valid = true;
        } else {
            m_session.last_chirp_enrollee_valid = false;
        }
        LOG(INFO) << "DPP chirp matched alias=" << matched_info->alias << " proxy=" << src_mac
                  << " enrollee="
                  << (m_session.last_chirp_enrollee_valid
                          ? tlvf::mac_to_string(m_session.last_chirp_enrollee)
                          : std::string("none"));
        // One Authentication Request per Chirp Notification: the first acceptable match wins.
        break;
    }

    if (!any_match) {
        return true;
    }

    return send_dpp_authentication_request();
}

void dpp_protocol_task::log_unmatched_chirp(const sMacAddr &src_mac, const std::string &hash_hex,
                                            size_t hash_len)
{
    const auto now     = std::chrono::steady_clock::now();
    const auto entries = m_database.get_dpp_bootstrap_info_count();

    auto it = m_unmatched_chirps.find(hash_hex);
    if (it != m_unmatched_chirps.end() && now - it->second.last_seen > k_unmatched_chirp_forget) {
        m_unmatched_chirps.erase(it);
        it = m_unmatched_chirps.end();
    }

    if (it == m_unmatched_chirps.end()) {
        if (m_unmatched_chirps.size() >= k_unmatched_chirp_max) {
            m_unmatched_chirps.erase(
                std::min_element(m_unmatched_chirps.begin(), m_unmatched_chirps.end(),
                                 [](const auto &a, const auto &b) {
                                     return a.second.last_seen < b.second.last_seen;
                                 }));
        }
        sUnmatchedChirp state;
        state.last_report       = now;
        state.last_seen         = now;
        state.bootstrap_entries = entries;
        m_unmatched_chirps.emplace(hash_hex, state);

        LOG(WARNING) << "DPP chirp hash mismatch from agent " << src_mac << " hash_len=" << hash_len
                     << " hash=" << hash_hex << " bootstrap_entries=" << entries
                     << " (repeats summarised every "
                     << std::chrono::duration_cast<std::chrono::seconds>(
                            k_unmatched_chirp_report_interval)
                            .count()
                     << " s)";
        return;
    }

    auto &state     = it->second;
    state.last_seen = now;
    ++state.repeats;
    if (now - state.last_report < k_unmatched_chirp_report_interval) {
        LOG(DEBUG) << "DPP chirp hash mismatch from agent " << src_mac << " hash=" << hash_hex
                   << " (repeat " << state.repeats << ")";
        return;
    }

    LOG(INFO) << "DPP chirp hash " << hash_hex
              << " still matches no bootstrapping URI: " << state.repeats
              << " Chirp Notification(s) in "
              << std::chrono::duration_cast<std::chrono::seconds>(now - state.last_report).count()
              << " s, last from agent " << src_mac << " bootstrap_entries=" << entries;
    if (entries != state.bootstrap_entries) {
        // The URI set changed since the last report.
        state.bootstrap_entries = entries;
    }
    state.repeats     = 0;
    state.last_report = now;
}

bool dpp_protocol_task::set_direct_encap_onboarding_agent(const sMacAddr &agent_mac)
{
    if (agent_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Cannot set Direct Encap onboarding agent to ZERO_MAC";
        return false;
    }

    auto agent = m_database.m_agents.get(agent_mac);
    if (!agent || !agent->dpp_onboarding_support) {
        LOG(WARNING) << "Direct Encap Agent " << agent_mac
                     << " is unavailable or does not support DPP";
        return false;
    }

    m_session.use_direct_encap          = true;
    m_session.proxy_agent               = agent_mac;
    m_session.last_chirp_enrollee_valid = false;
    LOG(INFO) << "Direct Encap onboarding Agent set to " << agent_mac;
    return true;
}

bool dpp_protocol_task::start_direct_encap_onboarding(const sMacAddr &agent_mac)
{
    if (!set_direct_encap_onboarding_agent(agent_mac)) {
        return false;
    }

    const db::sDppBootstrappingInfo *info = m_database.get_dpp_bootstrap_info_by_mac(agent_mac);
    if (!info) {
        info = m_database.get_sole_dpp_bootstrap_info();
    }
    if (!info || info->public_key.empty()) {
        LOG(WARNING) << "Direct Encap onboarding requires a provisioned bootstrap URI "
                        "(MAC-matched or sole store entry)";
        m_session.use_direct_encap = false;
        m_session.proxy_agent      = beerocks::net::network_utils::ZERO_MAC;
        return false;
    }

    set_matched_bootstrap(*info);
    if (info->mac != beerocks::net::network_utils::ZERO_MAC) {
        m_session.last_chirp_enrollee       = info->mac;
        m_session.last_chirp_enrollee_valid = true;
    }

    LOG(INFO) << "Starting Direct Encap DPP Authentication toward Agent " << agent_mac
              << " alias=" << info->alias;
    return send_dpp_authentication_request();
}

bool dpp_protocol_task::send_dpp_authentication_request()
{
    const auto *matched = matched_bootstrap();
    if (!matched || matched->public_key.empty()) {
        LOG(WARNING) << "Cannot send DPP Authentication Request without bootstrapping public key";
        return false;
    }

    std::vector<uint8_t> auth_request_frame;
    std::string error;
    // URI V: when present; start() falls back to DPP default (2) if V is missing/0.
    const uint8_t uri_version = matched->version;
    if (!m_configurator.start(matched->public_key, uri_version, auth_request_frame, error)) {
        LOG(WARNING) << "Failed building DPP Authentication Request: " << error;
        push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED, error);
        return false;
    }

    m_session.authentication_confirm_sent    = false;
    m_session.configuration_request_received = false;
    m_session.configuration_request_json.clear();
    m_session.requested_net_role.clear();
    m_session.configuration_result_received     = false;
    m_session.configuration_result_status       = 0;
    m_session.connection_status_result_received = false;
    m_session.connection_status_result          = 0;
    m_session.pending_configuration_objects.clear();
    m_session.pending_send_conn_status    = false;
    m_session.configuration_response_sent = false;
    m_active_request_conn_status          = false;
    m_session.config_response_cached      = false;
    m_session.config_request_frame.clear();
    m_session.config_response_frame.clear();
    m_session.auth_response_frame.clear();
    m_session.auth_confirm_dest = beerocks::net::network_utils::ZERO_MAC;
    m_session.auth_confirm_frame.clear();
    m_session.proxy_agent_pinned = false;

    auto session_agent = m_database.m_agents.get(m_session.proxy_agent);
    if (!session_agent || !session_agent->dpp_onboarding_support) {
        LOG(WARNING) << "Session Agent is unavailable or does not support DPP";
        m_configurator.reset();
        push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED,
                                       "Agent unavailable or lacks DPP support");
        return false;
    }

    if (m_session.use_direct_encap) {
        // DIRECT_ENCAP_DPP_MESSAGE carries tlvDppMessage only (no Chirp Value TLV).
        db::sDirectEncapDppMessage direct_message;
        direct_message.frame = std::move(auth_request_frame);
        if (!send_direct_encap_dpp_to_agent(m_session.proxy_agent, direct_message)) {
            LOG(WARNING) << "Failed sending direct DPP Authentication Request";
            m_configurator.reset();
            push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED,
                                           "Failed sending DPP Authentication Request");
            return false;
        }
        m_session.auth_request_sent_at = std::chrono::steady_clock::now();
        push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_STARTED);
        LOG(INFO) << "Controller DPP Authentication Request sent via Direct Encap to Agent "
                  << m_session.proxy_agent;
        return true;
    }

    sMacAddr enrollee_mac = beerocks::net::network_utils::ZERO_MAC;
    if (m_session.last_chirp_enrollee_valid) {
        enrollee_mac = m_session.last_chirp_enrollee;
    } else if (matched->mac != beerocks::net::network_utils::ZERO_MAC) {
        enrollee_mac                        = matched->mac;
        m_session.last_chirp_enrollee       = enrollee_mac;
        m_session.last_chirp_enrollee_valid = true;
    }

    db::sProxiedEncapDppMessage message;
    message.frame = std::move(auth_request_frame);
    message.frame_type =
        static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_REQUEST);
    message.dpp_frame_indicator = false;
    message.dest_sta_mac        = enrollee_mac;

    if (matched->chirp_hash_valid) {
        message.chirp_hash.assign(matched->chirp_hash.begin(), matched->chirp_hash.end());
        message.chirp_hash_valid = true;
    } else if (matched->pkhash_valid) {
        message.chirp_hash.assign(matched->pkhash.begin(), matched->pkhash.end());
        message.chirp_hash_valid = true;
    }

    LOG(DEBUG) << "DPP: sending Auth Request PROXIED_ENCAP to all Agents, chirp Agent "
               << m_session.proxy_agent << " dest_sta=" << tlvf::mac_to_string(enrollee_mac)
               << " tlv_frame_type=" << static_cast<unsigned>(message.frame_type)
               << " frame_len=" << message.frame.size()
               << " prefix=" << dpp_prefix_hex(message.frame.data(), message.frame.size())
               << " chirp_tlv=" << (message.chirp_hash_valid ? "yes" : "no")
               << " uri_version=" << static_cast<unsigned>(uri_version);

    // A takeover for another URI replaces the outstanding request: the Agents drop the old one.
    if (!m_sent_chirp_hash.empty() && m_sent_chirp_hash != message.chirp_hash) {
        send_chirp_hash_clear();
    }

    const size_t sent = send_auth_request_to_all_agents(message);
    if (sent == 0) {
        LOG(WARNING) << "DPP Authentication Request was not sent to any Agent";
        m_configurator.reset();
        push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_INIT_FAILED,
                                       "Failed sending DPP Authentication Request");
        return false;
    }

    if (message.chirp_hash_valid) {
        m_sent_chirp_hash     = message.chirp_hash;
        m_sent_chirp_enrollee = enrollee_mac;
    }
    m_session.auth_request_sent_at = std::chrono::steady_clock::now();
    push_dpp_onboarding_task_event(dpp_onboarding_task::AUTH_STARTED);
    LOG(INFO) << "Controller DPP Authentication Request sent to " << sent
              << " Agent(s), chirp Agent " << m_session.proxy_agent
              << " dest_sta=" << tlvf::mac_to_string(enrollee_mac);
    return true;
}

size_t
dpp_protocol_task::send_auth_request_to_all_agents(const db::sProxiedEncapDppMessage &message)
{
    size_t sent = 0;
    for (const auto &entry : m_database.m_agents) {
        const auto &agent = entry.second;
        if (!agent || !agent->dpp_onboarding_support || agent->state != beerocks::STATE_CONNECTED) {
            continue;
        }
        if (!send_proxied_encap_dpp_to_agent(entry.first, message)) {
            LOG(WARNING) << "Failed sending DPP Authentication Request to Agent " << entry.first;
            continue;
        }
        ++sent;
    }
    return sent;
}

void dpp_protocol_task::set_pending_configuration_objects(
    std::vector<std::string> config_object_jsons, bool send_conn_status)
{
    m_session.pending_configuration_objects = std::move(config_object_jsons);
    m_session.pending_send_conn_status      = send_conn_status;
    m_session.configuration_response_sent   = false;
    LOG(DEBUG) << "Staged " << m_session.pending_configuration_objects.size()
               << " DPP Configuration Object(s) for Encap TX"
               << " send_conn_status=" << send_conn_status;
}

bool dpp_protocol_task::send_dpp_authentication_confirm(const sMacAddr &enrollee_mac,
                                                        std::vector<uint8_t> auth_confirm_frame)
{
    if (m_session.proxy_agent == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Cannot send DPP Authentication Confirm without an active Agent";
        return false;
    }
    if (auth_confirm_frame.empty()) {
        LOG(WARNING) << "Refusing to send empty DPP Authentication Confirm";
        return false;
    }
    if (m_session.use_direct_encap) {
        db::sDirectEncapDppMessage response;
        response.frame = std::move(auth_confirm_frame);
        if (!send_direct_encap_dpp_to_agent(m_session.proxy_agent, response)) {
            return false;
        }
        m_session.authentication_confirm_sent = true;
        return true;
    }

    db::sProxiedEncapDppMessage response;
    response.frame = std::move(auth_confirm_frame);
    response.frame_type =
        static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_AUTHENTICATION_CONFIRM);
    response.dpp_frame_indicator = false;
    response.dest_sta_mac        = enrollee_mac;

    if (!send_proxied_encap_dpp_to_agent(m_session.proxy_agent, response)) {
        return false;
    }

    m_session.authentication_confirm_sent = true;
    return true;
}

bool dpp_protocol_task::send_dpp_configuration_response(
    const std::vector<std::string> &config_object_jsons, bool send_conn_status)
{
    if (m_session.proxy_agent == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Cannot send DPP Configuration Response without an active Agent";
        return false;
    }
    if (config_object_jsons.empty()) {
        LOG(WARNING) << "Cannot send DPP Configuration Response without Config Objects";
        return false;
    }
    if (m_session.use_direct_encap) {
        // EasyMesh 5.3.5: an Enrollee onboarded over Ethernet does not send a Connection Status
        // Result, so never request one on a Direct Encap session.
        if (send_conn_status) {
            LOG(DEBUG) << "Not requesting DPP Connection Status Result on Direct Encap session";
            send_conn_status = false;
        }

        // Direct / logical Ethernet: non-GAS Configuration Response in tlvDppMessage.
        std::vector<uint8_t> response_frame;
        std::string error;
        if (!m_configurator.build_configuration_response(config_object_jsons, response_frame, error,
                                                         send_conn_status)) {
            LOG(WARNING) << "Failed building direct DPP Configuration Response: " << error;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
            return false;
        }

        db::sDirectEncapDppMessage message;
        message.frame = std::move(response_frame);
        if (!send_direct_encap_dpp_to_agent(m_session.proxy_agent, message)) {
            LOG(ERROR) << "Failed sending direct DPP Configuration Response to Agent "
                       << m_session.proxy_agent;
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED,
                                           "Failed sending DPP Configuration Response");
            return false;
        }

        m_session.configuration_response_sent = true;
        m_session.pending_configuration_objects.clear();
        m_session.pending_send_conn_status = false;
        m_active_request_conn_status       = send_conn_status;
        LOG(INFO) << "DPP Configuration Response sent via Direct Encap to Agent "
                  << m_session.proxy_agent << " netRole=" << m_session.requested_net_role;
        if (send_conn_status) {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_SENT, "wait_conn_status=1");
        } else {
            push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_SENT);
        }
        return true;
    }

    // Proxied (hostapd relay) sessions: do not request a Connection Status Result. hostapd
    // closes the relay right after the Configuration Result, so the Connection Status Result
    // cannot reach the Controller. sendConnStatus is optional and Config Result OK = success.
    if (send_conn_status) {
        LOG(DEBUG) << "Not requesting DPP Connection Status Result on proxied session";
        send_conn_status = false;
    }

    const sMacAddr enrollee_mac = m_session.last_chirp_enrollee_valid
                                      ? m_session.last_chirp_enrollee
                                      : matched_bootstrap_mac();

    std::vector<uint8_t> gas_frame;
    std::string error;
    if (!m_configurator.build_gas_configuration_response(config_object_jsons, gas_frame, error,
                                                         send_conn_status)) {
        LOG(WARNING) << "Failed building DPP GAS Configuration Response: " << error;
        push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED, error);
        return false;
    }

    m_session.config_response_cached = false;
    m_session.config_response_frame  = gas_frame;
    m_session.config_response_dest   = enrollee_mac;

    db::sProxiedEncapDppMessage message;
    message.frame      = std::move(gas_frame);
    message.frame_type = static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_GAS_FRAME);
    message.dpp_frame_indicator = true;
    message.dest_sta_mac        = enrollee_mac;

    if (!send_proxied_encap_dpp_to_agent(m_session.proxy_agent, message)) {
        LOG(ERROR) << "Failed sending DPP Configuration Response through Proxy Agent "
                   << m_session.proxy_agent;
        push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_FAILED,
                                       "Failed sending DPP Configuration Response");
        return false;
    }

    m_session.configuration_response_sent = true;
    m_session.pending_configuration_objects.clear();
    m_session.pending_send_conn_status = false;
    m_active_request_conn_status       = false; // never requested on proxied sessions (see above)
    LOG(INFO) << "DPP Configuration Response sent through Proxy Agent " << m_session.proxy_agent
              << " netRole=" << m_session.requested_net_role;
    push_dpp_onboarding_task_event(dpp_onboarding_task::CONF_SENT);
    return true;
}

sMacAddr dpp_protocol_task::session_enrollee_mac() const
{
    if (m_session.config_response_dest != beerocks::net::network_utils::ZERO_MAC) {
        return m_session.config_response_dest;
    }
    if (m_session.last_chirp_enrollee_valid) {
        return m_session.last_chirp_enrollee;
    }
    return beerocks::net::network_utils::ZERO_MAC;
}

void dpp_protocol_task::mark_matched_bootstrap_onboarded()
{
    if (!matched_bootstrap()) {
        return;
    }
    if (auto *info = m_database.get_dpp_bootstrap_info(m_matched_alias)) {
        info->onboarded          = true;
        info->onboarded_enrollee = session_enrollee_mac();
        info->onboarded_time     = std::chrono::steady_clock::now();
    }
}

bool dpp_protocol_task::onboarded_enrollee_absent(const db::sDppBootstrappingInfo &info,
                                                  const sMacAddr &chirp_enrollee,
                                                  sMacAddr &enrollee_mac)
{
    const auto &zero_mac = beerocks::net::network_utils::ZERO_MAC;
    enrollee_mac         = chirp_enrollee;
    if (enrollee_mac == zero_mac) {
        enrollee_mac = info.mac;
    }
    if (enrollee_mac == zero_mac) {
        enrollee_mac = info.onboarded_enrollee;
    }
    if (enrollee_mac == zero_mac) {
        // Presence cannot be checked: ignore chirps only for a limited time after the
        // Configuration Result. An unknown onboarded time counts as expired.
        if (info.onboarded_time == std::chrono::steady_clock::time_point{}) {
            return true;
        }
        return std::chrono::steady_clock::now() - info.onboarded_time >= k_onboarded_no_mac_ignore;
    }
    if (!m_database.has_station(enrollee_mac)) {
        return true;
    }
    auto station = m_database.get_station(enrollee_mac);
    return !station || station->state == beerocks::STATE_DISCONNECTED;
}

bool dpp_protocol_task::replay_cached_configuration_response(const sMacAddr &enrollee_mac,
                                                             const std::vector<uint8_t> &request)
{
    if (!m_session.config_response_cached || !m_session.configuration_response_sent ||
        enrollee_mac != m_session.config_request_enrollee ||
        request != m_session.config_request_frame) {
        return false;
    }

    // GAS Initial Request: Action (0x0A) | Dialog Token | ...
    const unsigned dialog_token = (request.size() > 1) ? request[1] : 0;
    db::sProxiedEncapDppMessage message;
    message.frame      = m_session.config_response_frame;
    message.frame_type = static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::eFrameType::DPP_GAS_FRAME);
    message.dpp_frame_indicator = true;
    message.dest_sta_mac        = m_session.config_response_dest;
    if (!send_proxied_encap_dpp_to_agent(m_session.proxy_agent, message)) {
        LOG(WARNING) << "DPP: failed replaying Configuration Response (dialog token "
                     << dialog_token << ") through Proxy Agent " << m_session.proxy_agent;
        return true;
    }
    LOG(INFO) << "DPP: retransmitted Configuration Request (dialog token " << dialog_token
              << ") from Enrollee " << tlvf::mac_to_string(enrollee_mac)
              << ": cached Configuration Response replayed";
    return true;
}

bool dpp_protocol_task::replay_cached_authentication_confirm(
    const std::vector<uint8_t> &auth_response)
{
    // A Configuration Request proves the Enrollee got the Confirm; later duplicates are stale.
    if (m_session.auth_confirm_frame.empty() || m_session.configuration_request_received ||
        auth_response != m_session.auth_response_frame) {
        return false;
    }
    // The first Confirm went out with an unknown Enrollee; use the MAC learned since then.
    if (m_session.auth_confirm_dest == beerocks::net::network_utils::ZERO_MAC &&
        m_session.last_chirp_enrollee_valid) {
        m_session.auth_confirm_dest = m_session.last_chirp_enrollee;
    }
    if (!send_dpp_authentication_confirm(m_session.auth_confirm_dest,
                                         m_session.auth_confirm_frame)) {
        LOG(WARNING) << "DPP: failed replaying Authentication Confirm through Agent "
                     << m_session.proxy_agent;
        return true;
    }
    LOG(INFO) << "DPP: retransmitted Authentication Response from Enrollee "
              << tlvf::mac_to_string(m_session.auth_confirm_dest)
              << ": cached Authentication Confirm replayed";
    return true;
}

bool dpp_protocol_task::send_1905_ack(const sMacAddr &dest_mac, uint16_t mid)
{
    // 1905 Ack (EasyMesh v6.1 section 17.1.32) carries the MID of the acknowledged message.
    if (!m_cmdu_tx.create(mid, ieee1905_1::eMessageType::ACK_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type ACK_MESSAGE failed";
        return false;
    }
    if (!son_actions::send_cmdu_to_agent(dest_mac, m_cmdu_tx, m_database)) {
        LOG(WARNING) << "Failed sending ACK_MESSAGE to " << dest_mac << " mid=" << std::hex << mid
                     << std::dec;
        return false;
    }
    LOG(DEBUG) << "DPP: sent ACK_MESSAGE to " << dest_mac << " mid=" << std::hex << mid << std::dec;
    return true;
}

void dpp_protocol_task::send_chirp_hash_clear()
{
    if (m_sent_chirp_hash.empty()) {
        return;
    }
    const std::vector<uint8_t> hash = std::move(m_sent_chirp_hash);
    const sMacAddr enrollee         = m_sent_chirp_enrollee;
    m_sent_chirp_hash.clear();
    m_sent_chirp_enrollee = beerocks::net::network_utils::ZERO_MAC;

    const bool enrollee_present = enrollee != beerocks::net::network_utils::ZERO_MAC;
    size_t sent                 = 0;
    for (const auto &entry : m_database.m_agents) {
        const auto &agent = entry.second;
        if (!agent || !agent->dpp_onboarding_support || agent->state != beerocks::STATE_CONNECTED) {
            continue;
        }
        if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::CHIRP_NOTIFICATION_MESSAGE)) {
            LOG(ERROR) << "cmdu creation of type CHIRP_NOTIFICATION_MESSAGE failed";
            return;
        }
        auto chirp_tlv = m_cmdu_tx.addClass<wfa_map::tlvDppChirpValue>();
        if (!chirp_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvDppChirpValue failed";
            return;
        }
        chirp_tlv->flags().hash_validity                = false;
        chirp_tlv->flags().enrollee_mac_address_present = enrollee_present;
        if (enrollee_present) {
            chirp_tlv->set_dest_sta_mac(enrollee);
        }
        if (!chirp_tlv->set_hash(hash.data(), hash.size())) {
            LOG(ERROR) << "Failed setting chirp hash payload";
            return;
        }
        chirp_tlv->hash_length() = hash.size();
        if (!son_actions::send_cmdu_to_agent(entry.first, m_cmdu_tx, m_database)) {
            LOG(WARNING) << "Failed sending DPP chirp hash clear to Agent " << entry.first;
            continue;
        }
        ++sent;
    }
    LOG(INFO) << "DPP: Chirp Notification with Hash Validity=0 sent to " << sent
              << " Agent(s), Enrollee "
              << (enrollee_present ? tlvf::mac_to_string(enrollee) : std::string("unknown"));
}
bool dpp_protocol_task::send_proxied_encap_dpp_to_agent(const sMacAddr &agent_mac,
                                                        const db::sProxiedEncapDppMessage &message)
{
    if (agent_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Missing target agent for PROXIED_ENCAP_DPP_MESSAGE";
        return false;
    }
    if (message.frame.empty()) {
        LOG(WARNING) << "Refusing to send empty PROXIED_ENCAP_DPP_MESSAGE";
        return false;
    }

    const bool dest_present = message.dest_sta_mac != beerocks::net::network_utils::ZERO_MAC;

    // DEPENDENCY: the Proxy Agent (ProxyAgentDppTask) forwards this message to the fronthaul
    // ApManager, which handles only DIRECT_ENCAP_DPP_MESSAGE today. Until ApManager relays
    // PROXIED_ENCAP_DPP_MESSAGE, the frame does not reach the Enrollee.
    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::PROXIED_ENCAP_DPP_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type PROXIED_ENCAP_DPP_MESSAGE failed!";
        return false;
    }

    auto encap_1905_dpp_tlv = m_cmdu_tx.addClass<wfa_map::tlv1905EncapDpp>();
    if (!encap_1905_dpp_tlv) {
        LOG(ERROR) << "addClass wfa_map::tlv1905EncapDpp failed!";
        return false;
    }

    encap_1905_dpp_tlv->frame_type() =
        static_cast<wfa_map::tlv1905EncapDpp::eFrameType>(message.frame_type);
    encap_1905_dpp_tlv->frame_flags().dpp_frame_indicator          = message.dpp_frame_indicator;
    encap_1905_dpp_tlv->frame_flags().enrollee_mac_address_present = dest_present;
    if (dest_present) {
        encap_1905_dpp_tlv->set_dest_sta_mac(message.dest_sta_mac);
    }

    if (!encap_1905_dpp_tlv->set_encapsulated_frame(message.frame.data(), message.frame.size())) {
        LOG(ERROR) << "Failed setting proxied DPP payload";
        return false;
    }

    if (message.chirp_hash_valid && !message.chirp_hash.empty()) {
        auto chirp_tlv = m_cmdu_tx.addClass<wfa_map::tlvDppChirpValue>();
        if (!chirp_tlv) {
            LOG(ERROR) << "addClass wfa_map::tlvDppChirpValue failed";
            return false;
        }
        chirp_tlv->flags().hash_validity                = true;
        chirp_tlv->flags().enrollee_mac_address_present = dest_present;
        if (dest_present) {
            chirp_tlv->set_dest_sta_mac(message.dest_sta_mac);
        }
        if (!chirp_tlv->set_hash(message.chirp_hash.data(), message.chirp_hash.size())) {
            LOG(ERROR) << "Failed setting chirp hash payload";
            return false;
        }
        chirp_tlv->hash_length() = message.chirp_hash.size();
    }
    return son_actions::send_cmdu_to_agent(agent_mac, m_cmdu_tx, m_database);
}

bool dpp_protocol_task::send_direct_encap_dpp_to_agent(const sMacAddr &agent_mac,
                                                       const db::sDirectEncapDppMessage &message)
{
    if (agent_mac == beerocks::net::network_utils::ZERO_MAC) {
        LOG(WARNING) << "Missing target agent for DIRECT_ENCAP_DPP_MESSAGE";
        return false;
    }
    if (message.frame.empty()) {
        LOG(WARNING) << "Refusing to send empty DIRECT_ENCAP_DPP_MESSAGE";
        return false;
    }

    if (!m_cmdu_tx.create(0, ieee1905_1::eMessageType::DIRECT_ENCAP_DPP_MESSAGE)) {
        LOG(ERROR) << "cmdu creation of type DIRECT_ENCAP_DPP_MESSAGE failed!";
        return false;
    }

    auto dpp_msg_tlv = m_cmdu_tx.addClass<wfa_map::tlvDppMessage>();
    if (!dpp_msg_tlv) {
        LOG(ERROR) << "addClass wfa_map::tlvDppMessage failed!";
        return false;
    }

    if (!dpp_msg_tlv->set_dpp_frame(message.frame.data(), message.frame.size())) {
        LOG(ERROR) << "Failed setting DPP frame payload";
        return false;
    }

    // EasyMesh Direct Encap: tlvDppMessage only - do not append Chirp Value TLV.
    return son_actions::send_cmdu_to_agent(agent_mac, m_cmdu_tx, m_database);
}

} // namespace son
