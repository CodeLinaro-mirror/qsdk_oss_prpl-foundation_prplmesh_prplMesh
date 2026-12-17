/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2019-2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */
#ifndef _AGENT_DB_H_
#define _AGENT_DB_H_

#include "cac_capabilities.h"
#include "tasks/task_messages.h"
#include <bcl/beerocks_defines.h>
#include <bcl/beerocks_mac_map.h>
#include <bcl/beerocks_wifi_channel.h>
#include <bcl/network/network_utils.h>
#include <bcl/son/son_wireless_utils.h>
#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/enums/eDfsState.h>
#include <beerocks/tlvf/structs/sSupportedBandwidth.h>
#include <bwl/sta_wlan_hal.h>
#include <tlvf/WSC/EncryptedSettingsPayload.h>
#include <tlvf/wfa_map/tlvChannelPreference.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvProfile2ApCapability.h>
#include <tlvf/wfa_map/tlvProfile2ChannelScanResult.h>
#include <tlvf/wfa_map/tlvProfile2MultiApProfile.h>
#include <tlvf/wfa_map/tlvServicePrioritizationRule.h>

#include <bpl/bpl_cfg.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>

#include <unordered_map>

namespace beerocks {

/**
 * @brief AgentDB is a class used by all main Agent threads on the Agent process to store the Agent
 * common data.
 *
 * The class is implemented using singleton design pattern.
 * It is thread safe and being locked and released automatically.
 *
 * How to use:
 * @code
 * auto db = AgentDB::get();            // Get DB and automatically lock it. The lock will be
 *                                      // Released when 'db' will be destructed.
 *
 * db->foo = 42;                        // Change database member 'foo' to value 42.
 * db->bar = "prpl"                     // Set another database member.
 * auto &my_foo = db->foo;              // Get a refernce to a member.
 *
 * AgentDB::get()->foo = 44;            // Set database member directly.
 *
 *
 * Unsafe operation which should never be done:
 * auto my_foo = AgentDB::get()->foo;   // Unsafe! Don't do it! The database might be unlocked,
 *                                      // if used on ranged loop. So better not use it.
 *
 * auto &foo = AgentDB::get()->foo;     // Unsafe! Don't do it! The database will be unlocked,
 *                                      // but the reference will remain.
 *
 * std::string &get_foo() {             // Unsafe! Don't do it! Returning refernce to the database
 *     auto db = AgentDB::get();        // on a wrapper function is unsafe because the database will
 *     return db->foo;                  // be unlocked when the function ends, and the caller will
 * }                                    // hold a refernce to it.
 *
 * {
 *     auto db = AgentDB::get();        // Unsafe! Don't do it! AgentDM, NBAPI, WBAPI and HAL
 *     hal->refresh_radio_info();       // calls that use WBAPI take AMX. The lock order is
 * }                                    // AMX -> AgentDB, so taking AMX while holding the
 *                                      // database can deadlock. Copy the values, release
 *                                      // the database, then make the call.
 * @endcode
 */
class AgentDB {
public:
    class SafeDB {
    public:
        explicit SafeDB(AgentDB &db) : m_db(db) { m_db.db_lock(); }
        ~SafeDB() { m_db.db_unlock(); }
        AgentDB *operator->() { return &m_db; }

    private:
        AgentDB &m_db;
    };
    static SafeDB get()
    {
        // Guaranteed to be destroyed.
        // Instantiated on first use.
        static AgentDB instance;
        return SafeDB(instance);
    }
    AgentDB(const AgentDB &) = delete;
    void operator=(const AgentDB &) = delete;

private:
    // Private constructor so that no objects can be created.
    AgentDB() = default;
    std::recursive_mutex m_db_mutex;
    void db_lock() { m_db_mutex.lock(); }
    void db_unlock() { m_db_mutex.unlock(); }

    /* Put down from here database members and functions used by the Agent modules */

public:
    /* Agent Configuration */
    struct sDeviceConf {
        struct sFrontRadio {
            char ssid[beerocks::message::WIFI_SSID_MAX_LENGTH];
            char pass[beerocks::message::WIFI_PASS_MAX_LENGTH];
            bwl::WiFiSec security_type;

            /* Front radio wlan settings */
            struct sWlanSettings {
                bool band_enabled;
                // Front radio configured channel, if 0 auto channel selection.
                uint8_t configured_channel;
                bool sub_band_dfs;
            };

            // Wlan settings mapped by front interface name.
            std::unordered_map<std::string, sWlanSettings> config;
        } front_radio;

        struct sBackRadio {
            std::string ssid;
            std::string pass;
            bwl::WiFiSec security_type;

            bool mem_only_psk;
            beerocks::eFreqType backhaul_preferred_radio_band;
        } back_radio;

        enum class eBackhaulWireDiscoveryMode {
            StaticList = 0,
            Auto,
        };

        // Put in DeviceConf since it is configuration policy, not current backhaul runtime state.
        eBackhaulWireDiscoveryMode backhaul_wire_discovery_mode =
            eBackhaulWireDiscoveryMode::StaticList;
        bool local_gw;
        bool local_controller;
        bool local_non_prplmesh_controller;
        uint8_t management_mode;
        bool certification_mode;
        std::string certification_program = "mapr4";
        uint8_t stop_on_failure_attempts;

        bool check_connectivity_to_controller_enable;
        bool check_indirect_connectivity_to_controller_enable;
        std::chrono::seconds controller_discovery_timeout_seconds;
        std::chrono::seconds controller_message_timeout_seconds;
        std::chrono::seconds controller_heartbeat_state_timeout_seconds;

        int zwdfs_flag;
        uint32_t best_channel_rank_threshold;
        uint16_t multi_chan_bcn_req_duration;
        /** Agent Configuration.EnableDPPOnboarding: start the DPP-over-TCP relay at
         * STATE_OPERATIONAL and let a wireless Agent chirp as a DPP Enrollee. */
        bool enable_dpp_onboarding = true;

        std::string vendor;
        std::string model;
        std::string device_friendly_name;
        std::string device_manufacturer;
        std::string device_model_name;
        std::string software_version;
        std::string operating_system;
        std::string device_serial_number;
        uint16_t ucc_listener_port;
        CountryCode country_code;
        wfa_map::tlvProfile2ApCapability::eByteCounterUnits byte_counter_units =
            wfa_map::tlvProfile2ApCapability::eByteCounterUnits::BYTES;
        uint32_t max_prioritization_rules{1};
        int on_boot_scan;
        wfa_map::tlvProfile2MultiApProfile::eMultiApProfile multi_ap_profile = wfa_map::
            tlvProfile2MultiApProfile::eMultiApProfile::MULTIAP_PROFILE_2; // R2 is a default
        bool is_multiap_profile_1_as_of_r4 = false;
        int dwell_time;
        bool send_btm_to_non_11v_sta = false;
        uint8_t max_num_mlds         = 0;
        uint8_t ap_maximum_links     = 0;
        uint8_t bsta_maximum_links   = 0;
        bool enable_auto_chansel_handling;

        eUnsupportedProfileDisallowPolicy unsupported_profile_disallow_policy =
            eUnsupportedProfileDisallowPolicy::NO_OVERRIDE;
    } device_conf;

    struct sControllerInfo {
        bool prplmesh_controller;
        sMacAddr bridge_mac;
        wfa_map::tlvProfile2MultiApProfile::eMultiApProfile profile_support =
            wfa_map::tlvProfile2MultiApProfile::eMultiApProfile::PRPLMESH_PROFILE_UNKNOWN;
        bool direct_link_to_controller = false;
        std::chrono::steady_clock::time_point last_controller_contact_time;
        bool early_ap_capability             = false;
        bool early_ap_capability_report_sent = false;
    } controller_info;

    struct sStatus {
        bool ap_autoconfiguration_completed = false;
        bool controller_connected           = false;
        bool first_m2_received              = false;
        uint32_t zwdfs_cac_remaining_time_sec;
    } statuses;

    /**
     * Agent Sub Entities Data
     */
    struct sBridge {
        sMacAddr mac;
        std::string iface_name;
    } bridge;

    struct sBackhaul {
        enum class eConnectionType { Invalid = 0, Wired, Wireless } connection_type;
        std::string selected_iface_name;
        sMacAddr preferred_bssid;

        // Multi-AP Profile advertised by the upstream AP in its association response.
        // Read-only from prplMesh perspective (populated by pwhm via EndPoint.MultiAPProfile).
        // Used together with our own device_conf.multi_ap_profile and controller profile
        // to determine the effective profile for this backhaul link.
        uint8_t backhaul_bss_multi_ap_profile;
        sMacAddr backhaul_bssid;

        struct sBackhaulLink {
            explicit sBackhaulLink(
                const sBackhaul::eConnectionType &connection_type_, const std::string &iface_name_,
                const sMacAddr &iface_mac_ = net::network_utils::ZERO_MAC,
                const std::vector<WSC::EncryptedSettingsPayload::config> &credentials_ = {})
                : connection_type(connection_type_), iface_name(std::move(iface_name_)),
                  iface_mac(std::move(iface_mac_)), credentials(std::move(credentials_))
            {
            }
            sBackhaul::eConnectionType connection_type;
            std::string iface_name;
            sMacAddr iface_mac;
            // BSS credentials received from M2 message
            std::vector<WSC::EncryptedSettingsPayload::config> credentials;
        };
        // List with all available backhaul links to the controller
        std::list<sBackhaulLink> backhaul_links;
    } backhaul;

    struct sEthernetPort {
        std::string iface_name;
        sMacAddr mac = net::network_utils::ZERO_MAC;

        sEthernetPort() = default;
        explicit sEthernetPort(const std::string &iface_name_,
                               const sMacAddr &mac_ = net::network_utils::ZERO_MAC)
            : iface_name(iface_name_), mac(mac_)
        {
        }
    };

    struct sEthernet {
        sEthernetPort wan;
        std::vector<sEthernetPort> lan;
        std::vector<sEthernetPort> wan_candidates;
    } ethernet;

    struct sLayer3PathEntry {
        std::string dest_ip;
        uint16_t dest_port{0};
        uint8_t add_path{1}; // 0 = Remove, 1 = Add
        std::string source_addr;
        uint16_t source_port{0};
    };
    std::list<sLayer3PathEntry> layer3_path_entries;

    struct sSensingExchangeEntry {
        uint32_t exchange_id{0};
        uint8_t add_exchange{1};           // 0 = Remove, 1 = Add
        uint8_t measurements_requested{0}; // 1 = send via Layer3Path
        uint8_t exchange_type{0};
        std::string exchange_type_str;
        uint16_t rate_tu10{0};     // SensingPeriod
        uint16_t bandwidth_mhz{0}; // SensingBandwidth
        uint16_t ntx{0};           // SensingNTx
        uint16_t nrx{0};           // SensingNRx
        uint32_t data_type{0};     // SensingDataType
        uint8_t ltf_rep{0};        // SensingLTFRep
        uint8_t tx_mac_valid{0};
        uint8_t rx_mac_valid{0};
        sMacAddr tx_mac{};
        sMacAddr rx_mac{};
        std::string error_code{};
    };
    std::list<sSensingExchangeEntry> sensing_exchange_entries;

    struct sChannelPreference;

    struct sRadio {
        sRadio(const std::string &front_iface_name, const std::string &back_iface_name)
            : front(front_iface_name), back(back_iface_name)
        {
        }

        struct sFront {
            explicit sFront(const std::string &iface_name_)
                : iface_name(iface_name_), iface_mac(net::network_utils::ZERO_MAC)
            {
            }
            std::string iface_name;
            sMacAddr iface_mac;
            eWiFiBandwidth max_supported_bw;

            // When set, radio can only be used for ZWDFS purpose.
            bool zwdfs;
            bool hybrid_mode_supported;

            struct sBssid {
                std::string iface_name;
                sMacAddr mac;
                std::string ssid;
                // MLD unit owner, including when the VAP is disabled.
                std::string configured_ssid;
                bool fronthaul_bss;
                bool backhaul_bss;
                bool backhaul_bss_disallow_profile1_agent_association;
                bool backhaul_bss_disallow_profile2_agent_association;
                bool active  = false;
                bool enabled = false;
                sMacAddr apmld_mac;
                int8_t mld_id  = -1;
                int8_t link_id = -1;
                uint8_t eht_operations[10];
                WSC::eWscVendorExtHiddenSsid hidden_ssid = WSC::eWscVendorExtHiddenSsid::UNSET;
                eVapType vap_type                        = eVapType::OTHER;
                std::string vap_label;
            };
            uint8_t radio_max_bss     = 0;
            bool rsn_override_support = false;
            std::array<sBssid, eBeeRocksIfaceIds::IFACE_TOTAL_VAPS> bssids{};
        } front;

        struct sBack {
            explicit sBack(const std::string &iface_name_)
                : iface_name(iface_name_), iface_mac(net::network_utils::ZERO_MAC)
            {
            }
            std::string iface_name;
            sMacAddr iface_mac;
        } back;

        struct sStatus {
            bool channel_scan_in_progress = false;
        } statuses;

        struct sClient {
            sClient(sMacAddr bssid_, size_t association_frame_length_, uint8_t *association_frame_,
                    uint8_t btm_supported_)
                : bssid(bssid_), association_time(std::chrono::steady_clock::now()),
                  association_frame_length(association_frame_length_), supports_11v(btm_supported_)
            {
                std::copy_n(association_frame_, association_frame_length_,
                            association_frame.begin());
            }
            sMacAddr bssid;
            std::chrono::steady_clock::time_point association_time;
            size_t association_frame_length;
            std::array<uint8_t, ASSOCIATION_FRAME_SIZE> association_frame;
            bool supports_11v;
            std::string wds_iface_name;
        };

        wfa_map::tlvMetricReportingPolicy::sPolicy ap_metrics_reporting_policy{};

        struct sCacCapabilities {
            struct sCacMethodCapabilities {
                wfa_map::eCacMethod cac_method;
                uint32_t cac_duration_sec;
                CacCapabilities::CacOperatingClasses operating_classes;
            };
            // for each cac method - the capabilities for it
            std::map<wfa_map::eCacMethod, sCacMethodCapabilities> cac_method_capabilities;
        } cac_capabilities;

        struct sChannelInfo {
            int8_t tx_power_dbm;
            std::vector<beerocks_message::sSupportedBandwidth> supported_bw_list;
            beerocks_message::eDfsState dfs_state;
        };

        son::wireless_utils::sSpatialReuseParams spatial_reuse_params;

        // Estimated time of completion of the CAC procedure.
        std::chrono::time_point<std::chrono::steady_clock> cac_completion_time;

        // Key: Channel
        std::unordered_map<uint8_t, sChannelInfo> channels_list;
        using channel_preferences_map = std::map<sChannelPreference, std::set<uint8_t>>;

        /**
         * @brief Map of the Radio's Channel Preference.
         * When the Radio reports its preferences, need to store it for Channel Selection
         * Key: sChannelPreference, which consists of an Operating Class number, a preference value,
         * and reason code aligned with the 1905.1 Preference Flag structure.
         * Value: A set of channels.
         * requirements.
         */
        channel_preferences_map channel_preferences;

        using eScanStatus = wfa_map::tlvProfile2ChannelScanResult::eScanStatus;

        // Key: Channel number
        // Value: Tuple containing:
        //              Status for scan
        //              Timestamp of Scan request
        //              Vector of Neighboring APs as ChannelScanResults.
        std::unordered_map<uint8_t, std::tuple<eScanStatus, std::chrono::system_clock::time_point,
                                               std::vector<beerocks_message::sChannelScanResults>>>
            channel_scan_results;

        // Associated clients grouped by Client MAC.
        std::unordered_map<sMacAddr, sClient> associated_clients;

        bool sta_iface_filter_low;

        /**
         * @brief The channel of the radio
         */
        beerocks::WifiChannel wifi_channel;

        eWiFiBandwidth max_supported_bw = eWiFiBandwidth::BANDWIDTH_UNKNOWN;
        std::string supported_standards; ///< Hardware-supported IEEE 802.11 standards
        uint8_t number_of_antennas;
        uint8_t antenna_gain_dB;
        uint8_t tx_power_dB;

        bool ht_supported; ///< Is 802.11n (High Throughput) protocol supported
        uint8_t ht_capability;

        // 16-byte attribute containing the MCS set as defined in 802.11n
        std::array<uint8_t, beerocks::message::HT_MCS_SET_SIZE> ht_mcs_set;

        bool vht_supported; ///< Is 802.11ac (Very High Throughput) protocol supported
        uint16_t vht_capability;

        // 8-byte attribute containing the MCS set as defined in 802.11ac
        std::array<uint8_t, beerocks::message::VHT_MCS_SET_SIZE> vht_mcs_set;

        bool he_supported = false; ///< Is 802.11ax (High Efficiency) protocol supported
        uint16_t he_capability;    // Both he_capability and wifi6_capability stores HE Capabilities

        // With introduction of Wi-Fi 6 certification extra HE capabilities has been identified,
        // To capture these additional capabilities, EasyMesh R3 [4] includes
        // new capability announcements for a WiFi 6 AP
        uint64_t wifi6_capability;

        // 12-byte attribute containing the MCS set as defined in 802.11ax
        std::array<uint8_t, beerocks::message::HE_MCS_SET_SIZE> he_mcs_set;

        bool eht_supported  = false;
        bool mscs_supported = false;
        bool scs_supported  = false;
        typedef struct {
            bool str_support   = false;
            bool nstr_support  = false;
            bool emlsr_support = false;
            bool emlmr_support = false;
        } sMloModesSupport;
        sMloModesSupport ap_modes_support, bsta_modes_support;

        bool report_indepent_scans_policy = false;

        // Information on the last channel switch request which containing the requested channel
        // and bandwidth.
        std::shared_ptr<sSwitchChannelRequest> last_switch_channel_request;

        // Briefly suppress late CAC/CSA notifications after termination. The
        // deadline also bounds suppression if a cancellation reply never arrives.
        struct sCacTermination {
            std::shared_ptr<const sSwitchChannelRequest> request;
            uint8_t return_channel = 0;
            bool pending           = false;
            std::chrono::steady_clock::time_point expires_at{};

            bool is_active(
                std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) const
            {
                return request && now < expires_at;
            }
        } cac_termination;

        std::string chipset_vendor;

        std::string supported_data_types;
        std::string supported_ap_exchange_types;
        std::string supported_ep_exchange_types;
    };
    struct {
        uint16_t max_number_of_vlans_ids;
        // Key: SSID, Value: VID
        std::unordered_map<std::string, uint16_t> ssid_vid_mapping;
        uint16_t primary_vlan_id;
        uint8_t default_pcp;
        std::unordered_set<uint16_t> secondary_vlans_ids;
        // UNCONFIGURED_VLAN_ID alone cannot distinguish startup state, where backhaul
        // telemetry may provide the primary VLAN, from an explicitly disabled policy,
        // where such telemetry must not re-enable Traffic Separation.
        bool is_enabled = true;
    } traffic_separation;

    struct {
        // Key: rule ID
        std::unordered_map<uint32_t,
                           wfa_map::tlvServicePrioritizationRule::sServicePrioritizationRule>
            rules;
        std::array<uint8_t, beerocks::message::DSCP_MAPPING_LIST_LENGTH> dscp_mapping_table;
    } service_prioritization;
    struct {
        uint32_t reporting_interval_sec;
        bool report_independent_channel_scans               = false;
        bool report_unsuccessful_associations               = false;
        uint32_t failed_associations_maximum_reporting_rate = 0;
        std::chrono::steady_clock::time_point failed_association_last_reporting_time_point =
            std::chrono::steady_clock::time_point::min();
        uint32_t number_of_reports_in_last_minute = 0;
    } link_metrics_policy;

    struct {
        std::unordered_set<sMacAddr> btm_steering_disallowed;
    } steering_policy;

    struct sChannelPreference {
        sChannelPreference(uint8_t oper_class,
                           wfa_map::cPreferenceOperatingClasses::ePreference preference,
                           wfa_map::cPreferenceOperatingClasses::eReasonCode reason_code)
            : operating_class(oper_class)
        {
            flags.reason_code = reason_code;
            flags.preference  = preference;
        }
        sChannelPreference(uint8_t _operating_class,
                           wfa_map::cPreferenceOperatingClasses::sFlags _flags)
            : operating_class(_operating_class), flags(_flags)
        {
        }

        uint8_t operating_class;
        wfa_map::cPreferenceOperatingClasses::sFlags flags;

        bool operator==(const sChannelPreference &rhs) const
        {
            return operating_class == rhs.operating_class &&
                   flags.preference == rhs.flags.preference &&
                   flags.reason_code == rhs.flags.reason_code;
        }

        bool operator<(const sChannelPreference &rhs) const
        {
            if (operating_class != rhs.operating_class) {
                return operating_class < rhs.operating_class;
            }
            if (flags.preference != rhs.flags.preference) {
                return flags.preference < rhs.flags.preference;
            }
            if (flags.reason_code != rhs.flags.reason_code) {
                return flags.reason_code < rhs.flags.reason_code;
            }
            return false;
        }
    };
    /**
     * @brief Last AFC channel-preference snapshot for one radio.
     */
    struct sAfcRadioState {
        std::unordered_map<uint8_t, bool>
            channel_operable_snapshot;      /**< Beacon channel -> operable. */
        std::set<uint8_t> changed_channels; /**< Channels whose preference changed. */
    };
    /**
     * @brief Per-radio AFC platform data forwarded from ap_manager (WHM DM reads).
     */
    struct sAfcRadioPlatformData {
        /** @brief AFC-allowed 20 MHz beacon channels, parsed from Radio.PossibleChannels. */
        std::unordered_set<uint8_t> possible_channels;
        /** @brief True for a StandardPower radio with a usable AFC grant and inquiry data. */
        bool regulatory_applicable = false;
        /** @brief True once an AFC update notification has been received for the radio. */
        bool data_valid = false;
    };

    /**
     * @brief Per-radio AFC channel operability snapshots for delta Channel Preference reporting.
     */
    std::unordered_map<sMacAddr, sAfcRadioState> afc_radio_states;
    /**
     * @brief Per-radio AFC platform data (PossibleChannels, regulatory applicability).
     */
    std::unordered_map<sMacAddr, sAfcRadioPlatformData> afc_radio_platform_data;

    /**
     * @brief Cached AFC Available Spectrum Inquiry Request (opaque JSON).
     *
     * Read from Device.WiFi.AFC.Stats.AvailableSpectrumRequest and stored on each AFC update
     * notification. Sent in the Available Spectrum Inquiry Request TLV, and re-sent when the
     * agent onboards. Empty until the first AFC update notification.
     */
    std::string afc_available_spectrum_request;

    /**
     * @brief Cached AFC Available Spectrum Inquiry Response (opaque JSON).
     *
     * Read from Device.WiFi.AFC.Stats.AvailableSpectrumResponse and stored on each AFC update
     * notification. Sent in the Available Spectrum Inquiry Response TLV, and re-sent when the
     * agent onboards. Empty until the first AFC update notification.
     */
    std::string afc_available_spectrum_response;

    /**
     * @brief Set after a valid AFC update event (InquiryStatus=UPDATE) with successful grant.
     * Used for EasyMesh Section 8.1 regulatory channel preferences on 6 GHz Standard Power radios.
     */
    bool afc_spectrum_update_completed = false;

    /**
     * @brief Get pointer to the radio data struct of a specific interface. The function can
     * accepts either front or back interface name.
     *
     * @param iface_name Interface name of a radio, front or back.
     * @return std::unique_ptr<sRadio> to the radio struct if exist, otherwise, nullptr.
     */
    sRadio *radio(const std::string &iface_name);

    /**
     * @brief Add radio node to the database. At least one of the input arguments must not be empty.
     * This function should be called only once with valid arguments. If called once and then called
     * again, the radio struct on the database will not be updated with new arguments, and the
     * function will return nullptr.
     *
     * @param front_iface_name Front interface name.
     * @param back_iface_name Back interface name.
     * @return true if a radio struct has been added to the database, otherwise return false.
     * @return pointer to the radio struct added to the database on success, nullptr otherwise.
     */
    sRadio *add_radio(const std::string &front_iface_name, const std::string &back_iface_name);

    /**
     * @brief Get list of all radio objects on the database.
     * This function shall be used in order to iterate over all the radios.
     *
     * @return const std::vector<std::string &>& Intefaces names list.
     */
    const std::vector<sRadio *> &get_radios_list() { return m_radios_list; };

    /**
     * @brief Removes a radio object from the radios list.
     * This function does not remove the radio completely from the database, only the pointer to
     * that radio, from the list which is get when calling "get_radios_list()".
     *
     * @param iface_name Front or back interface name.
     */
    void remove_radio_from_radios_list(const std::string &iface_name);

    /* Helper enum for get_radio_by_mac() function */
    enum class eMacType : uint8_t { ALL, RADIO, BSSID, CLIENT };

    /**
     * @brief Get a pointer to the parent radio struct of given MAC address.
     *
     * @param mac MAC address of radio interface or bssid.
     * @param mac_type_hint Hint for the MAC type, for faster lookup.
     * @return sRadio* A pointer to the radio struct containing the given MAC address.
     */
    sRadio *get_radio_by_mac(const sMacAddr &mac, eMacType mac_type_hint = eMacType::ALL);

    /**
     * @brief Erase client from associated_clients list.
     * If @a bssid is given, then remove client only from its radio, otherwise remove from all
     * radios.
     * Also removes MLO client entry from associated_sta_mlds if present independent from bssid argument.
     *
     * @param client_mac The client MAC address.
     * @param bssid The bssid that the client will be removed from its radio. Defaults to ZERO_MAC
     *              to remove from all radios.
     */
    void erase_client(const sMacAddr &client_mac, sMacAddr bssid = net::network_utils::ZERO_MAC);

    /**
     * @brief Get the MAC address (or bssid) of an AP based on the ruid and ssid.
     *
     * @param[in] ruid The Radio UID.
     * @param[in] ssid The ssid of the AP.
     * @param[out] value The mac address/bssid if found, else an invalid MAC (zero).
     * @return true if the mac/bssid was found, false otherwise.
     */
    bool get_mac_by_ssid(const sMacAddr &ruid, const std::string &ssid, sMacAddr &value);

    /**
     * @brief Get the MLD MAC of a MLO AP based on the SSID
     *
     * @param[in] ssid The ssid of the MLO AP.
     * @param[out] value The MLD mac if found, else an invalid MAC (zero).
     * @return true if the MLD mac was found, false otherwise.
     */
    bool get_ap_mld_mac_by_ssid(const std::string &ssid, sMacAddr &value);

    /**
     * @brief Get the MLD MAC of a MLO bSTA based on the SSID
     * in case of RUID argument has not been provided.
     * 
     * Otherwise return the Affiliated MAC Addr based on RUID and SSID
     *
     * @param[in] ssid The ssid of the bSTA MLO.
     * @param[in] ruid RUID of Affiliated bSTA exist
     * @param[out] value The MLD mac if found, else an invalid MAC (zero).
     * @return true if the MLD mac was found, false otherwise.
     */
    bool get_bsta_mld_mac_by_ssid(const std::string &ssid, sMacAddr &ruid, sMacAddr &value);

    /**
     * @brief Returns true if the agent is a dummy (controller-only or non-MultiAP) agent
     * that should not run regular agent tasks.
     *
     * @return whether agent must be dummy in the current management mode
     */
    bool agent_is_dummy() const;

    /**
     * @brief 1905.1 Neighbor device information
     * Information gathered from a neighbor device upon reception of a Topology Discovery message.
     */
    struct sNeighborDevice {
        // MAC address of the interface on which the Topology Discovery message is transmitted.
        sMacAddr transmitting_iface_mac;

        // Timestamp of the last Topology Discovery message received from this neighbor device.
        std::chrono::steady_clock::time_point timestamp;

        // Name of the network interface on which the neighbor has been seen
        std::string receiving_iface_name;
    };

    /**
     * @brief List of known 1905 neighbor devices.
     *
     * Upper key: Local interface MAC on which the Topology Discovery message was received from.
     * Upper value: Map containing 1905.1 device information ordered by neighbor device al_mac -
     *  Sub-key: 1905.1 AL MAC address of the Topology Discovery message transmitting device.
     *  Sub-value: 1905.1 device information.
     *
     * Devices are being added to the list when receiving a 1905.1 Topology Discovery message from
     * an unknown 1905.1 device. Every 1905.1 device shall send this message every 60 seconds, and
     * we update the time stamp in which the message is received.
     */
    std::unordered_map<sMacAddr, std::unordered_map<sMacAddr, sNeighborDevice>> neighbor_devices;

    /**
     * Internal structure to keep MLO configuration configured
     */

    // Worst possible case is one MLD by BSSID (max_mlds <= max_bssids)
    const uint8_t max_mlds = eBeeRocksIfaceIds::IFACE_TOTAL_VAPS;

    typedef struct {
        std::string mld_ssid         = "";
        sMacAddr mld_mac             = net::network_utils::ZERO_MAC;
        int8_t mld_unit              = DISABLED_MLDUNIT;
        beerocks::eMLOModes mld_mode = beerocks::MLO_MODE_NONE;
    } sMLDConfiguration;

    struct sAPMLDConfiguration {
        typedef struct {
            std::string alias;
            sMacAddr ruid  = net::network_utils::ZERO_MAC;
            sMacAddr bssid = net::network_utils::ZERO_MAC;
            int8_t link_id = DISABLED_MLDUNIT;

            bool has_valid_link_id() const { return link_id >= 0 && link_id <= 15; }
        } sAffiliatedAP;

        sMLDConfiguration mld_config;
        std::vector<sAffiliatedAP> affiliated_aps;

        // Called on a freshly parsed descriptor. Preserve notification-confirmed
        // fields for unchanged other radios, never pre-configuration BSS caches.
        void retain_unchanged_links(const sAPMLDConfiguration &previous,
                                    const sMacAddr &reconfigured_ruid)
        {
            if (reconfigured_ruid == net::network_utils::ZERO_MAC ||
                mld_config.mld_unit == DISABLED_MLDUNIT ||
                mld_config.mld_ssid != previous.mld_config.mld_ssid ||
                mld_config.mld_unit != previous.mld_config.mld_unit ||
                mld_config.mld_mode != previous.mld_config.mld_mode ||
                previous.mld_config.mld_mac == net::network_utils::ZERO_MAC ||
                affiliated_aps.size() != previous.affiliated_aps.size()) {
                return;
            }

            std::unordered_map<sMacAddr, const sAffiliatedAP *> previous_links;
            for (const auto &ap : previous.affiliated_aps) {
                if (!previous_links.emplace(ap.ruid, &ap).second) {
                    return;
                }
            }
            std::unordered_set<sMacAddr> requested_ruids;
            for (const auto &ap : affiliated_aps) {
                if (ap.ruid == net::network_utils::ZERO_MAC ||
                    !requested_ruids.insert(ap.ruid).second || !previous_links.count(ap.ruid)) {
                    return;
                }
            }

            for (auto &ap : affiliated_aps) {
                const auto &old = *previous_links.at(ap.ruid);
                if (ap.ruid == reconfigured_ruid || old.bssid == net::network_utils::ZERO_MAC ||
                    !old.has_valid_link_id()) {
                    continue;
                }
                ap.bssid           = old.bssid;
                ap.link_id         = old.link_id;
                mld_config.mld_mac = previous.mld_config.mld_mac;
            }
        }
    };

    typedef struct {
        typedef struct {
            sMacAddr mac_addr;
            sMacAddr bssid;
        } sAffiliatedBSta;
        sMLDConfiguration mld_config;
        // Key: RUID, Value: Affiliated bsta
        std::unordered_map<sMacAddr, sAffiliatedBSta> affiliated_bstas;
        sMacAddr ap_mld_mac;
    } sBStaMLDConfiguration;

    typedef struct {
        typedef struct {
            sMacAddr sta_mld_mac         = beerocks::net::network_utils::ZERO_MAC;
            sMacAddr ap_mld_mac          = beerocks::net::network_utils::ZERO_MAC;
            beerocks::eMLOModes mld_mode = beerocks::MLO_MODE_NONE;
        } sMLDConfiguration;

        typedef struct {
            sMacAddr bssid;
            sMacAddr affiliated_sta_mac;
        } sAffiliatedSta;

        sMLDConfiguration mld_config;
        std::vector<sAffiliatedSta> affiliated_stas;
        std::vector<uint8_t> association_frame;
        sMacAddr primary_bssid = beerocks::net::network_utils::ZERO_MAC;
        std::string wds_iface_name;
        std::chrono::steady_clock::time_point association_time = std::chrono::steady_clock::now();
    } sAssociatedStaMld;

    std::vector<sAPMLDConfiguration> ap_mld_configurations;
    std::unique_ptr<sBStaMLDConfiguration> bsta_mld_configuration;

    /**
     * @brief Map of associated MLO (Multi-Link Operation) client stations.
     *
     * Key: STA MLD MAC address (the MAC address of the MLO client's MLD)
     * Value: sAssociatedStaMld structure containing:
     *   - mld_config: MLO configuration (STA MLD MAC, AP MLD MAC, MLO mode)
     *   - affiliated_stas: Vector of affiliated STA links, each containing:
     *     - bssid: BSSID of the affiliated link
     *     - mac: MAC address of the affiliated STA
     *   - association_frame: Most recently received (re)association request frame
     *   - primary_bssid and wds_iface_name: parent AssociatedDevice WDS state
     *
     * This map stores information about MLO clients that are associated with the AP,
     * including their MLD configuration, affiliated STA links, association frame, and
     * primary WDS state.
     */
    std::unordered_map<sMacAddr, sAssociatedStaMld> associated_sta_mlds;

    struct sAssociatedStaMetricIdentity {
        bool is_mld            = false;
        sMacAddr reporting_mac = beerocks::net::network_utils::ZERO_MAC;
        sMacAddr link_mac      = beerocks::net::network_utils::ZERO_MAC;
        sMacAddr bssid         = beerocks::net::network_utils::ZERO_MAC;
    };

    /**
     * @brief Resolve a STA identity used in an AP Metrics Response.
     *
     * @param [in] sta_mac Legacy STA, Client MLD, or affiliated STA MAC address.
     * @param [in] bssid Link BSSID, or zero to resolve by affiliated STA MAC.
     * @param [out] identity Legacy/Client MLD reporting MAC, per-link MAC, BSSID,
     * and MLD status.
     * @return true if a matching station is found, false otherwise.
     */
    bool get_associated_sta_metric_identity(const sMacAddr &sta_mac, const sMacAddr &bssid,
                                            sAssociatedStaMetricIdentity &identity);

    std::string em_handle_third_party;
    bool em_ap_controller_found = false;

private:
    std::list<sRadio> m_radios;
    std::vector<sRadio *> m_radios_list;
};

/**
 * @brief Update the affiliated AP of a radio from a VAP notification of that radio.
 *
 * Only an AP MLD that has the radio as a link is updated, so a BSS with the same SSID on
 * another radio or in another AP MLD is ignored. A VAP without an AP MLD MAC (MLD not
 * resolved yet or the link left it) clears the MLD MAC only when no link of the AP MLD
 * has a valid link ID left.
 *
 * @param [in,out] configurations AP MLD configurations.
 * @param [in] ssid VAP SSID.
 * @param [in] ruid Radio UID of the VAP.
 * @param [in] bssid VAP BSSID.
 * @param [in] link_id VAP link ID.
 * @param [in] mld_mac AP MLD MAC reported for the VAP, or zero.
 * @return true if an affiliated AP was updated, false otherwise.
 */
inline bool update_ap_mld_link(std::vector<AgentDB::sAPMLDConfiguration> &configurations,
                               const std::string &ssid, const sMacAddr &ruid, const sMacAddr &bssid,
                               int8_t link_id, const sMacAddr &mld_mac)
{
    using sAffiliatedAP = AgentDB::sAPMLDConfiguration::sAffiliatedAP;

    for (auto &configuration : configurations) {
        if (configuration.mld_config.mld_ssid != ssid) {
            continue;
        }
        auto &affiliated_aps = configuration.affiliated_aps;
        auto affiliated_ap =
            std::find_if(affiliated_aps.begin(), affiliated_aps.end(),
                         [&ruid](const sAffiliatedAP &ap) { return ap.ruid == ruid; });
        if (affiliated_ap == affiliated_aps.end()) {
            continue;
        }

        affiliated_ap->bssid   = bssid;
        affiliated_ap->link_id = link_id;
        if (mld_mac != net::network_utils::ZERO_MAC) {
            configuration.mld_config.mld_mac = mld_mac;
        } else if (std::none_of(affiliated_aps.begin(), affiliated_aps.end(),
                                [](const sAffiliatedAP &ap) { return ap.has_valid_link_id(); })) {
            configuration.mld_config.mld_mac = net::network_utils::ZERO_MAC;
        }
        return true;
    }
    return false;
}

} // namespace beerocks

#endif // _AGENT_DB_H_
