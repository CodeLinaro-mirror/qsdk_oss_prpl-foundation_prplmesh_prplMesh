/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */
#include "../../db/station.h"
#include "../../dpp/dpp_internal.h"
#include "../../son_actions.h"
#include "../dpp_protocol_task.h"
#include "dpp_test_responder.h"

#include <gtest/gtest.h>
#include <openssl/obj_mac.h>
#include <openssl/x509.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/wfa_map/tlv1905EncapDpp.h>
#include <tlvf/wfa_map/tlvDppChirpValue.h>
#include <tlvf/wfa_map/tlvDppMessage.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
struct TransportCapture {
    bool result    = true;
    unsigned calls = 0;
    sMacAddr destination{};
    std::vector<sMacAddr> destinations; // every destination, in send order
    std::vector<uint8_t> wire;
};
TransportCapture transport;
} // namespace

// This definition belongs only to dpp_protocol_task_test. The protocol task,
// crypto, database and TLV serialization remain the production implementations.
namespace son {
bool son_actions::send_cmdu_to_agent(const sMacAddr &destination,
                                     ieee1905_1::CmduMessageTx &message, db &, const std::string &)
{
    ++transport.calls;
    transport.destination = destination;
    transport.destinations.push_back(destination);
    if (!message.finalize()) {
        return false;
    }
    transport.wire.assign(message.getMessageBuff(),
                          message.getMessageBuff() + message.getMessageLength());
    return transport.result;
}

// Ages the Authentication Request timer so the 5 s takeover rule is tested without sleeping.
class DppProtocolTaskTestPeer {
public:
    /**
     * @brief Move the Authentication Request timestamp into the past.
     *
     * @param[in,out] task Protocol task whose session timer is modified.
     * @param[in] age Amount of time to subtract from the request-sent timestamp.
     */
    static void age_auth_request(dpp_protocol_task &task, std::chrono::milliseconds age)
    {
        task.m_session.auth_request_sent_at -= age;
    }
};
} // namespace son

namespace {
namespace dpp     = son::controller_dpp;
using MessageType = ieee1905_1::eMessageType;

class DppProtocolTaskTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        transport                         = {};
        logging_config.sLog.global_levels = "error,fatal,warning";
        logging_config.sLog.syslog_levels = "off";
        logger.reset(new beerocks::logging("dpp-protocol-task-test", logging_config.sLog));
        database.reset(
            new son::db(config, *logger, tlvf::mac_from_string("02:00:00:00:00:01"), nullptr));
        protocol.reset(new son::dpp_protocol_task(*database, outgoing));
        auto agent = database->m_agents.add(agent_mac);
        ASSERT_NE(nullptr, agent);
        agent->dpp_onboarding_support = true;
    }

    /**
     * @brief Add the "protocol-test" bootstrap entry to the database.
     *
     * @param[in] onboarded Initial onboarded state of the entry.
     * @param[in] public_key Base64url bootstrap public key; a fresh key is generated if empty.
     * @param[in] with_mac Include the Enrollee MAC ("M:020000000002;") in the URI.
     */
    void insert_bootstrap(bool onboarded = false, std::string public_key = {}, bool with_mac = true)
    {
        if (public_key.empty()) {
            dpp::DppKeyPtr key;
            ASSERT_TRUE(dpp::generate_ec_key(NID_X9_62_prime256v1, key));
            const int length = i2d_PUBKEY(key.get(), nullptr);
            ASSERT_GT(length, 0);
            std::vector<uint8_t> der(static_cast<size_t>(length));
            auto *ptr = der.data();
            ASSERT_EQ(length, i2d_PUBKEY(key.get(), &ptr));
            public_key = dpp::base64url_encode(der.data(), der.size());
        }

        son::db::sDppBootstrappingInfo info;
        std::string error;
        const std::string mac = with_mac ? "M:020000000002;" : "";
        ASSERT_TRUE(database->parse_dpp_bootstrap_info("DPP:" + mac + "K:" + public_key + ";;",
                                                       info, error))
            << error;
        info.alias     = "protocol-test";
        info.onboarded = onboarded;
        ASSERT_TRUE(database->add_dpp_bootstrap_info(std::move(info), error)) << error;
    }

    /**
     * @brief Dispatch the built message from the test Agent and check the handler result.
     *
     * @param[in] expected Expected handler return value.
     */
    void dispatch(bool expected) { dispatch_from(agent_mac, expected); }

    /**
     * @brief Pretend the pending Authentication Request was sent @a age ago.
     *
     * @param[in] age Time elapsed since the request was sent.
     */
    void age_auth_request(std::chrono::milliseconds age)
    {
        son::DppProtocolTaskTestPeer::age_auth_request(*protocol, age);
    }

    /**
     * @brief Add another Agent to the database.
     *
     * @param[in] mac AL MAC of the Agent.
     * @param[in] dpp DPP Onboarding support of the Agent.
     * @param[in] connected true for STATE_CONNECTED, false for STATE_DISCONNECTED.
     * @return AL MAC of the added Agent.
     */
    sMacAddr add_agent(const std::string &mac, bool dpp = true, bool connected = true)
    {
        const sMacAddr al_mac = tlvf::mac_from_string(mac);
        auto agent            = database->m_agents.add(al_mac);
        EXPECT_NE(nullptr, agent);
        if (agent) {
            agent->dpp_onboarding_support = dpp;
            agent->state = connected ? beerocks::STATE_CONNECTED : beerocks::STATE_DISCONNECTED;
        }
        return al_mac;
    }

    /**
     * @brief Count the CMDUs sent to an Agent.
     *
     * @param[in] al_mac AL MAC of the Agent.
     * @return Number of CMDUs sent to @a al_mac.
     */
    static size_t sent_to(const sMacAddr &al_mac)
    {
        return static_cast<size_t>(
            std::count(transport.destinations.begin(), transport.destinations.end(), al_mac));
    }

    /**
     * @brief Expect the last CMDU sent to be a Proxied Encap DPP Authentication Request.
     */
    void expect_last_sent_auth_request()
    {
        ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
        ASSERT_TRUE(rx.parse());
        ASSERT_EQ(MessageType::PROXIED_ENCAP_DPP_MESSAGE, rx.getMessageType());
        auto encap = rx.getClass<wfa_map::tlv1905EncapDpp>();
        ASSERT_NE(nullptr, encap);
        EXPECT_EQ(wfa_map::tlv1905EncapDpp::DPP_AUTHENTICATION_REQUEST, encap->frame_type());
    }

    /**
     * @brief Finalize the incoming message, dispatch it from a source and check the result.
     *
     * @param[in] src_mac MAC address of the sender.
     * @param[in] expected Expected handler return value.
     */
    void dispatch_from(const sMacAddr &src_mac, bool expected)
    {
        ASSERT_TRUE(incoming.finalize());
        ieee1905_1::CmduMessageRx rx(incoming_buffer.data(), incoming.getMessageLength());
        ASSERT_TRUE(rx.parse());
        EXPECT_EQ(expected, protocol->handle_ieee1905_1_msg(src_mac, rx));
    }

    /**
     * @brief Build a Chirp Notification for the "protocol-test" bootstrap entry.
     *
     * @param[in] valid Value of the Hash Validity flag.
     */
    void add_chirp(bool valid = true)
    {
        ASSERT_TRUE(incoming.create(1, MessageType::CHIRP_NOTIFICATION_MESSAGE));
        auto chirp = incoming.addClass<wfa_map::tlvDppChirpValue>();
        ASSERT_NE(nullptr, chirp);
        chirp->flags().hash_validity = valid;
        const auto *info             = database->get_dpp_bootstrap_info("protocol-test");
        ASSERT_NE(nullptr, info);
        ASSERT_TRUE(chirp->set_hash(info->chirp_hash.data(), info->chirp_hash.size()));
    }

    /**
     * @brief Build a Proxied Encap DPP message.
     *
     * @param[in] frame_type 1905 Encap DPP frame type.
     * @param[in] gas true if the encapsulated frame is a GAS frame.
     * @param[in] frame Encapsulated frame bytes.
     * @param[in] mid CMDU message id.
     * @param[in] enrollee Enrollee MAC address, or nullptr to omit it.
     */
    void add_proxied(uint8_t frame_type, bool gas, const std::vector<uint8_t> &frame, uint16_t mid,
                     const sMacAddr *enrollee)
    {
        ASSERT_TRUE(incoming.create(mid, MessageType::PROXIED_ENCAP_DPP_MESSAGE));
        auto encap = incoming.addClass<wfa_map::tlv1905EncapDpp>();
        ASSERT_NE(nullptr, encap);
        encap->frame_type() = static_cast<wfa_map::tlv1905EncapDpp::eFrameType>(frame_type);
        encap->frame_flags().dpp_frame_indicator          = gas;
        encap->frame_flags().enrollee_mac_address_present = enrollee != nullptr;
        if (enrollee) {
            ASSERT_TRUE(encap->set_dest_sta_mac(*enrollee));
        }
        ASSERT_TRUE(encap->set_encapsulated_frame(frame.data(), frame.size()));
    }

    /**
     * @brief Build a Direct Encap DPP message.
     *
     * @param[in] frame Encapsulated DPP frame bytes.
     * @param[in] mid CMDU message id.
     */
    void add_direct(const std::vector<uint8_t> &frame, uint16_t mid)
    {
        ASSERT_TRUE(incoming.create(mid, MessageType::DIRECT_ENCAP_DPP_MESSAGE));
        auto tlv = incoming.addClass<wfa_map::tlvDppMessage>();
        ASSERT_NE(nullptr, tlv);
        ASSERT_TRUE(tlv->set_dpp_frame(frame.data(), frame.size()));
    }

    /**
     * @brief Get the Enrollee MAC Address Present flag of the last Proxied Encap DPP CMDU sent.
     *
     * @return The flag value; false (with a recorded failure) if the CMDU is unexpected.
     */
    bool last_sent_enrollee_mac_present()
    {
        auto wire = transport.wire;
        ieee1905_1::CmduMessageRx rx(wire.data(), wire.size());
        if (!rx.parse() || rx.getMessageType() != MessageType::PROXIED_ENCAP_DPP_MESSAGE) {
            ADD_FAILURE() << "unexpected last sent CMDU";
            return false;
        }
        auto encap = rx.getClass<wfa_map::tlv1905EncapDpp>();
        if (!encap) {
            ADD_FAILURE() << "missing 1905 Encap DPP TLV";
            return false;
        }
        return encap->frame_flags().enrollee_mac_address_present;
    }

    /**
     * @brief Get the DPP frame carried by the last CMDU sent by the task.
     *
     * @param[in] type Expected message type of the last CMDU.
     * @return Encapsulated DPP frame bytes, empty on type mismatch.
     */
    std::vector<uint8_t> last_sent_frame(MessageType type)
    {
        std::vector<uint8_t> frame;
        auto wire = transport.wire;
        ieee1905_1::CmduMessageRx rx(wire.data(), wire.size());
        if (!rx.parse() || rx.getMessageType() != type) {
            ADD_FAILURE() << "unexpected last sent CMDU";
            return frame;
        }
        if (type == MessageType::PROXIED_ENCAP_DPP_MESSAGE) {
            auto encap = rx.getClass<wfa_map::tlv1905EncapDpp>();
            if (encap && encap->encapsulated_frame()) {
                frame.assign(encap->encapsulated_frame(),
                             encap->encapsulated_frame() + encap->encapsulated_frame_length());
            }
        } else {
            auto tlv = rx.getClass<wfa_map::tlvDppMessage>();
            if (tlv && tlv->dpp_frame()) {
                frame.assign(tlv->dpp_frame(), tlv->dpp_frame() + tlv->dpp_frame_length());
            }
        }
        return frame;
    }

    /**
     * @brief Build a GAS Initial Request (Action, Dialog Token, Advertisement Protocol, Query).
     *
     * @param[in] attrs DPP attributes carried in the Query Request.
     * @param[in] token Dialog Token.
     * @return GAS Initial Request frame.
     */
    static std::vector<uint8_t> gas_request(const std::vector<uint8_t> &attrs, uint8_t token)
    {
        std::vector<uint8_t> frame{0x0A, token, 0x6C, 0x08, 0x7f, 0xdd,
                                   0x05, 0x50,  0x6f, 0x9a, 0x1a, 0x01};
        frame.push_back(static_cast<uint8_t>(attrs.size() & 0xff));
        frame.push_back(static_cast<uint8_t>(attrs.size() >> 8));
        frame.insert(frame.end(), attrs.begin(), attrs.end());
        return frame;
    }

    /**
     * @brief Run Chirp -> Authentication Request -> Response -> Confirm through the Proxy Agent.
     */
    void authenticate_proxied()
    {
        std::string key;
        ASSERT_TRUE(enrollee.init(key));
        insert_bootstrap(false, key);
        ASSERT_FALSE(HasFatalFailure());
        add_chirp();
        ASSERT_FALSE(HasFatalFailure());
        dispatch(true);
        ASSERT_EQ(1U, transport.calls);
        auth_response.clear();
        ASSERT_TRUE(enrollee.respond(last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE),
                                     auth_response));
        add_proxied(k_auth_response, false, auth_response, 2, &agent_mac);
        ASSERT_FALSE(HasFatalFailure());
        dispatch(true);
        // 1905 Ack followed by the Authentication Confirm.
        ASSERT_EQ(3U, transport.calls);
        ASSERT_TRUE(protocol->session_state().authentication_confirm_sent);
        auth_confirm = last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE);
        ASSERT_GT(auth_confirm.size(), dpp::k_dpp_public_action_attrs_offset);
        EXPECT_EQ(dpp::k_dpp_authentication_confirm,
                  auth_confirm[dpp::k_dpp_public_action_attrs_offset - 1]);
        EXPECT_EQ(dpp::k_dpp_public_action_vendor, auth_confirm[0]);
    }

    /**
     * @brief Run GAS Configuration Request -> staged Configuration Response via the Proxy Agent.
     *
     * @param[out] gas GAS Initial Request sent by the Enrollee.
     * @param[out] gas_response GAS Initial Response frame sent by the task.
     */
    void configure_proxied(std::vector<uint8_t> &gas, std::vector<uint8_t> &gas_response)
    {
        std::vector<uint8_t> attrs;
        ASSERT_TRUE(enrollee.configuration_request(attrs));
        gas = gas_request(attrs, 0x21);
        protocol->set_pending_configuration_objects({k_config_object}, true);
        add_proxied(k_gas_frame, true, gas, 4, &agent_mac);
        ASSERT_FALSE(HasFatalFailure());
        const auto calls = transport.calls;
        dispatch(true);
        ASSERT_EQ(calls + 2, transport.calls); // Ack + GAS Initial Response
        gas_response = last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE);
    }

    static constexpr uint8_t k_auth_response =
        static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::DPP_AUTHENTICATION_RESPONSE);
    static constexpr uint8_t k_gas_frame =
        static_cast<uint8_t>(wfa_map::tlv1905EncapDpp::DPP_GAS_FRAME);
    const std::string k_config_object = R"({"wi-fi_tech":"map","cred":{"akm":"dpp"}})";
    dpp_test::Responder enrollee;
    std::vector<uint8_t> auth_response; // Authentication Response sent by authenticate_proxied()
    std::vector<uint8_t> auth_confirm;  // Authentication Confirm it received

    beerocks::config_file::sConfigMaster logging_config{};
    son::db::sDbMasterConfig config{};
    std::unique_ptr<beerocks::logging> logger;
    std::unique_ptr<son::db> database;
    std::array<uint8_t, 4096> outgoing_buffer{}, incoming_buffer{};
    ieee1905_1::CmduMessageTx outgoing{outgoing_buffer.data(), outgoing_buffer.size()};
    ieee1905_1::CmduMessageTx incoming{incoming_buffer.data(), incoming_buffer.size()};
    std::unique_ptr<son::dpp_protocol_task> protocol;
    const sMacAddr agent_mac = tlvf::mac_from_string("02:00:00:00:00:02");
};

TEST_F(DppProtocolTaskTest, RejectsUnrelatedCmdu)
{
    ASSERT_TRUE(incoming.create(1, MessageType::TOPOLOGY_QUERY_MESSAGE));
    dispatch(false);
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, RejectsChirpWithoutTlv)
{
    ASSERT_TRUE(incoming.create(1, MessageType::CHIRP_NOTIFICATION_MESSAGE));
    dispatch(false);
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, RejectsAuthenticationWithoutBootstrap)
{
    EXPECT_FALSE(protocol->send_dpp_authentication_request());
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, RejectsZeroUnknownAndUnsupportedDirectAgents)
{
    EXPECT_FALSE(
        protocol->set_direct_encap_onboarding_agent(beerocks::net::network_utils::ZERO_MAC));
    EXPECT_FALSE(
        protocol->set_direct_encap_onboarding_agent(tlvf::mac_from_string("02:00:00:00:00:99")));
    database->m_agents.get(agent_mac)->dpp_onboarding_support = false;
    EXPECT_FALSE(protocol->set_direct_encap_onboarding_agent(agent_mac));
    EXPECT_FALSE(protocol->session_state().use_direct_encap);
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, MissingBootstrapRollsBackDirectSelection)
{
    EXPECT_FALSE(protocol->start_direct_encap_onboarding(agent_mac));
    EXPECT_FALSE(protocol->session_state().use_direct_encap);
    EXPECT_EQ(beerocks::net::network_utils::ZERO_MAC, protocol->session_state().proxy_agent);
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, DirectStartBuildsAuthenticationWithoutChirpTlv)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(protocol->start_direct_encap_onboarding(agent_mac));
    EXPECT_EQ(1U, transport.calls);
    EXPECT_EQ(agent_mac, transport.destination);
    EXPECT_TRUE(protocol->session_state().use_direct_encap);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(MessageType::DIRECT_ENCAP_DPP_MESSAGE, rx.getMessageType());
    auto frame = rx.getClass<wfa_map::tlvDppMessage>();
    ASSERT_NE(nullptr, frame);
    EXPECT_GT(frame->dpp_frame_length(), 0U);
    EXPECT_EQ(nullptr, rx.getClass<wfa_map::tlvDppChirpValue>());
    EXPECT_EQ(nullptr, rx.getClass<wfa_map::tlv1905EncapDpp>());
}

TEST_F(DppProtocolTaskTest, DirectTransportFailureIsReturned)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    transport.result = false;
    EXPECT_FALSE(protocol->start_direct_encap_onboarding(agent_mac));
    EXPECT_EQ(1U, transport.calls);
    EXPECT_FALSE(protocol->session_state().authentication_confirm_sent);
}

TEST_F(DppProtocolTaskTest, MatchedChirpBuildsProxiedAuthentication)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    EXPECT_EQ(agent_mac, transport.destination);
    EXPECT_FALSE(protocol->session_state().use_direct_encap);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    EXPECT_TRUE(protocol->session_state().last_chirp_enrollee_valid);
    EXPECT_EQ(agent_mac, protocol->session_state().last_chirp_enrollee);
    ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(MessageType::PROXIED_ENCAP_DPP_MESSAGE, rx.getMessageType());
    auto encap = rx.getClass<wfa_map::tlv1905EncapDpp>();
    ASSERT_NE(nullptr, encap);
    EXPECT_EQ(wfa_map::tlv1905EncapDpp::DPP_AUTHENTICATION_REQUEST, encap->frame_type());
    EXPECT_FALSE(encap->frame_flags().dpp_frame_indicator);
    ASSERT_NE(nullptr, encap->dest_sta_mac());
    EXPECT_EQ(agent_mac, *encap->dest_sta_mac());
    EXPECT_GT(encap->encapsulated_frame_length(), 0U);
    auto chirp = rx.getClass<wfa_map::tlvDppChirpValue>();
    ASSERT_NE(nullptr, chirp);
    EXPECT_TRUE(chirp->flags().hash_validity);
}

TEST_F(DppProtocolTaskTest, DuplicateChirpDuringActiveSessionIsIgnored)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);

    // Within the Authentication Response timeout a repeated chirp must not restart the exchange.
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(1U, transport.calls);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
}

TEST_F(DppProtocolTaskTest, ChirpThroughAnotherProxyDuringActiveSessionIsIgnored)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    // The second Agent joins after the Authentication Request went out.
    const sMacAddr other_proxy = add_agent("02:00:00:00:00:03");

    // The same Enrollee relayed by a second Proxy Agent: the session keeps the first one.
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch_from(other_proxy, true);
    EXPECT_EQ(1U, transport.calls);
    EXPECT_EQ(agent_mac, transport.destination);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
}

TEST_F(DppProtocolTaskTest, ChirpBeforeAuthResponseTimeoutIsIgnored)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);

    // 4 s of the 5 s Authentication Response timeout (1 s margin for a slow test host).
    age_auth_request(std::chrono::seconds(4));
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(1U, transport.calls);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
}

TEST_F(DppProtocolTaskTest, ChirpAfterAuthResponseTimeoutRestartsSession)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);

    // EC v3.0 6.3.1.2: no Authentication Response within 5 s, the next chirp restarts.
    age_auth_request(std::chrono::seconds(5));
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(2U, transport.calls);
    EXPECT_EQ(agent_mac, transport.destination);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    EXPECT_FALSE(protocol->session_state().authentication_confirm_sent);
    expect_last_sent_auth_request();
    ASSERT_FALSE(HasFatalFailure());

    // The restart re-arms the timer: an immediate repeat is ignored again.
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(2U, transport.calls);
}

TEST_F(DppProtocolTaskTest, ChirpThroughAnotherProxyAfterTimeoutTakesOverSession)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    // The second Agent joins after the first Authentication Request went out.
    const sMacAddr other_proxy = add_agent("02:00:00:00:00:03");

    age_auth_request(std::chrono::seconds(5));
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch_from(other_proxy, true);
    // The new Authentication Request goes to both Agents.
    ASSERT_EQ(3U, transport.calls);
    EXPECT_EQ(2U, sent_to(agent_mac));
    EXPECT_EQ(1U, sent_to(other_proxy));
    EXPECT_EQ(other_proxy, protocol->session_state().proxy_agent);
    EXPECT_FALSE(protocol->session_state().proxy_agent_pinned);
    expect_last_sent_auth_request();
    ASSERT_FALSE(HasFatalFailure());

    // A late Response to the replaced Authentication Request: until a Response is accepted any
    // Agent may carry it, so it is processed; it fails against the new request and is dropped.
    add_proxied(k_auth_response, false, {0x04, 0x09, 0x50, 0x6f, 0x9a, 0x1a, 0x01, 0x01}, 3,
                &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(false);
    EXPECT_EQ(4U, transport.calls); // Ack only
    EXPECT_EQ(agent_mac, transport.destination);
    EXPECT_EQ(other_proxy, protocol->session_state().proxy_agent);
    EXPECT_FALSE(protocol->session_state().proxy_agent_pinned);
    EXPECT_FALSE(protocol->session_state().authentication_confirm_sent);
}

// Until a Response is accepted, a Response that does not answer the Request (late, for another
// Enrollee, corrupted) must not end the session nor set its Enrollee: the Enrollee's real
// Response still authenticates.
TEST_F(DppProtocolTaskTest, BadAuthResponseBeforeAcceptanceIsDroppedWithoutAbortingSession)
{
    std::string key;
    ASSERT_TRUE(enrollee.init(key));
    insert_bootstrap(false, key, false);
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    const sMacAddr other_proxy = add_agent("02:00:00:00:00:03");

    auth_response.clear();
    ASSERT_TRUE(
        enrollee.respond(last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE), auth_response));
    auto bad_response = auth_response;
    bad_response.back() ^= 0x01; // does not unwrap with k2

    const sMacAddr other_enrollee = tlvf::mac_from_string("02:00:00:00:00:77");
    add_proxied(k_auth_response, false, bad_response, 2, &other_enrollee);
    ASSERT_FALSE(HasFatalFailure());
    dispatch_from(other_proxy, false);
    EXPECT_EQ(2U, transport.calls); // Ack only
    EXPECT_EQ(1U, sent_to(other_proxy));
    EXPECT_FALSE(protocol->session_state().last_chirp_enrollee_valid);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    EXPECT_FALSE(protocol->session_state().proxy_agent_pinned);
    EXPECT_FALSE(protocol->session_state().authentication_confirm_sent);

    // Fails with "secrets were erased" if the bad Response wiped k1 and M, or with an Enrollee
    // mismatch if it set the session Enrollee.
    add_proxied(k_auth_response, false, auth_response, 3, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(4U, transport.calls); // Ack + Authentication Confirm
    EXPECT_EQ(3U, sent_to(agent_mac));
    EXPECT_TRUE(protocol->session_state().authentication_confirm_sent);
    EXPECT_TRUE(protocol->session_state().proxy_agent_pinned);
    const auto confirm = last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE);
    ASSERT_GT(confirm.size(), dpp::k_dpp_public_action_attrs_offset);
    EXPECT_EQ(dpp::k_dpp_authentication_confirm,
              confirm[dpp::k_dpp_public_action_attrs_offset - 1]);
}

TEST_F(DppProtocolTaskTest, AuthenticatedSessionIsNotTakenOverAfterTimeout)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(3U, transport.calls);
    const sMacAddr other_proxy = add_agent("02:00:00:00:00:03");

    // The timeout only applies while the Authentication Response is outstanding.
    age_auth_request(std::chrono::seconds(10));
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch_from(other_proxy, true);
    EXPECT_EQ(3U, transport.calls);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    EXPECT_TRUE(protocol->session_state().authentication_confirm_sent);
}

TEST_F(DppProtocolTaskTest, AuthenticationRequestGoesToEveryConnectedDppAgent)
{
    const sMacAddr other  = add_agent("02:00:00:00:00:03");
    const sMacAddr no_dpp = add_agent("02:00:00:00:00:04", false);
    const sMacAddr gone   = add_agent("02:00:00:00:00:05", true, false);
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    // EasyMesh v6.1 section 5.3.4: the Authentication Request goes to all Agents.
    ASSERT_EQ(2U, transport.calls);
    EXPECT_EQ(1U, sent_to(agent_mac));
    EXPECT_EQ(1U, sent_to(other));
    EXPECT_EQ(0U, sent_to(no_dpp));
    EXPECT_EQ(0U, sent_to(gone));
    expect_last_sent_auth_request();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    EXPECT_FALSE(protocol->session_state().proxy_agent_pinned);
}

TEST_F(DppProtocolTaskTest, AuthenticationResponseThroughAnotherAgentPinsIt)
{
    const sMacAddr other = add_agent("02:00:00:00:00:03");
    std::string key;
    ASSERT_TRUE(enrollee.init(key));
    insert_bootstrap(false, key);
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(2U, transport.calls);

    // The Enrollee answers through the second Agent, not the chirp Agent.
    std::vector<uint8_t> response;
    ASSERT_TRUE(
        enrollee.respond(last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE), response));
    add_proxied(k_auth_response, false, response, 2, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch_from(other, true);
    ASSERT_EQ(4U, transport.calls); // Ack + Authentication Confirm
    EXPECT_EQ(other, transport.destination);
    const auto &state = protocol->session_state();
    EXPECT_EQ(other, state.proxy_agent);
    EXPECT_TRUE(state.proxy_agent_pinned);
    EXPECT_TRUE(state.authentication_confirm_sent);

    // From now on only that Proxy Agent is used: the chirp Agent is acked but rejected.
    add_proxied(k_gas_frame, true, gas_request({}, 0x21), 3, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(false);
    EXPECT_EQ(5U, transport.calls); // Ack only
    EXPECT_EQ(agent_mac, transport.destination);
    EXPECT_FALSE(state.configuration_request_received);
}

TEST_F(DppProtocolTaskTest, InvalidChirpDoesNotStartAuthentication)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp(false);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(0U, transport.calls);
    EXPECT_EQ(beerocks::net::network_utils::ZERO_MAC, protocol->session_state().proxy_agent);
}

TEST_F(DppProtocolTaskTest, CompletedBootstrapChirpDoesNotRestartAuthentication)
{
    insert_bootstrap(true);
    ASSERT_FALSE(HasFatalFailure());
    // The URI M: address must still be connected. An absent/disconnected enrollee
    // is intentionally allowed to onboard again even when this URI completed before.
    auto station = database->add_station(agent_mac, agent_mac);
    ASSERT_NE(nullptr, station);
    station->state = beerocks::STATE_CONNECTED;
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(0U, transport.calls);
    EXPECT_TRUE(database->get_dpp_bootstrap_info("protocol-test")->onboarded);
    EXPECT_EQ(beerocks::net::network_utils::ZERO_MAC, protocol->session_state().proxy_agent);
}

TEST_F(DppProtocolTaskTest, CompletedBootstrapChirpRestartsAuthenticationForAbsentEnrollee)
{
    insert_bootstrap(true);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_FALSE(database->has_station(agent_mac));
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    EXPECT_FALSE(database->get_dpp_bootstrap_info("protocol-test")->onboarded);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(MessageType::PROXIED_ENCAP_DPP_MESSAGE, rx.getMessageType());
    auto encap = rx.getClass<wfa_map::tlv1905EncapDpp>();
    ASSERT_NE(nullptr, encap);
    EXPECT_EQ(wfa_map::tlv1905EncapDpp::DPP_AUTHENTICATION_REQUEST, encap->frame_type());
}

TEST_F(DppProtocolTaskTest, CompletedBootstrapChirpRestartsAuthenticationForDisconnectedEnrollee)
{
    insert_bootstrap(true);
    ASSERT_FALSE(HasFatalFailure());
    auto station = database->add_station(agent_mac, agent_mac);
    ASSERT_NE(nullptr, station);
    station->state = beerocks::STATE_DISCONNECTED;
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    EXPECT_FALSE(database->get_dpp_bootstrap_info("protocol-test")->onboarded);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(MessageType::PROXIED_ENCAP_DPP_MESSAGE, rx.getMessageType());
    auto encap = rx.getClass<wfa_map::tlv1905EncapDpp>();
    ASSERT_NE(nullptr, encap);
    EXPECT_EQ(wfa_map::tlv1905EncapDpp::DPP_AUTHENTICATION_REQUEST, encap->frame_type());
}

TEST_F(DppProtocolTaskTest, DirectSessionRejectsMissingDppTlv)
{
    ASSERT_TRUE(protocol->set_direct_encap_onboarding_agent(agent_mac));
    ASSERT_TRUE(incoming.create(1, MessageType::DIRECT_ENCAP_DPP_MESSAGE));
    dispatch(false);
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, DirectSessionRejectsProxiedTraffic)
{
    ASSERT_TRUE(protocol->set_direct_encap_onboarding_agent(agent_mac));
    ASSERT_TRUE(incoming.create(1, MessageType::PROXIED_ENCAP_DPP_MESSAGE));
    dispatch(false);
    EXPECT_TRUE(protocol->session_state().use_direct_encap);
    EXPECT_EQ(agent_mac, protocol->session_state().proxy_agent);
    EXPECT_FALSE(protocol->session_state().authentication_confirm_sent);
    EXPECT_FALSE(protocol->session_state().configuration_request_received);
    // Rejection prevents DPP processing, not the required 1905 acknowledgement.
    ASSERT_EQ(1U, transport.calls);
    EXPECT_EQ(agent_mac, transport.destination);
    ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
    ASSERT_TRUE(rx.parse());
    EXPECT_EQ(MessageType::ACK_MESSAGE, rx.getMessageType());
    EXPECT_EQ(1U, rx.getMessageId());
}

TEST_F(DppProtocolTaskTest, ConfigurationRequiresAgentAndObjects)
{
    EXPECT_FALSE(protocol->send_dpp_configuration_response({"{}"}));
    ASSERT_TRUE(protocol->set_direct_encap_onboarding_agent(agent_mac));
    EXPECT_FALSE(protocol->send_dpp_configuration_response({}));
    EXPECT_FALSE(protocol->send_dpp_configuration_response({"{}"}));
    EXPECT_FALSE(protocol->session_state().configuration_response_sent);
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, DirectSessionNeverRequestsConnectionStatus)
{
    // EasyMesh 5.3.5: no Connection Status Result over Ethernet, even if requested by the caller.
    std::string key;
    ASSERT_TRUE(enrollee.init(key));
    insert_bootstrap(false, key);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(protocol->start_direct_encap_onboarding(agent_mac));
    std::vector<uint8_t> response;
    ASSERT_TRUE(enrollee.respond(last_sent_frame(MessageType::DIRECT_ENCAP_DPP_MESSAGE), response));
    add_direct(response, 2);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_TRUE(protocol->session_state().authentication_confirm_sent);

    std::vector<uint8_t> request;
    ASSERT_TRUE(enrollee.configuration_request(request));
    protocol->set_pending_configuration_objects({k_config_object}, true);
    add_direct(request, 3);
    ASSERT_FALSE(HasFatalFailure());
    const auto calls = transport.calls;
    dispatch(true);
    ASSERT_EQ(calls + 1, transport.calls); // Configuration Response, no 1905 Ack
    EXPECT_TRUE(protocol->session_state().configuration_response_sent);

    std::string object;
    bool conn_status = true;
    ASSERT_TRUE(enrollee.configuration_response(
        last_sent_frame(MessageType::DIRECT_ENCAP_DPP_MESSAGE), object, conn_status));
    EXPECT_EQ(k_config_object, object);
    EXPECT_FALSE(conn_status);
}
TEST_F(DppProtocolTaskTest, ResetClearsSelectedAgentAndStagedConfiguration)
{
    ASSERT_TRUE(protocol->set_direct_encap_onboarding_agent(agent_mac));
    protocol->set_pending_configuration_objects({"{\"test\":1}"}, true);
    ASSERT_EQ(1U, protocol->session_state().pending_configuration_objects.size());
    ASSERT_TRUE(protocol->session_state().pending_send_conn_status);
    protocol->reset_session();
    const auto &state = protocol->session_state();
    EXPECT_FALSE(state.use_direct_encap);
    EXPECT_EQ(beerocks::net::network_utils::ZERO_MAC, state.proxy_agent);
    EXPECT_FALSE(state.last_chirp_enrollee_valid);
    EXPECT_FALSE(state.authentication_confirm_sent);
    EXPECT_FALSE(state.configuration_request_received);
    EXPECT_FALSE(state.configuration_response_sent);
    EXPECT_FALSE(state.configuration_result_received);
    EXPECT_FALSE(state.connection_status_result_received);
    EXPECT_TRUE(state.pending_configuration_objects.empty());
    EXPECT_FALSE(state.pending_send_conn_status);
    EXPECT_TRUE(state.configuration_request_json.empty());
    EXPECT_TRUE(state.requested_net_role.empty());
    EXPECT_FALSE(protocol->send_dpp_authentication_request());
    EXPECT_EQ(0U, transport.calls);
}

TEST_F(DppProtocolTaskTest, ResetAfterProxiedAuthenticationRequestClearsChirpHashOnAgents)
{
    const sMacAddr other = add_agent("02:00:00:00:00:03");
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(2U, transport.calls);

    // EasyMesh v6.1 section 5.3.4: Hash Validity=0 tells the Agents to stop comparing the hash
    // and drop the stored Authentication Request.
    protocol->reset_session();
    ASSERT_EQ(4U, transport.calls);
    EXPECT_EQ(2U, sent_to(agent_mac));
    EXPECT_EQ(2U, sent_to(other));
    ieee1905_1::CmduMessageRx rx(transport.wire.data(), transport.wire.size());
    ASSERT_TRUE(rx.parse());
    ASSERT_EQ(MessageType::CHIRP_NOTIFICATION_MESSAGE, rx.getMessageType());
    auto chirp = rx.getClass<wfa_map::tlvDppChirpValue>();
    ASSERT_NE(nullptr, chirp);
    EXPECT_FALSE(chirp->flags().hash_validity);
    ASSERT_TRUE(chirp->flags().enrollee_mac_address_present);
    ASSERT_NE(nullptr, chirp->dest_sta_mac());
    EXPECT_EQ(agent_mac, *chirp->dest_sta_mac());
    const auto *info = database->get_dpp_bootstrap_info("protocol-test");
    ASSERT_NE(nullptr, info);
    ASSERT_NE(nullptr, chirp->hash());
    EXPECT_EQ(std::vector<uint8_t>(info->chirp_hash.begin(), info->chirp_hash.end()),
              std::vector<uint8_t>(chirp->hash(), chirp->hash() + chirp->hash_length()));

    // Nothing outstanding any more: a second reset sends nothing.
    protocol->reset_session();
    EXPECT_EQ(4U, transport.calls);
}

// ---- handle_cmdu_1905_proxied_encap_dpp: success paths ----

TEST_F(DppProtocolTaskTest, ProxiedSessionCompletesAuthenticationConfigurationAndResults)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    std::vector<uint8_t> gas, gas_response;
    configure_proxied(gas, gas_response);
    ASSERT_FALSE(HasFatalFailure());
    const auto &state = protocol->session_state();
    EXPECT_TRUE(state.configuration_request_received);
    EXPECT_EQ("mapAgent", state.requested_net_role);
    EXPECT_TRUE(state.configuration_response_sent);
    EXPECT_TRUE(state.pending_configuration_objects.empty());
    ASSERT_GT(gas_response.size(), 18U);
    EXPECT_EQ(0x0B, gas_response[0]); // GAS Initial Response
    EXPECT_EQ(0x21, gas_response[1]); // Dialog Token echoed
    std::string object;
    bool conn_status = true;
    ASSERT_TRUE(enrollee.configuration_response(
        std::vector<uint8_t>(gas_response.begin() + 18, gas_response.end()), object, conn_status));
    EXPECT_EQ(k_config_object, object);
    EXPECT_FALSE(conn_status); // sendConnStatus is never requested on proxied sessions

    // Retransmitted GAS Configuration Request: the cached response is replayed unchanged.
    add_proxied(k_gas_frame, true, gas, 5, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    auto calls = transport.calls;
    dispatch(true);
    ASSERT_EQ(calls + 2, transport.calls);
    EXPECT_EQ(gas_response, last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE));

    std::vector<uint8_t> frame;
    ASSERT_TRUE(enrollee.configuration_result(dpp::k_dpp_status_ok, frame));
    add_proxied(dpp::k_dpp_configuration_result, false, frame, 6, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    calls = transport.calls;
    dispatch(true);
    EXPECT_EQ(calls + 1, transport.calls); // Ack only
    EXPECT_TRUE(state.configuration_result_received);
    EXPECT_EQ(dpp::k_dpp_status_ok, state.configuration_result_status);
    const auto *info = database->get_dpp_bootstrap_info("protocol-test");
    ASSERT_NE(nullptr, info);
    EXPECT_TRUE(info->onboarded);
    EXPECT_EQ(agent_mac, info->onboarded_enrollee);

    ASSERT_TRUE(enrollee.connection_status_result(0, frame));
    add_proxied(dpp::k_dpp_connection_status_result, false, frame, 7, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_TRUE(state.connection_status_result_received);
    EXPECT_EQ(0, state.connection_status_result);
}

TEST_F(DppProtocolTaskTest, ProxiedDuplicateAuthenticationResponseIsAckedAndIgnored)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    // A Response that differs from the accepted one is not a retransmission: after success
    // it hits the "already complete" path (checked before the frame is parsed).
    const std::vector<uint8_t> response{0x04, 0x09, 0x50, 0x6f,
                                        0x9a, 0x1a, 0x01, dpp::k_dpp_authentication_response};
    add_proxied(k_auth_response, false, response, 3, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(4U, transport.calls); // Ack only, no second Confirm
    EXPECT_TRUE(protocol->session_state().authentication_confirm_sent);
}

TEST_F(DppProtocolTaskTest, ProxiedRetransmittedAuthenticationResponseReplaysConfirm)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    // The Enrollee missed the Confirm and retransmits the identical Response.
    add_proxied(k_auth_response, false, auth_response, 3, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(5U, transport.calls); // Ack + replayed Confirm
    EXPECT_EQ(auth_confirm, last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE));

    // A Configuration Request proves the Confirm arrived: later duplicates are only acked.
    std::vector<uint8_t> gas, gas_response;
    configure_proxied(gas, gas_response);
    ASSERT_FALSE(HasFatalFailure());
    add_proxied(k_auth_response, false, auth_response, 5, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    const auto calls = transport.calls;
    dispatch(true);
    EXPECT_EQ(calls + 1, transport.calls);
}

TEST_F(DppProtocolTaskTest, ProxiedSessionWithoutAnyEnrolleeMacCompletesAuthentication)
{
    // URI without M:, chirp and uplink without Enrollee MAC (TCP relay has no SA):
    // the session continues with an unknown Enrollee instead of rejecting the Response.
    std::string key;
    ASSERT_TRUE(enrollee.init(key));
    insert_bootstrap(false, key, false);
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    EXPECT_FALSE(last_sent_enrollee_mac_present());
    std::vector<uint8_t> response;
    ASSERT_TRUE(
        enrollee.respond(last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE), response));
    add_proxied(k_auth_response, false, response, 2, nullptr);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(3U, transport.calls); // 1905 Ack + Authentication Confirm
    EXPECT_TRUE(protocol->session_state().authentication_confirm_sent);
    EXPECT_FALSE(last_sent_enrollee_mac_present());
    const auto confirm = last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE);
    ASSERT_GT(confirm.size(), dpp::k_dpp_public_action_attrs_offset);
    EXPECT_EQ(dpp::k_dpp_authentication_confirm,
              confirm[dpp::k_dpp_public_action_attrs_offset - 1]);

    // A retransmission that reveals the Enrollee MAC replays the Confirm to that MAC.
    add_proxied(k_auth_response, false, response, 3, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(5U, transport.calls); // 1905 Ack + replayed Confirm
    EXPECT_TRUE(last_sent_enrollee_mac_present());
    EXPECT_EQ(confirm, last_sent_frame(MessageType::PROXIED_ENCAP_DPP_MESSAGE));
    EXPECT_TRUE(agent_mac == protocol->session_state().auth_confirm_dest);
}

TEST_F(DppProtocolTaskTest, ProxiedUplinkWithoutEnrolleeMacAndSessionIsRejected)
{
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    const std::vector<uint8_t> response{0x04, 0x09, 0x50, 0x6f,
                                        0x9a, 0x1a, 0x01, dpp::k_dpp_authentication_response};
    add_proxied(k_auth_response, false, response, 2, nullptr);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(false);
}

TEST_F(DppProtocolTaskTest, ProxiedFailureStatusResultsAreHandledWithoutOnboarding)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    std::vector<uint8_t> gas, gas_response;
    configure_proxied(gas, gas_response);
    ASSERT_FALSE(HasFatalFailure());

    std::vector<uint8_t> frame;
    ASSERT_TRUE(enrollee.configuration_result(1, frame));
    add_proxied(dpp::k_dpp_configuration_result, false, frame, 6, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_TRUE(protocol->session_state().configuration_result_received);
    EXPECT_EQ(1, protocol->session_state().configuration_result_status);
    EXPECT_FALSE(database->get_dpp_bootstrap_info("protocol-test")->onboarded);

    ASSERT_TRUE(enrollee.connection_status_result(3, frame));
    add_proxied(dpp::k_dpp_connection_status_result, false, frame, 7, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_TRUE(protocol->session_state().connection_status_result_received);
    EXPECT_EQ(3, protocol->session_state().connection_status_result);
}

TEST_F(DppProtocolTaskTest, ProxiedOwnDownlinkEchoIsNeitherAckedNorProcessed)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    const std::vector<uint8_t> echo{0x04, 0x09, 0x50, 0x6f,
                                    0x9a, 0x1a, 0x01, dpp::k_dpp_authentication_confirm};
    add_proxied(dpp::k_dpp_authentication_confirm, false, echo, 9, &agent_mac);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(3U, transport.calls);
}

TEST_F(DppProtocolTaskTest, ProxiedFrameForAnotherEnrolleeIsAckedAndRejected)
{
    authenticate_proxied();
    ASSERT_FALSE(HasFatalFailure());
    const sMacAddr other = tlvf::mac_from_string("02:00:00:00:00:77");
    std::vector<uint8_t> frame;
    ASSERT_TRUE(enrollee.configuration_result(dpp::k_dpp_status_ok, frame));
    add_proxied(dpp::k_dpp_configuration_result, false, frame, 6, &other);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(false);
    EXPECT_EQ(4U, transport.calls); // the 1905 Ack is still sent
    EXPECT_FALSE(protocol->session_state().configuration_result_received);
}

// ---- handle_cmdu_1905_direct_encap_dpp ----
// Direct Encap (logical Ethernet) onboarding has no production trigger in FEAT-68 Phase 1, so
// only its rejection paths are reachable; Direct Encap success paths are covered in a later FEAT.

TEST_F(DppProtocolTaskTest, UnsolicitedDirectEncapIsRejectedWithoutReply)
{
    // Proxied (chirp) session in progress: Direct Encap traffic must not be processed or acked.
    insert_bootstrap();
    ASSERT_FALSE(HasFatalFailure());
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);

    const std::vector<uint8_t> response{0x04, 0x09, 0x50, 0x6f,
                                        0x9a, 0x1a, 0x01, dpp::k_dpp_authentication_response};
    add_direct(response, 2);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(false);
    EXPECT_EQ(1U, transport.calls);
    EXPECT_FALSE(protocol->session_state().use_direct_encap);
    EXPECT_FALSE(protocol->session_state().authentication_confirm_sent);

    // No session at all: rejected the same way.
    protocol->reset_session();
    ASSERT_EQ(2U, transport.calls); // Chirp Notification with Hash Validity=0
    add_direct(response, 3);
    ASSERT_FALSE(HasFatalFailure());
    dispatch(false);
    EXPECT_EQ(2U, transport.calls);
}

// No Enrollee MAC known (no URI M:, no chirp MAC): a chirp right after the Configuration Result
// is ignored, but only for a limited time.
TEST_F(DppProtocolTaskTest, OnboardedBootstrapWithoutMacIgnoredWithinWindow)
{
    insert_bootstrap(true, {}, false);
    ASSERT_FALSE(HasFatalFailure());
    database->get_dpp_bootstrap_info("protocol-test")->onboarded_time =
        std::chrono::steady_clock::now();
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    EXPECT_EQ(0U, transport.calls);
    EXPECT_TRUE(database->get_dpp_bootstrap_info("protocol-test")->onboarded);
}

TEST_F(DppProtocolTaskTest, OnboardedBootstrapWithoutMacOnboardsAgainAfterWindow)
{
    insert_bootstrap(true, {}, false);
    ASSERT_FALSE(HasFatalFailure());
    database->get_dpp_bootstrap_info("protocol-test")->onboarded_time =
        std::chrono::steady_clock::now() - std::chrono::minutes(10);
    add_chirp();
    ASSERT_FALSE(HasFatalFailure());
    dispatch(true);
    ASSERT_EQ(1U, transport.calls);
    EXPECT_FALSE(database->get_dpp_bootstrap_info("protocol-test")->onboarded);
}

// namespace
} // namespace
