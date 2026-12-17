/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */
#ifndef UCC_WIRED_ISOLATION_H
#define UCC_WIRED_ISOLATION_H

#include <map>
#include <set>
#include <string>

namespace beerocks {

// Keep the original port state across dev_reset_default until UCC explicitly requests Ethernet.
template <class Network> class UccWiredIsolation {
public:
    bool isolate(const std::string &bridge, const std::set<std::string> &ifaces, std::string &error)
    {
        error.clear();
        Ports changed;
        for (const auto &iface : ifaces) {
            if (iface.empty() || !Network::linux_iface_exists(iface)) {
                continue;
            }

            const auto host = Network::linux_iface_get_host_bridge(iface);
            if (!host.empty() && host != bridge) {
                continue;
            }

            const bool up = Network::linux_iface_is_up(iface);
            if (!up && host.empty()) {
                continue;
            }
            if (!host.empty() && !Network::linux_remove_iface_from_bridge(host, iface)) {
                error = "Failed to remove " + iface + " from bridge " + host;
                break;
            }

            changed.emplace(iface, Port{host, up});
            if (up && !Network::linux_iface_ctrl(iface, false)) {
                error = "Failed to disable Ethernet interface " + iface;
                break;
            }
        }

        // Undo only this attempt. Earlier wireless selections must stay isolated.
        if (!error.empty() && !restore_ports(changed)) {
            error += " (could not restore all Ethernet interfaces)";
        }

        m_saved.insert(changed.begin(), changed.end());
        return error.empty();
    }

    bool restore() { return restore_ports(m_saved); }

private:
    struct Port {
        std::string bridge;
        bool up;
    };
    using Ports = std::map<std::string, Port>;

    // Retain failed entries so that a later dev_set_config can retry them.
    static bool restore_ports(Ports &ports)
    {
        for (auto it = ports.begin(); it != ports.end();) {
            const auto &iface = it->first;
            const auto &port  = it->second;
            if (!Network::linux_iface_exists(iface)) {
                it = ports.erase(it);
                continue;
            }
            if (!port.bridge.empty() && !Network::linux_add_iface_to_bridge(port.bridge, iface)) {
                ++it;
                continue;
            }
            if (port.up && !Network::linux_iface_is_up(iface)) {
                Network::set_interface_state(iface, true);
                if (!Network::linux_iface_is_up(iface)) {
                    ++it;
                    continue;
                }
            }
            it = ports.erase(it);
        }
        return ports.empty();
    }

    Ports m_saved;
};

} // namespace beerocks

#endif // UCC_WIRED_ISOLATION_H
