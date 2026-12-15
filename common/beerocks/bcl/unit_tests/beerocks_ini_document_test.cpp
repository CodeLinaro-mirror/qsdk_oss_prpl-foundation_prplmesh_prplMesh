/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_ini_document.h>

#include <gtest/gtest.h>

#include <string>
#include <utility>

using beerocks::IniDocument;

namespace {

TEST(IniDocumentTest, get_finds_trimmed_value_in_section)
{
    IniDocument doc;
    doc.parse("# comment\n[a]\nkey=1\n[ b ]\n  key  =  2  \n");
    std::string value;
    ASSERT_TRUE(doc.get("a", "key", value));
    EXPECT_EQ(value, "1");
    ASSERT_TRUE(doc.get("b", "key", value));
    EXPECT_EQ(value, "2");
}

TEST(IniDocumentTest, get_missing_key_leaves_value)
{
    IniDocument doc;
    doc.parse("[a]\nkey=1\n");
    std::string value = "unchanged";
    EXPECT_FALSE(doc.get("a", "other", value));
    EXPECT_FALSE(doc.get("b", "key", value));
    EXPECT_EQ(value, "unchanged");
}

TEST(IniDocumentTest, set_keeps_foreign_lines_verbatim)
{
    IniDocument doc;
    doc.parse("; header\n[a]\n  key = old\ngarbage line\n[b]\nx=1\n");
    doc.set("a", "key", "new");
    EXPECT_EQ(doc.serialize(), "; header\n[a]\nkey=new\ngarbage line\n[b]\nx=1\n");
}

TEST(IniDocumentTest, set_adds_key_at_end_of_existing_section)
{
    IniDocument doc;
    doc.parse("[a]\nx=1\n\n[b]\ny=2\n");
    doc.set("a", "z", "3");
    EXPECT_EQ(doc.serialize(), "[a]\nx=1\nz=3\n\n[b]\ny=2\n");
}

TEST(IniDocumentTest, set_on_empty_document_matches_legacy_store_format)
{
    IniDocument doc;
    doc.set("dpp_enrollee_keys", "bootstrap_key", "00ff");
    EXPECT_EQ(doc.serialize(), "[dpp_enrollee_keys]\nbootstrap_key=00ff\n");
}

TEST(IniDocumentTest, set_fills_empty_value)
{
    IniDocument doc;
    doc.parse("[dpp_controller_keys]\ncsign_key=\n");
    doc.set("dpp_controller_keys", "csign_key", "abcd");
    EXPECT_EQ(doc.serialize(), "[dpp_controller_keys]\ncsign_key=abcd\n");
}
TEST(IniDocumentTest, erase_removes_all_duplicates)
{
    IniDocument doc;
    doc.parse("[a]\nk=1\nother=2\nk=3\n[b]\nk=4\n");
    EXPECT_TRUE(doc.erase("a", "k"));
    EXPECT_FALSE(doc.erase("a", "k"));
    EXPECT_EQ(doc.serialize(), "[a]\nother=2\n[b]\nk=4\n");
}

TEST(IniDocumentTest, crlf_input_is_accepted)
{
    IniDocument doc;
    doc.parse("[a]\r\nkey=1\r\n");
    std::string value;
    ASSERT_TRUE(doc.get("a", "key", value));
    EXPECT_EQ(value, "1");
    EXPECT_EQ(doc.serialize(), "[a]\nkey=1\n");
}

TEST(IniDocumentTest, key_before_first_section_has_empty_section)
{
    IniDocument doc;
    doc.parse("top=1\n[a]\nkey=2\n");
    std::string value;
    ASSERT_TRUE(doc.get("", "top", value));
    EXPECT_EQ(value, "1");
    EXPECT_FALSE(doc.get("a", "top", value));
}

TEST(IniDocumentTest, value_may_contain_equal_sign)
{
    IniDocument doc;
    doc.parse("[a]\nuri=DPP:K:abc==;;\n");
    std::string value;
    ASSERT_TRUE(doc.get("a", "uri", value));
    EXPECT_EQ(value, "DPP:K:abc==;;");
}

TEST(IniDocumentTest, last_line_without_newline_is_kept)
{
    IniDocument doc;
    doc.parse("[a]\nkey=1");
    EXPECT_EQ(doc.serialize(), "[a]\nkey=1\n");
}

TEST(IniDocumentTest, has_section_matches_trimmed_headers_only)
{
    IniDocument doc;
    doc.parse("top=1\n; [c]\n[ a ]\n");
    EXPECT_TRUE(doc.has_section("a"));
    EXPECT_FALSE(doc.has_section("c"));
    EXPECT_FALSE(doc.has_section(""));
}

TEST(IniDocumentTest, clear_and_move)
{
    IniDocument doc;
    doc.parse("[a]\nkey=1\n");
    EXPECT_FALSE(doc.empty());

    IniDocument moved(std::move(doc));
    EXPECT_FALSE(moved.empty());

    IniDocument assigned;
    assigned.parse("[b]\nx=2\n");
    assigned = std::move(moved);
    std::string value;
    EXPECT_TRUE(assigned.get("a", "key", value));
    EXPECT_FALSE(assigned.get("b", "x", value));

    assigned.clear();
    EXPECT_TRUE(assigned.empty());
    EXPECT_EQ(assigned.serialize(), "");
}

} // namespace
