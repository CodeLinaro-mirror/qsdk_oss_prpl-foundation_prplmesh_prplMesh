/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _SON_WIRELESS_UTILS_H_
#define _SON_WIRELESS_UTILS_H_

#include "../beerocks_defines.h"
#include "../beerocks_message_structs.h"
#include "../beerocks_wifi_channel.h"

#include <tlvf/WSC/eWscAuth.h>
#include <tlvf/WSC/eWscEncr.h>
#include <tlvf/WSC/eWscVendorExt.h>
#include <tlvf/WSC/eWscVendorExtHiddenSsid.h>
#include <tlvf/common/eVapType.h>

#include <array>
#include <deque>
#include <list>
#include <map>
#include <set>
#include <string>
#include <vector>

constexpr float NOISE_FIGURE = 8.0f;

#define PHY_RATE_TABLE_ANT_MODE_MAX (beerocks::ANT_MODE_2X2_SS2 + 1)
#define PHY_RATE_TABLE_MCS_MAX (beerocks::MCS_9 + 1)
#define PHY_RATE_TABLE_BANDWIDTH_MAX (beerocks::BANDWIDTH_160 + 1)

constexpr int BIT_RATE_MAX_TABLE_SIZE = 42;

constexpr uint8_t LAST_2G_CHANNEL            = 14;
constexpr uint8_t FIRST_5G_CHANNEL           = 36;
constexpr uint8_t FIRST_5G_6G_COMMON_CHANNEL = 149;
constexpr uint8_t LAST_5G_6G_COMMON_CHANNEL  = 165;

constexpr uint32_t START_OF_HIGH_BAND = 100U;
constexpr uint32_t END_OF_HIGH_BAND   = 165U;
constexpr uint32_t END_OF_LOW_BAND    = 64U;

constexpr uint32_t START_OF_LOW_BAND_NON_DFS  = 36U;
constexpr uint32_t START_OF_HIGH_BAND_NON_DFS = 149U;
constexpr uint32_t END_OF_HIGH_BAND_NON_DFS   = 161U;
constexpr uint32_t END_OF_LOW_BAND_NON_DFS    = 48U;
//DFS CHANNELS
constexpr uint32_t START_OF_LOW_DFS_SUBBAND  = 52U;
constexpr uint32_t START_OF_HIGH_DFS_SUBBAND = 100U;
constexpr uint32_t END_OF_LOW_DFS_SUBBAND    = 64U;
constexpr uint32_t END_OF_HIGH_DFS_SUBBAND   = 144U;

constexpr uint32_t START_OF_FIRST_DFS_SUBBAND  = 100U;
constexpr uint32_t START_OF_SECOND_DFS_SUBBAND = 116U;
constexpr uint32_t START_OF_THIRD_DFS_SUBBAND  = 132U;
constexpr uint32_t END_OF_FIRST_DFS_SUBBAND    = 112U;
constexpr uint32_t END_OF_SECOND_DFS_SUBBAND   = 128U;
constexpr uint32_t END_OF_THIRD_DFS_SUBBAND    = 144U;
//

constexpr uint32_t BAND_5G_CHANNEL_CHECK = 14U;
constexpr size_t RADAR_STATS_LIST_MAX    = 10U;

//Based on https://en.wikipedia.org/wiki/List_of_WLAN_channels
constexpr uint32_t BAND_24G_MIN_FREQ = 2401U;
constexpr uint32_t BAND_24G_MAX_FREQ = 2473U;
constexpr uint32_t BAND_5G_MIN_FREQ  = 5150U;
constexpr uint32_t BAND_5G_MAX_FREQ  = 5895U;
constexpr uint32_t BAND_6G_MIN_FREQ  = 5945U;
constexpr uint32_t BAND_6G_MAX_FREQ  = 7125U;

#define BANDWIDTH_320_2_LOWER_CHANNEL_LIMIT 29
#define BANDWIDTH_320_1_UPPER_CHANNEL_LIMIT 193

#define OPCLASS_5GHZ_USING_CENTER_CHANNEL_FIRST 128
#define OPCLASS_5GHZ_USING_CENTER_CHANNEL_LAST 130
#define OPCLASS_6GHZ_USING_CENTER_CHANNEL_FIRST 132
#define OPCLASS_6GHZ_EXCEPTION 136
#define OPCLASS_6GHZ_USING_CENTER_CHANNEL_LAST 137

constexpr std::array<uint8_t, 99> wpa3_pcm_2g_5g_eht = {
    /****
     RSNE
     ****/
    // Element ID
    0x30,
    // Length
    0x1A,
    // Version
    0x01, 0x00,
    // Group Data Cipher Suite
    0x00, 0x0F, 0xAC, 0x04,
    // Pairwise Cipher Suite Count
    0x01, 0x00,
    // Pairwise Cipher Suite List
    0x00, 0x0F, 0xAC, 0x04,
    // AKM Suite Count
    0x01, 0x00,
    // AKM Suite List
    0x00, 0x0F, 0xAC, 0x02,
    // RSN Capabilities
    0x08, 0x00,
    // PMKID Count
    0x00, 0x00,
    // PMKID List
    // Group Management Cipher Suite
    0x00, 0x0F, 0xAC, 0x06,

    /****
     RSNOE
     ****/
    // Vendor Spec Header
    0xDD, 0x1E, 0x50, 0x6F, 0x9A,
    // VS OUI Type
    0x29,
    // Version
    0x01, 0x00,
    // Group Data Cipher Suite
    0x00, 0x0F, 0xAC, 0x04,
    // Pairwise Cipher Suite Count
    0x01, 0x00,
    // Pairwise Cipher Suite List
    0x00, 0x0F, 0xAC, 0x04,
    // AKM Suite Count
    0x01, 0x00,
    // AKM Suite List
    0x00, 0x0F, 0xAC, 0x08,
    // RSN Capabilities
    0x0C, 0x00,
    // PMKID Count
    0x00, 0x00,
    // PMKID List
    // Group Management Cipher Suite
    0x00, 0x0F, 0xAC, 0x06,

    /****
     RSNO2E
     ****/
    // Vendor Spec Header
    0xDD, 0x1E, 0x50, 0x6F, 0x9A,
    // VS OUI Type
    0x2A,
    // Version
    0x01, 0x00,
    // Group Data Cipher Suite
    0x00, 0x0F, 0xAC, 0x04,
    // Pairwise Cipher Suite Count
    0x01, 0x00,
    // Pairwise Cipher Suite List
    0x00, 0x0F, 0xAC, 0x09,
    // AKM Suite Count
    0x01, 0x00,
    // AKM Suite List
    0x00, 0x0F, 0xAC, 0x18,
    // RSN Capabilities
    0x0C, 0x00,
    // PMKID Count
    0x00, 0x00,
    // PMKID List
    // Group Management Cipher Suite
    0x00, 0x0F, 0xAC, 0x06,

    /****
     RSNXOE
     ****/
    // Vendor Spec Header
    0xDD, 0x05, 0x50, 0x6F, 0x9A,
    // VS OUI Type
    0x2B,
    // Extended RSN Capabilities
    0x20};

constexpr std::array<uint8_t, 70> wpa3_pcm_6g_eht = {
    /****
     RSNE
     ****/
    // Element ID
    0x30,
    // Length
    0x1A,
    // Version
    0x01, 0x00,
    // Group Data Cipher Suite
    0x00, 0x0F, 0xAC, 0x04,
    // Pairwise Cipher Suite Count
    0x01, 0x00,
    // Pairwise Cipher Suite List
    0x00, 0x0F, 0xAC, 0x04,
    // AKM Suite Count
    0x01, 0x00,
    // AKM Suite List
    0x00, 0x0F, 0xAC, 0x08,
    // RSN Capabilities
    0x0C, 0x00,
    // PMKID Count
    0x00, 0x00,
    // PMKID List
    // Group Management Cipher Suite
    0x00, 0x0F, 0xAC, 0x06,

    /****
     RSNO2E
     ****/
    // Vendor Spec Header
    0xDD, 0x1E, 0x50, 0x6F, 0x9A,
    // VS OUI Type
    0x2A,
    // Version
    0x01, 0x00,
    // Group Data Cipher Suite
    0x00, 0x0F, 0xAC, 0x04,
    // Pairwise Cipher Suite Count
    0x01, 0x00,
    // Pairwise Cipher Suite List
    0x00, 0x0F, 0xAC, 0x09,
    // AKM Suite Count
    0x01, 0x00,
    // AKM Suite List
    0x00, 0x0F, 0xAC, 0x18,
    // RSN Capabilities
    0x0C, 0x00,
    // PMKID Count
    0x00, 0x00,
    // PMKID List
    // Group Management Cipher Suite
    0x00, 0x0F, 0xAC, 0x06,

    /****
     RSNXE
     ****/
    // Element ID
    0xF4,
    // Length
    0x01,
    // Extended RSN Capabilities
    0x20,

    /****
     RSNXOE
     ****/
    // Vendor Spec Header
    0xDD, 0x05, 0x50, 0x6F, 0x9A,
    // VS OUI Type
    0x2B,
    // Extended RSN Capabilities
    0x20};

namespace son {
class wireless_utils {
public:
    enum eAdditionalAuth {
        NONE = 0,
        // TODO: add future modes (PPM-3450)
        WPA3_PERSONAL_COMPATIBILITY = 1
    };

    enum eEstimationStatus {
        ESTIMATION_SUCCESS              = 0,
        ESTIMATION_FAILURE_BELOW_RANGE  = 1,
        ESTIMATION_FAILURE_INVALID_RSSI = 2
    };

    typedef struct {
        int tx_power;
        int rssi;
        eEstimationStatus status;
    } sPhyUlParams;

    typedef struct {
        bool is_5ghz;
        beerocks::eWiFiBandwidth bw;
        beerocks::eWiFiAntNum ant_num;
        int ant_gain;
        int tx_power;
    } sPhyApParams;

    typedef struct {
        std::string ssid;
        uint16_t vlan_id;
    } sTrafficSeparationSsid;

    typedef struct {
        uint16_t primary_vlan_id;
        uint8_t default_pcp;
    } s8021QSettings;

    typedef struct {
        std::list<uint8_t> operating_class;
        std::string ssid;
        WSC::eWscAuth authentication_type;
        WSC::eWscEncr encryption_type;
        std::string network_key;
        sMacAddr bssid;
        bool teardown                                     = false;
        bool fronthaul                                    = false;
        bool backhaul                                     = false;
        bool profile1_backhaul_sta_association_disallowed = false;
        bool profile2_backhaul_sta_association_disallowed = false;
        WSC::eWscVendorExtHiddenSsid hidden_ssid          = WSC::eWscVendorExtHiddenSsid::UNSET;
        eVapType vap_type                                 = eVapType::OTHER;
        std::string vap_label;
        std::string mld_id              = "";
        bool bSTA                       = false;
        uint8_t bss_index               = 0;
        eAdditionalAuth additional_auth = eAdditionalAuth::NONE;
    } sBssInfoConf;

    typedef struct sMldInfoConf {
        std::string ssid = "";
        bool str         = false;
        bool nstr        = false;
        bool emlsr       = false;
        bool emlmr       = false;

        bool operator==(const struct sMldInfoConf &rhs) const
        {
            return (this->ssid == rhs.ssid) && (this->str == rhs.str) && (this->nstr == rhs.nstr) &&
                   (this->emlsr == rhs.emlsr) && (this->emlmr == rhs.emlmr);
        }

        bool operator!=(const struct sMldInfoConf &rhs) const
        {
            return (this->ssid != rhs.ssid) || (this->str != rhs.str) || (this->nstr != rhs.nstr) ||
                   (this->emlsr != rhs.emlsr) || (this->emlmr != rhs.emlmr);
        }
    } sMldInfoConf;
    typedef struct {
        uint16_t phy_rate_100kb;
        double bit_rate_max_mbps;
    } sPhyRateBitRateEntry;

    typedef struct {
        uint8_t eht_operation_information_valid;
        uint8_t disabled_subchannel_valid;
        uint8_t eht_default_pe_duration;
        uint8_t group_addressed_bu_indication_limit;
        uint8_t group_addressed_bu_indication_exponent;
        uint32_t basic_eht_mcs_and_nss_set;
        uint8_t control;
        uint8_t ccfs0;
        uint8_t ccfs1;
        uint16_t disabled_subchannel_bitmap;
    } sEhtOperationParams;

    typedef struct {
        uint8_t bss_color;
        uint8_t partial_bss_color;
        bool hesiga_spatial_reuse_value15_allowed;
        bool srg_information_valid;
        bool non_srg_offset_valid;
        bool psr_disallowed;
        uint8_t non_srg_obsspd_max_offset;
        uint8_t srg_obsspd_min_offset;
        uint8_t srg_obsspd_max_offset;
        uint64_t srg_bss_color_bitmap;
        uint64_t srg_partial_bssid_bitmap;
        uint64_t neighbor_bss_color_in_use_bitmap;
    } sSpatialReuseParams;

    static sPhyUlParams
    estimate_ul_params(int ul_rssi, uint16_t sta_phy_tx_rate_100kb,
                       const beerocks::message::sRadioCapabilities *capabilities,
                       beerocks::eWiFiBandwidth ap_bw, bool is_5ghz);
    static int estimate_dl_rssi(int ul_rssi, int tx_power, const sPhyApParams &ap_params);
    static double estimate_ap_tx_phy_rate(int estimated_dl_rssi,
                                          const beerocks::message::sRadioCapabilities *capabilities,
                                          beerocks::eWiFiBandwidth ap_bw, bool is_5ghz);

    static double get_load_max_bit_rate_mbps(double phy_rate_100kb);
    static bool get_mcs_from_rate(const uint16_t rate, const beerocks::eWiFiAntMode ant_mode,
                                  const beerocks::eWiFiBandwidth bw, uint8_t &mcs,
                                  uint8_t &short_gi);

    /**
     * @brief Translate a channel number to its frequency value
     * 
     * @param channel the channel number to be translated
     * @param freq_type the frequency type: 2.4ghz, 5ghz or 6ghz
     * @return the frequency value of the channel number.
     *  In case of failure, return 0 on the following scenarios:
     *      1. The frequency type is not included in one of the following bands: 2.4ghz, 5ghz or 6ghz.
     *      2. The channel number does is not match the frequency type.
     */
    static uint16_t channel_to_freq(int channel, beerocks::eFreqType freq_type);
    /**
     * @brief Translate a channel number to its frequency value
     * 
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     * @param channel a channel number
     * @return the frequency value. in case of an invalid channel, 0 is returned.
     */
    static int channel_to_freq(int channel);

    /**
     * @brief Obtains the channel number that corresponds to given frequency value.
     *
     * @param center_freq center frequency value in MHz.
     * @return channel number.
     */
    static int freq_to_channel(uint32_t center_freq);
    /**
     * @brief Get the center frequency of a channel.
     * 
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     * @param channel a 20MHz channel
     * @param bandwidth the bandwidth of the channel
     * @param channel_ext_above_secondary true if the secondary channel is above the channel.
     * @return On success, return the center frequency of the channel.
     * Otherwise, -1 is returned.
     */
    static int channel_to_vht_center_freq(int channel, beerocks::eWiFiBandwidth bandwidth,
                                          bool channel_ext_above_secondary);
    /**
     * @brief Get the center frequency of a channel.
     * 
     * @param channel a 20MHz channel
     * @param freq_type frequency type of a 2.4ghz, 5ghz or 6ghz
     * @param bandwidth the bandwidth of the channel
     * @param channel_ext_above_secondary true if the secondary channel is above the channel.
     * @return On success, return the center frequency of the channel.
     * Otherwise, -1 is returned.
     */
    static int channel_to_vht_center_freq(int channel, beerocks::eFreqType freq_type,
                                          beerocks::eWiFiBandwidth bandwidth,
                                          bool channel_ext_above_secondary);
    /**
     * @brief Get a frequency type based on a channel number
     * 
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits. Use which_freq_type(...) instead.
     * @param chn a channel number
     * @return the frequency type of the channel number. In case of an invalid
     * channel number, FREQ_UNKNOWN is returned.
     */
    static beerocks::eFreqType which_freq(uint32_t chn);
    static beerocks::eFreqType which_freq_op_cls(const uint8_t op_cls);
    /**
     * @brief Get a frequency type based on a frequency

     * @param frequency a channel's frequency
     * @return the frequency type. In case of an invalid
     * frequency, FREQ_UNKNOWN is returned.
     */
    static beerocks::eFreqType which_freq_type(uint32_t frequency);
    static bool is_same_freq_band(int chn1, int chn2);
    static beerocks::eSubbandType which_subband(uint32_t chn);
    static bool is_low_subband(const uint32_t chn);
    static bool is_high_subband(const uint32_t chn);
    static bool is_dfs_channel(const uint32_t chn, beerocks::eFreqType freq_type);
    static bool is_same_interface(const std::string &ifname1, const std::string &ifname2);
    static std::vector<std::pair<uint8_t, beerocks::eWifiChannelType>>
    split_channel_to_20MHz(int channel, beerocks::eWiFiBandwidth bw,
                           bool channel_ext_above_secondary, bool channel_ext_above_primary);
    static std::vector<std::pair<uint8_t, beerocks::eWifiChannelType>>
    split_channel_to_20MHz(beerocks::WifiChannel &wifi_channel);
    static uint8_t channel_step_multiply(bool channel_ext_above_secondary,
                                         bool channel_ext_above_primary);
    static std::vector<uint8_t> get_5g_20MHz_channels(beerocks::eWiFiBandwidth bw,
                                                      uint16_t vht_center_frequency);
    static std::vector<uint8_t> calc_5g_20MHz_subband_channels(beerocks::eWiFiBandwidth prev_bw,
                                                               uint16_t prev_vht_center_frequency,
                                                               beerocks::eWiFiBandwidth bw,
                                                               uint16_t vht_center_frequency);
    static const std::set<uint8_t> &operating_class_to_channel_set(uint8_t operating_class);
    static const beerocks::eWiFiBandwidth &operating_class_to_bandwidth(uint8_t operating_class);
    static std::string wsc_to_bwl_authentication(WSC::eWscAuth authtype,
                                                 eAdditionalAuth additional_auth = NONE);
    static std::string wsc_to_bwl_encryption(WSC::eWscEncr enctype);
    static beerocks::eBssType wsc_to_bwl_bss_type(WSC::eWscVendorExtSubelementBssType bss_type);
    static std::list<uint8_t> string_to_wsc_oper_class(const std::string &operating_class);

    /*
     * @brief Converts string to vap_type
     *
     * @param type - the string (e.g., "home", "guest").
     * @return string - eVapType enum 
     **/
    static eVapType string_to_vap_type(const std::string &type);

    /**
     * @brief Get the vht central frequency object
     * 
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     * @param channel the channel number
     * @param bandwidth the bandwidth
     * @return the center frequency of the channel
     */
    static uint16_t get_vht_central_frequency(uint8_t channel, beerocks::eWiFiBandwidth bandwidth);
    /**
     * @brief Get the vht central frequency object
     * 
     * @param channel the channel number
     * @param bandwidth the bandwidth
     * @param freq_type the frequency type - 2.4GHz, 5GHz, or 6GHz
     * @return the center frequency of the channel
     */
    static uint16_t get_vht_central_frequency(uint8_t channel, beerocks::eWiFiBandwidth bandwidth,
                                              beerocks::eFreqType freq_type);
    /**
     * @brief Get the center channel of the channel
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     * 
     * @param channel channel number
     * @param bandwidth the bandiwdth of the channel
     * @return the centeral channel. on failure, 0 is returned.
     */
    static uint8_t get_5g_center_channel(uint8_t channel, beerocks::eWiFiBandwidth bandwidth);

    /**
     * @brief Get the center channel of the channel
     *
     * Supports 2.4GHz, 5GHz and 6GHz bands.
     *
     * The reason for the seemingly redundant op_class and
     * bandwidth arguments are the following:
     *
     * 1. only the bandwidth argument can differentiate
     *    between 6GHz 320MHz-1 and 320MHz-2 variants
     *
     * 2. only the op_class argument can differentiate
     *    between 2.4GHz 40MHz plus and minus behaviors
     *
     * The given op_class bandwidth and the given
     * bandwidth are expected to be aligned.
     * If they are not, the behavior is undefined.
     *
     * @param channel the channel number
     * @param op_class the operating class
     * @param bandwidth the bandiwdth of the channel
     * @return the center channel. on failure, 0 is returned.
     */
    static uint8_t get_center_channel(uint8_t channel, uint8_t op_class,
                                      beerocks::eWiFiBandwidth bandwidth);

    static bool is_valid_bandwidth(uint8_t channel, beerocks::eFreqType freq_type,
                                   beerocks::eWiFiBandwidth bandwidth);

    static uint8_t get_operating_class_by_channel(const beerocks::message::sWifiChannel &channel);
    /**
     * @brief Get the operating class of the wifiChannel object.
     * 
     * @param wifi_channel the wifiChannel object
     * @return on success, the operating class number. otherwise, 0 is returned.
     */
    static uint8_t get_operating_class_by_channel(const beerocks::WifiChannel &wifi_channel);

    /**
    * @brief Match channel number in the given operating class.
    *
    * @param operating_class operating class
    * @param channel channel number
    * @return True if channel matches to operating class
    */
    static bool is_channel_in_operating_class(uint8_t operating_class, uint8_t channel);

    /**
     * @brief Check if frequency band is 5GHz frequency
     *
     * @return False if band is not 5GHz or there is not enoguh data, true otherwise
     */
    static bool is_frequency_band_5ghz(beerocks::eFreqType frequency_band);

    /**
     * @brief A vector of overlapping channels and bandwidths.
     * E.g taken from wireless_utils::channels_table_5g (see the cpp file):
     * {{104,beerocks::BANDWIDTH_80}, {112,beerocks::BANDWIDTH_40}, ... }
     * they are both overlapping because both share channel 108.
     * Note: the common channel is NOT part of this structure
     */
    using OverlappingChannels = std::vector<std::pair<uint8_t, beerocks::eWiFiBandwidth>>;

    /**
     * @brief Calculates the list of overlapping 5GHz channels and bandwidths
     * for the given source channel.
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     *
     * @param source_channel The 5Ghz channel to calculate its overlapping pairs.
     * @return OverlappingChannles A vector of the overlapping channels for the
     * given source channel. Empty list if not as such.
     */
    static OverlappingChannels get_overlapping_5g_channels(uint8_t source_channel);

    /**
     * @brief Calculates the list of overlapping 5GHz channels and bandwidths
     * for the given source channel.
     *
     * @param source_channel The 5Ghz/6G channel to calculate its overlapping pairs.
     * @param freq_type Either 5G or 6G frequency type
     * @return OverlappingChannles A vector of the overlapping channels for the
     * given source channel. Empty list if not as such.
     */
    static OverlappingChannels get_overlapping_channels(uint8_t source_channel,
                                                        beerocks::eFreqType freq_type);

    /**
     * @brief Get a list of overlapping 5GHz beacon channel for a given channel and bandwidth.
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     *
     * @param beacon_channel Channel.
     * @param bw Bandwidth.
     * @return std::vector<uint8_t> List of overlapping beacon channels (20 MHz).
     */
    static std::vector<uint8_t> get_overlapping_5g_beacon_channels(uint8_t beacon_channel,
                                                                   beerocks::eWiFiBandwidth bw);

    /**
     * @brief Get a list of overlapping 5GHz/6GHz beacon channel for a given channel and bandwidth.
     * 
     * @param beacon_channel Channel.
     * @param freq_type Either 5G or 6G frequency type
     * @param bw Bandwidth.
     * @return std::vector<uint8_t> List of overlapping beacon channels (20 MHz).
     */
    static std::vector<uint8_t> get_overlapping_beacon_channels(uint8_t beacon_channel,
                                                                beerocks::eFreqType freq_type,
                                                                beerocks::eWiFiBandwidth bw);

    /**
     * @brief Get list of all possible beacon channels for a give center channel and bandwidth on
     * the 5G band.
     * @deprecated This function is deprecated since it doesn't support a 6GHz band.
     * It will be removed in the upcoming commits.
     * @param center_channel Center channel.
     * @param bw Bandwidth.
     * @return List of beacon channels that have the given center channel.
     */
    static std::vector<uint8_t> center_channel_5g_to_beacon_channels(uint8_t center_channel,
                                                                     beerocks::eWiFiBandwidth bw);

    /**
     * @brief Get list of all possible beacon channels for a give center channel and bandwidth on
     * the 5G or 6G band.
     *
     * @param center_channel Center channel.
     * @param bw Bandwidth.
     * @param freq_type either 5G or 6G band
     * 
     * @return List of beacon channels that have the given center channel.
     */
    static std::vector<uint8_t> center_channel_to_beacon_channels(uint8_t center_channel,
                                                                  beerocks::eWiFiBandwidth bw,
                                                                  beerocks::eFreqType freq_type);

    struct sChannel {
        uint8_t center_channel;
        std::pair<uint8_t, uint8_t> overlap_beacon_channels_range;
    };

    static const std::map<uint8_t, std::map<beerocks::eWiFiBandwidth, sChannel>> channels_table_6g;
    static const std::map<uint8_t, std::map<beerocks::eWiFiBandwidth, sChannel>> channels_table_5g;
    static const std::map<uint8_t, std::map<uint8_t, uint8_t>> channels_table_24g;

    typedef struct sta_statistic {
        std::chrono::time_point<std::chrono::steady_clock> timestamp;
        int rcpi;
    } sta_statistic_t;

    struct sOperatingClass {
        std::set<uint8_t> channels;
        beerocks::eWiFiBandwidth band;
    };
    // Key: Operating Class
    static const std::map<uint8_t, sOperatingClass> operating_classes_list;

    /**
     * @brief Check whether a primary channel and bandwidth are part of an operating class.
     *
     * Most operating classes list primary channels (e.g. 81-84, 115-127, 131, 136), so a
     * plain lookup in @p operating_class_info.channels is enough. Others list center
     * channels instead (e.g. 128-130, 132-135, 137), so @p channel is first converted to its
     * center channel. @p operating_class_info alone can't tell which scheme applies, hence
     * the separate @p operating_class number.
     *
     * @param operating_class Numeric operating class identifier.
     * @param operating_class_info The sOperatingClass entry for @p operating_class, as found
     * in operating_classes_list.
     * @param channel Radio's primary channel number to test.
     * @param bw Bandwidth to test. BANDWIDTH_320_1/320_2 match a BANDWIDTH_320 class.
     * @return true if the channel/bandwidth pair belongs to the operating class.
     */
    static bool has_operating_class_channel(uint8_t operating_class,
                                            const sOperatingClass &operating_class_info,
                                            uint8_t channel, beerocks::eWiFiBandwidth bw);

    /**
     * @brief Get a list of operating classes that are associated with the frequency type
     * 
     * @param freq_type operating class's frequency
     * @return list of operating classes. otherwise, an empty list is returned.
     */
    static std::vector<uint8_t> get_operating_classes_of_freq_type(beerocks::eFreqType freq_type);

    /**
     * @brief get max supported bandwidth in station capabilities.
     * in this order:
     * - max_ch_width (valid even for a/b/g)
     * - vht_bw (valid for ac)
     * - ht_bw (valid for n)
     * @param sta_caps in station capabilities
     * @param max_bw out filled max supported bandwidth
     * @return false if none of above is valid bw (+unchanged out param)
     */
    static bool get_station_max_supported_bw(beerocks::message::sRadioCapabilities &sta_caps,
                                             beerocks::eWiFiBandwidth &max_bw);

    /**
     * @brief Makes conversion from RSSI to RCPI.
     *
     * RCPI means Received channel power indicator.
     * RSSI means Received signal strength indicator.
     *
     * This method can only return between 0-220 values.
     *
     * Between 221-254 values are reserved (MultiAP Spec.).
     * 255 means measurement is not avaliable.
     *
     * @param rssi signal strength mostly negative value.
     * @return converted rcpi value.
     */
    static uint8_t convert_rcpi_from_rssi(int8_t rssi);

    /**
     * @brief Makes conversion from RCPI to RSSI.
     *
     * RCPI means Received channel power indicator.
     * RSSI means Received signal strength indicator.
     *
     * Between 221-254 values are reserved.
     * In case of these values are requested to be converted, it returns RSSI_INVALID value.
     *
     * @param rcpi signal power indicator value.
     * @return converted rssi value.
     */
    static int8_t convert_rssi_from_rcpi(uint8_t rcpi);

    /**
     * @brief Retrieve the subset of 20MHz channels of the given channel & bandwidth
     * 
     * @param [in] channel_number Central channel number.
     * @param [in] operating_class Operating class of the given channel.
     * @param [in] operating_bandwidth Bandwidth of the given channel.
     * @param [out] resulting_channels set containing the resulting 20MHz channels
     * @return true if the operation was successful, otherwise false. 
     */
    static bool get_subset_20MHz_channels(const uint8_t channel_number,
                                          const uint8_t operating_class,
                                          const beerocks::eWiFiBandwidth operating_bandwidth,
                                          std::unordered_set<uint8_t> &resulting_channels);

    /**
     * @brief Print station capabilities.
     *
     * @param sta_caps Capabilities to be displayed.
     * @return void.
     */
    static void print_station_capabilities(beerocks::message::sRadioCapabilities &sta_caps);

    /**
     * @brief Calculate the vht MCS set (mask of 16bits)
     * using the maximum supported MCS and number of Spatial streams
     * (Cf. IEEE802.11-2016 Figure 9-562-Rx VHT-MCS Map and Tx VHT-MCS Map subfields).
     *
     * @param vht_mcs_max Maximum supported MCS value.
     * @param vht_ss_max Maximum supported number of spatial stream.
     * @return Calculated VHT MCS set 16 bits mask.
     */
    static uint16_t get_vht_mcs_set(uint8_t vht_mcs, uint8_t vht_ss);

    /**
     * @brief Check if bandwidth is 320-1 or 320-2
     *
     * @param wifi_channel the wifiChannel object
     * @return False if bandwidth is not any of them, true otherwise
     */
    static bool is_320MHz_channelization(const beerocks::WifiChannel &wifi_channel);

    /**
     * @brief Check if bandwidth is 320-1 or 320-2
     *
     * @param freq_type the frequency type - 2.4GHz, 5GHz, or 6GHz
     * @param bandwidth the bandwidth
     * @return False if bandwidth is not any of them, true otherwise
     */
    static bool is_320MHz_channelization(beerocks::eFreqType freq_type,
                                         beerocks::eWiFiBandwidth bandwidth);

    static bool is_operating_class_using_central_channel(int operating_class)
    {
        return ((OPCLASS_5GHZ_USING_CENTER_CHANNEL_FIRST <= operating_class &&
                 operating_class <= OPCLASS_5GHZ_USING_CENTER_CHANNEL_LAST) ||
                (OPCLASS_6GHZ_USING_CENTER_CHANNEL_FIRST <= operating_class &&
                 operating_class <= OPCLASS_6GHZ_USING_CENTER_CHANNEL_LAST &&
                 operating_class != OPCLASS_6GHZ_EXCEPTION));
    }

    /**
     * @brief Get bandwith from the operating class (cannot distinguish between 320-1 and 320-2)
     *
     * @param op_class operating class
     * @return bandwidth, BANDWIDTH_UNKNOWN if bandwidth not found
     */
    static beerocks::eWiFiBandwidth get_bandwidth_from_op_class(const uint8_t &op_class);

    /**
     * @brief Get bandwith from the operating class for applications that need to distinguish 
     * between 320-1 and 320-2
     * 
     * @param[in] channel logical channel
     * @param[in] op_class operating class
     * @return eWiFiBandwidth
     */
    static beerocks::eWiFiBandwidth get_bandwidth_from_channel_and_op_class(const uint8_t channel,
                                                                            const uint8_t op_class);

private:
    enum eAntennaFactor {
        ANT_FACTOR_1X1 = 0,
        ANT_FACTOR_2X2 = 0,
        ANT_FACTOR_3X3 = 2,
        ANT_FACTOR_4X4 = 3,
    };

    typedef struct {
        uint16_t gi_long_rate;
        uint16_t gi_short_rate;
        int16_t rssi;
    } sPhyRateTableValues;

    typedef struct {
        int8_t tx_power_2_4;
        int8_t tx_power_5;
        std::map<uint8_t, sPhyRateTableValues> bw_values; //20/40/80/160
    } sPhyRateTableEntry;

    // LUT for phy parameters //
    static constexpr beerocks::eWiFiAntNum
        phy_rate_table_mode_to_ant_num[PHY_RATE_TABLE_ANT_MODE_MAX] = {
            beerocks::ANT_1X1, beerocks::ANT_2X2, beerocks::ANT_2X2};
    static constexpr beerocks::eWiFiSS phy_rate_table_mode_to_ss[PHY_RATE_TABLE_ANT_MODE_MAX] = {
        beerocks::SS_1, beerocks::SS_1, beerocks::SS_2};

    // clang-format off
    static const sPhyRateTableEntry phy_rate_table[PHY_RATE_TABLE_ANT_MODE_MAX][PHY_RATE_TABLE_MCS_MAX];

    static constexpr sPhyRateBitRateEntry bit_rate_max_table_mbps[BIT_RATE_MAX_TABLE_SIZE] = {
            {65,3},     {130,86},   {135,71},   {195,89},   {234,107},  {260,92},   {270,125},  {293,129},  {390,133},  {405,139},
            {520,140},  {540,141},  {585,146},  {650,147},  {780,148},  {810,151},  {878,151},  {1040,161}, {1080,172}, {1170,182},
            {1215,156}, {1300,189}, {1350,157}, {1560,196}, {1620,202}, {1755,208}, {1800,161}, {2160,213}, {2340,241}, {2430,220},
            {2633,169}, {2700,232}, {2925,189}, {3240,237}, {3510,251}, {3600,246}, {3900,328}, {4680,251}, {5265,253}, {5850,261},
            {7020,266}, {7800,266}
    };

    /**
     * @brief Initialized 6GHz channels table variable on son_wireless-utils.cpp
     * 
     * Instead of initializing a huge map of 6GHz channels, like in channels_table_5g, which will inflate
     * the size of the file in son_wireless_utils.cpp, this function does the same.
     * It is called and assigned once to channels_table_6g member.
     * 
     * @return const std::map<uint8_t, std::map<beerocks::eWiFiBandwidth, sChannel>> 
     */
    static const std::map<uint8_t, std::map<beerocks::eWiFiBandwidth, sChannel>>
    initialize_channels_table_6g();

    // clang-format on
};

// RSN Override (MRSNO, EasyMesh R6.1 §17.2.105) IE helpers. Kept here next to sBssInfoConf so
// the byte layout stays in sync between the Controller (NBAPI/TLV builders) and the Agent HAL
// (pWHM RSNOverride* params). Only the parser subset needed by the Agent is provided here.
namespace rsn_ie_utils {

// WFA OUI (50:6F:9A) used by the RSN Override vendor-specific elements.
constexpr uint8_t kWfaOui0 = 0x50;
constexpr uint8_t kWfaOui1 = 0x6F;
constexpr uint8_t kWfaOui2 = 0x9A;

// RSN Override vendor element OUI types.
constexpr uint8_t kOuiTypeRsnoe  = 0x29; // RSN Override Element   (override 1, AKM8)
constexpr uint8_t kOuiTypeRsno2e = 0x2A; // RSN Override 2 Element (override 2, AKM24)
constexpr uint8_t kOuiTypeRsnxoe = 0x2B; // RSNX Override Element

// 00-0F-AC suite selector OUI (IEEE 802.11).
constexpr uint8_t kRsnSuiteOui0 = 0x00;
constexpr uint8_t kRsnSuiteOui1 = 0x0F;
constexpr uint8_t kRsnSuiteOui2 = 0xAC;

// AKM suite selector last byte (00-0F-AC:<akm>).
constexpr uint8_t kAkmPsk       = 0x02; // WPA-PSK
constexpr uint8_t kAkmSae       = 0x08; // SAE          (AKM8)
constexpr uint8_t kAkmSaeExtKey = 0x18; // SAE-EXT-KEY  (AKM24)

// Pairwise cipher suite selector last byte (00-0F-AC:<cipher>).
constexpr uint8_t kCipherCcmp    = 0x04; // CCMP-128
constexpr uint8_t kCipherGcmp    = 0x08; // GCMP-128
constexpr uint8_t kCipherGcmp256 = 0x09; // GCMP-256
constexpr uint8_t kCipherCcmp256 = 0x0A; // CCMP-256

// RSN Capabilities low byte bits.
constexpr uint8_t kRsnCapMfpc = 0x80; // Management Frame Protection Capable
constexpr uint8_t kRsnCapMfpr = 0x40; // Management Frame Protection Required

// hostapd/pWHM "rsn_override_mfp" token: "2"=required, "1"=capable/optional, "0"=disabled.
inline std::string rsn_caps_low_byte_to_mfp_token(uint8_t caps_low)
{
    if (caps_low & kRsnCapMfpr) {
        return "2"; // MFP required
    } else if (caps_low & kRsnCapMfpc) {
        return "1"; // MFP capable/optional
    }
    return "0"; // MFP disabled
}

// Map a 4-byte 00-0F-AC:xx AKM suite selector to a hostapd/pWHM key_mgmt token.
inline std::string rsn_akm_selector_to_token(const uint8_t *sel)
{
    if (sel[0] != kRsnSuiteOui0 || sel[1] != kRsnSuiteOui1 || sel[2] != kRsnSuiteOui2) {
        return {};
    }
    switch (sel[3]) {
    case kAkmPsk:
        return "WPA-PSK";
    case kAkmSae:
        return "SAE";
    case kAkmSaeExtKey:
        return "SAE-EXT-KEY";
    default:
        return {};
    }
}

// Map a 4-byte 00-0F-AC:xx cipher suite selector to a hostapd/pWHM pairwise token.
inline std::string rsn_pairwise_selector_to_token(const uint8_t *sel)
{
    if (sel[0] != kRsnSuiteOui0 || sel[1] != kRsnSuiteOui1 || sel[2] != kRsnSuiteOui2) {
        return {};
    }
    switch (sel[3]) {
    case kCipherCcmp:
        return "CCMP";
    case kCipherGcmp256:
        return "GCMP-256";
    case kCipherGcmp:
        return "GCMP";
    case kCipherCcmp256:
        return "CCMP-256";
    default:
        return {};
    }
}

/**
 * @brief Extract the AKM/pairwise/MFP tokens from one RSN Override vendor element body.
 * @param body Points at the bytes AFTER the WFA OUI(3) + OUI type(1) (i.e. "Version" onward).
 * @return true if both AKM and pairwise tokens were recognized.
 */
inline bool parse_rsn_override_body(const uint8_t *body, size_t len, std::string &akm_token,
                                    std::string &pairwise_token, std::string &mfp_token)
{
    // Need at least up to the RSN Capabilities low byte (offset 20) — body of 26 bytes.
    if (len < 26) {
        return false;
    }
    // Pairwise Cipher Suite selector at offset 6..9, AKM Suite selector at offset 14..17.
    pairwise_token         = rsn_pairwise_selector_to_token(body + 6);
    akm_token              = rsn_akm_selector_to_token(body + 14);
    const uint8_t caps_low = body[20]; // RSN Capabilities low byte (MFPC bit7 / MFPR bit6)
    mfp_token              = rsn_caps_low_byte_to_mfp_token(caps_low);
    return !akm_token.empty() && !pairwise_token.empty();
}

// Decoded RSN Override parameters for one override slot (RSNOE or RSNO2E).
struct sRsnOverride {
    bool present = false;
    std::string key_mgmt; ///< e.g. "SAE" / "SAE-EXT-KEY"
    std::string pairwise; ///< e.g. "CCMP" / "GCMP-256"
    std::string mfp;      ///< "2" / "1" / "0"
};

/**
 * @brief Scan a full SecurityIEs blob and decode override-1 (RSNOE 0x29) and override-2
 *        (RSNO2E 0x2A) into hostapd/pWHM rsn_override_* tokens.
 */
inline void parse_security_ies_overrides(const std::vector<uint8_t> &security_ies,
                                         sRsnOverride &override1, sRsnOverride &override2)
{
    override1 = sRsnOverride{};
    override2 = sRsnOverride{};

    size_t i = 0;
    while (i + 2 <= security_ies.size()) {
        const uint8_t eid = security_ies[i];
        const uint8_t len = security_ies[i + 1];
        if (i + 2 + static_cast<size_t>(len) > security_ies.size()) {
            break; // malformed / truncated
        }
        const uint8_t *elem_body = &security_ies[i + 2];
        if (eid == 0xDD && len >= 4 && elem_body[0] == kWfaOui0 && elem_body[1] == kWfaOui1 &&
            elem_body[2] == kWfaOui2) {
            const uint8_t oui_type = elem_body[3];
            const uint8_t *ov      = elem_body + 4; // RSN body (after OUI + type)
            const size_t ov_len    = static_cast<size_t>(len) - 4;
            if (oui_type == kOuiTypeRsnoe) {
                override1.present = parse_rsn_override_body(ov, ov_len, override1.key_mgmt,
                                                            override1.pairwise, override1.mfp);
            } else if (oui_type == kOuiTypeRsno2e) {
                override2.present = parse_rsn_override_body(ov, ov_len, override2.key_mgmt,
                                                            override2.pairwise, override2.mfp);
            }
        }
        i += 2 + static_cast<size_t>(len);
    }
}

} // namespace rsn_ie_utils

} // namespace son

#endif
