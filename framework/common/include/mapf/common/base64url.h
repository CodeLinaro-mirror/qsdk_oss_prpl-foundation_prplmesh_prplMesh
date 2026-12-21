/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef MAPF_COMMON_BASE64URL_H_
#define MAPF_COMMON_BASE64URL_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mapf {
namespace encoding {

/**
 * @brief Encode bytes as standard base64 (RFC 4648 section 4) with '=' padding.
 *
 * This is the form used in the K: field of a DPP bootstrapping URI.
 *
 * @param[in] data Bytes to encode. May be null when len is 0.
 * @param[in] len Number of bytes.
 * @return Encoded text, or an empty string when len is 0.
 */
std::string base64_encode(const uint8_t *data, size_t len);

/**
 * @brief Encode bytes as base64url (RFC 4648 section 5) without padding.
 *
 * This is the form used in JWS and JWK objects.
 *
 * @param[in] data Bytes to encode. May be null when len is 0.
 * @param[in] len Number of bytes.
 * @return Encoded text, or an empty string when len is 0.
 */
std::string base64url_encode(const uint8_t *data, size_t len);

/**
 * @brief Decode strict base64url text without padding.
 *
 * Rejects '=', '+', '/', whitespace, a length of 1 modulo 4 and non-zero
 * trailing bits.
 *
 * @param[in] text Encoded text.
 * @param[out] out Decoded bytes. Empty on failure.
 * @return true on success, false otherwise.
 */
bool base64url_decode(const std::string &text, std::vector<uint8_t> &out);

/**
 * @brief Decode base64 text in either alphabet, with or without padding.
 *
 * Accepts '+' and '/' as well as '-' and '_'. Padding is optional, but when
 * present it must be at the end and make the length a multiple of 4. Non-zero
 * trailing bits are rejected. This covers what DPP URI producers emit.
 *
 * @param[in] text Encoded text.
 * @param[out] out Decoded bytes. Empty on failure.
 * @return true on success, false otherwise.
 */
bool base64_decode_lenient(const std::string &text, std::vector<uint8_t> &out);

} // namespace encoding
} // namespace mapf

#endif // MAPF_COMMON_BASE64URL_H_
