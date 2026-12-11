/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_secure_file.h>

#include <gtest/gtest.h>

#include <ftw.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

using beerocks::SecureFile;

namespace {

int remove_entry(const char *path, const struct stat *, int, struct FTW *)
{
    return ::remove(path);
}

class SecureFileTest : public ::testing::Test {
protected:
    void SetUp() override
    {
        char tmpl[] = "/tmp/bcl_secure_file_XXXXXX";
        ASSERT_NE(mkdtemp(tmpl), nullptr);
        m_dir  = tmpl;
        m_path = m_dir + "/store.conf";
    }

    void TearDown() override
    {
        EXPECT_EQ(nftw(m_dir.c_str(), remove_entry, 8, FTW_DEPTH | FTW_PHYS), 0);
    }

    static void put(const std::string &path, const std::string &content, mode_t mode)
    {
        std::ofstream(path) << content;
        ASSERT_EQ(chmod(path.c_str(), mode), 0);
    }

    static std::string get(const std::string &path)
    {
        std::ifstream in(path);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    static mode_t mode_of(const std::string &path)
    {
        struct stat st = {};
        EXPECT_EQ(lstat(path.c_str(), &st), 0);
        return st.st_mode & 0777;
    }

    std::string m_dir;
    std::string m_path;
    std::string m_content;
    std::string m_error;
    std::string m_warning;
};
TEST_F(SecureFileTest, write_then_read_round_trip)
{
    SecureFile file(m_path);
    ASSERT_TRUE(file.write("key=00ff\n", m_error)) << m_error;
    EXPECT_EQ(mode_of(m_path), 0600u);
    EXPECT_NE(access((m_path + ".tmp").c_str(), F_OK), 0);

    EXPECT_EQ(file.read(m_content, m_error, m_warning), SecureFile::eReadResult::OK);
    EXPECT_EQ(m_content, "key=00ff\n");
    EXPECT_TRUE(m_error.empty());
    EXPECT_TRUE(m_warning.empty());
}

TEST_F(SecureFileTest, missing_file_is_not_found)
{
    SecureFile file(m_path);
    EXPECT_EQ(file.read(m_content, m_error, m_warning), SecureFile::eReadResult::NOT_FOUND);
    EXPECT_TRUE(m_content.empty());
    EXPECT_TRUE(m_error.empty());
}

TEST_F(SecureFileTest, open_permissions_are_tightened)
{
    put(m_path, "x\n", 0644);
    SecureFile file(m_path);
    EXPECT_EQ(file.read(m_content, m_error, m_warning), SecureFile::eReadResult::OK);
    EXPECT_EQ(m_content, "x\n");
    EXPECT_FALSE(m_warning.empty());
    EXPECT_EQ(mode_of(m_path), 0600u);
}

TEST_F(SecureFileTest, symlink_is_refused)
{
    const std::string target = m_dir + "/target";
    put(target, "x\n", 0600);
    ASSERT_EQ(symlink(target.c_str(), m_path.c_str()), 0);
    SecureFile file(m_path);
    EXPECT_EQ(file.read(m_content, m_error, m_warning), SecureFile::eReadResult::FAILED);
    EXPECT_FALSE(m_error.empty());
    EXPECT_TRUE(m_content.empty());
}

TEST_F(SecureFileTest, directory_is_refused)
{
    ASSERT_EQ(mkdir(m_path.c_str(), 0700), 0);
    SecureFile file(m_path);
    EXPECT_EQ(file.read(m_content, m_error, m_warning), SecureFile::eReadResult::FAILED);
    EXPECT_FALSE(m_error.empty());
}

TEST_F(SecureFileTest, oversized_file_is_too_large)
{
    put(m_path, "12345", 0600);
    SecureFile file(m_path, 4);
    EXPECT_EQ(file.read(m_content, m_error, m_warning), SecureFile::eReadResult::TOO_LARGE);
    EXPECT_TRUE(m_content.empty());
}

TEST_F(SecureFileTest, write_replaces_content)
{
    SecureFile file(m_path);
    ASSERT_TRUE(file.write("first, longer content\n", m_error)) << m_error;
    ASSERT_TRUE(file.write("second\n", m_error)) << m_error;
    EXPECT_EQ(get(m_path), "second\n");
}

TEST_F(SecureFileTest, symlinked_tmp_fails_and_keeps_target)
{
    put(m_path, "old\n", 0600);
    const std::string other = m_dir + "/other";
    put(other, "other\n", 0600);
    ASSERT_EQ(symlink(other.c_str(), (m_path + ".tmp").c_str()), 0);

    SecureFile file(m_path);
    EXPECT_FALSE(file.write("new\n", m_error));
    EXPECT_FALSE(m_error.empty());
    EXPECT_EQ(get(m_path), "old\n");
    EXPECT_EQ(get(other), "other\n");
}
TEST_F(SecureFileTest, missing_parent_directory_is_created)
{
    const std::string path = m_dir + "/sub/store.conf";
    SecureFile file(path);
    ASSERT_TRUE(file.write("x\n", m_error)) << m_error;
    EXPECT_EQ(get(path), "x\n");
}

TEST_F(SecureFileTest, remove_deletes_and_tolerates_missing)
{
    SecureFile file(m_path);
    ASSERT_TRUE(file.write("x\n", m_error)) << m_error;
    EXPECT_TRUE(file.remove(m_error)) << m_error;
    EXPECT_NE(access(m_path.c_str(), F_OK), 0);
    EXPECT_TRUE(file.remove(m_error)) << m_error;
}

TEST(SecureWipeTest, empties_the_string)
{
    std::string secret = "0123456789abcdef0123456789abcdef";
    beerocks::secure_wipe(secret);
    EXPECT_TRUE(secret.empty());
}

TEST(SecureFileReadResultTest, to_string_names)
{
    EXPECT_STREQ(beerocks::to_string(SecureFile::eReadResult::OK), "OK");
    EXPECT_STREQ(beerocks::to_string(SecureFile::eReadResult::NOT_FOUND), "NOT_FOUND");
    EXPECT_STREQ(beerocks::to_string(SecureFile::eReadResult::TOO_LARGE), "TOO_LARGE");
    EXPECT_STREQ(beerocks::to_string(SecureFile::eReadResult::FAILED), "FAILED");
}

} // namespace
