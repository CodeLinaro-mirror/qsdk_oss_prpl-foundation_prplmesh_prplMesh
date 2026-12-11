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

const char *to_string(eKeyStoreResult result);

/** True when the result leaves a usable key loaded. */
bool is_success(eKeyStoreResult result);

/** Private-key hex copy that is wiped when it goes out of scope. */
struct PrivateKeyCopy {
    std::string value;
    PrivateKeyCopy() = default;
    ~PrivateKeyCopy() { mapf::crypto::secure_clear(value); }
    PrivateKeyCopy(const PrivateKeyCopy &) = delete;
    PrivateKeyCopy &operator=(const PrivateKeyCopy &) = delete;
};

/** Store file text: "[dpp_enrollee_keys]\nbootstrap_key=<hex>\n". */
std::string build_store_content(const std::string &private_key_hex);

/** Reads bootstrap_key from [dpp_enrollee_keys]. The key itself is not validated. */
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
    /** <install path>/share/prplmesh_dpp_enrollee_keystore, or empty when unknown. */
    static std::string default_path();

    explicit DppEnrolleeKeyStore(std::string path);
    /**
     * Loads the stored key or creates one. Once a key is loaded, later calls return LOADED
     * without disk I/O. @a message gets a warning or error text, or is cleared.
     */
    eKeyStoreResult load_or_create(std::string &message);

    bool is_loaded() const { return static_cast<bool>(m_key); }
    const std::string &path() const { return m_path; }

    /** Loaded key, or an empty EcKey. */
    const mapf::crypto::EcKey &key() const { return m_key; }

    /** Copies the private key (DER ECPrivateKey hex) into @a out. Caller must wipe it. */
    bool get_private_key_hex(std::string &out) const;

    /** Compressed SubjectPublicKeyInfo DER (59 bytes); empty when no key is loaded. */
    const std::vector<uint8_t> &public_key_der() const { return m_public_key_der; }

    /** Lowercase hex SHA-256 of the compressed SPKI; empty when no key is loaded. */
    const std::string &pkhash_hex() const { return m_pkhash_hex; }

    /** True when the K: key of @a uri is the loaded public key (any point encoding). */
    bool matches(const std::string &uri) const;

    /** "DPP:V:2;K:<base64 SPKI>;;" of the loaded key; empty when no key is loaded. */
    std::string bootstrap_uri() const;

private:
    bool use_key(mapf::crypto::EcKey key);
    eKeyStoreResult create_and_store(bool replacing, std::string &message);
    void clear();

    std::string m_path;
    beerocks::SecureFile m_file;
    mapf::crypto::EcKey m_key;
    std::vector<uint8_t> m_public_key_der;
    std::string m_pkhash_hex;
};

} // namespace dpp_enrollee
} // namespace beerocks

#endif // _DPP_ENROLLEE_KEYSTORE_H_
