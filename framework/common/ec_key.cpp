/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <mapf/common/ec_key.h>
#include <mapf/common/secure_clear.h>

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/obj_mac.h>
#include <openssl/objects.h>
#include <openssl/sha.h>
#include <openssl/x509.h>
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
#include <openssl/core_names.h>
#include <openssl/param_build.h>
#include <openssl/params.h>
#endif

#include <cstring>
#include <utility>

namespace mapf {
namespace crypto {

void EvpPkeyDeleter::operator()(EVP_PKEY *key) const noexcept { EVP_PKEY_free(key); }

namespace {

using BignumPtr = std::unique_ptr<BIGNUM, decltype(&BN_free)>;

const EcCurveInfo k_curves[] = {
    {EcCurve::P256, NID_X9_62_prime256v1, 32, "ES256"},
    {EcCurve::P384, NID_secp384r1, 48, "ES384"},
    {EcCurve::P521, NID_secp521r1, 66, "ES512"},
};

// DER AlgorithmIdentifier {id-ecPublicKey, namedCurve} of each curve.
const uint8_t k_alg_p256[] = {0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01,
                              0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
const uint8_t k_alg_p384[] = {0x30, 0x10, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d,
                              0x02, 0x01, 0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x22};
const uint8_t k_alg_p521[] = {0x30, 0x10, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d,
                              0x02, 0x01, 0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x23};

/**
 * @brief Get the DER AlgorithmIdentifier of a curve.
 *
 * @param[in] curve Curve to look up. Unknown values map to P-256.
 * @param[out] der Points to a static DER buffer.
 * @param[out] len Length of der in bytes.
 */
void algorithm_id(EcCurve curve, const uint8_t *&der, size_t &len)
{
    switch (curve) {
    case EcCurve::P384:
        der = k_alg_p384;
        len = sizeof(k_alg_p384);
        return;
    case EcCurve::P521:
        der = k_alg_p521;
        len = sizeof(k_alg_p521);
        return;
    case EcCurve::P256:
    default:
        der = k_alg_p256;
        len = sizeof(k_alg_p256);
        return;
    }
}

/**
 * @brief Append a DER length in short or long form.
 *
 * @param[in,out] out Buffer to append to.
 * @param[in] len Length to encode. At most 0xffff.
 */
void append_der_length(std::vector<uint8_t> &out, size_t len)
{
    if (len < 0x80) {
        out.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xff) {
        out.push_back(0x81);
        out.push_back(static_cast<uint8_t>(len));
    } else {
        out.push_back(0x82);
        out.push_back(static_cast<uint8_t>(len >> 8));
        out.push_back(static_cast<uint8_t>(len & 0xff));
    }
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
 * @brief Strict hex decode: even length, hex digits only.
 *
 * @param[in] hex Text to decode.
 * @param[out] out Decoded bytes. Wiped and empty on failure.
 * @return true on success, false otherwise.
 */
bool from_hex(const std::string &hex, std::vector<uint8_t> &out)
{
    out.clear();
    if (hex.empty() || (hex.size() % 2) != 0) {
        return false;
    }
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int high = hex_value(hex[i]);
        const int low  = hex_value(hex[i + 1]);
        if (high < 0 || low < 0) {
            secure_clear(out);
            return false;
        }
        out.push_back(static_cast<uint8_t>((high << 4) | low));
    }
    return true;
}

/**
 * @brief Encode bytes as lower-case hex.
 *
 * @param[in] data Bytes to encode.
 * @param[in] len Number of bytes.
 * @return The hex text, two digits per byte.
 */
std::string to_hex(const uint8_t *data, size_t len)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * len);
    for (size_t i = 0; i < len; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 0x0f];
    }
    return out;
}

/**
 * @brief Get the curve of an EC key.
 *
 * @param[in] key Key to inspect. May be null.
 * @param[out] curve Curve of the key. Unchanged on failure.
 * @return true on success, false for a null or non-EC key or an unsupported
 * curve.
 */
bool key_curve(EVP_PKEY *key, EcCurve &curve)
{
    if (!key || EVP_PKEY_base_id(key) != EVP_PKEY_EC) {
        return false;
    }
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    const EC_KEY *ec_key  = EVP_PKEY_get0_EC_KEY(key);
    const EC_GROUP *group = ec_key ? EC_KEY_get0_group(ec_key) : nullptr;
    return group && curve_from_nid(EC_GROUP_get_curve_name(group), curve);
#else
    char name[64]   = {};
    size_t name_len = 0;
    if (EVP_PKEY_get_utf8_string_param(key, OSSL_PKEY_PARAM_GROUP_NAME, name, sizeof(name),
                                       &name_len) != 1) {
        return false;
    }
    int nid = OBJ_sn2nid(name);
    if (nid == NID_undef) {
        nid = EC_curve_nist2nid(name);
    }
    if (nid == NID_undef && std::strcmp(name, "secp256r1") == 0) {
        nid = NID_X9_62_prime256v1;
    }
    return curve_from_nid(nid, curve);
#endif
}

/**
 * @brief Run the OpenSSL key check.
 *
 * @param[in] key EC key to check.
 * @param[in] with_private true to also check the private part. OpenSSL 1.1
 * always checks the private part when the key has one.
 * @return true if the key passes the check, false otherwise.
 */
bool key_is_valid(EVP_PKEY *key, bool with_private)
{
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    (void)with_private;
    const EC_KEY *ec_key = EVP_PKEY_get0_EC_KEY(key);
    return ec_key && EC_KEY_check_key(ec_key) == 1;
#else
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(
        EVP_PKEY_CTX_new_from_pkey(nullptr, key, nullptr), EVP_PKEY_CTX_free);
    if (!ctx) {
        return false;
    }
    return (with_private ? EVP_PKEY_check(ctx.get()) : EVP_PKEY_public_check(ctx.get())) == 1;
#endif
}

/**
 * @brief Read the public point as X || Y.
 *
 * @param[in] key EC key to read.
 * @param[in] coord_len Length in bytes of one coordinate on the curve of key.
 * @param[out] xy X || Y, each zero-padded to coord_len. Empty on failure.
 * @return true on success, false otherwise.
 */
bool read_xy(EVP_PKEY *key, size_t coord_len, std::vector<uint8_t> &xy)
{
    xy.clear();
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    const EC_KEY *ec_key  = EVP_PKEY_get0_EC_KEY(key);
    const EC_GROUP *group = ec_key ? EC_KEY_get0_group(ec_key) : nullptr;
    const EC_POINT *point = ec_key ? EC_KEY_get0_public_key(ec_key) : nullptr;
    if (!group || !point) {
        return false;
    }
    BignumPtr x(BN_new(), BN_free);
    BignumPtr y(BN_new(), BN_free);
    if (!x || !y ||
        EC_POINT_get_affine_coordinates_GFp(group, point, x.get(), y.get(), nullptr) != 1) {
        return false;
    }
#else
    BIGNUM *x_raw     = nullptr;
    BIGNUM *y_raw     = nullptr;
    const bool have_x = EVP_PKEY_get_bn_param(key, OSSL_PKEY_PARAM_EC_PUB_X, &x_raw) == 1;
    const bool have_y = EVP_PKEY_get_bn_param(key, OSSL_PKEY_PARAM_EC_PUB_Y, &y_raw) == 1;
    BignumPtr x(x_raw, BN_free);
    BignumPtr y(y_raw, BN_free);
    if (!have_x || !have_y) {
        return false;
    }
#endif
    xy.assign(2 * coord_len, 0);
    const int x_len = static_cast<int>(coord_len);
    if (BN_bn2binpad(x.get(), xy.data(), x_len) != x_len ||
        BN_bn2binpad(y.get(), xy.data() + coord_len, x_len) != x_len) {
        xy.clear();
        return false;
    }
    return true;
}

} // namespace

bool curve_info(EcCurve curve, EcCurveInfo &info)
{
    for (const auto &entry : k_curves) {
        if (entry.curve == curve) {
            info = entry;
            return true;
        }
    }
    return false;
}

bool curve_from_nid(int nid, EcCurve &curve)
{
    for (const auto &entry : k_curves) {
        if (entry.nid == nid) {
            curve = entry.curve;
            return true;
        }
    }
    return false;
}

EcKey::EcKey(EvpPkeyPtr key)
{
    EcCurve curve = EcCurve::P256;
    if (key_curve(key.get(), curve)) {
        m_key   = std::move(key);
        m_curve = curve;
    }
}

EvpPkeyPtr EcKey::release() { return std::move(m_key); }

bool EcKey::generate(EcCurve curve, EcKey &out)
{
    out = EcKey();
    EcCurveInfo info{};
    if (!curve_info(curve, info)) {
        return false;
    }
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    std::unique_ptr<EC_KEY, decltype(&EC_KEY_free)> ec_key(EC_KEY_new_by_curve_name(info.nid),
                                                           EC_KEY_free);
    if (!ec_key || EC_KEY_generate_key(ec_key.get()) != 1) {
        return false;
    }
    EvpPkeyPtr key(EVP_PKEY_new());
    if (!key || EVP_PKEY_set1_EC_KEY(key.get(), ec_key.get()) != 1) {
        return false;
    }
#else
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(
        EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY *raw = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) != 1 ||
        EVP_PKEY_CTX_set_group_name(ctx.get(), OBJ_nid2sn(info.nid)) != 1 ||
        EVP_PKEY_generate(ctx.get(), &raw) != 1) {
        return false;
    }
    EvpPkeyPtr key(raw);
#endif
    EcKey result(std::move(key));
    if (!result || result.curve() != curve) {
        return false;
    }
    out = std::move(result);
    return true;
}

bool EcKey::from_private_hex(EcCurve curve, const std::string &hex, EcKey &out)
{
    out = EcKey();
    std::vector<uint8_t> der;
    SecureClearGuard<std::vector<uint8_t>> der_guard(der);
    if (!from_hex(hex, der)) {
        return false;
    }
    const unsigned char *ptr = der.data();
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    std::unique_ptr<EC_KEY, decltype(&EC_KEY_free)> ec_key(
        d2i_ECPrivateKey(nullptr, &ptr, static_cast<long>(der.size())), EC_KEY_free);
    EvpPkeyPtr key(ec_key ? EVP_PKEY_new() : nullptr);
    if (!key || EVP_PKEY_set1_EC_KEY(key.get(), ec_key.get()) != 1) {
        return false;
    }
#else
    EvpPkeyPtr key(d2i_PrivateKey(EVP_PKEY_EC, nullptr, &ptr, static_cast<long>(der.size())));
    if (!key) {
        return false;
    }
#endif
    // Reject trailing bytes, other curves and inconsistent keys.
    if (ptr != der.data() + der.size()) {
        return false;
    }
    EcKey result(std::move(key));
    if (!result || result.curve() != curve || !result.has_private_key() ||
        !key_is_valid(result.get(), true)) {
        return false;
    }
    out = std::move(result);
    return true;
}

bool EcKey::from_public_der(const uint8_t *der, size_t len, EcKey &out)
{
    out = EcKey();
    if (!der || len == 0) {
        return false;
    }
    const unsigned char *ptr = der;
    EvpPkeyPtr key(d2i_PUBKEY(nullptr, &ptr, static_cast<long>(len)));
    if (!key || ptr != der + len) {
        return false;
    }
    EcKey result(std::move(key));
    if (!result || !key_is_valid(result.get(), false)) {
        return false;
    }
    out = std::move(result);
    return true;
}

bool EcKey::from_public_xy(EcCurve curve, const uint8_t *xy, size_t len, EcKey &out)
{
    out = EcKey();
    EcCurveInfo info{};
    if (!xy || !curve_info(curve, info) || len != 2 * info.coord_len) {
        return false;
    }
    std::vector<uint8_t> oct(1 + len);
    oct[0] = 0x04; // uncompressed point
    std::memcpy(oct.data() + 1, xy, len);
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    std::unique_ptr<EC_KEY, decltype(&EC_KEY_free)> ec_key(EC_KEY_new_by_curve_name(info.nid),
                                                           EC_KEY_free);
    const EC_GROUP *group = ec_key ? EC_KEY_get0_group(ec_key.get()) : nullptr;
    std::unique_ptr<EC_POINT, decltype(&EC_POINT_free)> point(group ? EC_POINT_new(group) : nullptr,
                                                              EC_POINT_free);
    if (!point || EC_POINT_oct2point(group, point.get(), oct.data(), oct.size(), nullptr) != 1 ||
        EC_KEY_set_public_key(ec_key.get(), point.get()) != 1) {
        return false;
    }
    EvpPkeyPtr key(EVP_PKEY_new());
    if (!key || EVP_PKEY_set1_EC_KEY(key.get(), ec_key.get()) != 1) {
        return false;
    }
#else
    std::unique_ptr<OSSL_PARAM_BLD, decltype(&OSSL_PARAM_BLD_free)> bld(OSSL_PARAM_BLD_new(),
                                                                        OSSL_PARAM_BLD_free);
    if (!bld ||
        OSSL_PARAM_BLD_push_utf8_string(bld.get(), OSSL_PKEY_PARAM_GROUP_NAME, OBJ_nid2sn(info.nid),
                                        0) != 1 ||
        OSSL_PARAM_BLD_push_octet_string(bld.get(), OSSL_PKEY_PARAM_PUB_KEY, oct.data(),
                                         oct.size()) != 1) {
        return false;
    }
    std::unique_ptr<OSSL_PARAM, decltype(&OSSL_PARAM_free)> params(
        OSSL_PARAM_BLD_to_param(bld.get()), OSSL_PARAM_free);
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(
        EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY *raw = nullptr;
    if (!params || !ctx || EVP_PKEY_fromdata_init(ctx.get()) != 1 ||
        EVP_PKEY_fromdata(ctx.get(), &raw, EVP_PKEY_PUBLIC_KEY, params.get()) != 1) {
        return false;
    }
    EvpPkeyPtr key(raw);
#endif
    EcKey result(std::move(key));
    if (!result || result.curve() != curve || !key_is_valid(result.get(), false)) {
        return false;
    }
    out = std::move(result);
    return true;
}

namespace {

/** true if key is set and holds a private part. */
bool key_has_private(EVP_PKEY *key)
{
    if (!key) {
        return false;
    }
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    const EC_KEY *ec_key = EVP_PKEY_get0_EC_KEY(key);
    return ec_key && EC_KEY_get0_private_key(ec_key) != nullptr;
#else
    BIGNUM *priv = nullptr;
    const bool has =
        EVP_PKEY_get_bn_param(key, OSSL_PKEY_PARAM_PRIV_KEY, &priv) == 1 && priv != nullptr;
    BN_clear_free(priv);
    return has;
#endif
}

/** Hex of the DER ECPrivateKey of key. Temporaries are wiped. out is empty on failure. */
bool key_private_hex(EVP_PKEY *key, std::string &out)
{
    secure_clear(out);
    if (!key_has_private(key)) {
        return false;
    }
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    EC_KEY *ec_key    = EVP_PKEY_get0_EC_KEY(key);
    const int der_len = ec_key ? i2d_ECPrivateKey(ec_key, nullptr) : 0;
#else
    const int der_len = i2d_PrivateKey(key, nullptr);
#endif
    if (der_len <= 0) {
        return false;
    }
    std::vector<uint8_t> der(static_cast<size_t>(der_len));
    SecureClearGuard<std::vector<uint8_t>> der_guard(der);
    auto ptr = der.data();
#if OPENSSL_VERSION_NUMBER < 0x30000000L
    const int written = i2d_ECPrivateKey(ec_key, &ptr);
#else
    const int written = i2d_PrivateKey(key, &ptr);
#endif
    if (written != der_len) {
        return false;
    }
    out = to_hex(der.data(), der.size());
    return true;
}

/** X || Y of key on curve, each zero-padded to coord_len. out is empty on failure. */
bool key_public_xy(EVP_PKEY *key, EcCurve curve, std::vector<uint8_t> &out)
{
    out.clear();
    EcCurveInfo info{};
    return key && curve_info(curve, info) && read_xy(key, info.coord_len, out);
}

/** DER SubjectPublicKeyInfo of key on curve with the requested point format. */
bool key_public_der(EVP_PKEY *key, EcCurve curve, EcKey::PointFormat format,
                    std::vector<uint8_t> &out)
{
    out.clear();
    std::vector<uint8_t> xy;
    if (!key_public_xy(key, curve, xy)) {
        return false;
    }
    const size_t coord_len = xy.size() / 2;
    std::vector<uint8_t> point;
    if (format == EcKey::PointFormat::Compressed) {
        point.push_back((xy.back() & 0x01) ? 0x03 : 0x02); // parity of Y
        point.insert(point.end(), xy.begin(), xy.begin() + coord_len);
    } else {
        point.push_back(0x04);
        point.insert(point.end(), xy.begin(), xy.end());
    }

    // BIT STRING with no unused bits holding the point.
    std::vector<uint8_t> bit_string{0x03};
    append_der_length(bit_string, point.size() + 1);
    bit_string.push_back(0x00);
    bit_string.insert(bit_string.end(), point.begin(), point.end());

    const uint8_t *alg = nullptr;
    size_t alg_len     = 0;
    algorithm_id(curve, alg, alg_len);

    out.push_back(0x30); // SEQUENCE
    append_der_length(out, alg_len + bit_string.size());
    out.insert(out.end(), alg, alg + alg_len);
    out.insert(out.end(), bit_string.begin(), bit_string.end());
    return true;
}

} // namespace

bool EcKey::has_private_key() const { return key_has_private(m_key.get()); }

bool EcKey::private_hex(std::string &out) const { return key_private_hex(m_key.get(), out); }

bool EcKey::public_xy(std::vector<uint8_t> &out) const
{
    return key_public_xy(m_key.get(), m_curve, out);
}

bool EcKey::public_x(std::vector<uint8_t> &out) const
{
    if (!public_xy(out)) {
        return false;
    }
    out.resize(out.size() / 2);
    return true;
}

bool EcKey::public_der(PointFormat format, std::vector<uint8_t> &out) const
{
    return key_public_der(m_key.get(), m_curve, format, out);
}

bool EcKey::curve_of(EVP_PKEY *key, EcCurve &curve) { return key_curve(key, curve); }

bool EcKey::public_xy_of(EVP_PKEY *key, std::vector<uint8_t> &out)
{
    out.clear();
    EcCurve curve = EcCurve::P256;
    return key_curve(key, curve) && key_public_xy(key, curve, out);
}

bool EcKey::public_der_of(EVP_PKEY *key, PointFormat format, std::vector<uint8_t> &out)
{
    out.clear();
    EcCurve curve = EcCurve::P256;
    return key_curve(key, curve) && key_public_der(key, curve, format, out);
}

bool EcKey::private_hex_of(EVP_PKEY *key, std::string &out)
{
    secure_clear(out);
    EcCurve curve = EcCurve::P256;
    return key_curve(key, curve) && key_private_hex(key, out);
}

bool EcKey::public_key_hash(std::vector<uint8_t> &out) const
{
    std::vector<uint8_t> der;
    out.clear();
    if (!public_der(PointFormat::Compressed, der)) {
        return false;
    }
    out.assign(SHA256_DIGEST_LENGTH, 0);
    SHA256(der.data(), der.size(), out.data());
    return true;
}

bool EcKey::same_public_key(const EcKey &other) const
{
    if (!m_key || !other.m_key || m_curve != other.m_curve) {
        return false;
    }
    std::vector<uint8_t> mine;
    std::vector<uint8_t> theirs;
    return public_xy(mine) && other.public_xy(theirs) && mine == theirs;
}

} // namespace crypto
} // namespace mapf
