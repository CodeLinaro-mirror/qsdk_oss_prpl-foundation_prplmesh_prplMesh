/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef MAPF_COMMON_SECURE_CLEAR_H_
#define MAPF_COMMON_SECURE_CLEAR_H_

#include <openssl/crypto.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mapf {
namespace crypto {

/**
 * @brief Overwrite a secret with zeros and empty it.
 *
 * Uses OPENSSL_cleanse() so the compiler cannot drop the write.
 *
 * @param[in,out] secret Secret to wipe. It is empty on return.
 */
inline void secure_clear(std::string &secret)
{
    if (!secret.empty()) {
        OPENSSL_cleanse(&secret[0], secret.size());
    }
    secret.clear();
}

/**
 * @brief Overwrite a secret byte buffer with zeros and empty it.
 *
 * @param[in,out] secret Secret to wipe. It is empty on return.
 */
template <class Alloc> void secure_clear(std::vector<uint8_t, Alloc> &secret)
{
    if (!secret.empty()) {
        OPENSSL_cleanse(secret.data(), secret.size());
    }
    secret.clear();
}

/**
 * @brief Wipes a secret when the guard goes out of scope.
 *
 * Use it for temporaries that hold key material so every return path wipes them.
 */
template <class T> class SecureClearGuard {
public:
    /**
     * @brief Guard a secret.
     *
     * @param[in] secret Secret to wipe on destruction. Must outlive the guard.
     */
    explicit SecureClearGuard(T &secret) : m_secret(secret) {}

    /** @brief Wipe the guarded secret with secure_clear(). */
    ~SecureClearGuard() { secure_clear(m_secret); }

    SecureClearGuard(const SecureClearGuard &) = delete;
    SecureClearGuard &operator=(const SecureClearGuard &) = delete;

private:
    T &m_secret; ///< Guarded secret
};

} // namespace crypto
} // namespace mapf

#endif // MAPF_COMMON_SECURE_CLEAR_H_
