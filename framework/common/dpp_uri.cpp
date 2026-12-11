/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <mapf/common/base64url.h>
#include <mapf/common/dpp_uri.h>

namespace mapf {
namespace dpp {

namespace {

constexpr char k_prefix[]          = "DPP:";
constexpr size_t k_prefix_len      = sizeof(k_prefix) - 1;
constexpr char k_suffix[]          = ";;";
constexpr size_t k_suffix_len      = sizeof(k_suffix) - 1;
constexpr size_t k_max_key_text    = 2048;
constexpr size_t k_max_key_der     = 1024;
constexpr size_t k_max_host_length = 255;

/**
 * @brief Check for the whitespace that parse() trims around a URI.
 *
 * @param[in] ch Character to check.
 * @return true for space, tab, CR and LF, false otherwise.
 */
bool is_space(char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; }

/**
 * @brief Check that a value is valid I: or H: text.
 *
 * @param[in] value Text to check.
 * @return true if value is printable ASCII without ';', false otherwise.
 */
bool is_field_text(const std::string &value)
{
    for (const unsigned char ch : value) {
        if (ch < 0x20 || ch > 0x7e || ch == ';') {
            return false;
        }
    }
    return true;
}

/**
 * @brief Map a hex digit to its value.
 *
 * @param[in] ch Hex digit, upper or lower case.
 * @return The value, or -1 when ch is not a hex digit.
 */
int hex_value(char ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

/**
 * @brief Parse a decimal number of 1 to 3 digits in [min_value, 255].
 *
 * @param[in] text Digits to parse. No sign or whitespace.
 * @param[in] min_value Smallest accepted value.
 * @param[out] out Parsed value. Unchanged on failure.
 * @return true on success, false otherwise.
 */
bool parse_number(const std::string &text, unsigned min_value, uint8_t &out)
{
    if (text.empty() || text.size() > 3) {
        return false;
    }
    unsigned value = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        value = value * 10 + static_cast<unsigned>(ch - '0');
    }
    if (value < min_value || value > 255) {
        return false;
    }
    out = static_cast<uint8_t>(value);
    return true;
}

/**
 * @brief Parse a C: value.
 *
 * Format: "<op>/<ch>[,<ch>|,<op>/<ch>]...". A bare channel uses the operating
 * class of the previous entry. Duplicate pairs are rejected.
 *
 * @param[in] value C: value to parse.
 * @param[out] out Operating class / channel pairs. Cleared first, may be
 * partly filled on failure.
 * @param[out] error Reason for the failure. Unchanged on success.
 * @return true on success, false otherwise.
 */
bool parse_channels(const std::string &value, std::vector<BootstrapChannel> &out,
                    std::string &error)
{
    out.clear();
    int op_class = -1;
    size_t pos   = 0;
    while (pos <= value.size()) {
        size_t comma = value.find(',', pos);
        if (comma == std::string::npos) {
            comma = value.size();
        }
        const std::string token = value.substr(pos, comma - pos);
        pos                     = comma + 1;

        std::string channel_text = token;
        const size_t slash       = token.find('/');
        if (slash != std::string::npos) {
            uint8_t parsed_op = 0;
            if (!parse_number(token.substr(0, slash), 1, parsed_op)) {
                error = "invalid operating class in channel list";
                return false;
            }
            op_class     = parsed_op;
            channel_text = token.substr(slash + 1);
        } else if (op_class < 0) {
            error = "channel without operating class in channel list";
            return false;
        }

        uint8_t channel = 0;
        if (!parse_number(channel_text, 1, channel)) {
            error = "invalid channel in channel list";
            return false;
        }
        const BootstrapChannel entry{static_cast<uint8_t>(op_class), channel};
        for (const auto &existing : out) {
            if (existing == entry) {
                error = "duplicate channel in channel list";
                return false;
            }
        }
        out.push_back(entry);
    }
    return true;
}

/**
 * @brief Parse an M: value: exactly 12 hex digits without separators.
 *
 * @param[in] value M: value to parse.
 * @param[out] out MAC address. May be partly written on failure.
 * @return true on success, false otherwise.
 */
bool parse_mac(const std::string &value, std::array<uint8_t, 6> &out)
{
    if (value.size() != 2 * out.size()) {
        return false;
    }
    for (size_t i = 0; i < out.size(); ++i) {
        const int high = hex_value(value[2 * i]);
        const int low  = hex_value(value[2 * i + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        out[i] = static_cast<uint8_t>((high << 4) | low);
    }
    return true;
}

} // namespace
bool BootstrapUri::parse(const std::string &uri, BootstrapUri &out, std::string &error)
{
    out = BootstrapUri();
    error.clear();

    size_t begin = 0;
    size_t end   = uri.size();
    while (begin < end && is_space(uri[begin])) {
        ++begin;
    }
    while (end > begin && is_space(uri[end - 1])) {
        --end;
    }
    const std::string text = uri.substr(begin, end - begin);

    if (text.compare(0, k_prefix_len, k_prefix) != 0) {
        error = "missing DPP prefix";
        return false;
    }
    if (text.size() < k_prefix_len + k_suffix_len ||
        text.compare(text.size() - k_suffix_len, k_suffix_len, k_suffix) != 0) {
        error = "missing DPP suffix";
        return false;
    }
    const std::string body = text.substr(k_prefix_len, text.size() - k_prefix_len - k_suffix_len);
    if (body.empty()) {
        error = "empty DPP payload";
        return false;
    }

    BootstrapUri result;
    bool seen_c = false, seen_m = false, seen_i = false;
    bool seen_v = false, seen_h = false, seen_k = false;

    size_t pos = 0;
    while (pos <= body.size()) {
        size_t semicolon = body.find(';', pos);
        if (semicolon == std::string::npos) {
            semicolon = body.size();
        }
        const std::string field = body.substr(pos, semicolon - pos);
        pos                     = semicolon + 1;
        if (field.empty()) {
            continue;
        }
        if (field.find(':') != 1) {
            error = "invalid DPP field format";
            return false;
        }
        const char tag          = field[0];
        const std::string value = field.substr(2);
        if (value.empty()) {
            error = std::string("empty ") + tag + " field";
            return false;
        }
        auto first_time = [&](bool &seen) {
            if (seen) {
                error = std::string("duplicate ") + tag + " field";
                return false;
            }
            seen = true;
            return true;
        };
        switch (tag) {
        case 'C':
            if (!first_time(seen_c) || !parse_channels(value, result.m_channels, error)) {
                return false;
            }
            break;
        case 'M':
            if (!first_time(seen_m)) {
                return false;
            }
            if (!parse_mac(value, result.m_mac)) {
                error = "invalid MAC address";
                return false;
            }
            result.m_has_mac = true;
            break;
        case 'I':
            if (!first_time(seen_i)) {
                return false;
            }
            if (!is_field_text(value)) {
                error = "invalid information field";
                return false;
            }
            result.m_info = value;
            break;
        case 'V':
            if (!first_time(seen_v)) {
                return false;
            }
            if (!parse_number(value, 0, result.m_version)) {
                error = "invalid version";
                return false;
            }
            break;
        case 'H':
            if (!first_time(seen_h)) {
                return false;
            }
            if (value.size() > k_max_host_length || !is_field_text(value)) {
                error = "invalid host field";
                return false;
            }
            result.m_host = value;
            break;
        case 'K': {
            if (!first_time(seen_k)) {
                return false;
            }
            std::vector<uint8_t> der;
            if (value.size() > k_max_key_text || !encoding::base64_decode_lenient(value, der)) {
                error = "invalid base64 in public key";
                return false;
            }
            crypto::EcKey key;
            if (der.size() > k_max_key_der ||
                !crypto::EcKey::from_public_der(der.data(), der.size(), key)) {
                error = "invalid public key";
                return false;
            }
            result.m_public_key_der = std::move(der);
            break;
        }
        default:
            // Unknown fields are reserved for future use and must be ignored.
            break;
        }
    }

    if (!seen_k) {
        error = "missing K field";
        return false;
    }
    out = std::move(result);
    return true;
}
std::string BootstrapUri::to_string() const
{
    if (m_public_key_der.empty()) {
        return std::string();
    }
    std::string out = k_prefix;
    if (!m_channels.empty()) {
        out += "C:";
        int last_op_class = -1;
        for (size_t i = 0; i < m_channels.size(); ++i) {
            const auto &entry = m_channels[i];
            if (i > 0) {
                out += ',';
            }
            if (entry.op_class != last_op_class) {
                out += std::to_string(entry.op_class) + "/";
                last_op_class = entry.op_class;
            }
            out += std::to_string(entry.channel);
        }
        out += ';';
    }
    if (m_has_mac) {
        static const char digits[] = "0123456789abcdef";
        out += "M:";
        for (const uint8_t byte : m_mac) {
            out += digits[byte >> 4];
            out += digits[byte & 0x0f];
        }
        out += ';';
    }
    if (!m_info.empty()) {
        out += "I:" + m_info + ";";
    }
    if (m_version != 0) {
        out += "V:" + std::to_string(m_version) + ";";
    }
    if (!m_host.empty()) {
        out += "H:" + m_host + ";";
    }
    out += "K:" + encoding::base64_encode(m_public_key_der.data(), m_public_key_der.size());
    out += k_suffix;
    return out;
}

bool BootstrapUri::set_public_key(const crypto::EcKey &key)
{
    std::vector<uint8_t> der;
    if (!key.public_der(crypto::EcKey::PointFormat::Compressed, der)) {
        return false;
    }
    m_public_key_der = std::move(der);
    return true;
}

bool BootstrapUri::mac(std::array<uint8_t, 6> &out) const
{
    if (!m_has_mac) {
        return false;
    }
    out = m_mac;
    return true;
}

void BootstrapUri::set_mac(const std::array<uint8_t, 6> &mac)
{
    m_mac     = mac;
    m_has_mac = true;
}

void BootstrapUri::clear_mac()
{
    m_mac.fill(0);
    m_has_mac = false;
}

bool BootstrapUri::set_info(const std::string &info)
{
    if (!is_field_text(info)) {
        return false;
    }
    m_info = info;
    return true;
}

bool BootstrapUri::set_host(const std::string &host)
{
    if (host.size() > k_max_host_length || !is_field_text(host)) {
        return false;
    }
    m_host = host;
    return true;
}

bool BootstrapUri::public_key(crypto::EcKey &out) const
{
    return crypto::EcKey::from_public_der(m_public_key_der.data(), m_public_key_der.size(), out);
}

bool BootstrapUri::matches(const crypto::EcKey &key) const
{
    crypto::EcKey own;
    return public_key(own) && own.same_public_key(key);
}

} // namespace dpp
} // namespace mapf
