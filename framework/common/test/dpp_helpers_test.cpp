/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <mapf/common/base64url.h>
#include <mapf/common/dpp_uri.h>
#include <mapf/common/ec_key.h>
#include <mapf/common/secure_clear.h>

#include <gtest/gtest.h>

#include <openssl/obj_mac.h>
#include <openssl/x509.h>

#include <array>
#include <string>
#include <utility>
#include <vector>

using mapf::crypto::EcCurve;
using mapf::crypto::EcKey;
using mapf::dpp::BootstrapChannel;
using mapf::dpp::BootstrapUri;
using mapf::encoding::base64_decode_lenient;
using mapf::encoding::base64_encode;
using mapf::encoding::base64url_decode;
using mapf::encoding::base64url_encode;

namespace {

/**
 * @brief Convert a string to its bytes.
 *
 * @param[in] str String to convert.
 * @return The characters of str as bytes, without a terminating NUL.
 */
std::vector<uint8_t> bytes(const std::string &str) { return {str.begin(), str.end()}; }

/**
 * @brief Convert bytes to a string.
 *
 * @param[in] data Bytes to convert.
 * @return A string with the bytes of data as its characters.
 */
std::string text(const std::vector<uint8_t> &data) { return {data.begin(), data.end()}; }

const EcCurve k_all_curves[] = {EcCurve::P256, EcCurve::P384, EcCurve::P521};

// RFC 4648 section 10 vectors.
// cppcheck-suppress syntaxError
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

/**
 * @brief Generate a P-256 key pair for a test.
 *
 * @return The new key, or an empty key if generation failed; the test then
 * fails at its first use of the key.
 */
EcKey make_key()
{
    EcKey key;
    EcKey::generate(EcCurve::P256, key);
    return key;
}

/**
 * @brief Encode the public key as it appears in the K: field of a DPP URI.
 *
 * @param[in] key Key to encode.
 * @return Base64 of the DER public key with a compressed point, or "" if
 * the key cannot be exported.
 */
std::string key_text(const EcKey &key)
{
    std::vector<uint8_t> der;
    key.public_der(EcKey::PointFormat::Compressed, der);
    return base64_encode(der.data(), der.size());
}
TEST(BootstrapUriTest, BuildAndParseRoundTrip)
{
    const EcKey key = make_key();
    BootstrapUri uri;
    EXPECT_EQ(uri.to_string(), "");
    ASSERT_TRUE(uri.set_public_key(key));
    EXPECT_EQ(uri.to_string(), "DPP:K:" + key_text(key) + ";;");

    uri.set_channels({{81, 1}, {81, 6}, {115, 36}});
    uri.set_mac({0x02, 0xAB, 0xcd, 0x00, 0x11, 0xff});
    ASSERT_TRUE(uri.set_info("box-b"));
    uri.set_version(2);
    ASSERT_TRUE(uri.set_host("192.168.1.1"));
    const std::string expected =
        "DPP:C:81/1,6,115/36;M:02abcd0011ff;I:box-b;V:2;H:192.168.1.1;K:" + key_text(key) + ";;";
    EXPECT_EQ(uri.to_string(), expected);

    BootstrapUri parsed;
    std::string error;
    ASSERT_TRUE(BootstrapUri::parse(expected, parsed, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(parsed.to_string(), expected);
    EXPECT_EQ(parsed.channels(), uri.channels());
    std::array<uint8_t, 6> mac{};
    ASSERT_TRUE(parsed.mac(mac));
    EXPECT_EQ(mac, (std::array<uint8_t, 6>{0x02, 0xab, 0xcd, 0x00, 0x11, 0xff}));
    EXPECT_EQ(parsed.info(), "box-b");
    EXPECT_EQ(parsed.version(), 2);
    EXPECT_EQ(parsed.host(), "192.168.1.1");
    EXPECT_TRUE(parsed.matches(key));
    EXPECT_FALSE(parsed.matches(make_key()));

    EcKey loaded;
    ASSERT_TRUE(parsed.public_key(loaded));
    EXPECT_TRUE(loaded.same_public_key(key));
}

TEST(BootstrapUriTest, ParseAcceptsVariants)
{
    const EcKey key = make_key();
    std::vector<uint8_t> der;
    ASSERT_TRUE(key.public_der(EcKey::PointFormat::Compressed, der));
    const std::string url_key = base64url_encode(der.data(), der.size());

    BootstrapUri parsed;
    std::string error;
    // URL alphabet without padding, whitespace around, empty and unknown fields.
    ASSERT_TRUE(BootstrapUri::parse("  \tDPP:;X:future;K:" + url_key + ";;\r\n", parsed, error))
        << error;
    EXPECT_TRUE(parsed.matches(key));
    std::array<uint8_t, 6> mac{};
    EXPECT_FALSE(parsed.mac(mac));
    EXPECT_EQ(parsed.version(), 0);
    EXPECT_TRUE(parsed.channels().empty());

    // Uppercase MAC, uncompressed key, op class repeated later in the list.
    std::vector<uint8_t> full;
    ASSERT_TRUE(key.public_der(EcKey::PointFormat::Uncompressed, full));
    ASSERT_TRUE(BootstrapUri::parse(
        "DPP:C:81/1,115/36,81/6;M:AABBCCDDEEFF;K:" + base64_encode(full.data(), full.size()) + ";;",
        parsed, error))
        << error;
    EXPECT_TRUE(parsed.matches(key));
    const std::vector<BootstrapChannel> channels = {{81, 1}, {115, 36}, {81, 6}};
    EXPECT_EQ(parsed.channels(), channels);
}
TEST(BootstrapUriTest, ParseRejectsInvalidUris)
{
    const std::string k = "K:" + key_text(make_key()) + ";;";
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"", "missing DPP prefix"},
        {"dpp:" + k, "missing DPP prefix"},
        {"DPP:K:abc;", "missing DPP suffix"},
        {"DPP:;;", "empty DPP payload"},
        {"DPP:;;;", "missing K field"},
        {"DPP:V:2;;", "missing K field"},
        {"DPP:Vx2;" + k, "invalid DPP field format"},
        {"DPP:V:;" + k, "empty V field"},
        {"DPP:V:2;V:2;" + k, "duplicate V field"},
        {"DPP:V:256;" + k, "invalid version"},
        {"DPP:V:-1;" + k, "invalid version"},
        {"DPP:M:0011223344;" + k, "invalid MAC address"},
        {"DPP:M:00112233445g;" + k, "invalid MAC address"},
        {"DPP:C:1;" + k, "channel without operating class in channel list"},
        {"DPP:C:0/1;" + k, "invalid operating class in channel list"},
        {"DPP:C:81/0;" + k, "invalid channel in channel list"},
        {"DPP:C:81/1,;" + k, "invalid channel in channel list"},
        {"DPP:C:81/1,1;" + k, "duplicate channel in channel list"},
        {"DPP:C:81/1;C:81/6;" + k, "duplicate C field"},
        {"DPP:K:****;;", "invalid base64 in public key"},
        {"DPP:K:AAAA;;", "invalid public key"},
        {"DPP:H:" + std::string(256, 'h') + ";" + k, "invalid host field"},
        {"DPP:I:bad\x01;" + k, "invalid information field"},
    };
    for (const auto &test_case : cases) {
        BootstrapUri parsed;
        parsed.set_version(7);
        std::string error;
        EXPECT_FALSE(BootstrapUri::parse(test_case.first, parsed, error)) << test_case.first;
        EXPECT_EQ(error, test_case.second) << test_case.first;
        EXPECT_EQ(parsed.version(), 0) << "out must be reset: " << test_case.first;
    }
}

TEST(BootstrapUriTest, SettersValidateInput)
{
    BootstrapUri uri;
    EXPECT_FALSE(uri.set_info("a;b"));
    EXPECT_FALSE(uri.set_info("tab\there"));
    EXPECT_TRUE(uri.set_info("ok info"));
    EXPECT_FALSE(uri.set_host(std::string(256, 'h')));
    EXPECT_TRUE(uri.set_host(std::string(255, 'h')));
    EXPECT_EQ(uri.info(), "ok info");

    uri.set_mac({1, 2, 3, 4, 5, 6});
    std::array<uint8_t, 6> mac{};
    EXPECT_TRUE(uri.mac(mac));
    uri.clear_mac();
    EXPECT_FALSE(uri.mac(mac));

    const EcKey key = make_key();
    ASSERT_TRUE(uri.set_public_key(key));
    EXPECT_TRUE(uri.matches(key));
    EcKey empty;
    EXPECT_FALSE(uri.set_public_key(empty));
    EXPECT_FALSE(uri.matches(empty));
}

} // namespace
