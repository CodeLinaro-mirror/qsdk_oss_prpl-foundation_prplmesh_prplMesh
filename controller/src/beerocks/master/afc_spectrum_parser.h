/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _AFC_SPECTRUM_PARSER_H_
#define _AFC_SPECTRUM_PARSER_H_

#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace son {
namespace afc_spectrum_parser {

/**
 * @brief One availableChannelInfo channel from an AFC grant.
 */
struct sAvailableChannel {
    uint8_t operating_class = 0;     /**< Global operating class (e.g. 131/132/133). */
    uint8_t channel         = 0;     /**< channelCfi (center channel when BW > 20 MHz). */
    int8_t max_eirp_dbm     = 0;     /**< Truncated maxEirp for this CFI. */
    bool max_eirp_valid     = false; /**< True when maxEirp was present for this CFI. */
};

/**
 * @brief One availableFrequencyInfo entry from a frequency-range AFC grant.
 *
 * maxPsd is the power spectral density in dBm/MHz. A response that disabled channel inquiry
 * carries these ranges instead of availableChannelInfo.
 */
struct sAvailableFrequencyRange {
    uint16_t low_frequency_mhz  = 0;     /**< Range low edge, MHz. */
    uint16_t high_frequency_mhz = 0;     /**< Range high edge, MHz. */
    double max_psd_dbm_per_mhz  = 0;     /**< maxPsd, dBm/MHz. */
    bool max_psd_valid          = false; /**< True when maxPsd was present. */
};

/**
 * @brief Parse AFC AvailableSpectrumInquiryResponse JSON for available channels / maxEirp.
 *
 * Extracts entries from availableChannelInfo[] (globalOperatingClass, channelCfi[], maxEirp[]).
 * Does not require a full JSON library; targeted for WinnForum AFC S2D response shape.
 *
 * @param[in] response_json Opaque JSON string from Available Spectrum Inquiry Response TLV.
 * @param[out] channels Parsed available channels (may be empty on parse failure).
 * @return true if at least one available channel was parsed, false otherwise.
 */
bool parse_available_channel_info(const std::string &response_json,
                                  std::vector<sAvailableChannel> &channels);

/**
 * @brief Parse availableFrequencyInfo[] (frequencyRange + maxPsd) from an AFC response.
 *
 * Entries with an invalid frequencyRange (lowFrequency not positive, highFrequency not above
 * lowFrequency, or above 65535 MHz) are skipped. maxPsd is optional for each entry.
 *
 * @param[in] response_json Opaque JSON from the Available Spectrum Inquiry Response TLV.
 * @param[out] ranges Parsed frequency ranges. Cleared first.
 * @return true if at least one frequency range was parsed.
 */
bool parse_available_frequency_info(const std::string &response_json,
                                    std::vector<sAvailableFrequencyRange> &ranges);

/**
 * @brief Whether the union of @p ranges covers [low_frequency_mhz, high_frequency_mhz].
 *
 * @param[in] ranges Available frequency ranges (any order, may overlap).
 * @param[in] low_frequency_mhz Lower edge of the interval to check, in MHz.
 * @param[in] high_frequency_mhz Upper edge of the interval to check, in MHz.
 * @return true if the interval is fully covered, false otherwise (also for an empty or
 * inverted interval).
 */
bool frequency_ranges_cover(const std::vector<sAvailableFrequencyRange> &ranges,
                            uint16_t low_frequency_mhz, uint16_t high_frequency_mhz);

/**
 * @brief 6 GHz 20 MHz channel number for a range aligned on a channel, otherwise 0.
 *
 * The range must be exactly 20 MHz wide and centered on a 6 GHz channel center frequency
 * (5950 + 5 * channel MHz).
 *
 * @param[in] low_frequency_mhz Lower edge of the range, in MHz.
 * @param[in] high_frequency_mhz Upper edge of the range, in MHz.
 * @return 6 GHz channel number, or 0 if the range is not a 20 MHz channel.
 */
uint8_t frequency_range_to_6ghz_channel(uint16_t low_frequency_mhz, uint16_t high_frequency_mhz);

/**
 * @brief Check whether an AFC inquiry result is a grant that can be acted upon.
 *
 * The response must carry responseCode 0, answer the request (same requestId) and have an
 * availabilityExpireTime later than @p now.
 *
 * @param[in] request_json Opaque JSON from the Available Spectrum Inquiry Request TLV.
 * @param[in] response_json Opaque JSON from the Available Spectrum Inquiry Response TLV.
 * @param[in] now Current UTC time.
 * @param[out] reason Why the grant is not usable, for logging.
 * @return true if the grant is usable.
 */
bool is_usable_grant(const std::string &request_json, const std::string &response_json,
                     std::time_t now, std::string &reason);

/**
 * @brief Choose a Transmit Power Limit (dBm) for a set of channels the radio may use.
 *
 * The Transmit Power Limit TLV carries one EIRP per 20 MHz for the whole radio (EasyMesh
 * 17.2.15). Pass the current channel. maxEirp is reported for that operating class's
 * bandwidth, so it is scaled down to 20 MHz. When several entries are passed, the minimum
 * per-20 MHz value is used.
 *
 * @param[in] allowed_channels Channels the radio may be steered to.
 * @param[out] limit_dbm Selected limit.
 * @return true if at least one channel had a maxEirp.
 */
bool select_transmit_power_limit_dbm(const std::vector<sAvailableChannel> &allowed_channels,
                                     int8_t &limit_dbm);

/**
 * @brief Transmit Power Limit from frequency-range maxPsd values.
 *
 * maxPsd is dBm/MHz. The TLV wants EIRP per 20 MHz, so the width in the conversion is
 * 20 MHz, not the radio's operating bandwidth: EIRP = PSD + 10*log10(20). Pass the ranges
 * that cover the current channel. The minimum PSD is floored to a whole dBm.
 *
 * @param[in] ranges Frequency ranges covering the current channel.
 * @param[out] limit_dbm Transmit Power Limit (EIRP per 20 MHz), in dBm. Left unchanged when
 * false is returned.
 * @return true if at least one range had a maxPsd.
 */
bool select_transmit_power_limit_from_psd(const std::vector<sAvailableFrequencyRange> &ranges,
                                          int8_t &limit_dbm);

} // namespace afc_spectrum_parser
} // namespace son

#endif // _AFC_SPECTRUM_PARSER_H_
