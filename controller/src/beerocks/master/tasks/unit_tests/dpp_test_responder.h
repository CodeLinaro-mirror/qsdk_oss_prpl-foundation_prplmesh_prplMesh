/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 */
#ifndef DPP_TEST_RESPONDER_H
#define DPP_TEST_RESPONDER_H

#include "../../dpp/dpp_internal.h"
#include <gtest/gtest.h>
#include <openssl/obj_mac.h>
#include <openssl/sha.h>
#include <openssl/x509.h>

#include <algorithm>
#include <string>
#include <vector>

namespace dpp_test {

// Minimal responder for task-level tests. Only transport is replaced in the tests;
// the configurator still validates the real ECDH/AES-SIV exchange.
class Responder {
public:
    /**
     * @brief Generate the bootstrap and protocol keys of the test Responder.
     *
     * @param[out] public_key Base64url DER of the bootstrap public key.
     * @return Assertion result; failure if key generation or encoding fails.
     */
    ::testing::AssertionResult init(std::string &public_key)
    {
        using namespace son::controller_dpp;
        if (!generate_ec_key(NID_X9_62_prime256v1, bootstrap) ||
            !generate_ec_key(NID_X9_62_prime256v1, protocol)) {
            return ::testing::AssertionFailure() << "key generation failed";
        }
        unsigned char *der = nullptr;
        const int size     = i2d_PUBKEY(bootstrap.get(), &der);
        if (size <= 0 || !der) {
            return ::testing::AssertionFailure() << "public key encoding failed";
        }
        hash.resize(SHA256_DIGEST_LENGTH);
        SHA256(der, size, hash.data());
        public_key = base64url_encode(der, size);
        OPENSSL_free(der);
        return ::testing::AssertionSuccess();
    }

    /**
     * @brief Decrypt an Authentication Request and build the matching Authentication Response.
     *
     * @param[in] request Authentication Request frame.
     * @param[out] response Resulting Authentication Response frame.
     * @return Assertion result; failure if any decryption, derivation or encryption step fails.
     */
    ::testing::AssertionResult respond(const std::vector<uint8_t> &request,
                                       std::vector<uint8_t> &response)
    {
        using namespace son::controller_dpp;
        const uint8_t *header = nullptr, *attrs = nullptr;
        size_t length = 0;
        DppAttributeView wrapped, pi, nonce;
        if (!split_dpp_public_action_frame(request, k_dpp_authentication_request, header, attrs,
                                           length) ||
            !get_dpp_attr(attrs, length, k_dpp_attr_wrapped_data, wrapped) || !wrapped.header) {
            return ::testing::AssertionFailure() << "invalid request";
        }
        const size_t before = wrapped.header - attrs;
        std::vector<uint8_t> mx, nx, k1, k2, clear, bk;
        if (!parse_required_attr(attrs, before, k_dpp_attr_i_protocol_key, 64, pi) ||
            !ec_public_from_xy(NID_X9_62_prime256v1, pi.data, pi.len, peer) ||
            !ecdh_secret(bootstrap.get(), peer.get(), 32, mx) ||
            !derive_intermediate_key(EVP_sha256(), mx, "first intermediate key", 32, k1) ||
            !aes_siv_decrypt_vector(k1, wrapped.data, wrapped.len,
                                    {std::vector<uint8_t>(header, header + 6),
                                     std::vector<uint8_t>(attrs, attrs + before)},
                                    clear) ||
            !parse_required_attr(clear.data(), clear.size(), k_dpp_attr_i_nonce, 16, nonce)) {
            return ::testing::AssertionFailure() << "request decryption failed";
        }
        std::vector<uint8_t> i_nonce(nonce.data, nonce.data + nonce.len);
        const std::vector<uint8_t> r_nonce(16, 0x42);
        if (!ecdh_secret(protocol.get(), peer.get(), 32, nx) ||
            !derive_intermediate_key(EVP_sha256(), nx, "second intermediate key", 32, k2) ||
            !derive_bk_ke(EVP_sha256(), i_nonce, r_nonce, mx, nx, 32, bk, ke)) {
            return ::testing::AssertionFailure() << "session key derivation failed";
        }
        std::vector<uint8_t> pi_x, pr_x, br_x, tag, secondary, encrypted, pr_xy;
        const uint8_t role = 0;
        if (!ec_public_x(peer.get(), 32, pi_x) || !ec_public_x(protocol.get(), 32, pr_x) ||
            !ec_public_x(bootstrap.get(), 32, br_x) ||
            !hash_vector(EVP_sha256(),
                         {{i_nonce.data(), i_nonce.size()},
                          {r_nonce.data(), r_nonce.size()},
                          {pi_x.data(), pi_x.size()},
                          {pr_x.data(), pr_x.size()},
                          {br_x.data(), br_x.size()},
                          {&role, 1}},
                         tag)) {
            return ::testing::AssertionFailure() << "authentication tag failed";
        }
        append_dpp_attr(secondary, k_dpp_attr_r_auth_tag, tag.data(), tag.size());
        if (!aes_siv_encrypt_vector(ke, secondary, {}, encrypted) ||
            !ec_public_xy(protocol.get(), 32, pr_xy)) {
            return ::testing::AssertionFailure() << "response encryption failed";
        }
        clear.clear();
        append_dpp_attr(clear, k_dpp_attr_r_nonce, r_nonce.data(), r_nonce.size());
        append_dpp_attr(clear, k_dpp_attr_i_nonce, i_nonce.data(), i_nonce.size());
        append_dpp_attr_u8(clear, k_dpp_attr_r_capabilities, k_dpp_capab_enrollee);
        append_dpp_attr(clear, k_dpp_attr_wrapped_data, encrypted.data(), encrypted.size());
        build_dpp_public_action_prefix(k_dpp_authentication_response, response);
        append_dpp_attr_u8(response, k_dpp_attr_status, k_dpp_status_ok);
        append_dpp_attr(response, k_dpp_attr_r_bootstrap_hash, hash.data(), hash.size());
        append_dpp_attr(response, k_dpp_attr_r_protocol_key, pr_xy.data(), pr_xy.size());
        const std::vector<uint8_t> ad_header(response.begin() + k_dpp_public_action_header_offset,
                                             response.begin() + k_dpp_public_action_attrs_offset);
        const std::vector<uint8_t> ad_attrs(response.begin() + k_dpp_public_action_attrs_offset,
                                            response.end());
        if (!aes_siv_encrypt_vector(k2, clear, {ad_header, ad_attrs}, encrypted)) {
            return ::testing::AssertionFailure() << "response wrapping failed";
        }
        append_dpp_attr(response, k_dpp_attr_wrapped_data, encrypted.data(), encrypted.size());
        return ::testing::AssertionSuccess();
    }

    /**
     * @brief Build an encrypted Configuration Request (Wrapped Data attribute only).
     *
     * @param[out] request Resulting Configuration Request attributes.
     * @param[in] json Configuration Attributes Object JSON text.
     * @return Assertion result; failure if wrapping fails.
     */
    ::testing::AssertionResult configuration_request(
        std::vector<uint8_t> &request,
        const std::string &json = R"({"name":"Task test","wi-fi_tech":"map","netRole":"mapAgent"})")
    {
        using namespace son::controller_dpp;
        std::vector<uint8_t> clear, encrypted;
        append_dpp_attr(clear, k_dpp_attr_enrollee_nonce, enrollee_nonce.data(),
                        enrollee_nonce.size());
        append_dpp_attr(clear, k_dpp_attr_config_attr_obj,
                        reinterpret_cast<const uint8_t *>(json.data()), json.size());
        if (!aes_siv_encrypt_vector(ke, clear, {}, encrypted)) {
            return ::testing::AssertionFailure() << "configuration wrapping failed";
        }
        request.clear();
        append_dpp_attr(request, k_dpp_attr_wrapped_data, encrypted.data(), encrypted.size());
        return ::testing::AssertionSuccess();
    }

    /**
     * @brief Decrypt a direct (non-GAS) Configuration Response built by the configurator.
     *
     * @param[in] response Configuration Response attributes.
     * @param[out] first_object First Configuration Object JSON text.
     * @param[out] send_conn_status Whether the Send Connection Status attribute is present.
     * @return Assertion result; failure if the response is invalid or cannot be decrypted.
     */
    ::testing::AssertionResult configuration_response(const std::vector<uint8_t> &response,
                                                      std::string &first_object,
                                                      bool &send_conn_status)
    {
        using namespace son::controller_dpp;
        DppAttributeView status, wrapped, nonce, object, conn_status;
        if (!parse_required_attr(response.data(), response.size(), k_dpp_attr_status, 1, status) ||
            status.data[0] != k_dpp_status_ok ||
            !get_dpp_attr(response.data(), response.size(), k_dpp_attr_wrapped_data, wrapped) ||
            !wrapped.header) {
            return ::testing::AssertionFailure() << "invalid configuration response";
        }
        const std::vector<uint8_t> ad(response.data(), wrapped.header);
        std::vector<uint8_t> clear;
        if (!aes_siv_decrypt_vector(ke, wrapped.data, wrapped.len, {ad}, clear) ||
            !parse_required_attr(clear.data(), clear.size(), k_dpp_attr_enrollee_nonce,
                                 enrollee_nonce.size(), nonce) ||
            !std::equal(enrollee_nonce.begin(), enrollee_nonce.end(), nonce.data) ||
            !get_dpp_attr(clear.data(), clear.size(), k_dpp_attr_config_obj, object) ||
            !object.data) {
            return ::testing::AssertionFailure() << "configuration response decryption failed";
        }
        first_object.assign(reinterpret_cast<const char *>(object.data), object.len);
        send_conn_status =
            get_dpp_attr(clear.data(), clear.size(), k_dpp_attr_send_conn_status, conn_status);
        return ::testing::AssertionSuccess();
    }

    /**
     * @brief Build an Enrollee DPP Configuration Result carrying the given status.
     *
     * @param[in] status DPP Status value.
     * @param[out] frame Resulting Configuration Result frame.
     * @return Assertion result; failure if wrapping fails.
     */
    ::testing::AssertionResult configuration_result(uint8_t status, std::vector<uint8_t> &frame)
    {
        using namespace son::controller_dpp;
        std::vector<uint8_t> clear;
        append_dpp_attr_u8(clear, k_dpp_attr_status, status);
        append_dpp_attr(clear, k_dpp_attr_enrollee_nonce, enrollee_nonce.data(),
                        enrollee_nonce.size());
        return result_frame(k_dpp_configuration_result, clear, frame);
    }

    /**
     * @brief Build an Enrollee DPP Connection Status Result with the given JSON result code.
     *
     * @param[in] result Value of the "result" JSON field.
     * @param[out] frame Resulting Connection Status Result frame.
     * @return Assertion result; failure if wrapping fails.
     */
    ::testing::AssertionResult connection_status_result(uint8_t result, std::vector<uint8_t> &frame)
    {
        using namespace son::controller_dpp;
        const std::string json = "{\"result\":" + std::to_string(result) + "}";
        std::vector<uint8_t> clear;
        append_dpp_attr(clear, k_dpp_attr_enrollee_nonce, enrollee_nonce.data(),
                        enrollee_nonce.size());
        append_dpp_attr(clear, k_dpp_attr_conn_status,
                        reinterpret_cast<const uint8_t *>(json.data()), json.size());
        return result_frame(k_dpp_connection_status_result, clear, frame);
    }

private:
    /**
     * @brief Build a Public Action prefix + Wrapped Data frame.
     *
     * The associated data is the DPP header and the (empty) attribute list before Wrapped
     * Data, matching the configurator's unwrap of the result frames.
     *
     * @param[in] type DPP Public Action frame type.
     * @param[in] clear Cleartext attributes to encrypt.
     * @param[out] frame Resulting frame.
     * @return Assertion result; failure if wrapping fails.
     */
    ::testing::AssertionResult result_frame(uint8_t type, const std::vector<uint8_t> &clear,
                                            std::vector<uint8_t> &frame)
    {
        using namespace son::controller_dpp;
        build_dpp_public_action_prefix(type, frame);
        const std::vector<uint8_t> header(frame.begin() + k_dpp_public_action_header_offset,
                                          frame.end());
        std::vector<uint8_t> wrapped;
        if (!aes_siv_encrypt_vector(ke, clear, {header, {}}, wrapped)) {
            return ::testing::AssertionFailure() << "result wrapping failed";
        }
        append_dpp_attr(frame, k_dpp_attr_wrapped_data, wrapped.data(), wrapped.size());
        return ::testing::AssertionSuccess();
    }

    const std::vector<uint8_t> enrollee_nonce = std::vector<uint8_t>(16, 0x73);
    son::controller_dpp::DppKeyPtr bootstrap, protocol, peer;
    std::vector<uint8_t> hash, ke;
};

} // namespace dpp_test
#endif
