/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _CONTROLLER_DPP_PROTOCOL_H_
#define _CONTROLLER_DPP_PROTOCOL_H_

#include <mapf/common/ec_key.h>
#include <openssl/evp.h>

#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace son {
namespace controller_dpp {

/** @brief OpenSSL key type used for DPP keys. */
using DppKey = EVP_PKEY;

/** @brief Owning pointer to an OpenSSL key, freed with EVP_PKEY_free(). */
using DppKeyPtr = mapf::crypto::EvpPkeyPtr;

/**
 * @brief Optional fields for build_dpp_configuration_object().
 *
 * The defaults give a "dpp" AKM Configuration Object with "discovery" and without
 * "netRole". psk_hex takes precedence over passphrase.
 */
struct DppConfigurationObjectOptions {
    std::string akm        = "dpp";
    bool include_discovery = true;
    bool include_net_role  = false;
    std::string net_role;
    // Empty = derive from netRole prefix (map* → "map", else "infra").
    std::string wifi_tech;
    bool include_df_counter_threshold = false;
    uint16_t df_counter_threshold     = 0;
    std::string passphrase;
    std::string psk_hex;
    std::string security_ies_hex;
    bool ssid_advertisement_valid = false;
    bool ssid_advertisement       = true;
};

/**
 * @brief Parse a hex DER EC private key (SEC1 ECPrivateKey).
 *
 * @param[in] hex Private key as hex DER, e.g. from encode_ec_private_key_hex().
 * @param[out] out Parsed key pair; not modified on failure.
 * @return true on success, false if @a hex is not valid hex or not an EC private key.
 */
bool parse_ec_private_key_hex(const std::string &hex, DppKeyPtr &out);

/**
 * @brief Encode an EC private key as hex DER (SEC1 ECPrivateKey).
 *
 * Inverse of parse_ec_private_key_hex(). The temporary DER buffer is cleansed.
 *
 * @param[in] key EC key pair.
 * @param[out] out_hex Private key as hex DER; cleared on entry.
 * @return true on success, false if @a key is nullptr, not EC or encoding fails.
 */
bool encode_ec_private_key_hex(DppKey *key, std::string &out_hex);

/**
 * @brief Build and sign a DPP Connector for a netAccessKey.
 *
 * The payload is {"groups":[{"groupId","netRole"}],"netAccessKey":<JWK>,"version":3},
 * plus "expiry" when @a expiry is not 0. The header is {"typ":"dppCon","alg","kid"}.
 *
 * @param[in] csign_key C-sign private key.
 * @param[in] netaccess_key_hex netAccessKey private key as hex DER; must not be empty.
 * @param[in] net_role netRole to write; not validated.
 * @param[in] group_id groupId to write; "*" if empty.
 * @param[in] expiry Expiry in epoch seconds, or 0 for no expiry.
 * @param[out] connector JWS Connector; cleared on entry.
 * @param[in,out] csign_pub_hex C-sign public key as hex DER; computed from @a csign_key if
 * empty.
 * @param[in,out] netaccess_pub_hex netAccessKey public key as hex DER; derived from
 * @a netaccess_key_hex if empty.
 * @param[out] error Error text; cleared on entry.
 * @return true on success, false otherwise.
 */
bool build_signed_connector(DppKey *csign_key, const std::string &netaccess_key_hex,
                            const std::string &net_role, const std::string &group_id,
                            uint32_t expiry, std::string &connector, std::string &csign_pub_hex,
                            std::string &netaccess_pub_hex, std::string &error);

/**
 * @brief Build a signed DPP Configuration Object with default options.
 *
 * Same as the overload taking DppConfigurationObjectOptions, with default options.
 *
 * @param[in] csign_key C-sign private key.
 * @param[in] pp_key_hex Privacy protection private key as hex DER; empty to omit ppKey.
 * @param[in] connector_payload_json Connector payload JSON to sign.
 * @param[in] ssid_hex SSID as hex, written to "discovery".
 * @param[in] expected_net_role Required Connector netRole, or empty to skip the check.
 * @param[in] expected_group_id Required Connector groupId, or empty to skip the check.
 * @param[out] config_object_json Configuration Object JSON; cleared on entry.
 * @param[out] error Error text; cleared on entry.
 * @return true on success, false on invalid input or a netRole/groupId mismatch.
 */
bool build_dpp_configuration_object(DppKey *csign_key, const std::string &pp_key_hex,
                                    const std::string &connector_payload_json,
                                    const std::string &ssid_hex,
                                    const std::string &expected_net_role,
                                    const std::string &expected_group_id,
                                    std::string &config_object_json, std::string &error);

/**
 * @brief Build a signed DPP Configuration Object (JSON) for an Enrollee.
 *
 * Checks the Connector payload against @a expected_net_role and @a expected_group_id and
 * signs it. Writes "wi-fi_tech" (options.wifi_tech, else "map" for map* netRoles and "infra"
 * otherwise), optional "netRole", "dfCounterThreshold" and "discovery", and "cred" with akm,
 * signedConnector, csign, optional ppKey, psk_hex or pass, SecurityIEs and SSIDAdvertisement.
 *
 * @param[in] csign_key C-sign private key.
 * @param[in] pp_key_hex Privacy protection private key as hex DER; empty to omit ppKey.
 * @param[in] connector_payload_json Connector payload JSON to sign.
 * @param[in] ssid_hex SSID as hex; used only if options.include_discovery is set.
 * @param[in] expected_net_role Required Connector netRole, or empty to skip the check.
 * @param[in] expected_group_id Required Connector groupId, or empty to skip the check.
 * @param[in] options Optional fields (see DppConfigurationObjectOptions).
 * @param[out] config_object_json Configuration Object JSON; cleared on entry.
 * @param[out] error Error text; cleared on entry.
 * @return true on success, false on invalid input or a netRole/groupId mismatch.
 */
bool build_dpp_configuration_object(DppKey *csign_key, const std::string &pp_key_hex,
                                    const std::string &connector_payload_json,
                                    const std::string &ssid_hex,
                                    const std::string &expected_net_role,
                                    const std::string &expected_group_id,
                                    const DppConfigurationObjectOptions &options,
                                    std::string &config_object_json, std::string &error);

/**
 * @brief Controller-native DPP Configurator protocol session.
 *
 * This class implements the Controller side of the DPP Authentication and Configuration
 * exchanges with OpenSSL primitives and prplMesh common crypto helpers. It is not a wrapper
 * around hostapd's DPP implementation. hostapd remains on the Agent side for radio-facing
 * DPP frame TX/RX, GAS response transmission, and credential application.
 *
 * Call order: start(), handle_authentication_response(), unwrap_configuration_request() or
 * unwrap_gas_configuration_request(), build_connector_payload(),
 * build_configuration_response() or build_gas_configuration_response(),
 * unwrap_configuration_result() and, if requested, unwrap_connection_status_result().
 */
class DppConfiguratorSession {
public:
    DppConfiguratorSession() = default;
    /** @brief Irretrievably deletes every secret still held (see reset()). */
    ~DppConfiguratorSession();
    // Holds DPP key material; a copy would leave secrets behind.
    DppConfiguratorSession(const DppConfiguratorSession &) = delete;
    DppConfiguratorSession &operator=(const DppConfiguratorSession &) = delete;

    /**
     * @brief Abort the session and irretrievably delete every secret it
     * holds (protocol keys, M, N, k1, k2, bk, ke and nonces).
     */
    void reset();

    /**
     * @brief Start DPP Authentication as Initiator and build the Authentication Request.
     *
     * Resets the session, generates a per-session Initiator bootstrap key and protocol key,
     * derives k1 and wraps the I-nonce and I-capabilities (Configurator).
     *
     * @param[in] peer_bootstrap_public_key Enrollee bootstrap key, base64url DER
     * SubjectPublicKeyInfo.
     * @param[in] version DPP protocol version to offer; 0 selects the default version.
     * @param[out] auth_request_frame Authentication Request Public Action frame; cleared on
     * entry.
     * @param[out] error Error text; cleared on entry.
     * @return true on success, false otherwise (the session is left reset).
     */
    bool start(const std::string &peer_bootstrap_public_key, uint8_t version,
               std::vector<uint8_t> &auth_request_frame, std::string &error);

    /**
     * @brief Process the DPP Authentication Response and build the Authentication Confirm.
     *
     * Checks the status, bootstrap hashes, I-nonce, Enrollee role and R-auth, derives k2, bk
     * and ke, and lowers the protocol version to the Enrollee's if lower. M, N, k1, k2 and bk
     * are erased on every return (Wi-Fi Easy Connect v3.0 section 6.3.4), and ke on failure.
     * A second Response after success is rejected.
     *
     * @param[in] frame Authentication Response Public Action frame.
     * @param[out] auth_confirm_frame Authentication Confirm frame; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @return true if the Enrollee is authenticated, false otherwise.
     */
    bool handle_authentication_response(const std::vector<uint8_t> &frame,
                                        std::vector<uint8_t> &auth_confirm_frame,
                                        std::string &error);

    /**
     * @brief Decrypt a DPP Configuration Request and read its netRole.
     *
     * @a frame may be a DPP Public Action frame or a bare attribute list (GAS query). The
     * E-nonce is stored for the Configuration Response. Requires successful authentication.
     *
     * @param[in] frame Configuration Request frame or attributes.
     * @param[out] request_object_json Config Request Object JSON; cleared on entry.
     * @param[out] net_role Normalized netRole of the request; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @return true on success, false without authentication or if the request is invalid.
     */
    bool unwrap_configuration_request(const std::vector<uint8_t> &frame,
                                      std::string &request_object_json, std::string &net_role,
                                      std::string &error);

    /**
     * @brief Build the unsigned Connector payload JSON for the authenticated Enrollee.
     *
     * The netAccessKey is the Enrollee protocol key.
     *
     * @param[in] net_role netRole to write.
     * @param[in] group_id groupId to write; "*" if empty.
     * @param[in] expiry Expiry in epoch seconds, or 0 for no expiry.
     * @param[out] payload_json Connector payload JSON; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @return true on success, false before successful authentication or if encoding fails.
     */
    bool build_connector_payload(const std::string &net_role, const std::string &group_id,
                                 uint32_t expiry, std::string &payload_json,
                                 std::string &error) const;

    /**
     * @brief Build the DPP Configuration Response attributes for one Configuration Object.
     *
     * Same as the overload taking a list, with one object.
     *
     * @param[in] config_object_json Configuration Object JSON; must not be empty.
     * @param[out] response_frame Response attributes; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @param[in] send_conn_status Ask the Enrollee for a Connection Status Result.
     * @return true on success, false otherwise.
     */
    bool build_configuration_response(const std::string &config_object_json,
                                      std::vector<uint8_t> &response_frame, std::string &error,
                                      bool send_conn_status = false);

    /**
     * @brief Build the DPP Configuration Response attributes.
     *
     * Output is a Status (OK) attribute followed by Wrapped Data with the E-nonce, one Config
     * Object per entry and, if requested, Send Conn Status. It has no Public Action or GAS
     * header (see build_gas_configuration_response()).
     *
     * @param[in] config_object_jsons Configuration Object JSON strings; none may be empty.
     * @param[out] response_frame Response attributes; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @param[in] send_conn_status Ask the Enrollee for a Connection Status Result.
     * @return true on success, false without a processed Configuration Request or if
     * @a config_object_jsons is empty or has an empty entry.
     */
    bool build_configuration_response(const std::vector<std::string> &config_object_jsons,
                                      std::vector<uint8_t> &response_frame, std::string &error,
                                      bool send_conn_status = false);

    /**
     * @brief Decrypt a DPP Configuration Result and return its status.
     *
     * @param[in] frame Configuration Result Public Action frame.
     * @param[out] status DPP status sent by the Enrollee (0 is STATUS_OK); 0 on failure.
     * @param[out] error Error text; cleared on entry.
     * @return true if the frame was decrypted and its E-nonce matches, false otherwise.
     */
    bool unwrap_configuration_result(const std::vector<uint8_t> &frame, uint8_t &status,
                                     std::string &error);

    /**
     * @brief Decrypt a DPP Connection Status Result and return its result code.
     *
     * @param[in] frame Connection Status Result Public Action frame.
     * @param[out] result "result" value of the Connection Status object; 0 on failure.
     * @param[out] error Error text; cleared on entry.
     * @return true if the frame was decrypted, its E-nonce matches and "result" is in 0..255,
     * false otherwise.
     */
    bool unwrap_connection_status_result(const std::vector<uint8_t> &frame, uint8_t &result,
                                         std::string &error);

    /**
     * @brief Configuration Request helper for Proxied Encap GAS frames.
     *
     * Strips the GAS Initial Request framing, keeps the GAS dialog token for the response,
     * then calls unwrap_configuration_request().
     *
     * @param[in] gas_encap GAS Initial Request frame from the Proxied Encap DPP message.
     * @param[out] request_object_json Config Request Object JSON; cleared on entry.
     * @param[out] net_role Normalized netRole of the request; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @return true on success, false if the GAS framing or the request is invalid.
     */
    bool unwrap_gas_configuration_request(const std::vector<uint8_t> &gas_encap,
                                          std::string &request_object_json, std::string &net_role,
                                          std::string &error);

    /**
     * @brief Configuration Response helper for Proxied Encap GAS frames.
     *
     * Calls build_configuration_response(), then wraps the result in a GAS Initial Response
     * with the dialog token from unwrap_gas_configuration_request().
     *
     * @param[in] config_object_jsons Configuration Object JSON strings; none may be empty.
     * @param[out] gas_encap GAS Initial Response frame; cleared on entry.
     * @param[out] error Error text; cleared on entry.
     * @param[in] send_conn_status Ask the Enrollee for a Connection Status Result.
     * @return true on success, false if build_configuration_response() fails.
     */
    bool build_gas_configuration_response(const std::vector<std::string> &config_object_jsons,
                                          std::vector<uint8_t> &gas_encap, std::string &error,
                                          bool send_conn_status = false);

    /**
     * @brief Check whether start() has built an Authentication Request.
     *
     * @return true after a successful start(), until reset().
     */
    bool authentication_started() const { return m_authentication_started; }

    /**
     * @brief Check whether DPP Authentication has completed.
     *
     * @return true after a successful handle_authentication_response(), until reset().
     */
    bool authentication_success() const { return m_authentication_success; }

    /**
     * @brief Check whether the session can still accept a DPP Authentication Response.
     *
     * Stays true after a Response that did not answer this Request (stray, late or forged)
     * was rejected, so the caller can wait for the Enrollee's real Response.
     *
     * @return true after start() until a Response answering the Request has been processed.
     */
    bool awaiting_authentication_response() const
    {
        return m_authentication_started && !m_authentication_success && !m_k1.empty() &&
               !m_mx.empty();
    }

    /**
     * @brief Check whether M, N, k1, k2 or bk are held.
     *
     * Set by start(); erased once a DPP Authentication Response answering the Request has
     * been processed, whatever the outcome (Wi-Fi Easy Connect v3.0 section 6.3.4).
     *
     * @return true if any of these secrets is held, false otherwise.
     */
    bool has_authentication_intermediates() const;

    /**
     * @brief Check whether the session key ke is held.
     *
     * @return true after successful authentication, until reset().
     */
    bool has_session_key() const { return !m_ke.empty(); }

private:
    /** @brief Securely erase M, N, k1, k2 and bk. */
    void erase_authentication_intermediates();

    DppKeyPtr m_peer_bootstrap_key;
    DppKeyPtr m_own_bootstrap_key;
    DppKeyPtr m_own_protocol_key;
    DppKeyPtr m_peer_protocol_key;
    std::vector<uint8_t> m_peer_bootstrap_hash;
    std::vector<uint8_t> m_own_bootstrap_hash;
    std::vector<uint8_t> m_i_nonce;
    std::vector<uint8_t> m_r_nonce;
    std::vector<uint8_t> m_e_nonce;
    std::vector<uint8_t> m_mx;
    std::vector<uint8_t> m_nx;
    std::vector<uint8_t> m_k1;
    std::vector<uint8_t> m_k2;
    std::vector<uint8_t> m_bk;
    std::vector<uint8_t> m_ke;
    const EVP_MD *m_md            = nullptr;
    int m_curve_nid               = 0;
    size_t m_hash_len             = 0;
    size_t m_nonce_len            = 0;
    size_t m_coord_len            = 0;
    uint8_t m_version             = 2;
    bool m_authentication_started = false;
    bool m_authentication_success = false;
    uint8_t m_gas_dialog_token    = 0;
};

/**
 * @brief Verify a signed DPP Connector and return its groupId, netRole and expiry.
 *
 * Checks typ ("dppCon" if present), alg and kid against @a csign_key, the signature, the
 * payload, the netRole and the expiry time.
 *
 * @param[in] connector JWS Connector.
 * @param[in] csign_key C-sign public key.
 * @param[out] group_id Connector groupId; cleared on entry.
 * @param[out] net_role Normalized Connector netRole; cleared on entry.
 * @param[out] expiry Expiry in epoch seconds, or 0 if none; 0 on entry.
 * @param[out] error Error text; cleared on entry.
 * @return true if the Connector is valid and not expired, false otherwise.
 */
bool validate_signed_connector(const std::string &connector, DppKey *csign_key,
                               std::string &group_id, std::string &net_role, std::time_t &expiry,
                               std::string &error);

/**
 * @brief Collect netRoles and backhaul STA details from Config Request Objects.
 *
 * @a json_blob may be one object or an array. netRoles are read from each object and its
 * bSTAList entries; an object with netRole "mapBackhaulSta" is also read as a bSTA entry.
 *
 * @param[in] json_blob Config Request Object JSON; may be empty.
 * @param[out] net_roles Sorted, unique netRoles as sent (not normalized); cleared on entry.
 * @param[out] backhaul_akm First bSTA "akm" value; may be nullptr.
 * @param[out] bsta_max_links Set if a bSTA has bSTA_Maximum_Links > 0; may be nullptr.
 * @param[out] bsta_ruids RUIDs from bSTA RadioList entries; may be nullptr.
 * @return true on success or empty input, false if @a json_blob is not valid JSON.
 */
bool parse_dpp_config_request_objects(const std::string &json_blob,
                                      std::vector<std::string> &net_roles,
                                      std::string *backhaul_akm, bool *bsta_max_links,
                                      std::unordered_set<std::string> *bsta_ruids);

/**
 * @brief Find the attributes of a DPP Public Action frame and read its frame type.
 *
 * Accepts frames starting at Category, at Action or at the OUI. The crypto suite and frame
 * type are not checked (see split_dpp_public_action_frame()).
 *
 * @param[in] frame Frame bytes.
 * @param[in] len Length of @a frame in bytes.
 * @param[out] frame_type DPP frame type.
 * @param[out] attrs_offset Offset of the first attribute in @a frame.
 * @return true if the WFA DPP OUI and OUI type were found, false otherwise.
 */
bool find_dpp_public_action_attributes(const uint8_t *frame, size_t len, uint8_t &frame_type,
                                       size_t &attrs_offset);

/**
 * @brief Read the Connector attribute (0x100d) from a DPP Public Action frame.
 *
 * The Connector is returned as is; its signature is not verified.
 *
 * @param[in] frame DPP Public Action frame.
 * @param[out] frame_type DPP frame type.
 * @param[out] connector Connector string; cleared on entry.
 * @return true if @a frame is a DPP frame with a Connector attribute, false otherwise.
 */
bool extract_dpp_connector_from_frame(const std::vector<uint8_t> &frame, uint8_t &frame_type,
                                      std::string &connector);

/**
 * @brief Check a Connector's netRole without verifying its signature.
 *
 * @param[in] connector JWS Connector.
 * @param[in] expected_role netRole to compare with (case-insensitive).
 * @return true if the Connector's netRole matches @a expected_role, false otherwise.
 */
bool connector_has_netrole(const std::string &connector, const std::string &expected_role);

} // namespace controller_dpp
} // namespace son

#endif // _CONTROLLER_DPP_PROTOCOL_H_
