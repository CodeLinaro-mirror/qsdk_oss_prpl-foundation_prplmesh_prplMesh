/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <easylogging++.h>

#include <bcl/beerocks_backport.h>
#include <mapf/common/amx_mutex.h>

#include "include/ambiorix_connection.h"

#include <amxb/amxb_operators.h>

#include <amxd/amxd_path.h>

#include <cerrno>
#include <poll.h>

constexpr uint8_t AMX_CL_DEF_TIMEOUT = 3;

namespace {

void async_call_done(const amxb_bus_ctx_t *, amxb_request_t *request, int status, void *)
{
    beerocks::AmxGuard guard;
    LOG_IF(status != AMXB_STATUS_OK, ERROR)
        << "Asynchronous Ambiorix call completed with status " << status;

    if (request && amxb_close_request(&request) != AMXB_STATUS_OK) {
        LOG(ERROR) << "Failed to close asynchronous Ambiorix request";
    }
}

} // namespace

namespace beerocks {
namespace wbapi {

AmbiorixConnection::AmbiorixConnection(const std::string &amxb_backend, const std::string &bus_uri)
    : m_amxb_backend(amxb_backend), m_bus_uri(bus_uri)
{
}

AmbiorixConnection::~AmbiorixConnection()
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    amxc_var_delete(&m_config);
    amxb_free(&m_bus_ctx);
}

const std::string &AmbiorixConnection::uri() const { return m_bus_uri; }

bool AmbiorixConnection::init()
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_bus_ctx) {
        return true;
    }
    amxc_var_new(&m_config);
    amxc_var_set_type(m_config, AMXC_VAR_ID_HTABLE);

    // set requires-device-prefix configuration even the option is already set to true by default
    // The purpose is to workaround events issue (PPW-498)
    amxc_var_t *usp_section = amxc_var_add_key(amxc_htable_t, m_config, "usp", NULL);
    amxc_var_add_key(bool, usp_section, "requires-device-prefix", true);

    // set usp configuration
    if (amxb_set_config(m_config) != 0) {
        LOG(ERROR) << "Failed to set amxb config";
    }

#ifdef ENABLE_AMXB_LOGS
    amxb_set_log_cb([](const char *bus_name, const char *dm_op, const char *path, int result) {
        LOG(TRACE) << "AMXB: Bus = " << (bus_name ? bus_name : "<null>")
                   << ", operator = " << (dm_op ? dm_op : "<null>")
                   << ", path = " << (path ? path : "<null>") << ", result = " << result;
    });
#endif

    int ret = 0;
    // Load the backend .so file
    ret = amxb_be_load(m_amxb_backend.c_str());
    if (ret != 0) {
        LOG(ERROR) << "Failed to load the " << m_amxb_backend.c_str() << " backend";
        return false;
    }
    // Connect to the bus
    ret = amxb_connect(&m_bus_ctx, m_bus_uri.c_str());
    if (ret != 0) {
        LOG(ERROR) << "Failed to connect to the " << m_bus_uri.c_str() << " bus";
        return false;
    }
    m_fd        = amxb_get_fd(m_bus_ctx);
    m_signal_fd = amxp_signal_fd();
    return true;
}

AmbiorixVariantSmartPtr AmbiorixConnection::get_object(const std::string &object_path,
                                                       const int32_t depth, bool only_first)
{
    std::string path(object_path);
    // if direct usp socket is used add "Device." prefix if not present before getting object
    std::string prefix("Device.");
    if ((m_bus_uri.rfind("usp:", 0) == 0) && (path.rfind(prefix, 0) != 0)) {
        path.insert(0, prefix);
    }
    AmxGuard guard;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    AmbiorixVariant result;
    int ret =
        amxb_get(m_bus_ctx, path.c_str(), depth, get_amxc_var_ptr(result), AMX_CL_DEF_TIMEOUT);
    auto entries = result.find_child(0);
    if (ret != AMXB_STATUS_OK || !entries) {
        LOG(ERROR) << "Request path [" << path << "] failed";
        return AmbiorixVariantSmartPtr{};
    } else if ((depth == 0) && only_first) {
        auto first_entry = entries->first_child();
        if (first_entry) {
            first_entry->detach();
        }
        return first_entry;
    } else {
        entries->detach();
    }
    return entries;
}

AmbiorixVariantSmartPtr AmbiorixConnection::get_param(const std::string &object_path,
                                                      const std::string &param_name)
{
    auto answer = get_object(object_path + param_name, 0, true);
    if (answer) {
        auto entry = answer->first_child();
        if (entry) {
            entry->detach();
        }
        return entry;
    }
    return answer;
}

bool AmbiorixConnection::resolve_path(const std::string &search_path,
                                      std::vector<std::string> &absolute_path_list,
                                      int &amxb_status)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    absolute_path_list.clear();
    amxd_path_t amxd_path;
    amxd_path_init(&amxd_path, search_path.c_str());
    AmbiorixVariant result;
    auto ret = amxb_resolve(m_bus_ctx, &amxd_path, get_amxc_var_ptr(result));
    amxd_path_clean(&amxd_path);
    amxb_status = ret;
    if ((ret == 0) && (!result.empty()) && (result.get_type() == AMXC_VAR_ID_LIST)) {
        auto path_list = result.read_children<AmbiorixVariantListSmartPtr>();
        if (!path_list) {
            return false;
        }
        for (auto &path : *path_list) {
            absolute_path_list.push_back(path);
        }
    }
    return (!absolute_path_list.empty());
}

bool AmbiorixConnection::update_object(const std::string &object_path, AmbiorixVariant &object_data)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    AmbiorixVariant result;
    int ret = amxb_set(m_bus_ctx, object_path.c_str(), get_amxc_var_ptr(object_data),
                       get_amxc_var_ptr(result), AMX_CL_DEF_TIMEOUT);
    LOG_IF(ret != AMXB_STATUS_OK, ERROR) << "update object [" << object_path << "] failed";
    return (ret == AMXB_STATUS_OK);
}

bool AmbiorixConnection::add_instance(const std::string &object_path, AmbiorixVariant &object_data,
                                      int &instance_id)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    AmbiorixVariant result;
    bool success = false;
    if (amxb_add(m_bus_ctx, object_path.c_str(), 0, NULL, get_amxc_var_ptr(object_data),
                 get_amxc_var_ptr(result), AMX_CL_DEF_TIMEOUT) == AMXB_STATUS_OK) {
        auto pID = result.find_child_deep("0.index");
        if (pID) {
            instance_id = pID->get<uint32_t>();
            success     = true;
        }
    }
    return success;
}

bool AmbiorixConnection::remove_instances(const std::string &path)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    AmbiorixVariant result;
    // An instance path or a search path takes index 0 and no name.
    int ret =
        amxb_del(m_bus_ctx, path.c_str(), 0, NULL, get_amxc_var_ptr(result), AMX_CL_DEF_TIMEOUT);
    LOG_IF(ret != AMXB_STATUS_OK, ERROR) << "amxb_del [" << path << "] failed, ret=" << ret;
    return (ret == AMXB_STATUS_OK);
}

bool AmbiorixConnection::call(const std::string &object_path, const char *method,
                              AmbiorixVariant &args, AmbiorixVariant &result)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    int ret = amxb_call(m_bus_ctx, object_path.c_str(), method, get_amxc_var_ptr(args),
                        get_amxc_var_ptr(result), AMX_CL_DEF_TIMEOUT);
    LOG_IF(ret != AMXB_STATUS_OK, ERROR)
        << "calling [" << object_path << "." << method << "] failed";
    return (ret == AMXB_STATUS_OK);
}

bool AmbiorixConnection::call_async(const std::string &object_path, const char *method,
                                    AmbiorixVariant &args)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    auto request = amxb_async_call(m_bus_ctx, object_path.c_str(), method, get_amxc_var_ptr(args),
                                   async_call_done, nullptr);
    LOG_IF(!request, ERROR) << "calling [" << object_path << "." << method
                            << "] asynchronously failed";
    return request != nullptr;
}

int AmbiorixConnection::read()
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    // Drain the backend: one read may leave queued events undispatched.
    int ret = amxb_read(m_bus_ctx);
    if (ret > 0) {
        int ret2;
        do {
            ret2 = amxb_read(m_bus_ctx);
        } while (ret2 > 0);
    }
    return ret;
}

int AmbiorixConnection::read_signal()
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    int ret;
    do {
        ret = amxp_signal_read();
    } while (ret == 0);
    return ret;
}

int AmbiorixConnection::get_fd()
{
    AmxGuard guard;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_fd;
}

int AmbiorixConnection::get_signal_fd()
{
    AmxGuard guard;
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_signal_fd;
}

bool AmbiorixConnection::is_alive()
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_bus_ctx) {
        return false;
    }
    int fd = amxb_get_fd(m_bus_ctx);
    if (fd < 0) {
        return false;
    }
    // POLLHUP/POLLERR/POLLNVAL are reported even when no event is requested, so this
    // detects a peer that closed the socket without consuming any pending data.
    pollfd pfd{};
    pfd.fd     = fd;
    pfd.events = 0;
    if (poll(&pfd, 1, 0) < 0) {
        return errno == EINTR;
    }
    return (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) == 0;
}

static void event_callback(const char *const sig_name, const amxc_var_t *const data,
                           void *const priv)
{
    beerocks::AmxGuard guard;
    sAmbiorixEventHandler *handler = static_cast<sAmbiorixEventHandler *>(priv);
    if (!handler || !data) {
        return;
    }
    std::string event_type;
    AmbiorixVariant event_obj((amxc_var_t *)data, false);
    if (event_obj.empty() || !event_obj.read_child(event_type, "notification")) {
        return;
    }
    if (handler->event_type == event_type) {
        if (handler->callback_fn) {
            handler->callback_fn(event_obj);
        }
    }
}

bool AmbiorixConnection::subscribe(const std::string &object_path, const std::string &filter,
                                   sAmbiorixSubscriptionInfo &subscriptionInfo)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    int ret =
        amxb_subscription_new(&subscriptionInfo.subscription_ctx, m_bus_ctx, object_path.c_str(),
                              filter.c_str(), event_callback, subscriptionInfo.handler.get());
    LOG_IF(ret != AMXB_STATUS_OK, ERROR) << "subscribe to [" << object_path << "] failed";
    return (ret == AMXB_STATUS_OK);
}

bool AmbiorixConnection::unsubscribe(sAmbiorixSubscriptionInfo &subscriptionInfo)
{
    AmxGuard guard;
    const std::lock_guard<std::recursive_mutex> lock(m_mutex);
    int ret = amxb_subscription_delete(&subscriptionInfo.subscription_ctx);
    LOG_IF(ret != AMXB_STATUS_OK, ERROR) << "unsubscribe failed";
    return (ret == AMXB_STATUS_OK);
}

} // namespace wbapi
} // namespace beerocks
