/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef MAPF_COMMON_DPP_URI_H_
#define MAPF_COMMON_DPP_URI_H_

#include <mapf/common/ec_key.h>

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mapf {
namespace dpp {

/** One operating class / channel pair of the C: field. */
struct BootstrapChannel {
    uint8_t op_class;
    uint8_t channel;

    bool operator==(const BootstrapChannel &other) const
    {
        return op_class == other.op_class && channel == other.channel;
    }
};

/**
 * @brief DPP bootstrapping URI (Wi-Fi Easy Connect section 5.2.1).
 *
 * Format: "DPP:[C:<channels>;][M:<mac>;][I:<info>;][V:<version>;][H:<host>;]K:<key>;;"
 *
 * parse() is strict about the fields it knows and ignores unknown single-letter
 * fields, as the specification asks. K: must hold an EC public key on a
 * supported curve. to_string() writes K: as standard padded base64, the form
 * hostapd and the specification examples use.
 */
class BootstrapUri {
public:
    /**
     * @brief Parse a URI. Leading and trailing whitespace is ignored.
     *
     * @param[in] uri Text to parse.
     * @param[out] out Parsed URI. Reset to default on failure.
     * @param[out] error Reason for the failure. Empty on success.
     * @return true on success, false otherwise.
     */
    static bool parse(const std::string &uri, BootstrapUri &out, std::string &error);

    /** @brief Serialize. Returns an empty string when no public key is set. */
    std::string to_string() const;
    const std::vector<uint8_t> &public_key_der() const { return m_public_key_der; }
    void set_public_key_der(std::vector<uint8_t> der) { m_public_key_der = std::move(der); }

    /** @brief Set K: to the compressed DER SubjectPublicKeyInfo of key. */
    bool set_public_key(const crypto::EcKey &key);

    const std::vector<BootstrapChannel> &channels() const { return m_channels; }
    void set_channels(std::vector<BootstrapChannel> channels) { m_channels = std::move(channels); }

    /** @brief Get the M: value. Returns false when the URI has no M: field. */
    bool mac(std::array<uint8_t, 6> &out) const;
    void set_mac(const std::array<uint8_t, 6> &mac);
    void clear_mac();

    /** @brief V: value, or 0 when the URI has no V: field. */
    uint8_t version() const { return m_version; }
    void set_version(uint8_t version) { m_version = version; }

    const std::string &info() const { return m_info; }
    /** @brief Set I:. Rejects ';' and non-printable characters. */
    bool set_info(const std::string &info);

    const std::string &host() const { return m_host; }
    /** @brief Set H:. Rejects ';', non-printable characters and more than 255 bytes. */
    bool set_host(const std::string &host);

    /** @brief Load the K: value as an EcKey. */
    bool public_key(crypto::EcKey &out) const;

    /** @brief true if the K: value is the public part of key. */
    bool matches(const crypto::EcKey &key) const;

private:
    std::vector<uint8_t> m_public_key_der;
    std::vector<BootstrapChannel> m_channels;
    std::array<uint8_t, 6> m_mac{};
    bool m_has_mac    = false;
    uint8_t m_version = 0;
    std::string m_info;
    std::string m_host;
};

} // namespace dpp
} // namespace mapf

#endif // MAPF_COMMON_DPP_URI_H_
