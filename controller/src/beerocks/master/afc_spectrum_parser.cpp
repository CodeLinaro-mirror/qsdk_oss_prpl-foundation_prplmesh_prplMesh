/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "afc_spectrum_parser.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <easylogging++.h>
#include <limits>

namespace son {
namespace afc_spectrum_parser {

namespace {

/**
 * @brief Parse a base-10 integer from [begin, end).
 *
 * prplMesh is built with -fno-exceptions; avoid std::stoi (it throws).
 *
 * @param[in] begin First character of the text to parse.
 * @param[in] end One past the last character that may be parsed.
 * @param[out] out Parsed value.
 * @return true if a number was parsed within [begin, end) without range error, false
 * otherwise (@p out is then unchanged).
 */
bool parse_long(const char *begin, const char *end, long &out)
{
    if (begin >= end) {
        return false;
    }
    errno           = 0;
    char *parse_end = nullptr;
    const long v    = std::strtol(begin, &parse_end, 10);
    if (errno != 0 || parse_end == begin || parse_end > end) {
        return false;
    }
    out = v;
    return true;
}

/**
 * @brief Parse a floating-point number from [begin, end).
 *
 * @param[in] begin First character of the text to parse.
 * @param[in] end One past the last character that may be parsed.
 * @param[out] out Parsed value.
 * @return true if a number was parsed within [begin, end) without range error, false
 * otherwise (@p out is then unchanged).
 */
bool parse_double(const char *begin, const char *end, double &out)
{
    if (begin >= end) {
        return false;
    }
    errno           = 0;
    char *parse_end = nullptr;
    const double v  = std::strtod(begin, &parse_end);
    if (errno != 0 || parse_end == begin || parse_end > end) {
        return false;
    }
    out = v;
    return true;
}

/**
 * @brief Parse a JSON array of integers in 0..255 starting at '['.
 *
 * @param[in] json JSON text.
 * @param[in] array_start Index of the '[' opening the array in @p json.
 * @param[out] values Parsed values. Cleared first.
 * @return true if the array closed or at least one value was taken, false if there is no
 * '[' at @p array_start or a value is out of range.
 */
bool parse_uint8_array(const std::string &json, size_t array_start, std::vector<uint8_t> &values)
{
    values.clear();
    if (array_start >= json.size() || json[array_start] != '[') {
        return false;
    }

    size_t i = array_start + 1;
    while (i < json.size()) {
        while (i < json.size() &&
               (std::isspace(static_cast<unsigned char>(json[i])) || json[i] == ',')) {
            ++i;
        }
        if (i < json.size() && json[i] == ']') {
            return true;
        }
        if (i >= json.size() || !std::isdigit(static_cast<unsigned char>(json[i]))) {
            return !values.empty();
        }
        size_t end = i;
        while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end]))) {
            ++end;
        }
        long v = 0;
        if (!parse_long(json.data() + i, json.data() + end, v) || v < 0 || v > 255) {
            return false;
        }
        values.push_back(static_cast<uint8_t>(v));
        i = end;
    }
    return !values.empty();
}

/**
 * @brief Parse a JSON array of signed dBm values, truncating fractions.
 *
 * @param[in] json JSON text.
 * @param[in] array_start Index of the '[' opening the array in @p json.
 * @param[out] values Parsed values. Cleared first.
 * @return true if the array closed or at least one value was taken, false if there is no
 * '[' at @p array_start or a value is out of the int8_t range.
 */
bool parse_int8_array(const std::string &json, size_t array_start, std::vector<int8_t> &values)
{
    values.clear();
    if (array_start >= json.size() || json[array_start] != '[') {
        return false;
    }

    size_t i = array_start + 1;
    while (i < json.size()) {
        while (i < json.size() &&
               (std::isspace(static_cast<unsigned char>(json[i])) || json[i] == ',')) {
            ++i;
        }
        if (i < json.size() && json[i] == ']') {
            return true;
        }
        if (i >= json.size()) {
            return !values.empty();
        }
        size_t end = i;
        if (json[end] == '-' || json[end] == '+') {
            ++end;
        }
        while (end < json.size() &&
               (std::isdigit(static_cast<unsigned char>(json[end])) || json[end] == '.')) {
            ++end;
        }
        // AFC maxEirp may be fractional; store truncated dBm as signed limit.
        double v = 0;
        if (!parse_double(json.data() + i, json.data() + end, v) ||
            v < std::numeric_limits<int8_t>::min() || v > std::numeric_limits<int8_t>::max()) {
            return false;
        }
        values.push_back(static_cast<int8_t>(v));
        i = end;
    }
    return !values.empty();
}

/**
 * @brief Find the '[' of a JSON array named @p key.
 *
 * @param[in] json JSON text.
 * @param[in] from Index in @p json to start searching from.
 * @param[in] key Key name, without quotes.
 * @return Index of the first '[' after the key, or std::string::npos if not found.
 */
size_t find_key_array(const std::string &json, size_t from, const std::string &key)
{
    const std::string pattern = "\"" + key + "\"";
    size_t pos                = json.find(pattern, from);
    if (pos == std::string::npos) {
        return std::string::npos;
    }
    pos = json.find('[', pos + pattern.size());
    return pos;
}

/**
 * @brief Read an unsigned 0..255 number following @p key.
 *
 * @param[in] json JSON text.
 * @param[in] from Index in @p json to start searching from.
 * @param[in] key Key name, without quotes.
 * @param[out] value Parsed number.
 * @return Index past the number, or std::string::npos if the key is not found or its value
 * is not a number in 0..255.
 */
size_t find_key_number(const std::string &json, size_t from, const std::string &key, uint8_t &value)
{
    const std::string pattern = "\"" + key + "\"";
    size_t pos                = json.find(pattern, from);
    if (pos == std::string::npos) {
        return std::string::npos;
    }
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) {
        return std::string::npos;
    }
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
        ++pos;
    }
    size_t end = pos;
    while (end < json.size() && std::isdigit(static_cast<unsigned char>(json[end]))) {
        ++end;
    }
    if (end == pos) {
        return std::string::npos;
    }
    long v = 0;
    if (!parse_long(json.data() + pos, json.data() + end, v) || v < 0 || v > 255) {
        return std::string::npos;
    }
    value = static_cast<uint8_t>(v);
    return end;
}

/**
 * @brief Read the value of the first occurrence of @p key as a raw token.
 *
 * A string value is returned without its quotes; any other value up to the next delimiter.
 *
 * @param[in] json JSON text.
 * @param[in] key Key name, without quotes.
 * @param[out] value Raw value token.
 * @return true if the key and its value were found, false otherwise.
 */
bool find_key_value(const std::string &json, const std::string &key, std::string &value)
{
    const std::string pattern = "\"" + key + "\"";
    size_t pos                = json.find(pattern);
    if (pos == std::string::npos) {
        return false;
    }
    pos = json.find(':', pos + pattern.size());
    if (pos == std::string::npos) {
        return false;
    }
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
        ++pos;
    }
    if (pos >= json.size()) {
        return false;
    }
    if (json[pos] == '"') {
        const size_t end = json.find('"', pos + 1);
        if (end == std::string::npos) {
            return false;
        }
        value = json.substr(pos + 1, end - pos - 1);
        return true;
    }
    size_t end = pos;
    while (end < json.size() && json[end] != ',' && json[end] != '}' && json[end] != ']' &&
           !std::isspace(static_cast<unsigned char>(json[end]))) {
        ++end;
    }
    if (end == pos) {
        return false;
    }
    value = json.substr(pos, end - pos);
    return true;
}

/**
 * @brief Parse an RFC 3339 UTC time such as "2026-12-03T10:00:00Z".
 *
 * Fractional seconds are ignored. Only Z or +00:00 offsets are accepted.
 *
 * @param[in] text Time string to parse.
 * @param[out] out UTC time.
 * @return true on success, false if @p text is not a supported RFC 3339 UTC time.
 */
bool parse_utc_time(const std::string &text, std::time_t &out)
{
    std::tm tm = {};
    if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                    &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6) {
        return false;
    }
    const auto zone_pos = text.find_first_of("Zz+-", 19);
    if (zone_pos == std::string::npos) {
        return false;
    }
    const char zone = text[zone_pos];
    if (zone != 'Z' && zone != 'z') {
        // WinnForum AFC times are UTC; offsets other than +00:00 are not expected.
        if (text.compare(zone_pos + 1, 5, "00:00") != 0) {
            return false;
        }
    }
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    out = timegm(&tm);
    return out != static_cast<std::time_t>(-1);
}

/**
 * @brief 10*log10(bandwidth/20 MHz) for 6 GHz global operating classes.
 *
 * @param[in] operating_class 6 GHz global operating class.
 * @param[out] offset_db Subtract this from maxEirp to get EIRP per 20 MHz.
 * @return true on success, false for an operating class this conversion does not know.
 */
bool eirp_offset_to_20mhz_db(uint8_t operating_class, double &offset_db)
{
    switch (operating_class) {
    case 131:
    case 136:
        offset_db = 0;
        return true;
    case 132:
        offset_db = 10 * std::log10(2.0);
        return true;
    case 133:
        offset_db = 10 * std::log10(4.0);
        return true;
    case 134:
        offset_db = 10 * std::log10(8.0);
        return true;
    case 137:
        offset_db = 10 * std::log10(16.0);
        return true;
    default:
        return false;
    }
}

} // namespace

bool parse_available_channel_info(const std::string &response_json,
                                  std::vector<sAvailableChannel> &channels)
{
    channels.clear();
    if (response_json.empty()) {
        return false;
    }

    const std::string &json = response_json;

    // Walk each "availableChannelInfo" occurrence (array of objects).
    const std::string marker = "\"availableChannelInfo\"";
    size_t search_from       = 0;
    while (true) {
        size_t info_key = json.find(marker, search_from);
        if (info_key == std::string::npos) {
            break;
        }
        size_t array_pos = json.find('[', info_key + marker.size());
        if (array_pos == std::string::npos) {
            break;
        }

        // Parse objects inside this array until matching ']'.
        size_t i            = array_pos + 1;
        int bracket_depth   = 1;
        size_t object_start = std::string::npos;

        while (i < json.size() && bracket_depth > 0) {
            if (json[i] == '[') {
                ++bracket_depth;
            } else if (json[i] == ']') {
                --bracket_depth;
                if (bracket_depth == 0) {
                    break;
                }
            } else if (json[i] == '{' && bracket_depth == 1) {
                object_start = i;
            } else if (json[i] == '}' && bracket_depth == 1 && object_start != std::string::npos) {
                const std::string object = json.substr(object_start, i - object_start + 1);

                uint8_t op_class = 0;
                if (find_key_number(object, 0, "globalOperatingClass", op_class) ==
                    std::string::npos) {
                    object_start = std::string::npos;
                    ++i;
                    continue;
                }

                std::vector<uint8_t> channel_cfis;
                std::vector<int8_t> max_eirps;
                const size_t cfi_pos = find_key_array(object, 0, "channelCfi");
                if (cfi_pos == std::string::npos ||
                    !parse_uint8_array(object, cfi_pos, channel_cfis)) {
                    object_start = std::string::npos;
                    ++i;
                    continue;
                }

                const size_t eirp_pos = find_key_array(object, 0, "maxEirp");
                if (eirp_pos != std::string::npos) {
                    parse_int8_array(object, eirp_pos, max_eirps);
                }

                for (size_t idx = 0; idx < channel_cfis.size(); ++idx) {
                    sAvailableChannel entry;
                    entry.operating_class = op_class;
                    entry.channel         = channel_cfis[idx];
                    if (idx < max_eirps.size()) {
                        entry.max_eirp_dbm   = max_eirps[idx];
                        entry.max_eirp_valid = true;
                    }
                    channels.push_back(entry);
                }
                object_start = std::string::npos;
            }
            ++i;
        }

        search_from = i;
    }

    if (channels.empty()) {
        LOG(DEBUG) << "AFC response JSON contained no availableChannelInfo entries";
        return false;
    }

    LOG(INFO) << "Parsed " << channels.size()
              << " AFC available channel entries from inquiry response";
    return true;
}

bool is_usable_grant(const std::string &request_json, const std::string &response_json,
                     std::time_t now, std::string &reason)
{
    std::string value;
    if (!find_key_value(response_json, "responseCode", value)) {
        reason = "no responseCode";
        return false;
    }
    long response_code = 0;
    if (!parse_long(value.data(), value.data() + value.size(), response_code) ||
        response_code != 0) {
        reason = "responseCode " + value;
        return false;
    }

    std::string request_id;
    std::string response_request_id;
    if (!find_key_value(request_json, "requestId", request_id) ||
        !find_key_value(response_json, "requestId", response_request_id) ||
        request_id != response_request_id) {
        reason = "requestId mismatch (request '" + request_id + "', response '" +
                 response_request_id + "')";
        return false;
    }

    std::time_t expire_time = 0;
    if (!find_key_value(response_json, "availabilityExpireTime", value) ||
        !parse_utc_time(value, expire_time)) {
        reason = "no valid availabilityExpireTime";
        return false;
    }
    if (expire_time <= now) {
        reason = "grant expired at " + value;
        return false;
    }

    return true;
}

bool select_transmit_power_limit_dbm(const std::vector<sAvailableChannel> &allowed_channels,
                                     int8_t &limit_dbm)
{
    bool found_any     = false;
    double min_eirp_db = std::numeric_limits<double>::max();

    for (const auto &entry : allowed_channels) {
        double offset_db = 0;
        if (!entry.max_eirp_valid || !eirp_offset_to_20mhz_db(entry.operating_class, offset_db)) {
            continue;
        }
        min_eirp_db = std::min(min_eirp_db, entry.max_eirp_dbm - offset_db);
        found_any   = true;
    }

    if (!found_any) {
        return false;
    }

    limit_dbm = static_cast<int8_t>(
        std::max<double>(std::floor(min_eirp_db), std::numeric_limits<int8_t>::min()));
    return true;
}

bool parse_available_frequency_info(const std::string &response_json,
                                    std::vector<sAvailableFrequencyRange> &ranges)
{
    ranges.clear();
    if (response_json.empty()) {
        return false;
    }

    const std::string marker = "\"availableFrequencyInfo\"";
    size_t search_from       = 0;
    while (true) {
        const size_t info_key = response_json.find(marker, search_from);
        if (info_key == std::string::npos) {
            break;
        }
        const size_t array_pos = response_json.find('[', info_key + marker.size());
        if (array_pos == std::string::npos) {
            break;
        }

        size_t i            = array_pos + 1;
        int bracket_depth   = 1;
        int brace_depth     = 0;
        size_t object_start = std::string::npos;
        while (i < response_json.size() && bracket_depth > 0) {
            const char c = response_json[i];
            if (c == '[') {
                ++bracket_depth;
            } else if (c == ']') {
                --bracket_depth;
                if (bracket_depth == 0) {
                    break;
                }
            } else if (c == '{') {
                if (bracket_depth == 1 && brace_depth == 0) {
                    object_start = i;
                }
                ++brace_depth;
            } else if (c == '}') {
                if (brace_depth > 0) {
                    --brace_depth;
                }
                if (bracket_depth == 1 && brace_depth == 0 && object_start != std::string::npos) {
                    const std::string object =
                        response_json.substr(object_start, i - object_start + 1);
                    std::string low_text;
                    std::string high_text;
                    long low_mhz  = 0;
                    long high_mhz = 0;
                    if (find_key_value(object, "lowFrequency", low_text) &&
                        find_key_value(object, "highFrequency", high_text) &&
                        parse_long(low_text.data(), low_text.data() + low_text.size(), low_mhz) &&
                        parse_long(high_text.data(), high_text.data() + high_text.size(),
                                   high_mhz) &&
                        low_mhz > 0 && high_mhz > low_mhz && high_mhz <= UINT16_MAX) {
                        sAvailableFrequencyRange range;
                        range.low_frequency_mhz  = static_cast<uint16_t>(low_mhz);
                        range.high_frequency_mhz = static_cast<uint16_t>(high_mhz);
                        std::string psd_text;
                        double psd = 0;
                        if (find_key_value(object, "maxPsd", psd_text) &&
                            parse_double(psd_text.data(), psd_text.data() + psd_text.size(), psd)) {
                            range.max_psd_dbm_per_mhz = psd;
                            range.max_psd_valid       = true;
                        }
                        ranges.push_back(range);
                    }
                    object_start = std::string::npos;
                }
            }
            ++i;
        }
        search_from = i;
    }

    if (ranges.empty()) {
        LOG(DEBUG) << "AFC response JSON contained no availableFrequencyInfo entries";
        return false;
    }

    LOG(INFO) << "Parsed " << ranges.size()
              << " AFC available frequency ranges from inquiry response";
    return true;
}

bool frequency_ranges_cover(const std::vector<sAvailableFrequencyRange> &ranges,
                            uint16_t low_frequency_mhz, uint16_t high_frequency_mhz)
{
    if (high_frequency_mhz <= low_frequency_mhz) {
        return false;
    }

    std::vector<std::pair<uint16_t, uint16_t>> segments;
    segments.reserve(ranges.size());
    for (const auto &range : ranges) {
        if (range.high_frequency_mhz > range.low_frequency_mhz) {
            segments.emplace_back(range.low_frequency_mhz, range.high_frequency_mhz);
        }
    }
    std::sort(segments.begin(), segments.end());

    uint32_t cursor = low_frequency_mhz;
    for (const auto &segment : segments) {
        if (segment.second <= cursor) {
            continue;
        }
        if (segment.first > cursor) {
            return false;
        }
        cursor = std::max<uint32_t>(cursor, segment.second);
        if (cursor >= high_frequency_mhz) {
            return true;
        }
    }
    return false;
}

uint8_t frequency_range_to_6ghz_channel(uint16_t low_frequency_mhz, uint16_t high_frequency_mhz)
{
    if (high_frequency_mhz <= low_frequency_mhz) {
        return 0;
    }
    const uint32_t span = static_cast<uint32_t>(high_frequency_mhz) - low_frequency_mhz;
    // A single 20 MHz global operating class 131 channel.
    if (span != 20 || ((low_frequency_mhz + high_frequency_mhz) % 2) != 0) {
        return 0;
    }
    const uint32_t center_mhz = (static_cast<uint32_t>(low_frequency_mhz) + high_frequency_mhz) / 2;
    if (center_mhz < 5955 || ((center_mhz - 5950) % 5) != 0) {
        return 0;
    }
    const uint32_t channel = (center_mhz - 5950) / 5;
    if (channel == 0 || channel > UINT8_MAX) {
        return 0;
    }
    return static_cast<uint8_t>(channel);
}

bool select_transmit_power_limit_from_psd(const std::vector<sAvailableFrequencyRange> &ranges,
                                          int8_t &limit_dbm)
{
    bool found_any    = false;
    double min_psd_db = std::numeric_limits<double>::max();
    for (const auto &range : ranges) {
        if (!range.max_psd_valid) {
            continue;
        }
        min_psd_db = std::min(min_psd_db, range.max_psd_dbm_per_mhz);
        found_any  = true;
    }
    if (!found_any) {
        return false;
    }

    // EIRP per 20 MHz = PSD(dBm/MHz) + 10*log10(20 MHz).
    const double per_20mhz_db = min_psd_db + 10.0 * std::log10(20.0);
    limit_dbm                 = static_cast<int8_t>(
        std::max<double>(std::floor(per_20mhz_db), std::numeric_limits<int8_t>::min()));
    return true;
}

} // namespace afc_spectrum_parser
} // namespace son
