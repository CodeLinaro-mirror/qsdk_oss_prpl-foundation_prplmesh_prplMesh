/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2019-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "agent_db.h"

#include <bpl/bpl_cfg.h>
#include <easylogging++.h>

namespace beerocks {

AgentDB::sRadio *AgentDB::radio(const std::string &iface_name)
{
    if (iface_name.empty()) {
        LOG(ERROR) << "Given radio iface name is empty";
        return nullptr;
    }

    auto radio_it = std::find_if(m_radios.begin(), m_radios.end(), [&](const sRadio &radio_entry) {
        return iface_name == radio_entry.front.iface_name ||
               iface_name == radio_entry.back.iface_name;
    });

    return radio_it == m_radios.end() ? nullptr : &(*radio_it);
}

AgentDB::sRadio *AgentDB::add_radio(const std::string &front_iface_name,
                                    const std::string &back_iface_name)
{
    if (front_iface_name.empty() && back_iface_name.empty()) {
        LOG(ERROR) << "Both front and back interface names are empty!";
        return nullptr;
    }

    if (!front_iface_name.empty() && radio(front_iface_name)) {
        LOG(DEBUG) << "Radio entry of front iface " << front_iface_name
                   << " already exists. Not adding.";
        return nullptr;
    }

    if (!back_iface_name.empty() && radio(back_iface_name)) {
        LOG(DEBUG) << "Radio entry of back iface " << back_iface_name
                   << " already exists. Not adding.";
        return nullptr;
    }

    m_radios.emplace_back(front_iface_name, back_iface_name);
    m_radios_list.push_back(&m_radios.back());

    return &m_radios.back();
}

void AgentDB::remove_radio_from_radios_list(const std::string &iface_name)
{
    if (iface_name.empty()) {
        LOG(ERROR) << "Given interface name is empty";
        return;
    }
    for (auto radio_it = m_radios_list.begin(); radio_it != m_radios_list.end();) {
        if ((*radio_it)->front.iface_name == iface_name ||
            (*radio_it)->back.iface_name == iface_name) {
            radio_it = m_radios_list.erase(radio_it);
            return;
        }
        radio_it++;
    }
    return;
}

AgentDB::sRadio *AgentDB::get_radio_by_mac(const sMacAddr &mac, eMacType mac_type_hint)
{
    bool all_mac_types = mac_type_hint == eMacType::ALL;
    auto radio_it = std::find_if(m_radios.begin(), m_radios.end(), [&](const sRadio &radio_entry) {
        if (all_mac_types || mac_type_hint == eMacType::RADIO) {
            if (radio_entry.front.iface_mac == mac || radio_entry.back.iface_mac == mac) {
                return true;
            }
        }
        if (all_mac_types || mac_type_hint == eMacType::BSSID) {
            auto &bssid_list = radio_entry.front.bssids;
            auto bssid_it =
                std::find_if(bssid_list.begin(), bssid_list.end(),
                             [&](const sRadio::sFront::sBssid &bssid) { return bssid.mac == mac; });
            if (bssid_it != bssid_list.end()) {
                return true;
            }
        }
        if (all_mac_types || mac_type_hint == eMacType::CLIENT) {
            auto client_it = radio_entry.associated_clients.find(mac);
            return client_it != radio_entry.associated_clients.end();
        }
        // MAC is not one of the front\back radio MACs nor bssid MAC.
        return false;
    });

    return radio_it == m_radios.end() ? nullptr : &(*radio_it);
}

const AgentDB::sRadio *AgentDB::get_backhaul_radio_by_ruid(const sMacAddr &ruid) const
{
    if (ruid == net::network_utils::ZERO_MAC) {
        return nullptr;
    }

    // WPS selects the STA HAL by the radio MAC. A backhaul STA MAC is not a RUID.
    const auto &config = device_conf.front_radio.config;
    for (const auto *radio : m_radios_list) {
        if (!radio || radio->front.iface_mac != ruid || radio->front.zwdfs ||
            radio->back.iface_name.empty()) {
            continue;
        }
        auto it = config.find(radio->front.iface_name);
        if (it != config.end() && it->second.band_enabled) {
            return radio;
        }
    }
    return nullptr;
}

void AgentDB::erase_client(const sMacAddr &client_mac, sMacAddr bssid)
{

    if (bssid != net::network_utils::ZERO_MAC) {
        // Remove legacy client from specific radio with given BSSID
        auto radio = get_radio_by_mac(bssid, eMacType::BSSID);
        if (!radio) {
            LOG(WARNING) << "Radio not found with bssid:" << bssid;
            return;
        }

        radio->associated_clients.erase(client_mac);
        LOG(DEBUG) << "Removed client " << client_mac << " from radio with BSSID " << bssid;
    } else {
        // Remove client from all radios
        for (auto &radio : m_radios) {
            radio.associated_clients.erase(client_mac);
        }
    }

    // Always remove MLO client entry if present independent from bssid argument
    auto mld_it = associated_sta_mlds.find(client_mac);
    if (mld_it != associated_sta_mlds.end()) {
        LOG(DEBUG) << "Removing MLO client from associated_sta_mlds: STA MLD=" << client_mac
                   << ", AP MLD=" << mld_it->second.mld_config.ap_mld_mac;
        associated_sta_mlds.erase(mld_it);
    }
}

bool AgentDB::get_associated_sta_metric_identity(const sMacAddr &sta_mac, const sMacAddr &bssid,
                                                 sAssociatedStaMetricIdentity &identity)
{
    identity = {};

    // Pass 1: Client MLD MAC, STRICT link BSSID match
    auto mld_it = associated_sta_mlds.find(sta_mac);
    if (mld_it != associated_sta_mlds.end()) {
        auto affiliated_sta = std::find_if(mld_it->second.affiliated_stas.begin(),
                                           mld_it->second.affiliated_stas.end(),
                                           [&](const sAssociatedStaMld::sAffiliatedSta &link) {
                                               if (bssid == net::network_utils::ZERO_MAC) {
                                                   return link.affiliated_sta_mac == sta_mac;
                                               }
                                               return link.bssid == bssid;
                                           });
        if (affiliated_sta == mld_it->second.affiliated_stas.end()) {
            return false;
        }

        identity.is_mld        = true;
        identity.reporting_mac = sta_mac;
        identity.link_mac      = affiliated_sta->affiliated_sta_mac;
        identity.bssid         = affiliated_sta->bssid;
        return true;
    }

    // Pass 2: affiliated STA MAC, STRICT link MAC match, BSSID when given
    for (const auto &mld_entry : associated_sta_mlds) {
        auto affiliated_sta = std::find_if(
            mld_entry.second.affiliated_stas.begin(), mld_entry.second.affiliated_stas.end(),
            [&](const sAssociatedStaMld::sAffiliatedSta &link) {
                return link.affiliated_sta_mac == sta_mac &&
                       (bssid == net::network_utils::ZERO_MAC || link.bssid == bssid);
            });
        if (affiliated_sta == mld_entry.second.affiliated_stas.end()) {
            continue;
        }

        identity.is_mld        = true;
        identity.reporting_mac = mld_entry.first;
        identity.link_mac      = affiliated_sta->affiliated_sta_mac;
        identity.bssid         = affiliated_sta->bssid;
        return true;
    }

    // Pass 3: legacy STA fallback, STRICT radio and BSSID match
    auto radio = get_radio_by_mac(bssid, eMacType::BSSID);
    if (!radio) {
        return false;
    }

    auto client = radio->associated_clients.find(sta_mac);
    if (client == radio->associated_clients.end() || client->second.bssid != bssid) {
        return false;
    }

    identity.reporting_mac = sta_mac;
    identity.link_mac      = sta_mac;
    identity.bssid         = bssid;
    return true;
}

bool AgentDB::get_mac_by_ssid(const sMacAddr &ruid, const std::string &ssid, sMacAddr &value)
{
    value      = net::network_utils::ZERO_MAC;
    auto radio = get_radio_by_mac(ruid, AgentDB::eMacType::RADIO);
    if (!radio) {
        LOG(ERROR) << "No radio with ruid '" << ruid << "' found!";
        return false;
    }

    for (const auto &bssid : radio->front.bssids) {
        if (bssid.ssid == ssid) {
            value = bssid.mac;
            return true;
        }
    }
    return false;
}

bool AgentDB::get_ap_mld_mac_by_ssid(const std::string &ssid, sMacAddr &value)
{
    value = net::network_utils::ZERO_MAC;
    for (auto &ap_mld_conf : ap_mld_configurations) {
        if (ap_mld_conf.mld_config.mld_ssid == ssid) {
            value = ap_mld_conf.mld_config.mld_mac;
            return true;
        }
    }
    return false;
}

bool AgentDB::get_bsta_mld_mac_by_ssid(const std::string &ssid, sMacAddr &ruid, sMacAddr &value)
{
    value = net::network_utils::ZERO_MAC;
    if (bsta_mld_configuration) {
        if (bsta_mld_configuration->mld_config.mld_ssid == ssid) {

            // Return bSTA MLD MAC
            if (ruid == net::network_utils::ZERO_MAC) {
                value = bsta_mld_configuration->mld_config.mld_mac;
                return true;
            }

            // Search Affiliated MAC by RUID (map key)
            auto it = bsta_mld_configuration->affiliated_bstas.find(ruid);
            if (it == bsta_mld_configuration->affiliated_bstas.end()) {
                LOG(ERROR) << "RUID: " << ruid << "not found in configuration";
                return false;
            }
            value = it->second.mac_addr;
            if (value == net::network_utils::ZERO_MAC) {
                value = bsta_mld_configuration->mld_config.mld_mac;
                LOG(INFO) << "Affiliated MAC is zero, fallback to bSTA MLD MAC ruid: " << ruid;
            }
            return true;
        }
    }
    return false;
}

bool AgentDB::agent_is_dummy() const
{
    return device_conf.management_mode == BPL_MGMT_MODE_MULTIAP_CONTROLLER ||
           device_conf.management_mode == BPL_MGMT_MODE_NOT_MULTIAP;
}

} // namespace beerocks
