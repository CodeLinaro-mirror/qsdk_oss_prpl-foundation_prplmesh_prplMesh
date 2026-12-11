/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_internal.h"

#include <bcl/beerocks_string_utils.h>
#include <mapf/common/base64url.h>

#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/sha.h>

#include <ctime>

namespace son {
namespace controller_dpp {

std::string base64url_encode(const uint8_t *data, size_t len)
{
    if (!data || len == 0) {
        return {};
    }
    return mapf::encoding::base64url_encode(data, len);
}

bool parse_rfc3339_utc(const std::string &value, std::time_t &epoch)
{
    epoch = 0;
    if (value.empty()) {
        return true;
    }

    std::tm tm{};
    if (!strptime(value.c_str(), "%Y-%m-%dT%H:%M:%SZ", &tm)) {
        return false;
    }

    time_t when = timegm(&tm);
    if (when < 0) {
        return false;
    }
    epoch = when;
    return true;
}

namespace {

/**
 * @brief Check that hex is a non-empty, even-length string of hex digits.
 */
bool is_hex_bytes(const std::string &hex)
{
    return !hex.empty() && (hex.size() % 2) == 0 &&
           beerocks::string_utils::has_only_hex_digits(hex);
}

} // namespace

bool parse_ec_pubkey_hex(const std::string &hex, DppKeyPtr &out)
{
    if (!is_hex_bytes(hex)) {
        return false;
    }

    const auto der = beerocks::string_utils::hex_to_bytes<std::vector<uint8_t>>(hex);
    mapf::crypto::EcKey key;
    if (!mapf::crypto::EcKey::from_public_der(der.data(), der.size(), key)) {
        return false;
    }
    out = key.release();
    return true;
}

bool derive_pubkey_hex_from_private(const std::string &hex, std::string &out_hex)
{
    out_hex.clear();

    DppKeyPtr pkey;
    if (!parse_ec_private_key_hex(hex, pkey)) {
        return false;
    }

    std::vector<uint8_t> der;
    if (!mapf::crypto::EcKey::public_der_of(pkey.get(),
                                            mapf::crypto::EcKey::PointFormat::Uncompressed, der)) {
        return false;
    }

    out_hex = beerocks::string_utils::bytes_to_hex_string(der.data(), der.size());
    return !out_hex.empty();
}

namespace {

/**
 * @brief Get the DPP curve parameters for an OpenSSL curve NID.
 *
 * @param[in] nid OpenSSL curve NID (P-256, P-384 or P-521).
 * @param[out] info Curve NID, digest and coordinate length; unchanged on failure.
 * @return true if the curve is supported, false for any other NID.
 */
bool curve_info_by_nid(int nid, DppCurveInfo &info)
{
    switch (nid) {
    case NID_X9_62_prime256v1:
        info = {nid, EVP_sha256(), 32};
        return true;
    case NID_secp384r1:
        info = {nid, EVP_sha384(), 48};
        return true;
    case NID_secp521r1:
        info = {nid, EVP_sha512(), 66};
        return true;
    default:
        return false;
    }
}

} // namespace

bool ec_curve_info(EVP_PKEY *key, DppCurveInfo &info)
{
    mapf::crypto::EcCurve curve = mapf::crypto::EcCurve::P256;
    mapf::crypto::EcCurveInfo shared{};
    return mapf::crypto::EcKey::curve_of(key, curve) && mapf::crypto::curve_info(curve, shared) &&
           curve_info_by_nid(shared.nid, info);
}

bool ec_key_info(EVP_PKEY *key, std::string &alg, const EVP_MD *&md, size_t &sig_part_len)
{
    DppCurveInfo info{};
    if (!ec_curve_info(key, info)) {
        return false;
    }

    switch (info.nid) {
    case NID_X9_62_prime256v1:
        alg = "ES256";
        break;
    case NID_secp384r1:
        alg = "ES384";
        break;
    case NID_secp521r1:
        alg = "ES512";
        break;
    default:
        return false;
    }
    md           = info.md;
    sig_part_len = info.coord_len;
    return true;
}

bool compute_csign_kid(const std::string &csign_pub_hex, std::string &kid)
{
    kid.clear();

    DppKeyPtr pkey;
    if (!parse_ec_pubkey_hex(csign_pub_hex, pkey)) {
        return false;
    }

    std::vector<uint8_t> xy;
    if (!mapf::crypto::EcKey::public_xy_of(pkey.get(), xy)) {
        return false;
    }

    // Uncompressed point: 0x04 || X || Y.
    std::vector<uint8_t> pub;
    pub.reserve(1 + xy.size());
    pub.push_back(0x04);
    pub.insert(pub.end(), xy.begin(), xy.end());

    uint8_t hash[SHA256_DIGEST_LENGTH] = {};
    SHA256(pub.data(), pub.size(), hash);
    kid = base64url_encode(hash, sizeof(hash));
    return !kid.empty();
}

bool parse_ec_private_key_hex(const std::string &hex, DppKeyPtr &out)
{
    if (!is_hex_bytes(hex)) {
        return false;
    }

    // The DER names its curve; try each supported one.
    for (const auto curve :
         {mapf::crypto::EcCurve::P256, mapf::crypto::EcCurve::P384, mapf::crypto::EcCurve::P521}) {
        mapf::crypto::EcKey key;
        if (mapf::crypto::EcKey::from_private_hex(curve, hex, key)) {
            out = key.release();
            return true;
        }
    }
    return false;
}

bool encode_ec_private_key_hex(DppKey *key, std::string &out_hex)
{
    out_hex.clear();
    return mapf::crypto::EcKey::private_hex_of(key, out_hex) && !out_hex.empty();
}
} // namespace controller_dpp
} // namespace son
