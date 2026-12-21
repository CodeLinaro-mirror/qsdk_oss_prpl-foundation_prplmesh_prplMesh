/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <mapf/common/base64url.h>

namespace mapf {
namespace encoding {

namespace {

constexpr char k_std_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr char k_url_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

/**
 * @brief Encode bytes with the given base64 alphabet.
 *
 * @param[in] data Bytes to encode; may be null when len is 0.
 * @param[in] len Number of bytes in data.
 * @param[in] alphabet 64-character alphabet (standard or URL-safe).
 * @param[in] pad Append '=' padding to a multiple of 4 characters.
 * @return The encoded text; empty for empty input.
 */
std::string encode(const uint8_t *data, size_t len, const char *alphabet, bool pad)
{
    std::string out;
    if (!data || len == 0) {
        return out;
    }
    out.reserve(4 * ((len + 2) / 3));
    size_t i = 0;
    for (; i + 3 <= len; i += 3) {
        const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8) | data[i + 2];
        out += alphabet[(v >> 18) & 0x3f];
        out += alphabet[(v >> 12) & 0x3f];
        out += alphabet[(v >> 6) & 0x3f];
        out += alphabet[v & 0x3f];
    }
    const size_t rest = len - i;
    if (rest == 1) {
        const uint32_t v = uint32_t(data[i]) << 16;
        out += alphabet[(v >> 18) & 0x3f];
        out += alphabet[(v >> 12) & 0x3f];
        if (pad) {
            out += "==";
        }
    } else if (rest == 2) {
        const uint32_t v = (uint32_t(data[i]) << 16) | (uint32_t(data[i + 1]) << 8);
        out += alphabet[(v >> 18) & 0x3f];
        out += alphabet[(v >> 12) & 0x3f];
        out += alphabet[(v >> 6) & 0x3f];
        if (pad) {
            out += '=';
        }
    }
    return out;
}

/**
 * @brief Map a base64 character to its 6-bit value.
 *
 * @param[in] ch Character to map.
 * @param[in] accept_std Accept the standard '+' and '/' characters.
 * @param[in] accept_url Accept the URL-safe '-' and '_' characters.
 * @return The value, or -1 when the character is not in an accepted alphabet.
 */
int sextet(char ch, bool accept_std, bool accept_url)
{
    if (ch >= 'A' && ch <= 'Z') {
        return ch - 'A';
    }
    if (ch >= 'a' && ch <= 'z') {
        return ch - 'a' + 26;
    }
    if (ch >= '0' && ch <= '9') {
        return ch - '0' + 52;
    }
    if (accept_std && (ch == '+' || ch == '/')) {
        return ch == '+' ? 62 : 63;
    }
    if (accept_url && (ch == '-' || ch == '_')) {
        return ch == '-' ? 62 : 63;
    }
    return -1;
}

/**
 * @brief Decode the first data_len characters of text.
 *
 * Rejects characters outside the accepted alphabets, a length of 1 modulo 4
 * and non-zero bits left over after the last full byte.
 *
 * @param[in] text Encoded text; only the first data_len characters are used.
 * @param[in] data_len Number of characters of text to decode (padding excluded).
 * @param[in] accept_std Accept the standard '+' and '/' characters.
 * @param[in] accept_url Accept the URL-safe '-' and '_' characters.
 * @param[out] out Decoded bytes; cleared on failure.
 * @return true on success, false on invalid input.
 */
bool decode(const std::string &text, size_t data_len, bool accept_std, bool accept_url,
            std::vector<uint8_t> &out)
{
    out.clear();
    if (data_len % 4 == 1) {
        return false;
    }
    std::vector<uint8_t> bytes;
    bytes.reserve(data_len * 3 / 4);
    uint32_t acc  = 0;
    unsigned bits = 0;
    for (size_t i = 0; i < data_len; ++i) {
        const int value = sextet(text[i], accept_std, accept_url);
        if (value < 0) {
            return false;
        }
        acc = (acc << 6) | static_cast<uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<uint8_t>(acc >> bits));
            acc &= (1u << bits) - 1;
        }
    }
    if (acc != 0) {
        return false;
    }
    out.swap(bytes);
    return true;
}

} // namespace

/**
 * @brief Encode bytes as standard base64 with '=' padding.
 *
 * @param[in] data Bytes to encode. May be null when len is 0.
 * @param[in] len Number of bytes.
 * @return Encoded text, or an empty string when len is 0.
 */
std::string base64_encode(const uint8_t *data, size_t len)
{
    return encode(data, len, k_std_alphabet, true);
}

/**
 * @brief Encode bytes as base64url without padding.
 *
 * @param[in] data Bytes to encode. May be null when len is 0.
 * @param[in] len Number of bytes.
 * @return Encoded text, or an empty string when len is 0.
 */
std::string base64url_encode(const uint8_t *data, size_t len)
{
    return encode(data, len, k_url_alphabet, false);
}

/**
 * @brief Decode strict base64url text without padding.
 *
 * @param[in] text Encoded text.
 * @param[out] out Decoded bytes. Empty on failure.
 * @return true on success, false on invalid input.
 */
bool base64url_decode(const std::string &text, std::vector<uint8_t> &out)
{
    return decode(text, text.size(), false, true, out);
}

/**
 * @brief Decode base64 text in either alphabet, with or without padding.
 *
 * Padding, when present, must make the length a multiple of 4.
 *
 * @param[in] text Encoded text.
 * @param[out] out Decoded bytes. Empty on failure.
 * @return true on success, false on invalid input.
 */
bool base64_decode_lenient(const std::string &text, std::vector<uint8_t> &out)
{
    size_t pad = 0;
    while (pad < 2 && pad < text.size() && text[text.size() - 1 - pad] == '=') {
        ++pad;
    }
    if (pad > 0 && text.size() % 4 != 0) {
        out.clear();
        return false;
    }
    return decode(text, text.size() - pad, true, true, out);
}

} // namespace encoding
} // namespace mapf
