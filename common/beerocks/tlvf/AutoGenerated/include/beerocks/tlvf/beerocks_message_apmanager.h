///////////////////////////////////////
// AUTO GENERATED FILE - DO NOT EDIT //
///////////////////////////////////////

/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BEEROCKS_TLVF_BEEROCKS_MESSAGE_APMANAGER_H_
#define _BEEROCKS_TLVF_BEEROCKS_MESSAGE_APMANAGER_H_

#include <cstddef>
#include <stdint.h>
#include <tlvf/swap.h>
#include <string.h>
#include <memory>
#include <tlvf/BaseClass.h>
#include <tlvf/ClassList.h>
#include <tuple>
#include <vector>
#include "beerocks/tlvf/beerocks_message_common.h"
#include "classes/ChannelList.h"
#include "structs/sCacStartedNotificationParams.h"
#include "tlvf/WSC/WSC_Attributes.h"
#include "tlvf/wfa_map/tlvProfile2MultiApProfile.h"
#include "tlvf/wfa_map/tlvClientAssociationControlRequest.h"
#include "tlvf/airties/ACSChannelList.h"
#include "tlvf/airties/tlvAirtiesRadioCapability.h"

namespace beerocks_message {

typedef struct sFronthaulIface {
    char iface_name[beerocks::message::IFACE_NAME_LENGTH];
    void struct_swap(){
    }
    void struct_init(){
    }
} __attribute__((packed)) sFronthaulIface;


class cACTION_APMANAGER_UP_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_UP_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_UP_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_UP_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_UP_NOTIFICATION);
        }
        uint8_t& iface_name_length();
        std::string iface_name_str();
        char* iface_name(size_t length = 0);
        bool set_iface_name(const std::string& str);
        bool set_iface_name(const char buffer[], size_t size);
        bool alloc_iface_name(size_t count = 1);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_iface_name_length = nullptr;
        char* m_iface_name = nullptr;
        size_t m_iface_name_idx__ = 0;
        int m_lock_order_counter__ = 0;
};

class cACTION_APMANAGER_CONFIGURE : public BaseClass
{
    public:
        cACTION_APMANAGER_CONFIGURE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CONFIGURE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CONFIGURE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CONFIGURE);
        }
        uint8_t& channel();
        uint8_t& certification_mode();
        uint8_t& multi_ap_profile();
        uint8_t& enable_dpp_onboarding();
        uint8_t& clients_measurement_mode();
        sFronthaulIface& bridge_iface();
        uint16_t& hostapd_ctrl_path_length();
        std::string hostapd_ctrl_path_str();
        char* hostapd_ctrl_path(size_t length = 0);
        bool set_hostapd_ctrl_path(const std::string& str);
        bool set_hostapd_ctrl_path(const char buffer[], size_t size);
        bool alloc_hostapd_ctrl_path(size_t count = 1);
        uint8_t& monitored_vap_ifaces_size();
        std::tuple<bool, sFronthaulIface&> monitored_vap_ifaces(size_t idx);
        bool alloc_monitored_vap_ifaces(size_t count = 1);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_channel = nullptr;
        uint8_t* m_certification_mode = nullptr;
        uint8_t* m_multi_ap_profile = nullptr;
        uint8_t* m_enable_dpp_onboarding = nullptr;
        uint8_t* m_clients_measurement_mode = nullptr;
        sFronthaulIface* m_bridge_iface = nullptr;
        uint16_t* m_hostapd_ctrl_path_length = nullptr;
        char* m_hostapd_ctrl_path = nullptr;
        size_t m_hostapd_ctrl_path_idx__ = 0;
        int m_lock_order_counter__ = 0;
        uint8_t* m_monitored_vap_ifaces_size = nullptr;
        sFronthaulIface* m_monitored_vap_ifaces = nullptr;
        size_t m_monitored_vap_ifaces_idx__ = 0;
};

class cACTION_APMANAGER_JOINED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_JOINED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_JOINED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_JOINED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_JOINED_NOTIFICATION);
        }
        sNodeHostap& params();
        sApChannelSwitch& cs_params();
        bool isPostInitSucceeded() override;
        std::shared_ptr<cChannelList> create_channel_list();
        bool add_channel_list(std::shared_ptr<cChannelList> ptr);
        std::shared_ptr<cChannelList> channel_list() { return m_channel_list_ptr; }
        sVapsList& vap_list();
        sVapTypesList& vap_type_list();
        sVapMldUnitsList& vap_mld_unit_list();
        uint8_t& radio_max_bss();
        uint8_t& radio_rsn_override_support();
        uint8_t& radio_mscs_support();
        uint8_t& radio_scs_support();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNodeHostap* m_params = nullptr;
        sApChannelSwitch* m_cs_params = nullptr;
        cChannelList *m_channel_list = nullptr;
        std::shared_ptr<cChannelList> m_channel_list_ptr = nullptr;
        bool m_channel_list_init = false;
        bool m_lock_allocation__ = false;
        int m_lock_order_counter__ = 0;
        sVapsList* m_vap_list = nullptr;
        sVapTypesList* m_vap_type_list = nullptr;
        sVapMldUnitsList* m_vap_mld_unit_list = nullptr;
        uint8_t* m_radio_max_bss = nullptr;
        uint8_t* m_radio_rsn_override_support = nullptr;
        uint8_t* m_radio_mscs_support = nullptr;
        uint8_t* m_radio_scs_support = nullptr;
};

class cACTION_APMANAGER_ENABLE_APS_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_ENABLE_APS_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_ENABLE_APS_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_ENABLE_APS_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_ENABLE_APS_REQUEST);
        }
        uint8_t& channel();
        beerocks::eWiFiBandwidth& bandwidth();
        uint8_t& center_channel();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_channel = nullptr;
        beerocks::eWiFiBandwidth* m_bandwidth = nullptr;
        uint8_t* m_center_channel = nullptr;
};

class cACTION_APMANAGER_ENABLE_APS_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_ENABLE_APS_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_ENABLE_APS_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_ENABLE_APS_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_ENABLE_APS_RESPONSE);
        }
        uint8_t& success();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_success = nullptr;
};

class cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_REQUEST);
        }
        sApSetRestrictedFailsafe& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sApSetRestrictedFailsafe* m_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_SET_RESTRICTED_FAILSAFE_CHANNEL_RESPONSE);
        }
        uint8_t& success();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_success = nullptr;
};

class cACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_AP_DISABLED_NOTIFICATION);
        }
        int8_t& vap_id();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        int8_t* m_vap_id = nullptr;
};

class cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_AP_ENABLED_NOTIFICATION);
        }
        int8_t& vap_id();
        sVapInfo& vap_info();
        int8_t& mld_unit();
        std::string configured_ssid_str();
        char* configured_ssid(size_t length = 0);
        bool set_configured_ssid(const std::string& str);
        bool set_configured_ssid(const char buffer[], size_t size);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        int8_t* m_vap_id = nullptr;
        sVapInfo* m_vap_info = nullptr;
        int8_t* m_mld_unit = nullptr;
        char* m_configured_ssid = nullptr;
        size_t m_configured_ssid_idx__ = 0;
        int m_lock_order_counter__ = 0;
};

class cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_GENERATE_CLIENT_ASSOCIATION_NOTIFICATIONS_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_VAPS_LIST_UPDATE_NOTIFICATION);
        }
        sVapsList& params();
        sVapTypesList& vap_type_list();
        sVapMldUnitsList& vap_mld_unit_list();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sVapsList* m_params = nullptr;
        sVapTypesList* m_vap_type_list = nullptr;
        sVapMldUnitsList* m_vap_mld_unit_list = nullptr;
};

class cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_CHANNEL_SWITCH_ACS_START);
        }
        sApChannelSwitch& cs_params();
        sSpatialReuseParams& sr_params();
        sEhtOperationParams& eo_params();
        int8_t& tx_limit();
        uint8_t& cs_params_valid();
        uint8_t& tx_limit_valid();
        uint8_t& spatial_reuse_valid();
        uint8_t& eht_operation_valid();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sApChannelSwitch* m_cs_params = nullptr;
        sSpatialReuseParams* m_sr_params = nullptr;
        sEhtOperationParams* m_eo_params = nullptr;
        int8_t* m_tx_limit = nullptr;
        uint8_t* m_cs_params_valid = nullptr;
        uint8_t* m_tx_limit_valid = nullptr;
        uint8_t* m_spatial_reuse_valid = nullptr;
        uint8_t* m_eht_operation_valid = nullptr;
};

class cACTION_APMANAGER_PLATFORM_ACS : public BaseClass
{
    public:
        cACTION_APMANAGER_PLATFORM_ACS(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_PLATFORM_ACS(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_PLATFORM_ACS();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_PLATFORM_ACS);
        }
        bool isPostInitSucceeded() override;
        std::shared_ptr<airties::cACSChannelList> create_acs_params();
        bool add_acs_params(std::shared_ptr<airties::cACSChannelList> ptr);
        std::shared_ptr<airties::cACSChannelList> acs_params() { return m_acs_params_ptr; }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        airties::cACSChannelList *m_acs_params = nullptr;
        std::shared_ptr<airties::cACSChannelList> m_acs_params_ptr = nullptr;
        bool m_acs_params_init = false;
        bool m_lock_allocation__ = false;
        int m_lock_order_counter__ = 0;
};

class cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_REQUEST);
        }
        sApChannelSwitch& cs_params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sApChannelSwitch* m_cs_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_CANCEL_ACTIVE_CAC_RESPONSE);
        }
        uint8_t& success();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_success = nullptr;
};

class cACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_CSA_ERROR_NOTIFICATION);
        }
        sApChannelSwitch& cs_params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sApChannelSwitch* m_cs_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_CSA_NOTIFICATION);
        }
        sApChannelSwitch& cs_params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sApChannelSwitch* m_cs_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_ACS_NOTIFICATION);
        }
        sApChannelSwitch& cs_params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sApChannelSwitch* m_cs_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_DFS_CAC_STARTED_NOTIFICATION);
        }
        sCacStartedNotificationParams& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sCacStartedNotificationParams* m_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_DFS_CAC_COMPLETED_NOTIFICATION);
        }
        sDfsCacCompleted& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sDfsCacCompleted* m_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_DFS_CHANNEL_AVAILABLE_NOTIFICATION);
        }
        sDfsChannelAvailable& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sDfsChannelAvailable* m_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_SET_NEIGHBOR_11K_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_SET_NEIGHBOR_11K_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_SET_NEIGHBOR_11K_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_SET_NEIGHBOR_11K_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_SET_NEIGHBOR_11K_REQUEST);
        }
        sNeighborSetParams11k& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNeighborSetParams11k* m_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_REMOVE_NEIGHBOR_11K_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_REMOVE_NEIGHBOR_11K_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_REMOVE_NEIGHBOR_11K_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_REMOVE_NEIGHBOR_11K_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_REMOVE_NEIGHBOR_11K_REQUEST);
        }
        sNeighborRemoveParams11k& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNeighborRemoveParams11k* m_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_REQUEST);
        }
        uint8_t& ant_switch_on();
        uint8_t& channel();
        beerocks::eWiFiBandwidth& bandwidth();
        uint32_t& center_frequency();
        uint8_t& csa_count();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_ant_switch_on = nullptr;
        uint8_t* m_channel = nullptr;
        beerocks::eWiFiBandwidth* m_bandwidth = nullptr;
        uint32_t* m_center_frequency = nullptr;
        uint8_t* m_csa_count = nullptr;
};

class cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_ZWDFS_ANT_CHANNEL_SWITCH_RESPONSE);
        }
        uint8_t& success();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_success = nullptr;
};

class cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_SET_PRIMARY_VLAN_ID_REQUEST);
        }
        uint16_t& primary_vlan_id();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint16_t* m_primary_vlan_id = nullptr;
};

class cACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_SERVICE_PRIO_CONFIG);
        }
        sServicePrioConfig& cs_params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sServicePrioConfig* m_cs_params = nullptr;
};

class cACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HOSTAP_SPATIAL_REUSE_REPORT_NOTIFICATION);
        }
        sSpatialReuseParams& sr_params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sSpatialReuseParams* m_sr_params = nullptr;
};

class cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_ASSOCIATED_NOTIFICATION);
        }
        sMacAddr& mac();
        sMacAddr& bssid();
        beerocks::message::sRadioCapabilities& capabilities();
        int8_t& vap_id();
        //0 - Not Multi-AP station
        //1 - Profile 1 Agent
        //2 - Profile 2 Agent
        uint8_t& multi_ap_profile();
        //0 - Legacy STA
        //1 - MLO STA
        uint8_t& is_mlo();
        //Bitmap field for MLO modes:
        //Bit 7: str (0: disabled, 1: enabled)
        //Bit 6: nstr (0: disabled, 1: enabled)
        //Bit 5: emlsr (0: disabled, 1: enabled)
        //Bit 4: emlmr (0: disabled, 1: enabled)
        //Bits 3-0: reserved
        uint8_t& mlo_modes();
        uint8_t& num_affiliated_sta();
        std::tuple<bool, cAffiliatedSta&> affiliated_sta(size_t idx);
        std::shared_ptr<cAffiliatedSta> create_affiliated_sta();
        bool add_affiliated_sta(std::shared_ptr<cAffiliatedSta> ptr);
        size_t association_frame_length() { return m_association_frame_idx__ * sizeof(uint8_t); }
        uint8_t* association_frame(size_t idx = 0);
        bool set_association_frame(const void* buffer, size_t size);
        bool alloc_association_frame(size_t count = 1);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_mac = nullptr;
        sMacAddr* m_bssid = nullptr;
        beerocks::message::sRadioCapabilities* m_capabilities = nullptr;
        int8_t* m_vap_id = nullptr;
        uint8_t* m_multi_ap_profile = nullptr;
        uint8_t* m_is_mlo = nullptr;
        uint8_t* m_mlo_modes = nullptr;
        uint8_t* m_num_affiliated_sta = nullptr;
        cAffiliatedSta* m_affiliated_sta = nullptr;
        size_t m_affiliated_sta_idx__ = 0;
        std::vector<std::shared_ptr<cAffiliatedSta>> m_affiliated_sta_vector;
        bool m_lock_allocation__ = false;
        int m_lock_order_counter__ = 0;
        uint8_t* m_association_frame = nullptr;
        size_t m_association_frame_idx__ = 0;
};

class cACTION_APMANAGER_WDS_IFACE_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_WDS_IFACE_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_WDS_IFACE_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_WDS_IFACE_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_WDS_IFACE_NOTIFICATION);
        }
        sMacAddr& mac();
        sMacAddr& bssid();
        int8_t& vap_id();
        std::string wds_iface_name_str();
        char* wds_iface_name(size_t length = 0);
        bool set_wds_iface_name(const std::string& str);
        bool set_wds_iface_name(const char buffer[], size_t size);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_mac = nullptr;
        sMacAddr* m_bssid = nullptr;
        int8_t* m_vap_id = nullptr;
        char* m_wds_iface_name = nullptr;
        size_t m_wds_iface_name_idx__ = 0;
        int m_lock_order_counter__ = 0;
};

class cACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_DISCONNECTED_NOTIFICATION);
        }
        sClientDisconnectionParams& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sClientDisconnectionParams* m_params = nullptr;
};

class cACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_AFFILIATED_LINK_CHANGED_NOTIFICATION);
        }
        sMacAddr& sta_mld_mac();
        sMacAddr& affiliated_sta_mac();
        sMacAddr& bssid();
        //0 - ADD (link added, Active: 0 → 1)
        //1 - REMOVE (link removed, Active: 1 → 0 or instance deleted)
        uint8_t& action();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_sta_mld_mac = nullptr;
        sMacAddr* m_affiliated_sta_mac = nullptr;
        sMacAddr* m_bssid = nullptr;
        uint8_t* m_action = nullptr;
};

class cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_DISCONNECT_REQUEST);
        }
        sMacAddr& mac();
        int8_t& vap_id();
        eDisconnectType& type();
        uint32_t& reason();
        eClientDisconnectSource& src();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_mac = nullptr;
        int8_t* m_vap_id = nullptr;
        eDisconnectType* m_type = nullptr;
        uint32_t* m_reason = nullptr;
        eClientDisconnectSource* m_src = nullptr;
};

class cACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_DISCONNECT_RESPONSE);
        }
        sClientDisconnectResponse& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sClientDisconnectResponse* m_params = nullptr;
};

class cACTION_APMANAGER_CLIENT_DISALLOW_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_DISALLOW_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_DISALLOW_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_DISALLOW_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_DISALLOW_REQUEST);
        }
        uint8_t& sta_list_size();
        std::tuple<bool, sStaAssociationControl&> sta(size_t idx);
        bool alloc_sta(size_t count = 1);
        sMacAddr& bssid();
        uint16_t& validity_period_sec();
        wfa_map::tlvClientAssociationControlRequest::eAssociationControl& association_control();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_sta_list_size = nullptr;
        sStaAssociationControl* m_sta = nullptr;
        size_t m_sta_idx__ = 0;
        int m_lock_order_counter__ = 0;
        sMacAddr* m_bssid = nullptr;
        uint16_t* m_validity_period_sec = nullptr;
        wfa_map::tlvClientAssociationControlRequest::eAssociationControl* m_association_control = nullptr;
};

class cACTION_APMANAGER_CLIENT_ALLOW_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_ALLOW_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_ALLOW_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_ALLOW_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_ALLOW_REQUEST);
        }
        uint8_t& mac_list_size();
        std::tuple<bool, sMacAddr&> mac(size_t idx);
        bool alloc_mac(size_t count = 1);
        sMacAddr& bssid();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_mac_list_size = nullptr;
        sMacAddr* m_mac = nullptr;
        size_t m_mac_idx__ = 0;
        int m_lock_order_counter__ = 0;
        sMacAddr* m_bssid = nullptr;
};

class cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_REQUEST);
        }
        sNodeRssiMeasurementRequest& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNodeRssiMeasurementRequest* m_params = nullptr;
};

class cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_RESPONSE);
        }
        sNodeRssiMeasurement& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNodeRssiMeasurement* m_params = nullptr;
};

class cACTION_APMANAGER_ACK : public BaseClass
{
    public:
        cACTION_APMANAGER_ACK(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_ACK(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_ACK();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_ACK);
        }
        uint8_t& reason();
        sMacAddr& sta_mac();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_reason = nullptr;
        sMacAddr* m_sta_mac = nullptr;
};

class cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_BSS_STEER_REQUEST);
        }
        sNodeBssSteerRequest& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNodeBssSteerRequest* m_params = nullptr;
};

class cACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_BSS_STEER_RESPONSE);
        }
        sNodeBssSteerResponse& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sNodeBssSteerResponse* m_params = nullptr;
};

class cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CLIENT_RX_RSSI_MEASUREMENT_CMD_RESPONSE);
        }
        sMacAddr& mac();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_mac = nullptr;
};

class cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_STEERING_CLIENT_SET_REQUEST);
        }
        sSteeringClientSetRequest& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sSteeringClientSetRequest* m_params = nullptr;
};

class cACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_STEERING_CLIENT_SET_RESPONSE);
        }
        sSteeringClientSetResponse& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sSteeringClientSetResponse* m_params = nullptr;
};

class cACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_STEERING_EVENT_PROBE_REQ_NOTIFICATION);
        }
        sSteeringEvProbeReq& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sSteeringEvProbeReq* m_params = nullptr;
};

class cACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_STEERING_EVENT_AUTH_FAIL_NOTIFICATION);
        }
        sSteeringEvAuthFail& params();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sSteeringEvAuthFail* m_params = nullptr;
};

class cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_REQUEST);
        }
        uint8_t& report_teardown_completion();
        uint8_t& bridge_ifname_length();
        std::string bridge_ifname_str();
        char* bridge_ifname(size_t length = 0);
        bool set_bridge_ifname(const std::string& str);
        bool set_bridge_ifname(const char buffer[], size_t size);
        bool alloc_bridge_ifname(size_t count = 1);
        uint8_t& wifi_credentials_size();
        std::tuple<bool, WSC::cEncryptedSettingsPayload&> wifi_credentials(size_t idx);
        std::shared_ptr<WSC::cEncryptedSettingsPayload> create_wifi_credentials();
        bool add_wifi_credentials(std::shared_ptr<WSC::cEncryptedSettingsPayload> ptr);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_report_teardown_completion = nullptr;
        uint8_t* m_bridge_ifname_length = nullptr;
        char* m_bridge_ifname = nullptr;
        size_t m_bridge_ifname_idx__ = 0;
        int m_lock_order_counter__ = 0;
        uint8_t* m_wifi_credentials_size = nullptr;
        WSC::cEncryptedSettingsPayload* m_wifi_credentials = nullptr;
        size_t m_wifi_credentials_idx__ = 0;
        std::vector<std::shared_ptr<WSC::cEncryptedSettingsPayload>> m_wifi_credentials_vector;
        bool m_lock_allocation__ = false;
};

class cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_WIFI_CREDENTIALS_UPDATE_RESPONSE);
        }
        uint8_t& number_of_bss_available();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_number_of_bss_available = nullptr;
};

class cACTION_APMANAGER_BSS_TEARDOWN_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_BSS_TEARDOWN_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_BSS_TEARDOWN_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_BSS_TEARDOWN_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_BSS_TEARDOWN_RESPONSE);
        }
        uint8_t& success();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_success = nullptr;
};

class cACTION_APMANAGER_START_WPS_PBC_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_START_WPS_PBC_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_START_WPS_PBC_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_START_WPS_PBC_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_START_WPS_PBC_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_SET_ASSOC_DISALLOW_REQUEST);
        }
        uint8_t& enable();
        sMacAddr& bssid();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_enable = nullptr;
        sMacAddr* m_bssid = nullptr;
};

class cACTION_APMANAGER_RADIO_DISABLE_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_RADIO_DISABLE_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_RADIO_DISABLE_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_RADIO_DISABLE_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_RADIO_DISABLE_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_RADIO_ENABLE_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_RADIO_ENABLE_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_RADIO_ENABLE_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_RADIO_ENABLE_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_RADIO_ENABLE_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_RADIO_MODE_CONFIG_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_RADIO_MODE_CONFIG_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_RADIO_MODE_CONFIG_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_RADIO_MODE_CONFIG_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_RADIO_MODE_CONFIG_REQUEST);
        }
        airties::tlvAirtiesRadioCapability::sStandards& operating_standards();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        airties::tlvAirtiesRadioCapability::sStandards* m_operating_standards = nullptr;
};

class cACTION_APMANAGER_HEARTBEAT_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_HEARTBEAT_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_HEARTBEAT_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_HEARTBEAT_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_HEARTBEAT_NOTIFICATION);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_AFC_UPDATE_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_AFC_UPDATE_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_AFC_UPDATE_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_AFC_UPDATE_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_AFC_UPDATE_NOTIFICATION);
        }
        uint8_t& grant_successful();
        uint8_t& regulatory_applicable();
        uint16_t& inquiry_request_length();
        std::string inquiry_request_str();
        char* inquiry_request(size_t length = 0);
        bool set_inquiry_request(const std::string& str);
        bool set_inquiry_request(const char buffer[], size_t size);
        bool alloc_inquiry_request(size_t count = 1);
        uint16_t& inquiry_response_length();
        std::string inquiry_response_str();
        char* inquiry_response(size_t length = 0);
        bool set_inquiry_response(const std::string& str);
        bool set_inquiry_response(const char buffer[], size_t size);
        bool alloc_inquiry_response(size_t count = 1);
        uint16_t& possible_channels_length();
        std::string possible_channels_str();
        char* possible_channels(size_t length = 0);
        bool set_possible_channels(const std::string& str);
        bool set_possible_channels(const char buffer[], size_t size);
        bool alloc_possible_channels(size_t count = 1);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_grant_successful = nullptr;
        uint8_t* m_regulatory_applicable = nullptr;
        uint16_t* m_inquiry_request_length = nullptr;
        char* m_inquiry_request = nullptr;
        size_t m_inquiry_request_idx__ = 0;
        int m_lock_order_counter__ = 0;
        uint16_t* m_inquiry_response_length = nullptr;
        char* m_inquiry_response = nullptr;
        size_t m_inquiry_response_idx__ = 0;
        uint16_t* m_possible_channels_length = nullptr;
        char* m_possible_channels = nullptr;
        size_t m_possible_channels_idx__ = 0;
};

class cACTION_APMANAGER_CHANNELS_LIST_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_CHANNELS_LIST_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CHANNELS_LIST_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CHANNELS_LIST_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CHANNELS_LIST_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_CHANNELS_LIST_RESPONSE : public BaseClass
{
    public:
        cACTION_APMANAGER_CHANNELS_LIST_RESPONSE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_CHANNELS_LIST_RESPONSE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_CHANNELS_LIST_RESPONSE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_CHANNELS_LIST_RESPONSE);
        }
        bool isPostInitSucceeded() override;
        std::shared_ptr<cChannelList> create_channel_list();
        bool add_channel_list(std::shared_ptr<cChannelList> ptr);
        std::shared_ptr<cChannelList> channel_list() { return m_channel_list_ptr; }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        cChannelList *m_channel_list = nullptr;
        std::shared_ptr<cChannelList> m_channel_list_ptr = nullptr;
        bool m_channel_list_init = false;
        bool m_lock_allocation__ = false;
        int m_lock_order_counter__ = 0;
};

class cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE : public BaseClass
{
    public:
        cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_SET_MAP_CONTROLLER_PROFILE);
        }
        wfa_map::tlvProfile2MultiApProfile::eMultiApProfile& profile();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        wfa_map::tlvProfile2MultiApProfile::eMultiApProfile* m_profile = nullptr;
};

class cACTION_APMANAGER_STATE_NOTIFICATION : public BaseClass
{
    public:
        cACTION_APMANAGER_STATE_NOTIFICATION(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_STATE_NOTIFICATION(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_STATE_NOTIFICATION();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_STATE_NOTIFICATION);
        }
        std::string curstate_str();
        char* curstate(size_t length = 0);
        bool set_curstate(const std::string& str);
        bool set_curstate(const char buffer[], size_t size);
        std::string maxstate_str();
        char* maxstate(size_t length = 0);
        bool set_maxstate(const std::string& str);
        bool set_maxstate(const char buffer[], size_t size);
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        char* m_curstate = nullptr;
        size_t m_curstate_idx__ = 0;
        int m_lock_order_counter__ = 0;
        char* m_maxstate = nullptr;
        size_t m_maxstate_idx__ = 0;
};

class cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_MULTI_CHAN_BEACON_11K_REQUEST);
        }
        sMacAddr& sta_mac();
        uint16_t& timeout();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_sta_mac = nullptr;
        uint16_t* m_timeout = nullptr;
};

class cACTION_APMANAGER_MLD_UPDATE_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_MLD_UPDATE_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_MLD_UPDATE_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_MLD_UPDATE_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_MLD_UPDATE_REQUEST);
        }
        std::string ssid_str();
        char* ssid(size_t length = 0);
        bool set_ssid(const std::string& str);
        bool set_ssid(const char buffer[], size_t size);
        int8_t& mld_unit();
        uint8_t& mld_mode();
        uint8_t& reconfigure();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        char* m_ssid = nullptr;
        size_t m_ssid_idx__ = 0;
        int m_lock_order_counter__ = 0;
        int8_t* m_mld_unit = nullptr;
        uint8_t* m_mld_mode = nullptr;
        uint8_t* m_reconfigure = nullptr;
};

class cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_MLD_MODE_UPDATE_REQUEST);
        }
        std::string ssid_str();
        char* ssid(size_t length = 0);
        bool set_ssid(const std::string& str);
        bool set_ssid(const char buffer[], size_t size);
        uint8_t& mld_mode();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        char* m_ssid = nullptr;
        size_t m_ssid_idx__ = 0;
        int m_lock_order_counter__ = 0;
        uint8_t* m_mld_mode = nullptr;
};

class cACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_QOS_MANAGEMENT_DESCRIPTOR_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_QOS_MANAGEMENT_POLICY_REQUEST);
        }
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
};

class cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_BSS_SET_QOS_MANAGEMENT_REQUEST);
        }
        sMacAddr& bssid();
        uint8_t& mscs_enable();
        uint8_t& scs_enable();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        sMacAddr* m_bssid = nullptr;
        uint8_t* m_mscs_enable = nullptr;
        uint8_t* m_scs_enable = nullptr;
};

class cACTION_APMANAGER_SET_DPP_ONBOARDING_REQUEST : public BaseClass
{
    public:
        cACTION_APMANAGER_SET_DPP_ONBOARDING_REQUEST(uint8_t* buff, size_t buff_len, bool parse = false);
        explicit cACTION_APMANAGER_SET_DPP_ONBOARDING_REQUEST(std::shared_ptr<BaseClass> base, bool parse = false);
        ~cACTION_APMANAGER_SET_DPP_ONBOARDING_REQUEST();

        static eActionOp_APMANAGER get_action_op(){
            return (eActionOp_APMANAGER)(ACTION_APMANAGER_SET_DPP_ONBOARDING_REQUEST);
        }
        uint8_t& enable();
        void class_swap() override;
        bool finalize() override;
        static size_t get_initial_size();

    private:
        bool init();
        eActionOp_APMANAGER* m_action_op = nullptr;
        uint8_t* m_enable = nullptr;
};

}; // close namespace: beerocks_message

#endif //_BEEROCKS/TLVF_BEEROCKS_MESSAGE_APMANAGER_H_
