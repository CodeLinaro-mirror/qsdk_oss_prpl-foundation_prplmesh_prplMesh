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
    uint8_t op_class; ///< Global operating class
    uint8_t channel;  ///< Channel number in that operating class

    /**
     * @brief Compare two entries.
     *
     * @param[in] other Entry to compare with.
     * @return true if both the operating class and the channel are equal.
     */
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

    /**
     * @brief Serialize the URI.
     *
     * @return The URI text, or an empty string when no public key is set.
     */
    std::string to_string() const;

    /**
     * @brief Get the K: value.
     *
     * @return DER SubjectPublicKeyInfo of the bootstrapping key. Empty if unset.
     */
    const std::vector<uint8_t> &public_key_der() const { return m_public_key_der; }

    /**
     * @brief Set the K: value without checking it.
     *
     * @param[in] der DER SubjectPublicKeyInfo of the bootstrapping key.
     */
    void set_public_key_der(std::vector<uint8_t> der) { m_public_key_der = std::move(der); }

    /**
     * @brief Set K: to the compressed DER SubjectPublicKeyInfo of a key.
     *
     * @param[in] key Bootstrapping key. Only its public part is used.
     * @return true on success, false when the key is empty. K: is unchanged on
     * failure.
     */
    bool set_public_key(const crypto::EcKey &key);

    /**
     * @brief Get the C: value.
     *
     * @return Operating class / channel pairs. Empty when the URI has no C: field.
     */
    const std::vector<BootstrapChannel> &channels() const { return m_channels; }

    /**
     * @brief Set the C: value. An empty list removes the field.
     *
     * @param[in] channels Operating class / channel pairs.
     */
    void set_channels(std::vector<BootstrapChannel> channels) { m_channels = std::move(channels); }

    /**
     * @brief Get the M: value.
     *
     * @param[out] out MAC address. Unchanged when the URI has no M: field.
     * @return true on success, false when the URI has no M: field.
     */
    bool mac(std::array<uint8_t, 6> &out) const;

    /**
     * @brief Set the M: value.
     *
     * @param[in] mac MAC address.
     */
    void set_mac(const std::array<uint8_t, 6> &mac);

    /** @brief Remove the M: field. */
    void clear_mac();

    /**
     * @brief Get the V: value.
     *
     * @return DPP version, or 0 when the URI has no V: field.
     */
    uint8_t version() const { return m_version; }

    /**
     * @brief Set the V: value. 0 removes the field.
     *
     * @param[in] version DPP version.
     */
    void set_version(uint8_t version) { m_version = version; }

    /**
     * @brief Get the I: value.
     *
     * @return Information text. Empty when the URI has no I: field.
     */
    const std::string &info() const { return m_info; }

    /**
     * @brief Set the I: value. An empty string removes the field.
     *
     * @param[in] info Information text. Printable ASCII without ';'.
     * @return true on success, false if info has ';' or non-printable
     * characters. I: is unchanged on failure.
     */
    bool set_info(const std::string &info);

    /**
     * @brief Get the H: value.
     *
     * @return Host text. Empty when the URI has no H: field.
     */
    const std::string &host() const { return m_host; }

    /**
     * @brief Set the H: value. An empty string removes the field.
     *
     * @param[in] host Host text. Printable ASCII without ';', at most 255 bytes.
     * @return true on success, false if host has ';' or non-printable
     * characters or is too long. H: is unchanged on failure.
     */
    bool set_host(const std::string &host);

    /**
     * @brief Load the K: value as an EcKey.
     *
     * @param[out] out Public key. Empty on failure.
     * @return true on success, false when K: is unset or not a valid key.
     */
    bool public_key(crypto::EcKey &out) const;

    /**
     * @brief Check whether K: holds the public part of a key.
     *
     * @param[in] key Key to compare with.
     * @return true if K: is the public part of key, false otherwise.
     */
    bool matches(const crypto::EcKey &key) const;

private:
    std::vector<uint8_t> m_public_key_der;    ///< K: DER SubjectPublicKeyInfo
    std::vector<BootstrapChannel> m_channels; ///< C: pairs, empty if absent
    std::array<uint8_t, 6> m_mac{};           ///< M: value, valid if m_has_mac
    bool m_has_mac    = false;                ///< true if the URI has M:
    uint8_t m_version = 0;                    ///< V: value, 0 if absent
    std::string m_info;                       ///< I: value, empty if absent
    std::string m_host;                       ///< H: value, empty if absent
};

} // namespace dpp
} // namespace mapf

#endif // MAPF_COMMON_DPP_URI_H_
