/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _DPP_ENROLLEE_KEYSTORE_H_
#define _DPP_ENROLLEE_KEYSTORE_H_

#include <bcl/beerocks_secure_file.h>
#include <mapf/common/ec_key.h>
#include <mapf/common/secure_clear.h>

#include <cstdint>
#include <string>
#include <vector>

namespace beerocks {
namespace dpp_enrollee {

/** Result of DppEnrolleeKeyStore::load_or_create(). */
enum class eKeyStoreResult {
    LOADED,           ///< Valid stored key loaded (or already loaded in this process).
    CREATED,          ///< No store file: a new key was generated and stored.
    REPLACED_CORRUPT, ///< Store content was invalid and was replaced: reprovision the URI on the Controller.
    READ_ERROR, ///< Store exists but could not be read: nothing replaced; retry on a later WAIT_WPS pass.
    WRITE_ERROR, ///< New key could not be stored: disable DPP for this agent process (WPS stays usable).
    INVALID_PATH, ///< No usable store path (install path unknown). There is no /tmp fallback.
};

/**
 * @brief Get the name of a key store result, for logs.
 *
 * @param[in] result Key store result.
 * @return Name of the result, or "UNKNOWN" for an out-of-range value.
 */
const char *to_string(eKeyStoreResult result);

/**
 * @brief Check whether a key store result leaves a usable key loaded.
 *
 * @param[in] result Key store result.
 * @return true for LOADED, CREATED and REPLACED_CORRUPT, false otherwise.
 */
bool is_success(eKeyStoreResult result);

/** @brief Private-key hex copy that is wiped when it goes out of scope. */
struct PrivateKeyCopy {
    std::string value; ///< Private key as hex (DER ECPrivateKey).
    PrivateKeyCopy() = default;
    /** @brief Wipe the private key hex. */
    ~PrivateKeyCopy() { mapf::crypto::secure_clear(value); }
    PrivateKeyCopy(const PrivateKeyCopy &) = delete;
    PrivateKeyCopy &operator=(const PrivateKeyCopy &) = delete;
};

/**
 * @brief Build the key store file text.
 *
 * @param[in] private_key_hex Private key as hex (DER ECPrivateKey).
 * @return File text "[dpp_enrollee_keys]\nbootstrap_key=<hex>\n".
 */
std::string build_store_content(const std::string &private_key_hex);

/**
 * @brief Read bootstrap_key from the [dpp_enrollee_keys] section of the key store file text.
 *
 * The key itself is not validated.
 *
 * @param[in] content Key store file text.
 * @param[out] private_key_hex Private key as hex; wiped when the key is not found.
 * @return true when a non-empty bootstrap_key was found, false otherwise.
 */
bool parse_store_content(const std::string &content, std::string &private_key_hex);

/**
 * Persistent P-256 bootstrapping key of the DPP Enrollee (Agent bSTA).
 *
 * The file holds the DER ECPrivateKey as hex in an INI section, is owner-only (0600) and is
 * written atomically by beerocks::SecureFile. The key is kept in a mapf::crypto::EcKey.
 * The constructor does not touch the disk.
 */
class DppEnrolleeKeyStore {
public:
    /**
     * @brief Get the default key store path.
     *
     * @return The install path followed by /share/prplmesh_dpp_enrollee_keystore, or empty
     * when the install path is unknown.
     */
    static std::string default_path();

    /**
     * @brief Constructor. Does not touch the disk.
     *
     * @param[in] path Key store file path; empty when no store can be used.
     */
    explicit DppEnrolleeKeyStore(std::string path);

    /**
     * @brief Load the stored key, or create and store a new one.
     *
     * Once a key is loaded, later calls return LOADED without disk I/O.
     *
     * @param[out] message Warning or error text, or empty.
     * @return Result of the load; see is_success().
     */
    eKeyStoreResult load_or_create(std::string &message);

    /**
     * @brief Check whether a key is loaded.
     *
     * @return true when a key is loaded, false otherwise.
     */
    bool is_loaded() const { return static_cast<bool>(m_key); }

    /**
     * @brief Get the key store file path.
     *
     * @return Path given to the constructor.
     */
    const std::string &path() const { return m_path; }

    /**
     * @brief Get the loaded key.
     *
     * @return Loaded key, or an empty EcKey.
     */
    const mapf::crypto::EcKey &key() const { return m_key; }

    /**
     * @brief Copy the private key. The caller must wipe the copy.
     *
     * @param[out] out Private key as hex (DER ECPrivateKey); cleared first.
     * @return true on success, false when no key is loaded or the key cannot be encoded.
     */
    bool get_private_key_hex(std::string &out) const;

    /**
     * @brief Get the public key.
     *
     * @return Compressed SubjectPublicKeyInfo DER (59 bytes); empty when no key is loaded.
     */
    const std::vector<uint8_t> &public_key_der() const { return m_public_key_der; }

    /**
     * @brief Get the public key hash.
     *
     * @return Lowercase hex SHA-256 of the compressed SPKI; empty when no key is loaded.
     */
    const std::string &pkhash_hex() const { return m_pkhash_hex; }

    /**
     * @brief Check whether a bootstrapping URI holds the loaded public key.
     *
     * @param[in] uri DPP bootstrapping URI.
     * @return true when the K: key of uri is the loaded public key (any point encoding),
     * false otherwise or when no key is loaded.
     */
    bool matches(const std::string &uri) const;

    /**
     * @brief Build the bootstrapping URI of the loaded key.
     *
     * @return "DPP:V:2;K:<base64 SPKI>;;", or empty when no key is loaded.
     */
    std::string bootstrap_uri() const;

private:
    /**
     * @brief Make a key the loaded key.
     *
     * @param[in] key P-256 key with its private part.
     * @return true on success, false when the key is not usable (nothing changed).
     */
    bool use_key(mapf::crypto::EcKey key);

    /**
     * @brief Generate a new key, store it, read it back and load it.
     *
     * @param[in] replacing true when an invalid store file is replaced.
     * @param[out] message Warning or error text, or empty.
     * @return CREATED, REPLACED_CORRUPT when replacing, or WRITE_ERROR.
     */
    eKeyStoreResult create_and_store(bool replacing, std::string &message);

    /** @brief Drop the loaded key and its public key data. */
    void clear();

    std::string m_path;                    ///< Key store file path.
    beerocks::SecureFile m_file;           ///< Owner-only, atomically written store file.
    mapf::crypto::EcKey m_key;             ///< Loaded key, or empty.
    std::vector<uint8_t> m_public_key_der; ///< Compressed SPKI DER of m_key.
    std::string m_pkhash_hex;              ///< SHA-256 of m_public_key_der, as hex.
};

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_ENROLLEE_KEYSTORE_H_
