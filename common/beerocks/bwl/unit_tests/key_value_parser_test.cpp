/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <gtest/gtest.h>

#include <bwl/key_value_parser.h>

#include <chrono>
#include <cstdlib>
#include <future>
#include <map>
#include <utility>
#include <vector>

namespace bwl {
namespace tests {

class TestKeyValueParser : public KeyValueParser {
public:
    using KeyValueParser::parse_event;
};

typedef std::map<std::string, std::string> sorted_line_t;

/**
 * Parse an event in another thread, so that a parser that does not return fails the test
 * instead of blocking it. The thread of a hung parser cannot be stopped: the test binary then
 * ends with an error (std::_Exit), so the results of the remaining bwl tests are not reported.
 */
static sorted_line_t parse_event_with_timeout(const std::string &event)
{
    auto result = std::async(std::launch::async, [event]() {
        TestKeyValueParser parser;
        parsed_line_t out;
        parser.parse_event(event, out);
        return out;
    });
    if (result.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
        ADD_FAILURE() << "parse_event() did not return for: " << event;
        std::_Exit(1);
    }
    auto parsed = result.get();
    return sorted_line_t(parsed.begin(), parsed.end());
}

TEST(key_value_parser_test, dfs_cac_start_well_formed)
{
    auto parsed = parse_event_with_timeout("<3>DFS-CAC-START freq=5500 chan=100 sec_chan=1, "
                                           "width=1, seg0=106, seg1=0, cac_time=60s bitmap:0x0000");
    sorted_line_t expected = {{EVENT_KEYLESS_PARAM_OPCODE, "DFS-CAC-START"},
                              {"freq", "5500"},
                              {"chan", "100"},
                              {"sec_chan", "1,"},
                              {"width", "1,"},
                              {"seg0", "106,"},
                              {"seg1", "0,"},
                              {"cac_time", "60s bitmap:0x0000"}};
    EXPECT_EQ(parsed, expected);
}

/* QCA hostapd sends this after a CSA (no space after "width=1,"): it must not hang (PPM-4415) */
TEST(key_value_parser_test, dfs_cac_start_without_space_between_pairs)
{
    auto parsed = parse_event_with_timeout("<3>DFS-CAC-START freq=5500 chan=100 sec_chan=1, "
                                           "width=1,seg0=106, seg1=0, cac_time=60s bitmap:0x0000");
    sorted_line_t expected = {{EVENT_KEYLESS_PARAM_OPCODE, "DFS-CAC-START"},
                              {"freq", "5500"},
                              {"chan", "100"},
                              {"sec_chan", "1,"},
                              {"width", "1"},
                              {"seg0", "106,"},
                              {"seg1", "0,"},
                              {"cac_time", "60s bitmap:0x0000"}};
    EXPECT_EQ(parsed, expected);
}

/*
 * Malformed events return, with at worst a wrong or missing value. The expected maps pin the
 * current results, so that a change of behavior is seen.
 */
TEST(key_value_parser_test, malformed_events_return)
{
    const std::string op                                           = EVENT_KEYLESS_PARAM_OPCODE;
    const std::vector<std::pair<std::string, sorted_line_t>> cases = {
        // pairs separated by ',' only
        {"<3>EVENT a=1,b=2,c=3", {{op, "EVENT"}, {"a", "1"}, {"b", "2"}, {"c", "3"}}},
        {"<3>EVENT a=1,,,,b=2", {{op, "EVENT"}, {"a", "1,,,"}, {"b", "2"}}},
        // a value containing '=' is cut at its first '=' (parse_line() splits on every '=')
        {"<3>EVENT a=b=c d=1", {{op, "EVENT"}, {"a", "b"}, {"d", "1"}}},
        {"<3>EVENT key=abc== foo=1", {{op, "EVENT"}, {"key", "abc"}, {"foo", "1"}}},
        {"<3>EVENT a==1 b=2", {{op, "EVENT"}, {"a", ""}, {"b", "2"}}},
        // missing key or value
        {"<3>EVENT =1 b=2", {{op, "EVENT"}, {"", "1"}, {"b", "2"}}},
        {"<3>EVENT a=1 =", {{op, "EVENT"}, {"a", "1"}}},
        {"<3>EVENT a=", {{op, "EVENT"}}},
        {"<3>EVENT ===", {{op, "EVENT"}, {"", ""}}},
        // no event name: the first key keeps the end of the "<3>" prefix (unchanged behavior)
        {"<3>a=1 b=2", {{op, "a=1"}, {"3>a", "1"}, {"b", "2"}}},
        {"<3>", {}},
        {"", {}},
    };
    for (const auto &c : cases) {
        EXPECT_EQ(parse_event_with_timeout(c.first), c.second) << c.first;
    }
}

TEST(key_value_parser_test, keyless_params_and_value_with_spaces)
{
    auto parsed = parse_event_with_timeout(
        "<3>AP-STA-CONNECTED 11:22:33:44:55:66 keyid=1 ssid=my home net auth=7");
    sorted_line_t expected = {{EVENT_KEYLESS_PARAM_OPCODE, "AP-STA-CONNECTED"},
                              {EVENT_KEYLESS_PARAM_MAC, "11:22:33:44:55:66"},
                              {"keyid", "1"},
                              {"ssid", "my home net"},
                              {"auth", "7"}};
    EXPECT_EQ(parsed, expected);
}

} // namespace tests
} // namespace bwl
