/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2025 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef BWL_AKM_SUITES_H_
#define BWL_AKM_SUITES_H_

#include <stdint.h>

#include <iomanip>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace bwl {
namespace akm {

/**
 * Organizationally Unique Identifiers used in AKM suite selectors
 * (IEEE 802.11 Table 9-190 and the Wi-Fi Easy Connect specification).
 */
constexpr uint32_t OUI_IEEE80211 = 0x000FAC;
constexpr uint32_t OUI_WFA       = 0x506F9A;

/**
 * @brief AKM suite selector: OUI (3 bytes) and suite type (1 byte).
 */
struct sSelector {
    uint32_t oui;
    uint8_t type;

    bool operator<(const sSelector &o) const
    {
        return (oui != o.oui) ? (oui < o.oui) : (type < o.type);
    }
    bool operator==(const sSelector &o) const { return oui == o.oui && type == o.type; }
};

using SelectorSet = std::set<sSelector>;

// Selectors (IEEE 802.11 Table 9-190)
constexpr sSelector PSK            = {OUI_IEEE80211, 0x02};
constexpr sSelector FT_PSK         = {OUI_IEEE80211, 0x04};
constexpr sSelector PSK_SHA256     = {OUI_IEEE80211, 0x06};
constexpr sSelector SAE            = {OUI_IEEE80211, 0x08};
constexpr sSelector FT_SAE         = {OUI_IEEE80211, 0x09};
constexpr sSelector SAE_EXT_KEY    = {OUI_IEEE80211, 0x18};
constexpr sSelector FT_SAE_EXT_KEY = {OUI_IEEE80211, 0x19};
// Wi-Fi Easy Connect (DPP)
constexpr sSelector DPP = {OUI_WFA, 0x02};

inline std::vector<std::string> split(const std::string &str, const std::string &delimiters)
{
    std::vector<std::string> tokens;
    size_t pos = 0;
    while (pos < str.size()) {
        auto start = str.find_first_not_of(delimiters, pos);
        if (start == std::string::npos) {
            break;
        }
        auto end = str.find_first_of(delimiters, start);
        if (end == std::string::npos) {
            end = str.size();
        }
        tokens.push_back(str.substr(start, end - start));
        pos = end;
    }
    return tokens;
}

/**
 * @brief Formats selectors as "00:0F:AC:02 00:0F:AC:08" for logging.
 */
inline std::string to_string(const SelectorSet &selectors)
{
    std::ostringstream os;
    os << std::hex << std::uppercase << std::setfill('0');
    bool first = true;
    for (const auto &s : selectors) {
        os << (first ? "" : " ") << std::setw(2) << ((s.oui >> 16) & 0xFF) << ":" << std::setw(2)
           << ((s.oui >> 8) & 0xFF) << ":" << std::setw(2) << (s.oui & 0xFF) << ":" << std::setw(2)
           << int(s.type);
        first = false;
    }
    return os.str();
}

/**
 * @brief Maps a hostapd "key_mgmt" value (space separated tokens, e.g. "WPA-PSK SAE") to the
 * exact AKM suite selectors. Unknown tokens (e.g. enterprise ones) are ignored.
 */
inline SelectorSet from_hostapd_key_mgmt(const std::string &key_mgmt)
{
    SelectorSet result;
    for (const auto &token : split(key_mgmt, " \t")) {
        if (token == "WPA-PSK") {
            result.insert(PSK);
        } else if (token == "FT-PSK") {
            result.insert(FT_PSK);
        } else if (token == "WPA-PSK-SHA256") {
            result.insert(PSK_SHA256);
        } else if (token == "SAE") {
            result.insert(SAE);
        } else if (token == "FT-SAE") {
            result.insert(FT_SAE);
        } else if (token == "SAE-EXT-KEY") {
            result.insert(SAE_EXT_KEY);
        } else if (token == "FT-SAE-EXT-KEY") {
            result.insert(FT_SAE_EXT_KEY);
        } else if (token == "DPP") {
            result.insert(DPP);
        }
    }
    return result;
}

/**
 * @brief Maps a pWHM "Security.ModesAvailable" value (comma separated modes) to the AKM suite
 * selectors. Modes are matched exactly, since ModesAvailable can be restricted to a single mode.
 *
 * - WPA-Personal, WPA2-Personal, WPA-WPA2-Personal: PSK
 * - WPA3-Personal: SAE
 * - WPA2-WPA3-Personal, WPA3-Personal-Transition: PSK + SAE
 * - WPA3-Personal-Compatibility: SAE, plus PSK (WPA-PSK is configured by pWHM for this mode)
 * - DPP: DPP
 * PSK is never reported on 6 GHz, where it is not allowed.
 */
inline SelectorSet from_whm_modes_available(const std::string &modes_available, bool is_6ghz)
{
    SelectorSet result;
    for (const auto &mode : split(modes_available, ", \t")) {
        if (mode == "WPA-Personal" || mode == "WPA2-Personal" || mode == "WPA-WPA2-Personal") {
            result.insert(PSK);
        } else if (mode == "WPA3-Personal") {
            result.insert(SAE);
        } else if (mode == "WPA2-WPA3-Personal" || mode == "WPA3-Personal-Transition" ||
                   mode == "WPA3-Personal-Compatibility") {
            result.insert(PSK);
            result.insert(SAE);
        } else if (mode == "DPP") {
            result.insert(DPP);
        }
    }
    if (is_6ghz) {
        result.erase(PSK);
    }
    return result;
}

} // namespace akm
} // namespace bwl

#endif // BWL_AKM_SUITES_H_
