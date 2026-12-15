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
 * @brief Irretrievably delete a secret held in a string.
 *
 * clear() only resets size(); the bytes stay in the buffer. This overwrites the
 * whole capacity with OPENSSL_cleanse() (which the compiler may not elide),
 * because an earlier, longer secret may sit beyond size(), and then releases it.
 *
 * @param[in,out] secret Secret to wipe. It is empty on return.
 */
inline void secure_clear(std::string &secret)
{
    // Growing up to capacity() never reallocates, so the whole buffer is wiped.
    secret.resize(secret.capacity());
    if (!secret.empty()) {
        OPENSSL_cleanse(&secret[0], secret.size());
    }
    secret.clear();
    std::string().swap(secret);
}

/**
 * @brief Irretrievably delete a secret held in a byte vector.
 *
 * Like the string overload, the whole capacity is wiped and then released, e.g.
 * for the DPP Authentication secrets that Wi-Fi Easy Connect v3.0 section 6.3.4
 * requires to be irretrievably deleted.
 *
 * @param[in,out] secret Secret to wipe. It is empty with no allocation on return.
 */
template <class Alloc> void secure_clear(std::vector<uint8_t, Alloc> &secret)
{
    if (secret.capacity() > 0) {
        secret.resize(secret.capacity());
        OPENSSL_cleanse(secret.data(), secret.size());
    }
    secret.clear();
    std::vector<uint8_t, Alloc>(secret.get_allocator()).swap(secret);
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
