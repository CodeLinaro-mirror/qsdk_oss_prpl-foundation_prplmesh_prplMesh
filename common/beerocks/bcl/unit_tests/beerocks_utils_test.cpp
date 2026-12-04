/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_utils.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace {

TEST(BeerocksUtilsTest, extract_prefix_from_iface_name)
{
    std::unordered_map<std::string, std::string> maps = {
        /* success cases */
        {"wl", "wl"},
        {"wlan0", "wlan"},
        {"wlan0.0", "wlan"},
        {"eth10.10", "eth"},
        {"eth1p0.10", "eth1p"},
        {"wlan1-1", "wlan"},
        /* error cases */
        {"", ""},
        {"10", ""},
        {"eth10.x10", ""},
        {"eth10.10x", ""},
        {"wlan1-2.sta1", ""},
        {"wlan1-1.1", "wlan1-"},
    };

    for (auto &it : maps) {
        ASSERT_STREQ(beerocks::utils::get_prefix_from_iface_string(it.first).c_str(),
                     it.second.c_str());
    }
}

TEST(BeerocksUtilsTest, check_allowed_iface_prefix_regardless_name_format)
{
    std::map<std::pair<std::string, bool>, bool> maps = {
        /* success cases */
        {std::make_pair("wl", false), true},
        {std::make_pair("wlan", false), true},
        {std::make_pair("wl1.1", true), true},
        {std::make_pair("wlan0", true), true},
        {std::make_pair("wlx0", true), true},
        {std::make_pair("wlan1-2", true), true},
        {std::make_pair("wlan1-2.sta1", true), true},
        /* error cases */
        {std::make_pair("lwl", true), false},
        {std::make_pair("wl0", false), false},
        {std::make_pair("wlan1-2", false), false},
        {std::make_pair("eth0", false), false},
        {std::make_pair("eth0", true), false}};

    for (auto &it : maps) {
        ASSERT_EQ(beerocks::utils::is_allowed_ifname_prefix(it.first.first, it.first.second),
                  it.second);
    }
}

TEST(BeerocksUtilsTest, extract_ids_from_iface_name)
{
    std::unordered_map<std::string, std::pair<int8_t, int8_t>> maps = {
        /* success cases */
        {"wl0", std::make_pair(0, beerocks::IFACE_RADIO_ID)},
        {"wl1", std::make_pair(1, beerocks::IFACE_RADIO_ID)},
        {"wl1.0", std::make_pair(1, 0)},
        {"wlan1", std::make_pair(1, beerocks::IFACE_RADIO_ID)},
        {"wlan1-2", std::make_pair(1, 2)},
        /* error cases */
        {"wl", std::make_pair(beerocks::IFACE_ID_INVALID, beerocks::IFACE_ID_INVALID)},
        {"eth1", std::make_pair(beerocks::IFACE_ID_INVALID, beerocks::IFACE_ID_INVALID)},
        {"wl1.100", std::make_pair(1, beerocks::IFACE_ID_INVALID)},
        {"wlan2-100", std::make_pair(2, beerocks::IFACE_ID_INVALID)},
        {"wlan1-2.sta1", std::make_pair(beerocks::IFACE_ID_INVALID, beerocks::IFACE_ID_INVALID)},
        {"wlan1-2.1", std::make_pair(beerocks::IFACE_ID_INVALID, beerocks::IFACE_ID_INVALID)},
    };

    for (auto &it : maps) {
        auto iface_ids = beerocks::utils::get_ids_from_iface_string(it.first);
        ASSERT_EQ(iface_ids.iface_id, it.second.first);
        ASSERT_EQ(iface_ids.vap_id, it.second.second);
    }
}

TEST(BeerocksUtilsTest, format_iface_name_from_ids)
{
    std::map<std::pair<std::string, int8_t>, std::string> maps = {
        /* success cases */
        {std::make_pair("wl0", beerocks::IFACE_RADIO_ID), "wl0"},
        {std::make_pair("wlan1", beerocks::IFACE_RADIO_ID), "wlan1"},
        {std::make_pair("wl1.1", 2), "wl1.2"},
        {std::make_pair("wlan0-1", 2), "wlan0-2"},
        {std::make_pair("wlan0-1", beerocks::IFACE_RADIO_ID), "wlan0"},
        {std::make_pair("wl0", 0), "wl0.0"},
        {std::make_pair("wlan1", 1), "wlan1.1"},
        /* error cases */
        {std::make_pair("wl", 0), ""},
        {std::make_pair("wlx0", 0), ""},
        {std::make_pair("wlx0", beerocks::IFACE_RADIO_ID), ""},
        {std::make_pair("wlan1-2", beerocks::IFACE_VAP_ID_MAX + 1), ""},
        {std::make_pair("eth0", 0), ""}};

    for (auto &it : maps) {
        auto result =
            beerocks::utils::get_iface_string_from_iface_vap_ids(it.first.first, it.first.second);
        ASSERT_STREQ(result.c_str(), it.second.c_str());
    }
}

TEST(BeerocksUtilsTest, bytes_to_hex_string_should_convert_bytes)
{
    const uint8_t bytes[] = {0x12, 0xab, 0x00, 0xff};

    EXPECT_EQ("12ab00ff", beerocks::string_utils::bytes_to_hex_string(bytes, sizeof(bytes)));
}

TEST(BeerocksUtilsTest, bytes_to_hex_string_should_return_empty_for_empty_input)
{
    EXPECT_TRUE(beerocks::string_utils::bytes_to_hex_string(nullptr, 0).empty());
}

class ScopedTimezone {
public:
    explicit ScopedTimezone(const char *tz)
    {
        const char *old_tz = std::getenv("TZ");
        if (old_tz) {
            m_had_tz = true;
            m_old_tz = old_tz;
        }
        setenv("TZ", tz, 1);
        tzset();
    }

    ~ScopedTimezone()
    {
        if (m_had_tz) {
            setenv("TZ", m_old_tz.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    }

private:
    bool m_had_tz = false;
    std::string m_old_tz;
};

std::chrono::system_clock::time_point make_time_point(int64_t sec, int64_t nsec = 0)
{
    const auto total_ns = std::chrono::seconds(sec) + std::chrono::nanoseconds(nsec);
    return std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(total_ns));
}

TEST(BeerocksUtilsTest, get_iso_8601_timestamp_string_formats_utc_across_timezones)
{
    const auto winter_instant = make_time_point(1795787431, 335934464);
    const auto summer_instant = make_time_point(1782907200, 0);

    const std::vector<const char *> timezones = {
        "UTC0", "CST-8", "<+04>-4", "EST5EDT,M3.2.0,M11.1.0", "IST-2IDT,M3.4.4/26,M10.5.0",
    };

    for (const char *tz : timezones) {
        ScopedTimezone scoped_tz(tz);
        EXPECT_EQ("2026-11-27T13:50:31.335934464Z",
                  beerocks::utils::get_ISO_8601_timestamp_string(winter_instant))
            << "Failed winter UTC formatting under TZ=" << tz;
        EXPECT_EQ("2026-07-01T12:00:00.000000000Z",
                  beerocks::utils::get_ISO_8601_timestamp_string(summer_instant))
            << "Failed summer UTC formatting under TZ=" << tz;
    }
}

TEST(BeerocksUtilsTest, get_iso_8601_timestamp_string_zero_pads_fractional_seconds)
{
    ScopedTimezone scoped_tz("CST-8");

    EXPECT_EQ("2026-11-27T13:50:31.000000000Z",
              beerocks::utils::get_ISO_8601_timestamp_string(make_time_point(1795787431, 0)));
    EXPECT_EQ("2026-11-27T13:50:31.000000005Z",
              beerocks::utils::get_ISO_8601_timestamp_string(make_time_point(1795787431, 5)));
    EXPECT_EQ("2026-11-27T13:50:31.000010000Z",
              beerocks::utils::get_ISO_8601_timestamp_string(make_time_point(1795787431, 10000)));
    EXPECT_EQ("2026-11-27T13:50:31.035934464Z", beerocks::utils::get_ISO_8601_timestamp_string(
                                                    make_time_point(1795787431, 35934464)));
    EXPECT_EQ("2026-11-27T13:50:31.987654321Z", beerocks::utils::get_ISO_8601_timestamp_string(
                                                    make_time_point(1795787431, 987654321)));
    EXPECT_EQ("1969-12-31T23:59:59.500000000Z",
              beerocks::utils::get_ISO_8601_timestamp_string(make_time_point(0, -500000000)));
}

TEST(BeerocksUtilsTest, get_iso_8601_timestamp_string_handles_clock_minimum)
{
    using Clock = std::chrono::system_clock;
    if (!std::is_same<Clock::duration, std::chrono::nanoseconds>::value ||
        std::numeric_limits<Clock::duration::rep>::digits != 63) {
        GTEST_SKIP() << "The expected minimum date is for a signed 64-bit nanosecond clock";
    }

    const auto stamp = beerocks::utils::get_ISO_8601_timestamp_string(Clock::time_point::min());
    if (std::numeric_limits<std::time_t>::min() > -9223372037LL) {
        EXPECT_TRUE(stamp.empty());
    } else {
        EXPECT_EQ("1677-09-21T00:12:43.145224192Z", stamp);
    }
}

} // namespace
