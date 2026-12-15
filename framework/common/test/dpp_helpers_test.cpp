/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <mapf/common/base64url.h>
#include <mapf/common/ec_key.h>
#include <mapf/common/secure_clear.h>

#include <gtest/gtest.h>

#include <openssl/obj_mac.h>
#include <openssl/x509.h>

#include <string>
#include <utility>
#include <vector>

using mapf::crypto::EcCurve;
using mapf::crypto::EcKey;
using mapf::encoding::base64_decode_lenient;
using mapf::encoding::base64_encode;
using mapf::encoding::base64url_decode;
using mapf::encoding::base64url_encode;

namespace {

std::vector<uint8_t> bytes(const std::string &str) { return {str.begin(), str.end()}; }

std::string text(const std::vector<uint8_t> &data) { return {data.begin(), data.end()}; }

const EcCurve k_all_curves[] = {EcCurve::P256, EcCurve::P384, EcCurve::P521};

} // namespace

// RFC 4648 section 10 vectors.
TEST(Base64Test, StandardEncodeMatchesRfc4648)
{
    EXPECT_EQ(base64_encode(nullptr, 0), "");
    const std::vector<std::pair<std::string, std::string>> vectors = {
        {"f", "Zg=="},        {"fo", "Zm8="},        {"foo", "Zm9v"},
        {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"}};
    for (const auto &vector : vectors) {
        const auto in = bytes(vector.first);
        EXPECT_EQ(base64_encode(in.data(), in.size()), vector.second);
    }
}

TEST(Base64Test, UrlEncodeUsesUrlAlphabetWithoutPadding)
{
    const std::vector<uint8_t> in = {0xfb, 0xff, 0xbf};
    EXPECT_EQ(base64_encode(in.data(), in.size()), "+/+/");
    EXPECT_EQ(base64url_encode(in.data(), in.size()), "-_-_");
    const auto f = bytes("f");
    EXPECT_EQ(base64url_encode(f.data(), f.size()), "Zg");
}

TEST(Base64Test, UrlDecodeRoundTrip)
{
    std::vector<uint8_t> out;
    ASSERT_TRUE(base64url_decode("Zm9vYmE", out));
    EXPECT_EQ(text(out), "fooba");
    ASSERT_TRUE(base64url_decode("-_-_", out));
    EXPECT_EQ(out, (std::vector<uint8_t>{0xfb, 0xff, 0xbf}));
    ASSERT_TRUE(base64url_decode("", out));
    EXPECT_TRUE(out.empty());
}

TEST(Base64Test, UrlDecodeRejectsInvalidInput)
{
    std::vector<uint8_t> out;
    EXPECT_FALSE(base64url_decode("Zg==", out)); // padding
    EXPECT_FALSE(base64url_decode("+/+/", out)); // standard alphabet
    EXPECT_FALSE(base64url_decode("Z", out));    // length % 4 == 1
    EXPECT_FALSE(base64url_decode("Zh", out));   // non-zero trailing bits
    EXPECT_FALSE(base64url_decode("Zm 9v", out));
}

TEST(Base64Test, LenientDecodeAcceptsBothAlphabets)
{
    std::vector<uint8_t> out;
    ASSERT_TRUE(base64_decode_lenient("Zm9vYmE=", out));
    EXPECT_EQ(text(out), "fooba");
    ASSERT_TRUE(base64_decode_lenient("Zm9vYmE", out));
    EXPECT_EQ(text(out), "fooba");
    ASSERT_TRUE(base64_decode_lenient("+/+/", out));
    EXPECT_EQ(out, (std::vector<uint8_t>{0xfb, 0xff, 0xbf}));
    ASSERT_TRUE(base64_decode_lenient("-_-_", out));
    EXPECT_EQ(out, (std::vector<uint8_t>{0xfb, 0xff, 0xbf}));
}

TEST(Base64Test, LenientDecodeRejectsBadPadding)
{
    std::vector<uint8_t> out;
    EXPECT_FALSE(base64_decode_lenient("Zg=", out));   // size % 4 != 0
    EXPECT_FALSE(base64_decode_lenient("Zg===", out)); // too much padding
    EXPECT_FALSE(base64_decode_lenient("Zh==", out));  // trailing bits
    EXPECT_FALSE(base64_decode_lenient("Z!==", out));
    EXPECT_FALSE(base64_decode_lenient("Zg==Zg==", out)); // data after padding
}

TEST(SecureClearTest, ClearsStringAndVector)
{
    std::string secret = "secret";
    std::vector<uint8_t> data{1, 2, 3};
    {
        mapf::crypto::SecureClearGuard<std::vector<uint8_t>> guard(data);
    }
    mapf::crypto::secure_clear(secret);
    EXPECT_TRUE(secret.empty());
    EXPECT_TRUE(data.empty());
    EXPECT_EQ(data.capacity(), 0u);
}

TEST(EcKeyTest, CurveInfo)
{
    mapf::crypto::EcCurveInfo info{};
    ASSERT_TRUE(mapf::crypto::curve_info(EcCurve::P256, info));
    EXPECT_EQ(info.coord_len, 32U);
    EXPECT_STREQ(info.jws_alg, "ES256");
    ASSERT_TRUE(mapf::crypto::curve_info(EcCurve::P384, info));
    EXPECT_EQ(info.coord_len, 48U);
    ASSERT_TRUE(mapf::crypto::curve_info(EcCurve::P521, info));
    EXPECT_EQ(info.coord_len, 66U);
    EXPECT_STREQ(info.jws_alg, "ES512");

    EcCurve curve = EcCurve::P256;
    ASSERT_TRUE(mapf::crypto::curve_from_nid(NID_secp384r1, curve));
    EXPECT_EQ(curve, EcCurve::P384);
    EXPECT_FALSE(mapf::crypto::curve_from_nid(NID_secp256k1, curve));
}

TEST(EcKeyTest, GenerateAndPrivateHexRoundTrip)
{
    for (const auto curve : k_all_curves) {
        EcKey key;
        ASSERT_TRUE(EcKey::generate(curve, key));
        ASSERT_TRUE(static_cast<bool>(key));
        EXPECT_EQ(key.curve(), curve);
        EXPECT_TRUE(key.has_private_key());

        std::string hex;
        ASSERT_TRUE(key.private_hex(hex));
        EXPECT_FALSE(hex.empty());
        EXPECT_EQ(hex.size() % 2, 0U);

        EcKey loaded;
        ASSERT_TRUE(EcKey::from_private_hex(curve, hex, loaded));
        EXPECT_TRUE(loaded.has_private_key());
        EXPECT_TRUE(loaded.same_public_key(key));

        std::string hex_again;
        ASSERT_TRUE(loaded.private_hex(hex_again));
        EXPECT_EQ(hex_again, hex);
    }
}

TEST(EcKeyTest, FromPrivateHexRejectsBadInput)
{
    EcKey key;
    ASSERT_TRUE(EcKey::generate(EcCurve::P256, key));
    std::string hex;
    ASSERT_TRUE(key.private_hex(hex));

    EcKey out;
    EXPECT_FALSE(EcKey::from_private_hex(EcCurve::P256, "", out));
    EXPECT_FALSE(EcKey::from_private_hex(EcCurve::P256, hex.substr(1), out)); // odd length
    std::string bad = hex;
    bad[0]          = 'z';
    EXPECT_FALSE(EcKey::from_private_hex(EcCurve::P256, bad, out));
    EXPECT_FALSE(EcKey::from_private_hex(EcCurve::P256, hex + "00", out)); // trailing bytes
    EXPECT_FALSE(EcKey::from_private_hex(EcCurve::P384, hex, out));        // wrong curve
    EXPECT_FALSE(static_cast<bool>(out));
}

TEST(EcKeyTest, PublicDerRoundTrip)
{
    for (const auto curve : k_all_curves) {
        EcKey key;
        ASSERT_TRUE(EcKey::generate(curve, key));
        mapf::crypto::EcCurveInfo info{};
        ASSERT_TRUE(mapf::crypto::curve_info(curve, info));

        // The uncompressed form must match what OpenSSL writes itself.
        std::vector<uint8_t> uncompressed;
        ASSERT_TRUE(key.public_der(EcKey::PointFormat::Uncompressed, uncompressed));
        const int openssl_len = i2d_PUBKEY(key.get(), nullptr);
        ASSERT_GT(openssl_len, 0);
        std::vector<uint8_t> openssl_der(static_cast<size_t>(openssl_len));
        auto ptr = openssl_der.data();
        ASSERT_EQ(i2d_PUBKEY(key.get(), &ptr), openssl_len);
        EXPECT_EQ(uncompressed, openssl_der);

        std::vector<uint8_t> compressed;
        ASSERT_TRUE(key.public_der(EcKey::PointFormat::Compressed, compressed));
        EXPECT_LT(compressed.size(), uncompressed.size());
        if (curve == EcCurve::P256) {
            EXPECT_EQ(compressed.size(), 59U); // 0x30 0x39 ... as used in DPP URIs
        }

        for (const auto *der : {&compressed, &uncompressed}) {
            EcKey loaded;
            ASSERT_TRUE(EcKey::from_public_der(der->data(), der->size(), loaded));
            EXPECT_EQ(loaded.curve(), curve);
            EXPECT_FALSE(loaded.has_private_key());
            EXPECT_TRUE(loaded.same_public_key(key));
            std::string hex;
            EXPECT_FALSE(loaded.private_hex(hex));
        }

        EcKey out;
        auto trailing = compressed;
        trailing.push_back(0);
        EXPECT_FALSE(EcKey::from_public_der(trailing.data(), trailing.size(), out));
        EXPECT_FALSE(EcKey::from_public_der(compressed.data(), compressed.size() - 1, out));
        EXPECT_FALSE(EcKey::from_public_der(nullptr, 0, out));
    }
}

TEST(EcKeyTest, PublicXyRoundTrip)
{
    for (const auto curve : k_all_curves) {
        EcKey key;
        ASSERT_TRUE(EcKey::generate(curve, key));
        mapf::crypto::EcCurveInfo info{};
        ASSERT_TRUE(mapf::crypto::curve_info(curve, info));

        std::vector<uint8_t> xy;
        ASSERT_TRUE(key.public_xy(xy));
        ASSERT_EQ(xy.size(), 2 * info.coord_len);
        std::vector<uint8_t> x;
        ASSERT_TRUE(key.public_x(x));
        EXPECT_EQ(x, std::vector<uint8_t>(xy.begin(), xy.begin() + info.coord_len));

        EcKey loaded;
        ASSERT_TRUE(EcKey::from_public_xy(curve, xy.data(), xy.size(), loaded));
        EXPECT_TRUE(loaded.same_public_key(key));

        EcKey out;
        EXPECT_FALSE(EcKey::from_public_xy(curve, xy.data(), xy.size() - 1, out));
        auto off_curve = xy;
        off_curve.back() ^= 0x01;
        EXPECT_FALSE(EcKey::from_public_xy(curve, off_curve.data(), off_curve.size(), out));
    }
}

TEST(EcKeyTest, PublicKeyHashAndCompare)
{
    EcKey first;
    EcKey second;
    ASSERT_TRUE(EcKey::generate(EcCurve::P256, first));
    ASSERT_TRUE(EcKey::generate(EcCurve::P256, second));

    std::vector<uint8_t> hash_first;
    std::vector<uint8_t> hash_second;
    ASSERT_TRUE(first.public_key_hash(hash_first));
    ASSERT_TRUE(second.public_key_hash(hash_second));
    EXPECT_EQ(hash_first.size(), 32U);
    EXPECT_NE(hash_first, hash_second);
    EXPECT_FALSE(first.same_public_key(second));
    EXPECT_TRUE(first.same_public_key(first));

    // The hash covers the compressed DER, so a public-only copy hashes the same.
    std::vector<uint8_t> der;
    ASSERT_TRUE(first.public_der(EcKey::PointFormat::Uncompressed, der));
    EcKey copy;
    ASSERT_TRUE(EcKey::from_public_der(der.data(), der.size(), copy));
    std::vector<uint8_t> hash_copy;
    ASSERT_TRUE(copy.public_key_hash(hash_copy));
    EXPECT_EQ(hash_copy, hash_first);
}

TEST(EcKeyTest, EmptyAndReleasedKey)
{
    EcKey empty;
    EXPECT_FALSE(static_cast<bool>(empty));
    EXPECT_FALSE(empty.has_private_key());
    std::vector<uint8_t> out;
    EXPECT_FALSE(empty.public_xy(out));
    EXPECT_FALSE(empty.public_key_hash(out));
    EXPECT_FALSE(empty.same_public_key(empty));

    EcKey key;
    ASSERT_TRUE(EcKey::generate(EcCurve::P256, key));
    mapf::crypto::EvpPkeyPtr raw = key.release();
    EXPECT_TRUE(static_cast<bool>(raw));
    EXPECT_FALSE(static_cast<bool>(key));

    EcKey adopted(std::move(raw));
    EXPECT_TRUE(static_cast<bool>(adopted));
    EXPECT_TRUE(adopted.has_private_key());
}
