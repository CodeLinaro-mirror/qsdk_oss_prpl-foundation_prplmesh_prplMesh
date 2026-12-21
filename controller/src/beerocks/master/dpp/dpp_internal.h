/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _CONTROLLER_DPP_INTERNAL_H_
#define _CONTROLLER_DPP_INTERNAL_H_

#include "controller_dpp_protocol.h"

#include <json-c/json.h>
#include <openssl/evp.h>

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

namespace son {
namespace controller_dpp {

/**
 * @brief Fields parsed from a DPP Connector payload.
 *
 * Filled by parse_dpp_connector_payload(). group_id and net_role come from the first valid
 * "groups" entry. netaccess_jwk_der_hex is the netAccessKey JWK as hex DER
 * SubjectPublicKeyInfo. expiry is the "expiry" time in epoch seconds (0 means no expiry).
 */
struct DppConnectorPayload {
    std::string group_id;
    std::string net_role;
    std::string netaccess_jwk_der_hex;
    std::time_t expiry = 0;
};

constexpr uint8_t k_dpp_public_action_category   = 0x04;
constexpr uint8_t k_dpp_public_action_vendor     = 0x09;
constexpr uint8_t k_dpp_oui[]                    = {0x50, 0x6f, 0x9a};
constexpr uint8_t k_dpp_oui_type                 = 0x1a;
constexpr uint8_t k_dpp_crypto_suite             = 1;
constexpr uint8_t k_dpp_authentication_request   = 0;
constexpr uint8_t k_dpp_authentication_response  = 1;
constexpr uint8_t k_dpp_authentication_confirm   = 2;
constexpr uint8_t k_dpp_status_ok                = 0;
constexpr uint8_t k_dpp_capab_enrollee           = 0x01;
constexpr uint8_t k_dpp_capab_configurator       = 0x02;
constexpr uint8_t k_dpp_role_mask                = k_dpp_capab_enrollee | k_dpp_capab_configurator;
constexpr uint8_t k_dpp_default_version          = 2;
constexpr uint16_t k_dpp_attr_status             = 0x1000;
constexpr uint16_t k_dpp_attr_i_bootstrap_hash   = 0x1001;
constexpr uint16_t k_dpp_attr_r_bootstrap_hash   = 0x1002;
constexpr uint16_t k_dpp_attr_i_protocol_key     = 0x1003;
constexpr uint16_t k_dpp_attr_wrapped_data       = 0x1004;
constexpr uint16_t k_dpp_attr_i_nonce            = 0x1005;
constexpr uint16_t k_dpp_attr_i_capabilities     = 0x1006;
constexpr uint16_t k_dpp_attr_r_nonce            = 0x1007;
constexpr uint16_t k_dpp_attr_r_capabilities     = 0x1008;
constexpr uint16_t k_dpp_attr_r_protocol_key     = 0x1009;
constexpr uint16_t k_dpp_attr_i_auth_tag         = 0x100a;
constexpr uint16_t k_dpp_attr_r_auth_tag         = 0x100b;
constexpr uint16_t k_dpp_attr_config_obj         = 0x100c;
constexpr uint16_t k_dpp_attr_config_attr_obj    = 0x100e;
constexpr uint16_t k_dpp_attr_enrollee_nonce     = 0x1014;
constexpr uint16_t k_dpp_attr_protocol_version   = 0x1019;
constexpr uint16_t k_dpp_attr_send_conn_status   = 0x101b;
constexpr uint16_t k_dpp_attr_conn_status        = 0x101c;
constexpr uint8_t k_dpp_configuration_result     = 11;
constexpr uint8_t k_dpp_connection_status_result = 12;

/// Offset of the WFA OUI in a frame started by build_dpp_public_action_prefix().
constexpr size_t k_dpp_public_action_header_offset = 1;
/// Offset of the first attribute in a frame started by build_dpp_public_action_prefix().
constexpr size_t k_dpp_public_action_attrs_offset = 7;

/**
 * @brief Non-owning view of one DPP attribute inside a frame buffer.
 *
 * data points to the attribute value, len is the value length and header points to the
 * 4-byte attribute ID/length header. All pointers refer into the caller's buffer.
 */
struct DppAttributeView {
    const uint8_t *data   = nullptr;
    size_t len            = 0;
    const uint8_t *header = nullptr;
};

/**
 * @brief Append a 16-bit value to a buffer in little-endian byte order.
 *
 * @param[in,out] out Buffer to append to.
 * @param[in] value Value to append.
 */
void append_le16(std::vector<uint8_t> &out, uint16_t value);

/**
 * @brief Append one DPP attribute (ID, length, value) to a buffer.
 *
 * ID and length are written little-endian. The length field is cast to 16 bits, so the
 * caller must keep @a len <= 0xffff.
 *
 * @param[in,out] out Buffer to append to.
 * @param[in] attr_id DPP attribute ID.
 * @param[in] data Attribute value; may be nullptr when @a len is 0.
 * @param[in] len Length of @a data in bytes.
 */
void append_dpp_attr(std::vector<uint8_t> &out, uint16_t attr_id, const uint8_t *data, size_t len);

/**
 * @brief Append a DPP attribute with a one-byte value.
 *
 * @param[in,out] out Buffer to append to.
 * @param[in] attr_id DPP attribute ID.
 * @param[in] value Attribute value.
 */
void append_dpp_attr_u8(std::vector<uint8_t> &out, uint16_t attr_id, uint8_t value);

/**
 * @brief Find the first DPP attribute with a given ID in an attribute list.
 *
 * @param[in] attrs Start of the attribute list.
 * @param[in] len Length of @a attrs in bytes.
 * @param[in] attr_id Attribute ID to look for.
 * @param[out] attr View of the attribute; reset to empty when not found.
 * @return true if the attribute was found, false if it is missing, @a attrs is nullptr or
 * the list is truncated before a match.
 */
bool get_dpp_attr(const uint8_t *attrs, size_t len, uint16_t attr_id, DppAttributeView &attr);

/**
 * @brief Check that a frame is a DPP Public Action frame and locate its attributes.
 *
 * Accepts three layouts: Category + Action (0x04 0x09), Action only (0x09, EasyMesh proxied
 * frames) and a frame that starts at the WFA OUI (hostapd TCP payload). The OUI, OUI type,
 * crypto suite and frame type must match.
 *
 * @param[in] frame Received frame bytes.
 * @param[in] expected_type Expected DPP frame type, e.g. k_dpp_authentication_response.
 * @param[out] dpp_header Points to the OUI inside @a frame; nullptr on failure.
 * @param[out] attrs Points to the first attribute inside @a frame; nullptr on failure.
 * @param[out] attrs_len Length of the attribute list in bytes; 0 on failure.
 * @return true if @a frame is a DPP frame of @a expected_type, false otherwise.
 */
bool split_dpp_public_action_frame(const std::vector<uint8_t> &frame, uint8_t expected_type,
                                   const uint8_t *&dpp_header, const uint8_t *&attrs,
                                   size_t &attrs_len);

/**
 * @brief Start a DPP Public Action frame with its fixed header.
 *
 * Clears @a frame, then writes the Public Action field (0x09), WFA OUI, OUI type, crypto
 * suite and @a frame_type. The Category byte (0x04) is not written: EasyMesh carries DPP
 * frames in the Encap DPP TLV starting from the Action field.
 *
 * @param[in] frame_type DPP frame type.
 * @param[out] frame Buffer that receives the header.
 */
void build_dpp_public_action_prefix(uint8_t frame_type, std::vector<uint8_t> &frame);

/**
 * @brief Curve parameters shared by DPP authentication and connector signing.
 */
struct DppCurveInfo {
    int nid;          ///< OpenSSL curve NID.
    const EVP_MD *md; ///< Digest used with this curve.
    size_t coord_len; ///< Length of one point coordinate in bytes.
};

/**
 * @brief Identify a supported DPP curve (P-256, P-384 or P-521) from an EC key.
 *
 * Single source of the curve mapping used by curve_info_from_key() and ec_key_info().
 *
 * @param[in] key EC key.
 * @param[out] info Curve parameters; left unchanged on failure.
 * @return true on success, false if @a key is nullptr, not EC or on an unsupported curve.
 */
bool ec_curve_info(EVP_PKEY *key, DppCurveInfo &info);

/**
 * @brief Get the DPP curve parameters for an EC key.
 *
 * Supports P-256 (SHA-256), P-384 (SHA-384) and P-521 (SHA-512).
 *
 * @param[in] key EC key.
 * @param[out] nid OpenSSL curve NID.
 * @param[out] md Digest used with this curve.
 * @param[out] hash_len Digest length in bytes.
 * @param[out] nonce_len DPP nonce length in bytes.
 * @param[out] coord_len Length of one point coordinate in bytes.
 * @param[out] error Error text; set only on failure.
 * @return true on success, false if @a key is nullptr, not EC or on an unsupported curve.
 */
bool curve_info_from_key(EVP_PKEY *key, int &nid, const EVP_MD *&md, size_t &hash_len,
                         size_t &nonce_len, size_t &coord_len, std::string &error);

/**
 * @brief Parse a DER SubjectPublicKeyInfo into a public key.
 *
 * @param[in] der DER bytes.
 * @param[in] len Length of @a der; the whole buffer must be consumed.
 * @param[out] out Parsed key; reset on failure.
 * @return true on success, false if the input is empty, invalid or has trailing bytes.
 */
bool parse_ec_pubkey_der(const uint8_t *der, size_t len, DppKeyPtr &out);

/**
 * @brief Generate a new EC key pair on a given curve.
 *
 * @param[in] nid OpenSSL curve NID.
 * @param[out] out Generated key; reset on failure.
 * @return true on success, false otherwise.
 */
bool generate_ec_key(int nid, DppKeyPtr &out);

/**
 * @brief Get the public point of an EC key as X || Y.
 *
 * @param[in] key EC key.
 * @param[in] coord_len Length of each coordinate; values are left-padded with zeros.
 * @param[out] xy 2 * @a coord_len bytes; cleared on failure.
 * @return true on success, false otherwise.
 */
bool ec_public_xy(EVP_PKEY *key, size_t coord_len, std::vector<uint8_t> &xy);

/**
 * @brief Get the X coordinate of an EC public key.
 *
 * @param[in] key EC key.
 * @param[in] coord_len Length of the coordinate; the value is left-padded with zeros.
 * @param[out] x_only @a coord_len bytes; not modified on failure.
 * @return true on success, false otherwise.
 */
bool ec_public_x(EVP_PKEY *key, size_t coord_len, std::vector<uint8_t> &x_only);

/**
 * @brief Build an EC public key from raw X || Y coordinates.
 *
 * @param[in] nid OpenSSL curve NID.
 * @param[in] xy X || Y (uncompressed point without the 0x04 prefix).
 * @param[in] xy_len Length of @a xy; must be non-zero and even.
 * @param[out] out Public key; reset on failure.
 * @return true on success, false if the input is invalid or the point is not on the curve.
 */
bool ec_public_from_xy(int nid, const uint8_t *xy, size_t xy_len, DppKeyPtr &out);

/**
 * @brief Compute an ECDH shared secret (x coordinate of the shared point).
 *
 * @param[in] own Own key pair; must hold the private key.
 * @param[in] peer Peer public key.
 * @param[in] coord_len Output length. A shorter result is left-padded with zeros, a longer
 * one keeps its last @a coord_len bytes.
 * @param[out] secret Shared secret; cleared on failure.
 * @return true on success, false otherwise.
 */
bool ecdh_secret(EVP_PKEY *own, EVP_PKEY *peer, size_t coord_len, std::vector<uint8_t> &secret);

/**
 * @brief Compute HMAC(key, data).
 *
 * @param[in] md Digest to use.
 * @param[in] key HMAC key.
 * @param[in] key_len Length of @a key in bytes.
 * @param[in] data Input data; may be nullptr when @a data_len is 0.
 * @param[in] data_len Length of @a data in bytes.
 * @param[out] out MAC (digest length of @a md); cleared on failure.
 * @return true on success, false otherwise.
 */
bool hmac_digest(const EVP_MD *md, const uint8_t *key, size_t key_len, const uint8_t *data,
                 size_t data_len, std::vector<uint8_t> &out);

/**
 * @brief HKDF-Expand (RFC 5869) for an output of at most one hash block.
 *
 * Computes HMAC(prk, info || 0x01) and keeps the first @a out_len bytes.
 *
 * @param[in] md Digest to use.
 * @param[in] prk Pseudorandom key.
 * @param[in] info NUL-terminated info string.
 * @param[in] out_len Output length; must be > 0 and <= prk.size().
 * @param[out] out Output key material; cleared on failure.
 * @return true on success, false otherwise.
 */
bool hkdf_expand_one_block(const EVP_MD *md, const std::vector<uint8_t> &prk, const char *info,
                           size_t out_len, std::vector<uint8_t> &out);

/**
 * @brief Derive a DPP intermediate key (e.g. k1, k2) with HKDF.
 *
 * Runs HKDF-Extract over @a secret with an all-zero salt of @a hash_len bytes, then
 * hkdf_expand_one_block() with @a info.
 *
 * @param[in] md Digest to use.
 * @param[in] secret Input keying material (ECDH x coordinate).
 * @param[in] info NUL-terminated HKDF info string, e.g. "first intermediate key".
 * @param[in] hash_len Output length and salt length in bytes.
 * @param[out] out Derived key; cleared on failure.
 * @return true on success, false otherwise.
 */
bool derive_intermediate_key(const EVP_MD *md, const std::vector<uint8_t> &secret, const char *info,
                             size_t hash_len, std::vector<uint8_t> &out);

/**
 * @brief Derive the DPP Authentication keys bk and ke.
 *
 * bk = HKDF-Extract(I-nonce || R-nonce, M.x || N.x) and
 * ke = HKDF-Expand(bk, "DPP Key", @a hash_len).
 *
 * @param[in] md Digest to use.
 * @param[in] i_nonce Initiator nonce.
 * @param[in] r_nonce Responder nonce.
 * @param[in] mx M.x shared secret.
 * @param[in] nx N.x shared secret.
 * @param[in] hash_len Length of @a ke in bytes.
 * @param[out] bk Extracted key; cleared on entry.
 * @param[out] ke Encryption key for wrapped data; cleared on entry.
 * @return true on success, false if an input is empty or a derivation step fails.
 */
bool derive_bk_ke(const EVP_MD *md, const std::vector<uint8_t> &i_nonce,
                  const std::vector<uint8_t> &r_nonce, const std::vector<uint8_t> &mx,
                  const std::vector<uint8_t> &nx, size_t hash_len, std::vector<uint8_t> &bk,
                  std::vector<uint8_t> &ke);

/**
 * @brief Non-owning view of a byte buffer.
 *
 * The referenced bytes must stay valid while the view is used.
 */
struct DppBufferView {
    const uint8_t *data; ///< First byte; may be nullptr when @a size is 0.
    size_t size;         ///< Number of bytes.
};

/**
 * @brief Hash the concatenation of several byte buffers.
 *
 * Empty parts are skipped. The parts are only read, never copied.
 *
 * @param[in] md Digest to use.
 * @param[in] parts Buffers to hash, in order.
 * @param[out] out Digest; cleared on failure.
 * @return true on success, false otherwise.
 */
bool hash_vector(const EVP_MD *md, std::initializer_list<DppBufferView> parts,
                 std::vector<uint8_t> &out);

/**
 * @brief AES-SIV encrypt a buffer with a list of associated-data components.
 *
 * Wrapper around mapf::encryption::aes_siv_encrypt().
 *
 * @param[in] key AES-SIV key.
 * @param[in] plain Plaintext; may be empty.
 * @param[in] ad Associated-data components, in order.
 * @param[out] out Synthetic IV followed by the ciphertext.
 * @return true on success, false otherwise.
 */
bool aes_siv_encrypt_vector(const std::vector<uint8_t> &key, const std::vector<uint8_t> &plain,
                            const std::vector<std::vector<uint8_t>> &ad, std::vector<uint8_t> &out);

/**
 * @brief AES-SIV decrypt and authenticate a wrapped buffer.
 *
 * Wrapper around mapf::encryption::aes_siv_decrypt().
 *
 * @param[in] key AES-SIV key.
 * @param[in] wrapped Synthetic IV followed by the ciphertext.
 * @param[in] wrapped_len Length of @a wrapped in bytes.
 * @param[in] ad Associated-data components, in the order used for encryption.
 * @param[out] plain Decrypted plaintext.
 * @return true on success, false if the input is invalid or authentication fails.
 */
bool aes_siv_decrypt_vector(const std::vector<uint8_t> &key, const uint8_t *wrapped,
                            size_t wrapped_len, const std::vector<std::vector<uint8_t>> &ad,
                            std::vector<uint8_t> &plain);

/**
 * @brief Find a mandatory DPP attribute and optionally check its length.
 *
 * @param[in] attrs Start of the attribute list.
 * @param[in] attrs_len Length of @a attrs in bytes.
 * @param[in] attr_id Attribute ID to look for.
 * @param[in] expected_len Required value length, or 0 to accept any length.
 * @param[out] attr View of the attribute.
 * @return true if the attribute is present and its length matches, false otherwise.
 */
bool parse_required_attr(const uint8_t *attrs, size_t attrs_len, uint16_t attr_id,
                         size_t expected_len, DppAttributeView &attr);

/**
 * @brief Encode bytes as base64url (RFC 4648 section 5) without padding.
 *
 * @param[in] data Bytes to encode.
 * @param[in] len Length of @a data in bytes.
 * @return Encoded string, or an empty string if @a data is nullptr, @a len is 0 or encoding
 * fails.
 */
std::string base64url_encode(const uint8_t *data, size_t len);

/**
 * @brief Parse a UTC time in the form YYYY-MM-DDTHH:MM:SSZ.
 *
 * Fractional seconds and time-zone offsets are not supported. An empty string is accepted
 * and means "no expiry".
 *
 * @param[in] value Time string.
 * @param[out] epoch Seconds since the epoch; 0 for empty input or on failure.
 * @return true on success or empty input, false if the format is invalid or the time is
 * before 1970.
 */
bool parse_rfc3339_utc(const std::string &value, std::time_t &epoch);

/**
 * @brief Split a JWS compact serialization into its three base64url parts.
 *
 * The parts are not decoded or validated.
 *
 * @param[in] jws JWS in the form header.payload.signature.
 * @param[out] header_b64 Protected header part.
 * @param[out] payload_b64 Payload part.
 * @param[out] sig_b64 Signature part (everything after the second '.').
 * @param[out] error Error text; set only on failure.
 * @return true if all three parts are present and non-empty, false otherwise.
 */
bool split_jws(const std::string &jws, std::string &header_b64, std::string &payload_b64,
               std::string &sig_b64, std::string &error);

/**
 * @brief Read alg, typ and kid from a decoded JWS protected header.
 *
 * @param[in] json Header JSON text (already base64url-decoded).
 * @param[out] alg Value of the mandatory "alg" member.
 * @param[out] typ Value of "typ", or empty if absent.
 * @param[out] kid Value of "kid", or empty if absent.
 * @param[out] error Error text; set only on failure.
 * @return true if @a json is valid JSON with a string "alg", false otherwise.
 */
bool parse_jws_header(const std::string &json, std::string &alg, std::string &typ, std::string &kid,
                      std::string &error);

/**
 * @brief Convert an EC public JWK to a hex DER SubjectPublicKeyInfo.
 *
 * The JWK must have kty "EC", crv "P-256", "P-384" or "P-521", and base64url x and y.
 *
 * @param[in] jwk JWK JSON object; not owned.
 * @param[out] out_hex Hex DER public key; cleared on entry.
 * @return true on success, false if the JWK is malformed or uses an unsupported curve.
 */
bool jwk_pubkey_to_der_hex(json_object *jwk, std::string &out_hex);

/**
 * @brief Map a DPP netRole to its canonical spelling, ignoring case.
 *
 * Known roles: sta, ap, mapBackhaulSta, mapBackhaulBss, mapAgent, mapController and
 * configurator.
 *
 * @param[in] input netRole as received.
 * @param[out] normalized Canonical netRole; not modified if the role is unknown.
 * @return true if @a input is a known netRole, false otherwise.
 */
bool normalize_dpp_netrole(const std::string &input, std::string &normalized);

/**
 * @brief Parse a hex DER SubjectPublicKeyInfo into an EC public key.
 *
 * @param[in] hex Public key as hex DER.
 * @param[out] out Parsed key; not modified on failure.
 * @return true on success, false if @a hex is not valid hex, not valid DER or not an EC key.
 */
bool parse_ec_pubkey_hex(const std::string &hex, DppKeyPtr &out);

/**
 * @brief Get the public key of an EC private key as hex DER SubjectPublicKeyInfo.
 *
 * @param[in] hex EC private key as hex DER.
 * @param[out] out_hex Public key as hex DER; cleared on entry.
 * @return true on success, false otherwise.
 */
bool derive_pubkey_hex_from_private(const std::string &hex, std::string &out_hex);

/**
 * @brief Get the JWS signing parameters for an EC key.
 *
 * Maps P-256, P-384 and P-521 to ES256, ES384 and ES512 with SHA-256, SHA-384 and SHA-512.
 *
 * @param[in] key EC key.
 * @param[out] alg JWS "alg" name.
 * @param[out] md Digest for signing.
 * @param[out] sig_part_len Length in bytes of r and of s in a raw signature.
 * @return true on success, false if @a key is nullptr, not EC or on an unsupported curve.
 */
bool ec_key_info(EVP_PKEY *key, std::string &alg, const EVP_MD *&md, size_t &sig_part_len);

/**
 * @brief Compute the Connector "kid" of a C-sign key.
 *
 * kid = base64url(SHA-256(0x04 || X || Y)) without padding.
 *
 * @param[in] csign_pub_hex C-sign public key as hex DER.
 * @param[out] kid Key identifier; cleared on entry.
 * @return true on success, false otherwise.
 */
bool compute_csign_kid(const std::string &csign_pub_hex, std::string &kid);

/**
 * @brief Verify an ECDSA JWS signature given in raw r || s form.
 *
 * @param[in] pkey Signer public key.
 * @param[in] md Digest used for the signature.
 * @param[in] sig_part_len Length in bytes of r and of s.
 * @param[in] signing_input JWS signing input (header_b64 "." payload_b64).
 * @param[in] signature_raw Decoded signature r || s, 2 * @a sig_part_len bytes.
 * @param[out] error Error text; set only on failure.
 * @return true if the signature is valid, false otherwise.
 */
bool verify_jws_signature(EVP_PKEY *pkey, const EVP_MD *md, size_t sig_part_len,
                          const std::string &signing_input, const std::string &signature_raw,
                          std::string &error);

/**
 * @brief Sign a JWS signing input with ECDSA and return the raw r || s signature.
 *
 * @param[in] pkey Private signing key.
 * @param[in] md Digest for signing.
 * @param[in] sig_part_len Length in bytes of r and of s; each is left-padded with zeros.
 * @param[in] signing_input JWS signing input (header_b64 "." payload_b64).
 * @param[out] signature_raw Signature r || s, 2 * @a sig_part_len bytes; cleared on entry.
 * @param[out] error Error text; set only on failure.
 * @return true on success, false otherwise.
 */
bool jws_sign(EVP_PKEY *pkey, const EVP_MD *md, size_t sig_part_len,
              const std::string &signing_input, std::string &signature_raw, std::string &error);

/**
 * @brief Build a public JWK (kty, crv, x, y) from an EC key.
 *
 * @param[in] key EC key on P-256, P-384 or P-521.
 * @param[out] jwk_out New JSON object owned by the caller (release with json_object_put() or
 * add it to a parent); not modified on failure.
 * @param[out] error Error text; set only on failure.
 * @return true on success, false otherwise.
 */
bool ec_key_to_jwk(EVP_PKEY *key, json_object **jwk_out, std::string &error);

/**
 * @brief Parse and validate a DPP Connector payload.
 *
 * Requires "groups" (an object or an array; the first entry with a non-empty groupId and
 * netRole is used) and an EC "netAccessKey" JWK. "expiry" is optional.
 *
 * @param[in] payload_json Payload JSON text (already base64url-decoded).
 * @param[out] out Parsed fields; reset on entry.
 * @param[out] error Error text; set only on failure.
 * @return true on success, false otherwise.
 */
bool parse_dpp_connector_payload(const std::string &payload_json, DppConnectorPayload &out,
                                 std::string &error);

/**
 * @brief Sign a Connector payload with the C-sign key and build the JWS Connector.
 *
 * The payload is checked with parse_dpp_connector_payload() and signed unchanged. The
 * header is {"typ":"dppCon","alg":"ES256|ES384|ES512","kid":<C-sign kid>}.
 *
 * @param[in] csign_key C-sign private key.
 * @param[in] payload_json Connector payload JSON.
 * @param[out] connector JWS Connector (header.payload.signature); cleared on entry.
 * @param[in,out] csign_pub_hex C-sign public key as hex DER; computed from @a csign_key if
 * empty.
 * @param[out] kid Connector kid; cleared on entry.
 * @param[out] error Error text; cleared on entry.
 * @return true on success, false otherwise.
 */
bool build_signed_connector_from_payload(DppKey *csign_key, const std::string &payload_json,
                                         std::string &connector, std::string &csign_pub_hex,
                                         std::string &kid, std::string &error);

/**
 * @brief Add the public JWK of an EC key as a member of a JSON object.
 *
 * @param[in,out] parent JSON object that receives the JWK.
 * @param[in] name Member name, e.g. "csign".
 * @param[in] key EC key.
 * @param[in] kid Key identifier; added as "kid" when not empty.
 * @param[out] error Error text; set only on failure.
 * @return true on success, false otherwise.
 */
bool add_public_jwk(json_object *parent, const char *name, EVP_PKEY *key, const std::string &kid,
                    std::string &error);

/**
 * @brief Add the SSID to the "discovery" member of a DPP Configuration Object.
 *
 * A printable ASCII SSID is added as "ssid"; any other SSID is added as "ssid64"
 * (base64url).
 *
 * @param[in,out] discovery_obj "discovery" JSON object.
 * @param[in] ssid_hex SSID bytes as hex.
 * @param[out] error Error text; set only on failure.
 * @return true on success, false if @a discovery_obj is nullptr or @a ssid_hex is invalid.
 */
bool add_discovery_ssid(json_object *discovery_obj, const std::string &ssid_hex,
                        std::string &error);

/**
 * @brief Read the netRole from a Connector without verifying its signature.
 *
 * Decodes the payload part and returns the netRole of the first group that has one.
 *
 * @param[in] connector JWS Connector.
 * @param[out] net_role netRole value; cleared on entry.
 * @return true if a non-empty netRole was found, false otherwise.
 */
bool extract_dpp_netrole(const std::string &connector, std::string &net_role);

/**
 * @brief Copy the value of the first DPP attribute with a given ID into a string.
 *
 * @param[in] attrs Start of the attribute list.
 * @param[in] len Length of @a attrs in bytes.
 * @param[in] attr_id Attribute ID to look for.
 * @param[out] out Raw attribute value; cleared on entry.
 * @return true if the attribute was found, false if it is missing, @a attrs is nullptr or
 * too short, or the list is truncated before a match.
 */
bool extract_dpp_attribute(const uint8_t *attrs, size_t len, uint16_t attr_id, std::string &out);

} // namespace controller_dpp
} // namespace son

#endif // _CONTROLLER_DPP_INTERNAL_H_
