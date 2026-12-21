/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef MAPF_COMMON_EC_KEY_H_
#define MAPF_COMMON_EC_KEY_H_

#include <openssl/evp.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

namespace mapf {
namespace crypto {

/** @brief unique_ptr deleter that frees an EVP_PKEY. */
struct EvpPkeyDeleter {
    /**
     * @brief Free the key with EVP_PKEY_free().
     *
     * @param[in] key Key to free. May be null.
     */
    void operator()(EVP_PKEY *key) const noexcept;
};
/** @brief Owning pointer to an EVP_PKEY. */
using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, EvpPkeyDeleter>;

/** Elliptic curves allowed for DPP keys. */
enum class EcCurve : uint8_t { P256, P384, P521 };
// Enum AutoPrint generated code snippet begining- DON'T EDIT!
// clang-format off
static const char *EcCurve_str(EcCurve enum_value) {
    switch (enum_value) {
    case EcCurve::P256: return "EcCurve::P256";
    case EcCurve::P384: return "EcCurve::P384";
    case EcCurve::P521: return "EcCurve::P521";
    }
    static std::string out_str = std::to_string(int(enum_value));
    return out_str.c_str();
}
inline std::ostream &operator<<(std::ostream &out, EcCurve value) { return out << EcCurve_str(value); }
// clang-format on
// Enum AutoPrint generated code snippet end

/** Per-curve constants. */
struct EcCurveInfo {
    EcCurve curve;
    int nid;             ///< OpenSSL NID
    size_t coord_len;    ///< Length in bytes of one affine coordinate
    const char *jws_alg; ///< JWS "alg" value (ES256, ES384, ES512)
};

/**
 * @brief Get the constants of a curve.
 *
 * @param[in] curve Curve to look up.
 * @param[out] info Curve constants; unchanged on failure.
 * @return true on success, false if the curve value is not known.
 */
bool curve_info(EcCurve curve, EcCurveInfo &info);

/**
 * @brief Map an OpenSSL NID to a supported curve.
 *
 * @param[in] nid OpenSSL curve NID.
 * @param[out] curve Matching curve; unchanged on failure.
 * @return true on success, false if the NID is not P-256, P-384 or P-521.
 */
bool curve_from_nid(int nid, EcCurve &curve);

/**
 * @brief An EC key pair or public key on a supported curve.
 *
 * Move-only. Any failure leaves the output EcKey empty (operator bool is
 * false), so callers never see a half-built key. Works with OpenSSL 1.1 and 3.x.
 */
class EcKey {
public:
    /**
     * @brief Encoding of the public point in a SubjectPublicKeyInfo.
     *
     * Compressed is 0x02/0x03 || X, Uncompressed is 0x04 || X || Y.
     */
    enum class PointFormat : uint8_t { Compressed, Uncompressed };
    // Enum AutoPrint generated code snippet begining- DON'T EDIT!
    // clang-format off
    static const char *PointFormat_str(PointFormat enum_value) {
        switch (enum_value) {
        case PointFormat::Compressed:   return "PointFormat::Compressed";
        case PointFormat::Uncompressed: return "PointFormat::Uncompressed";
        }
        static std::string out_str = std::to_string(int(enum_value));
        return out_str.c_str();
    }
    friend inline std::ostream &operator<<(std::ostream &out, PointFormat value) { return out << PointFormat_str(value); }
    // clang-format on
    // Enum AutoPrint generated code snippet end

    EcKey() = default;

    /**
     * @brief Adopt an existing key.
     *
     * The key is kept only if it is an EC key on a supported curve. Otherwise
     * the EcKey is empty and the key is freed.
     *
     * @param[in] key Key to adopt.
     */
    explicit EcKey(EvpPkeyPtr key);

    /** @brief Move constructor; the moved-from key is left empty. */
    EcKey(EcKey &&) = default;

    /**
     * @brief Move assignment; the moved-from key is left empty.
     *
     * @return This key.
     */
    EcKey &operator=(EcKey &&) = default;
    EcKey(const EcKey &)       = delete;
    EcKey &operator=(const EcKey &) = delete;

    /**
     * @brief Generate a new key pair.
     *
     * @param[in] curve Curve of the new key.
     * @param[out] out New key pair. Empty on failure.
     * @return true on success, false otherwise.
     */
    static bool generate(EcCurve curve, EcKey &out);

    /**
     * @brief Load a private key from hex of its DER ECPrivateKey (RFC 5915).
     *
     * Strict: even length, hex digits only, no trailing bytes, key on curve and
     * passing the OpenSSL key check. Temporaries are wiped. This is the format
     * the Agent key store and the Controller already persist.
     *
     * @param[in] curve Curve the key must be on.
     * @param[in] hex Hex of the DER ECPrivateKey.
     * @param[out] out Loaded key pair. Empty on failure.
     * @return true on success, false otherwise.
     */
    static bool from_private_hex(EcCurve curve, const std::string &hex, EcKey &out);

    /**
     * @brief Load a public key from a DER SubjectPublicKeyInfo.
     *
     * Accepts compressed and uncompressed points. No trailing bytes allowed.
     *
     * @param[in] der DER SubjectPublicKeyInfo.
     * @param[in] len Length of der in bytes.
     * @param[out] out Loaded public key. Empty on failure.
     * @return true on success, false otherwise.
     */
    static bool from_public_der(const uint8_t *der, size_t len, EcKey &out);

    /**
     * @brief Load a public key from X || Y.
     *
     * @param[in] curve Curve of the key.
     * @param[in] xy X || Y, each coordinate coord_len bytes.
     * @param[in] len Length of xy in bytes. Must be 2 * coord_len.
     * @param[out] out Loaded public key. Empty on failure.
     * @return true on success, false otherwise.
     */
    static bool from_public_xy(EcCurve curve, const uint8_t *xy, size_t len, EcKey &out);

    /**
     * @brief Check whether the EcKey holds a key.
     *
     * @return true if it holds a key, false when it is empty.
     */
    explicit operator bool() const { return static_cast<bool>(m_key); }

    /**
     * @brief Non-owning access for OpenSSL calls.
     *
     * @return The key, or nullptr when the EcKey is empty.
     */
    EVP_PKEY *get() const { return m_key.get(); }

    /**
     * @brief Give up ownership. The EcKey is empty afterwards.
     *
     * @return The key, or an empty pointer when the EcKey was empty.
     */
    EvpPkeyPtr release();

    /**
     * @brief Get the curve of the key.
     *
     * @return Curve of the key. Only meaningful when the key is not empty.
     */
    EcCurve curve() const { return m_curve; }

    /**
     * @brief Check whether the key has a private part.
     *
     * @return true if it has one, false when it has not or the EcKey is empty.
     */
    bool has_private_key() const;

    /**
     * @brief Export the private key as hex of its DER ECPrivateKey.
     *
     * @param[out] out Hex of the DER ECPrivateKey. Wiped first, empty on
     * failure. The caller must wipe it with secure_clear() after use.
     * @return true on success, false when there is no private part or the
     * encoding fails.
     */
    bool private_hex(std::string &out) const;

    /**
     * @brief Export the public key as a DER SubjectPublicKeyInfo.
     *
     * @param[in] format Encoding of the public point.
     * @param[out] out DER SubjectPublicKeyInfo. Empty on failure.
     * @return true on success, false when the EcKey is empty.
     */
    bool public_der(PointFormat format, std::vector<uint8_t> &out) const;

    /**
     * @brief Export the public point as X || Y.
     *
     * @param[out] out X || Y, each zero-padded to coord_len. Empty on failure.
     * @return true on success, false when the EcKey is empty.
     */
    bool public_xy(std::vector<uint8_t> &out) const;

    /**
     * @brief Export the X coordinate of the public point.
     *
     * @param[out] out X, zero-padded to coord_len. Empty on failure.
     * @return true on success, false when the EcKey is empty.
     */
    bool public_x(std::vector<uint8_t> &out) const;

    /**
     * @brief SHA-256 of the compressed DER SubjectPublicKeyInfo.
     *
     * This is the DPP bootstrapping key hash for the compressed form that DPP
     * devices publish in their URI.
     *
     * @param[out] out 32-byte hash. Empty on failure.
     * @return true on success, false when the EcKey is empty.
     */
    bool public_key_hash(std::vector<uint8_t> &out) const;

    /**
     * @brief Compare the public points of two keys.
     *
     * @param[in] other Key to compare with.
     * @return true if both keys are set, on the same curve, with the same
     * point, false otherwise.
     */
    bool same_public_key(const EcKey &other) const;

    /**
     * @name Readers for a key owned elsewhere
     *
     * Same results as the member functions, for an EVP_PKEY held by another
     * owner such as an EvpPkeyPtr. They never take or share ownership of key.
     * All return false if key is null, not EC or on an unsupported curve.
     * @{
     */
    /** Same as curve(). */
    static bool curve_of(EVP_PKEY *key, EcCurve &curve);
    /** Same as public_xy(). */
    static bool public_xy_of(EVP_PKEY *key, std::vector<uint8_t> &out);
    /** Same as public_der(). */
    static bool public_der_of(EVP_PKEY *key, PointFormat format, std::vector<uint8_t> &out);
    /** The caller must wipe out. */
    static bool private_hex_of(EVP_PKEY *key, std::string &out);
    /** @} */
private:
    EvpPkeyPtr m_key;                ///< Owned key. Null when the EcKey is empty
    EcCurve m_curve = EcCurve::P256; ///< Curve of m_key
};

} // namespace crypto
} // namespace mapf

#endif // MAPF_COMMON_EC_KEY_H_
