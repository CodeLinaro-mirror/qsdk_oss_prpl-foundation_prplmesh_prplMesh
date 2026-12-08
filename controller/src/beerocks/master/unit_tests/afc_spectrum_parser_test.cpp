/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "../afc_spectrum_parser.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace {

// 2026-12-02T12:00:00Z
constexpr std::time_t NOW = 1796212800;

/* Build JSON with \x22 instead of \", which confuses cppcheck 2.4. */
std::string quoted(const std::string &key) { return std::string("\x22") + key + "\x22"; }

son::afc_spectrum_parser::sAvailableChannel make_channel(uint8_t op_class, uint8_t channel,
                                                         int8_t max_eirp_dbm, bool max_eirp_valid)
{
    son::afc_spectrum_parser::sAvailableChannel entry;
    entry.operating_class = op_class;
    entry.channel         = channel;
    entry.max_eirp_dbm    = max_eirp_dbm;
    entry.max_eirp_valid  = max_eirp_valid;
    return entry;
}

std::string inquiry_request(const std::string &request_id)
{
    return std::string("{") + quoted("availableSpectrumInquiryRequests") + ":[{" +
           quoted("requestId") + ":" + quoted(request_id) + "}]}";
}

std::string inquiry_response(const std::string &request_id, int response_code,
                             const std::string &expire_time)
{
    std::string response = std::string("{") + quoted("availableSpectrumInquiryResponses") + ":[{" +
                           quoted("requestId") + ":" + quoted(request_id) + ",";
    if (!expire_time.empty()) {
        response += quoted("availabilityExpireTime") + ":" + quoted(expire_time) + ",";
    }
    response += quoted("response") + ":{" + quoted("responseCode") + ":" +
                std::to_string(response_code) + "}}]}";
    return response;
}

} // namespace

namespace son {
namespace tests {

TEST(afc_spectrum_parser, parses_available_channel_info_and_max_eirp)
{
    const std::string response_json =
        std::string("{") + quoted("availableSpectrumInquiryResponses") + ":[{" +
        quoted("availableChannelInfo") + ":[{" + quoted("globalOperatingClass") + ":131," +
        quoted("channelCfi") + ":[5,21,37]," + quoted("maxEirp") + ":[36,30.5,24]},{" +
        quoted("globalOperatingClass") + ":133," + quoted("channelCfi") + ":[7]," +
        quoted("maxEirp") + ":[20]}]}]}";

    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    ASSERT_TRUE(son::afc_spectrum_parser::parse_available_channel_info(response_json, channels));
    ASSERT_EQ(channels.size(), 4U);

    EXPECT_EQ(channels[0].operating_class, 131);
    EXPECT_EQ(channels[0].channel, 5);
    EXPECT_TRUE(channels[0].max_eirp_valid);
    EXPECT_EQ(channels[0].max_eirp_dbm, 36);

    EXPECT_EQ(channels[1].operating_class, 131);
    EXPECT_EQ(channels[1].channel, 21);
    EXPECT_TRUE(channels[1].max_eirp_valid);
    EXPECT_EQ(channels[1].max_eirp_dbm, 30);

    EXPECT_EQ(channels[2].operating_class, 131);
    EXPECT_EQ(channels[2].channel, 37);
    EXPECT_EQ(channels[2].max_eirp_dbm, 24);

    EXPECT_EQ(channels[3].operating_class, 133);
    EXPECT_EQ(channels[3].channel, 7);
    EXPECT_EQ(channels[3].max_eirp_dbm, 20);
}

TEST(afc_spectrum_parser, rejects_empty_or_missing_channel_info)
{
    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    EXPECT_FALSE(son::afc_spectrum_parser::parse_available_channel_info("", channels));
    EXPECT_TRUE(channels.empty());

    const std::string no_info = std::string("{") + quoted("responseCode") + ":0}";
    EXPECT_FALSE(son::afc_spectrum_parser::parse_available_channel_info(no_info, channels));
    EXPECT_TRUE(channels.empty());
}

TEST(afc_spectrum_parser, parses_channels_without_max_eirp)
{
    const std::string response_json = std::string("{") + quoted("availableChannelInfo") + ":[{" +
                                      quoted("globalOperatingClass") + ":131," +
                                      quoted("channelCfi") + ":[1,5]}]}";

    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    ASSERT_TRUE(son::afc_spectrum_parser::parse_available_channel_info(response_json, channels));
    ASSERT_EQ(channels.size(), 2U);
    EXPECT_FALSE(channels[0].max_eirp_valid);
    EXPECT_FALSE(channels[1].max_eirp_valid);

    int8_t limit_dbm = 0;
    EXPECT_FALSE(son::afc_spectrum_parser::select_transmit_power_limit_dbm(channels, limit_dbm));
}

TEST(afc_spectrum_parser, parses_when_max_eirp_shorter_than_channel_list)
{
    const std::string response_json =
        std::string("{") + quoted("availableChannelInfo") + ":[{" + quoted("globalOperatingClass") +
        ":131," + quoted("channelCfi") + ":[5,21,37]," + quoted("maxEirp") + ":[36]}]}";

    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    ASSERT_TRUE(son::afc_spectrum_parser::parse_available_channel_info(response_json, channels));
    ASSERT_EQ(channels.size(), 3U);
    EXPECT_TRUE(channels[0].max_eirp_valid);
    EXPECT_EQ(channels[0].max_eirp_dbm, 36);
    EXPECT_FALSE(channels[1].max_eirp_valid);
    EXPECT_FALSE(channels[2].max_eirp_valid);
}

TEST(afc_spectrum_parser, parses_unescaped_json_with_whitespace)
{
    const std::string response_json = std::string("{ ") + quoted("availableChannelInfo") +
                                      " : [ { " + quoted("globalOperatingClass") + " : 131, " +
                                      quoted("channelCfi") + " : [ 5 ], " + quoted("maxEirp") +
                                      " : [ 36 ] } ] }";

    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    ASSERT_TRUE(son::afc_spectrum_parser::parse_available_channel_info(response_json, channels));
    ASSERT_EQ(channels.size(), 1U);
    EXPECT_EQ(channels[0].operating_class, 131);
    EXPECT_EQ(channels[0].channel, 5);
    EXPECT_EQ(channels[0].max_eirp_dbm, 36);
}

TEST(afc_spectrum_parser, usable_grant_accepts_matching_unexpired_success)
{
    std::string reason;
    EXPECT_TRUE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", 0, "2026-12-03T12:00:00Z"), NOW, reason));
    EXPECT_TRUE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", 0, "2026-12-03T12:00:00.123Z"), NOW, reason));
}

TEST(afc_spectrum_parser, usable_grant_rejects_error_response_code)
{
    std::string reason;
    EXPECT_FALSE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", 102, "2026-12-03T12:00:00Z"), NOW, reason));
    EXPECT_FALSE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", -1, "2026-12-03T12:00:00Z"), NOW, reason));
}

TEST(afc_spectrum_parser, usable_grant_rejects_mismatched_request_id)
{
    std::string reason;
    EXPECT_FALSE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("8"), inquiry_response("7", 0, "2026-12-03T12:00:00Z"), NOW, reason));
}

TEST(afc_spectrum_parser, usable_grant_rejects_expired_or_missing_expiry)
{
    std::string reason;
    EXPECT_FALSE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", 0, "2026-12-02T11:59:59Z"), NOW, reason));
    EXPECT_FALSE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", 0, ""), NOW, reason));
    EXPECT_FALSE(son::afc_spectrum_parser::is_usable_grant(
        inquiry_request("7"), inquiry_response("7", 0, "not-a-time"), NOW, reason));
}

TEST(afc_spectrum_parser, select_transmit_power_limit_uses_minimum_of_allowed_channels)
{
    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    channels.push_back(make_channel(131, 5, 36, true));
    channels.push_back(make_channel(131, 21, 24, true));
    channels.push_back(make_channel(131, 37, 30, true));
    channels.push_back(make_channel(131, 53, 10, false));

    int8_t limit_dbm = 0;
    ASSERT_TRUE(son::afc_spectrum_parser::select_transmit_power_limit_dbm(channels, limit_dbm));
    EXPECT_EQ(limit_dbm, 24);

    std::vector<son::afc_spectrum_parser::sAvailableChannel> empty;
    EXPECT_FALSE(son::afc_spectrum_parser::select_transmit_power_limit_dbm(empty, limit_dbm));
}

TEST(afc_spectrum_parser, select_transmit_power_limit_scales_to_20mhz)
{
    // 36 dBm over 160 MHz is 36 - 10*log10(8) = 26.97 dBm per 20 MHz.
    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    channels.push_back(make_channel(134, 15, 36, true));
    channels.push_back(make_channel(131, 5, 30, true));

    int8_t limit_dbm = 0;
    ASSERT_TRUE(son::afc_spectrum_parser::select_transmit_power_limit_dbm(channels, limit_dbm));
    EXPECT_EQ(limit_dbm, 26);

    // 24 dBm over 40 MHz is 20.99 dBm per 20 MHz.
    channels.push_back(make_channel(132, 3, 24, true));
    ASSERT_TRUE(son::afc_spectrum_parser::select_transmit_power_limit_dbm(channels, limit_dbm));
    EXPECT_EQ(limit_dbm, 20);
}

TEST(afc_spectrum_parser, frequency_range_grant_sets_limit_from_minimum_psd)
{
    // 20 MHz blocks. Channel 61 (6245-6265) has the lowest PSD, 9.3 dBm/MHz.
    // EIRP per 20 MHz = 9.3 + 10*log10(20) = 22.31, floored to 22.
    const std::string response_json =
        std::string("{") + quoted("availableFrequencyInfo") + ":[{" + quoted("frequencyRange") +
        ":{" + quoted("lowFrequency") + ":6185," + quoted("highFrequency") + ":6205}," +
        quoted("maxPsd") + ":10.3},{" + quoted("frequencyRange") + ":{" + quoted("lowFrequency") +
        ":6205," + quoted("highFrequency") + ":6225}," + quoted("maxPsd") + ":21.4},{" +
        quoted("frequencyRange") + ":{" + quoted("lowFrequency") + ":6245," +
        quoted("highFrequency") + ":6265}," + quoted("maxPsd") + ":9.3},{" +
        quoted("frequencyRange") + ":{" + quoted("lowFrequency") + ":6605," +
        quoted("highFrequency") + ":6625}," + quoted("maxPsd") + ":21.6}]}";

    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    EXPECT_FALSE(son::afc_spectrum_parser::parse_available_channel_info(response_json, channels));

    std::vector<son::afc_spectrum_parser::sAvailableFrequencyRange> ranges;
    ASSERT_TRUE(son::afc_spectrum_parser::parse_available_frequency_info(response_json, ranges));
    ASSERT_EQ(ranges.size(), 4U);
    EXPECT_EQ(ranges[0].low_frequency_mhz, 6185);
    EXPECT_EQ(ranges[0].high_frequency_mhz, 6205);
    EXPECT_DOUBLE_EQ(ranges[0].max_psd_dbm_per_mhz, 10.3);
    EXPECT_EQ(son::afc_spectrum_parser::frequency_range_to_6ghz_channel(6185, 6205), 49);
    EXPECT_EQ(son::afc_spectrum_parser::frequency_range_to_6ghz_channel(6245, 6265), 61);

    int8_t limit_dbm = 0;
    ASSERT_TRUE(son::afc_spectrum_parser::select_transmit_power_limit_from_psd(ranges, limit_dbm));
    EXPECT_EQ(limit_dbm, 22);

    // Channel 49 occupies 6185-6205. Channels 49+53 together occupy 6185-6225.
    // Channel 145 occupies 6665-6685 and is not granted.
    EXPECT_TRUE(son::afc_spectrum_parser::frequency_ranges_cover(ranges, 6185, 6205));
    EXPECT_TRUE(son::afc_spectrum_parser::frequency_ranges_cover(ranges, 6185, 6225));
    EXPECT_FALSE(son::afc_spectrum_parser::frequency_ranges_cover(ranges, 6665, 6685));
    // 6225-6245 is a hole between the granted blocks.
    EXPECT_FALSE(son::afc_spectrum_parser::frequency_ranges_cover(ranges, 6185, 6265));
}

TEST(afc_spectrum_parser, frequency_range_to_channel_rejects_non_20mhz_spans)
{
    EXPECT_EQ(son::afc_spectrum_parser::frequency_range_to_6ghz_channel(6185, 6225), 0);
    EXPECT_EQ(son::afc_spectrum_parser::frequency_range_to_6ghz_channel(6186, 6206), 0);
    EXPECT_EQ(son::afc_spectrum_parser::frequency_range_to_6ghz_channel(6205, 6185), 0);
}

TEST(afc_spectrum_parser, transmit_power_helpers_reject_unusable_inputs)
{
    std::vector<son::afc_spectrum_parser::sAvailableChannel> channels;
    channels.push_back(make_channel(1, 36, 30, true));
    int8_t limit_dbm = 7;
    EXPECT_FALSE(son::afc_spectrum_parser::select_transmit_power_limit_dbm(channels, limit_dbm));

    std::vector<son::afc_spectrum_parser::sAvailableFrequencyRange> ranges;
    son::afc_spectrum_parser::sAvailableFrequencyRange range;
    range.low_frequency_mhz  = 6185;
    range.high_frequency_mhz = 6205;
    range.max_psd_valid      = false;
    ranges.push_back(range);
    EXPECT_FALSE(son::afc_spectrum_parser::select_transmit_power_limit_from_psd(ranges, limit_dbm));

    std::vector<son::afc_spectrum_parser::sAvailableChannel> parsed;
    EXPECT_FALSE(son::afc_spectrum_parser::parse_available_channel_info("", parsed));
    std::vector<son::afc_spectrum_parser::sAvailableFrequencyRange> parsed_ranges;
    EXPECT_FALSE(son::afc_spectrum_parser::parse_available_frequency_info("{}", parsed_ranges));
}

} // namespace tests
} // namespace son
