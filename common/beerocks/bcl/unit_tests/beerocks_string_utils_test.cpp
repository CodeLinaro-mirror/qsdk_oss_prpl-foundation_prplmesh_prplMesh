/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_string_utils.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

namespace {

std::string base64url_encode(const std::string &in)
{
    static const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8) | uint8_t(in[i + 2]);
        out += tbl[(v >> 18) & 0x3f];
        out += tbl[(v >> 12) & 0x3f];
        out += tbl[(v >> 6) & 0x3f];
        out += tbl[v & 0x3f];
    }
    if (i + 1 == in.size()) {
        uint32_t v = uint8_t(in[i]) << 16;
        out += tbl[(v >> 18) & 0x3f];
        out += tbl[(v >> 12) & 0x3f];
    } else if (i + 2 == in.size()) {
        uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i + 1]) << 8);
        out += tbl[(v >> 18) & 0x3f];
        out += tbl[(v >> 12) & 0x3f];
        out += tbl[(v >> 6) & 0x3f];
    }
    return out;
}

TEST(StringUtilsBase64UrlTest, decodes_padded_free_input)
{
    std::string out;
    ASSERT_TRUE(beerocks::string_utils::base64_url_decode("Zm9vYmFy", out));
    EXPECT_EQ("foobar", out);
}

TEST(StringUtilsBase64UrlTest, decodes_unpadded_input)
{
    std::string out;
    ASSERT_TRUE(beerocks::string_utils::base64_url_decode("Zm9vYg", out));
    EXPECT_EQ("foob", out);
    ASSERT_TRUE(beerocks::string_utils::base64_url_decode("Zm9vYmE", out));
    EXPECT_EQ("fooba", out);
}

TEST(StringUtilsBase64UrlTest, invalid_character_fails)
{
    std::string out = "stale";
    EXPECT_FALSE(beerocks::string_utils::base64_url_decode("Zm9v$mFy", out));
}

TEST(StringUtilsBase64UrlTest, long_binary_roundtrip)
{
    std::string in;
    for (size_t i = 0; i < 3001; ++i) {
        in.push_back(static_cast<char>((i * 31 + 7) & 0xff));
    }
    std::string out;
    ASSERT_TRUE(beerocks::string_utils::base64_url_decode(base64url_encode(in), out));
    EXPECT_EQ(in, out);
}

} // namespace
