/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ambiorix_impl.h"

#include <amxb/amxb_register.h>
#include <amxd/amxd_action.h>
#include <amxd/amxd_object.h>
#include <amxd/amxd_object_event.h>
#include <amxd/amxd_transaction.h>

#include <bcl/network/network_utils.h>
#include <mapf/common/amx_mutex.h>
#include <tlvf/tlvftypes.h>

#include <cstring>

namespace beerocks {
namespace nbapi {

AmbiorixTransImpl::AmbiorixTransImpl() {}

AmbiorixTransImpl::~AmbiorixTransImpl() { clean(); }

bool AmbiorixTransImpl::apply()
{
    AmxGuard guard;
    if (!is_initialized) {
        return false;
    }

    bool ret             = true;
    amxd_status_t status = amxd_trans_apply(&transaction, Amxrt::getDatamodel());
    if (status != amxd_status_ok) {
        LOG(ERROR) << "Couldn't apply transaction object, status: " << amxd_status_string(status);
        ret = false;
    }

    clean();

    return ret;
}

bool AmbiorixTransImpl::set(const char *name, int8_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_int8_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, int16_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_int16_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, int32_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_int32_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, int64_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_int64_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, uint8_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_uint8_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, uint16_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_uint16_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, uint32_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_uint32_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, uint64_t value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_uint64_t(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, float value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_double(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, double value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_double(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, bool value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_bool(&transaction, name, value) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, const std::string &value)
{
    if (!is_initialized) {
        return false;
    }
    return amxd_trans_set_cstring_t(&transaction, name, value.c_str()) == amxd_status_ok;
}

bool AmbiorixTransImpl::set(const char *name, sMacAddr value)
{
    if (!is_initialized) {
        return false;
    }
    std::string str = tlvf::mac_to_string(value);
    return amxd_trans_set_cstring_t(&transaction, name, str.c_str()) == amxd_status_ok;
}

void AmbiorixTransImpl::clean()
{
    if (!is_initialized) {
        return;
    }

    AmxGuard guard;
    amxd_trans_clean(&transaction);
    is_initialized = false;
}

AmbiorixImpl::AmbiorixImpl(std::shared_ptr<EventLoop> event_loop,
                           const std::vector<sActionsCallback> &on_action,
                           const std::vector<sEvents> &events,
                           const std::vector<sFunctions> &funcs_list)
    : m_event_loop(event_loop), m_on_action_handlers(on_action), m_events_list(events),
      m_func_list(funcs_list)
{
    LOG_IF(!m_event_loop, FATAL) << "Event loop is a null pointer!";
    // amxrt_new must have been called before
}

bool AmbiorixImpl::init(const std::string &datamodel_path)
{
    AmxGuard guard;
    LOG(DEBUG) << "Initializing the bus connection.";

    if (!load_datamodel(datamodel_path)) {
        LOG(ERROR) << "Failed to load data model.";
        return false;
    }

    amxc_var_t *config = Amxrt::getConfig();
    amxc_var_set(bool, GET_ARG(config, AMXRT_COPT_AUTO_CONNECT), false);

    Amxrt::ConfigScanBackendDirs();

    Amxrt::Connect();

    if (!connect_and_register()) {
        LOG(ERROR) << "Failed to connect and register to the bus.";
        return false;
    }

    if (!init_event_loop()) {
        LOG(ERROR) << "Failed to initialize event loop.";
        return false;
    }

    if (!init_signal_loop()) {
        LOG(ERROR) << "Failed to initialize event handlers for the Ambiorix signals in the "
                      "event loop.";
        return false;
    }

    Amxrt::RegisterOrWait();

    LOG(DEBUG) << "The bus connection initialized successfully.";

    return true;
}

bool AmbiorixImpl::load_datamodel(const std::string &datamodel_path)
{
    AmxGuard guard;
    LOG(DEBUG) << "Loading the data model.";
    auto *root_obj = amxd_dm_get_root(Amxrt::getDatamodel());
    if (!root_obj) {
        LOG(ERROR) << "Failed to get datamodel root object.";
        return false;
    }

    int status = 0;
    for (const auto &action : m_on_action_handlers) {
        status = amxo_resolver_ftab_add(Amxrt::getParser(), action.action_name.c_str(),
                                        reinterpret_cast<amxo_fn_ptr_t>(action.callback));
        if (status != 0) {
            LOG(WARNING) << "Failed to add " << action.action_name;
            continue;
        }
        LOG(DEBUG) << "Added " << action.action_name << " to the functions table.";
    }
    for (const auto &event : m_events_list) {
        status = amxo_resolver_ftab_add(Amxrt::getParser(), event.name.c_str(),
                                        reinterpret_cast<amxo_fn_ptr_t>(event.callback));
        if (status != 0) {
            LOG(WARNING) << "Failed to add " << event.name;
            continue;
        }
        LOG(DEBUG) << "Added " << event.name << " to the functions table.";
    }
    for (const auto &func : m_func_list) {
        status =
            amxo_resolver_ftab_add(Amxrt::getParser(), func.path.c_str(), AMXO_FUNC(func.callback));
        if (status != 0) {
            LOG(WARNING) << "Failed to add " << func.name;
            continue;
        }
        LOG(DEBUG) << "Added " << func.name << " to the functions table.";
    }

    // Disable eventing while loading odls
    amxp_sigmngr_enable(&Amxrt::getDatamodel()->sigmngr, false);

    status = amxo_parser_parse_file(Amxrt::getParser(), datamodel_path.c_str(), root_obj);
    if (status != 0) {
        LOG(WARNING) << "Failed to parse/load odl file, status: " << status;
    }

    amxp_sigmngr_enable(&Amxrt::getDatamodel()->sigmngr, true);

    status = Amxrt::AddAutoSave(amxrt_dm_save_load_main);
    if (status != 0) {
        LOG(WARNING) << "Failed to add entry point function for auto save, status: " << status;
    }

    Amxrt::EnableSyssigs();

    LOG(DEBUG) << "The data model loaded successfully.";
    return true;
}

bool AmbiorixImpl::connect_and_register()
{
    AmxGuard guard;
    LOG(DEBUG) << "Connect and register.";

    const amxc_llist_t *uris =
        amxc_var_constcast(amxc_llist_t, GET_ARG(Amxrt::getConfig(), AMXRT_COPT_URIS));
    amxc_llist_for_each(it, uris)
    {
        int status                = 0;
        amxb_bus_ctx_t *m_bus_ctx = nullptr;
        const char *uri           = amxc_var_constcast(cstring_t, amxc_var_from_llist_it(it));

        status = amxb_connect(&m_bus_ctx, uri);
        if (status != 0) {
            LOG(ERROR) << "Failed to connect to the uri: " << uri << ", status: " << status;
            return false;
        }

        status = amxb_register(m_bus_ctx, Amxrt::getDatamodel());
        if (status != 0) {
            LOG(ERROR) << "Failed to register the data model on: " << uri;
            return false;
        }

        m_bus_ctx_vect.push_back(m_bus_ctx);

        LOG(DEBUG) << "Register succesfuly uri: " << uri;
    }

    LOG(DEBUG) << "Connection and registration succesful";
    return true;
}

bool AmbiorixImpl::init_event_loop()
{
    AmxGuard guard;
    LOG(DEBUG) << "Register event handlers for the Ambiorix fd in the event loop.";
    for (size_t i = 0; i < m_bus_ctx_vect.size(); i++) {
        auto ambiorix_fd = amxb_get_fd(m_bus_ctx_vect.at(i));
        if (ambiorix_fd < 0) {
            LOG(ERROR) << "Failed to get ambiorix file descriptor.";
            return false;
        }
        EventLoop::EventHandlers handlers = {
            .name = "ambiorix_events" + std::to_string(i),
            .on_read =
                [&, i](int fd, EventLoop &loop) {
                    AmxGuard guard;
                    amxb_read(m_bus_ctx_vect.at(i));
                    return true;
                },

            // Not implemented
            .on_write      = nullptr,
            .on_disconnect = nullptr,

            // Handle interface errors
            .on_error =
                [&](int fd, EventLoop &loop) {
                    LOG(ERROR) << "Error on ambiorix fd.";
                    return true;
                },
        };

        if (!m_event_loop->register_handlers(ambiorix_fd, handlers)) {
            LOG(ERROR) << "Couldn't register event handlers for the Ambiorix fd in the event loop.";
            return false;
        }

        LOG(DEBUG) << "Event handlers for the Ambiorix fd: " << ambiorix_fd
                   << " successfully registered in the event loop.";
    }
    return true;
}

bool AmbiorixImpl::init_signal_loop()
{
    AmxGuard guard;
    LOG(DEBUG) << "Register event handlers for the Ambiorix signals fd in the event loop.";

    auto ambiorix_fd = amxp_signal_fd();
    if (ambiorix_fd < 0) {
        LOG(ERROR) << "Failed to get ambiorix file descriptor.";
        return false;
    }

    EventLoop::EventHandlers handlers = {
        .name = "ambiorix_signal",
        .on_read =
            [&](int fd, EventLoop &loop) {
                AmxGuard guard;
                amxp_signal_read();
                return true;
            },
        // Not implemented
        .on_write      = nullptr,
        .on_disconnect = nullptr,

        // Handle interface errors
        .on_error =
            [&](int fd, EventLoop &loop) {
                LOG(ERROR) << "Error on ambiorix fd.";
                return true;
            },
    };

    if (!m_event_loop->register_handlers(ambiorix_fd, handlers)) {
        LOG(ERROR) << "Couldn't register event handlers for the Ambiorix signals in the "
                      "event loop.";
        return false;
    }

    LOG(DEBUG) << "Event handlers for the Ambiorix signals fd: " << ambiorix_fd
               << " successfully registered in the event loop.";

    return true;
}

bool AmbiorixImpl::remove_event_loop()
{
    AmxGuard guard;
    LOG(DEBUG) << "Remove event handlers for Ambiorix fd from the event loop.";

    for (size_t i = 0; i < m_bus_ctx_vect.size(); i++) {
        auto ambiorix_fd = amxb_get_fd(m_bus_ctx_vect.at(i));
        if (ambiorix_fd < 0) {
            LOG(ERROR) << "Failed to get ambiorix file descriptor.";
            return false;
        }

        if (!m_event_loop->remove_handlers(ambiorix_fd)) {
            LOG(ERROR) << "Couldn't remove event handlers for the Ambiorix fd from the event loop.";
            return false;
        }
    }
    LOG(DEBUG) << "Event handlers for the Ambiorix fd successfully removed from the event loop.";

    return true;
}

bool AmbiorixImpl::remove_signal_loop()
{
    AmxGuard guard;
    LOG(DEBUG) << "Remove event handlers for the Ambiorix signals fd from the event loop.";

    auto ambiorix_fd = amxp_signal_fd();
    if (ambiorix_fd < 0) {
        LOG(ERROR) << "Failed to get ambiorix file descriptor.";
        return false;
    }

    if (!m_event_loop->remove_handlers(ambiorix_fd)) {
        LOG(ERROR) << "Couldn't remove event handlers for the Ambiorix signals fd from the "
                      "event loop.";
        return false;
    }

    LOG(DEBUG) << "The event handlers for the Ambiorix signals fd removed successfully from the "
                  "event loop.";

    return true;
}

bool AmbiorixImpl::remove_easymesh_datamodel()
{
    AmxGuard guard;
    auto *dm   = Amxrt::getDatamodel();
    auto *root = amxd_dm_get_root(dm);
    if (!root) {
        LOG(ERROR) << "Data model root was not found.";
        return false;
    }

    auto *ieee1905_root   = amxd_object_get_child(root, IEEE1905_ROOT_DM);
    auto *controller_root = amxd_object_get_child(root, CONTROLLER_ROOT_DM);
    if (!ieee1905_root || !controller_root) {
        LOG(ERROR) << "Data model roots to preserve were not found.";
        return false;
    }

    static constexpr char controller_configuration[] = "Configuration";
    if (!amxd_object_get_child(controller_root, controller_configuration)) {
        LOG(ERROR) << "Controller configuration object was not found.";
        return false;
    }

    amxd_object_for_each(child, it, controller_root)
    {
        auto *object     = amxc_container_of(it, amxd_object_t, it);
        const auto *name = amxd_object_get_name(object, AMXD_OBJECT_NAMED);
        if (name && std::strcmp(name, controller_configuration) != 0) {
            amxd_object_send_del_object(object, false);
            amxd_object_delete(&object);
        }
    }

    amxd_object_for_each(child, it, root)
    {
        auto *object     = amxc_container_of(it, amxd_object_t, it);
        const auto *name = amxd_object_get_name(object, AMXD_OBJECT_NAMED);
        if (object != ieee1905_root && object != controller_root && name &&
            amxd_dm_remove_root_object(dm, name) != amxd_status_ok) {
            LOG(ERROR) << "Failed to remove data model root: " << name;
            return false;
        }
    }

    return true;
}

bool AmbiorixImpl::has_object(const std::string &relative_path)
{
    AmxGuard guard;
    return amxd_dm_findf(Amxrt::getDatamodel(), "%s", relative_path.c_str()) != nullptr;
}

amxd_object_t *AmbiorixImpl::find_object(const std::string &relative_path)
{

    auto object = amxd_dm_findf(Amxrt::getDatamodel(), "%s", relative_path.c_str());
    if (!object) {
        LOG(ERROR) << "Failed to get object from data model when searching for: " << relative_path;
        return nullptr;
    }

    return object;
}

bool AmbiorixImpl::add_optional_subobject(const std::string &path_to_obj,
                                          const std::string &subobject_name)
{
    AmxGuard guard;
    amxd_object_t *object = find_object(path_to_obj);

    if (!object) {
        LOG(ERROR) << "Failed to add mib [" << subobject_name << "] for " << path_to_obj;
        return false;
    }

    amxd_status_t status = amxd_object_add_mib(object, subobject_name.c_str());
    if (status == amxd_status_duplicate) {
        LOG(ERROR) << "Mib [" << subobject_name << "] already present in object: " << path_to_obj;
        return false;
    }

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to add mib [" << subobject_name << "] for " << path_to_obj;
        return false;
    }

    LOG(DEBUG) << "Mib [" << subobject_name << "] successfully added for object " << path_to_obj;

    return true;
}

bool AmbiorixImpl::remove_optional_subobject(const std::string &path_to_obj,
                                             const std::string &subobject_name)
{
    AmxGuard guard;
    amxd_object_t *object = find_object(path_to_obj);

    if (!object) {
        LOG(ERROR) << "Failed to remove mib [" << subobject_name << "] from " << path_to_obj;
        return false;
    }

    amxd_status_t status = amxd_object_remove_mib(object, subobject_name.c_str());
    if (status == amxd_status_object_not_found) {
        LOG(ERROR) << "Object [" << path_to_obj << "] not found.";
        return false;
    }

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to remove mib [" << subobject_name << "] for " << path_to_obj;
        return false;
    }

    LOG(DEBUG) << "Mib [" << subobject_name << "] successfully removed from " << path_to_obj;

    return true;
}

amxd_object_t *AmbiorixImpl::prepare_transaction(const std::string &relative_path,
                                                 amxd_trans_t &transaction)
{
    AmxGuard guard;
    auto object = find_object(relative_path);
    if (!object) {
        LOG(ERROR) << "Couldn't get object by relative path.";
        return nullptr;
    }

    auto status = amxd_trans_init(&transaction);
    if (status != amxd_status_ok) {
        LOG(ERROR) << "Couldn't inititalize transaction, status: " << amxd_status_string(status);
        return nullptr;
    }

    status = amxd_trans_set_attr(&transaction, amxd_tattr_change_ro, true);
    if (status != amxd_status_ok) {
        LOG(ERROR) << "Couldn't set transaction attributes, status: " << amxd_status_string(status);
        return nullptr;
    }

    status = amxd_trans_select_object(&transaction, object);
    if (status != amxd_status_ok) {
        LOG(ERROR) << "Couldn't select transaction object, status: " << amxd_status_string(status);
        return nullptr;
    }

    return object;
}

bool AmbiorixImpl::apply_transaction(amxd_trans_t &transaction)
{
    auto ret    = true;
    auto status = amxd_trans_apply(&transaction, Amxrt::getDatamodel());
    if (status != amxd_status_ok) {
        LOG(ERROR) << "Couldn't apply transaction object, status: " << amxd_status_string(status);
        ret = false;
    }

    amxd_trans_clean(&transaction);

    return ret;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const std::string &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << "." << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(cstring_t, &transaction, parameter.c_str(), value.c_str());

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << "." << parameter << "="
                   << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set_strings(const std::string &relative_path,
                               const std::map<std::string, std::string> &values)
{
    AmxGuard guard;
    if (values.empty()) {
        return true;
    }

    amxd_trans_t transaction;
    if (!prepare_transaction(relative_path, transaction)) {
        return false;
    }

    for (const auto &value : values) {
        auto status = amxd_trans_set_value(cstring_t, &transaction, value.first.c_str(),
                                           value.second.c_str());
        if (status != amxd_status_ok) {
            LOG(ERROR) << "Failed to set transaction value: " << relative_path << "." << value.first
                       << ", status: " << amxd_status_string(status);
            amxd_trans_clean(&transaction);
            return false;
        }
    }

    return apply_transaction(transaction);
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const int8_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    amxd_trans_set_value(int8_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const int16_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    amxd_trans_set_value(int16_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const int32_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(int32_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const int64_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(int64_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const uint8_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    amxd_trans_set_value(uint8_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const uint16_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    amxd_trans_set_value(uint16_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const uint32_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(uint32_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const uint64_t &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(uint64_t, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const double &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(double, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const bool &value)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);

    if (!object) {
        LOG(ERROR) << "Failed to prepare transaction: " << relative_path << parameter << "="
                   << value;
        return false;
    }

    // LOG(DEBUG) << "Set " << relative_path << "." << parameter << ": " << value;

    amxd_trans_set_value(bool, &transaction, parameter.c_str(), value);

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Couldn't apply transaction: " << relative_path << parameter << "=" << value;
        return false;
    }

    return true;
}

bool AmbiorixImpl::set(const std::string &relative_path, const std::string &parameter,
                       const sMacAddr &value)
{
    AmxGuard guard;
    return set(relative_path, parameter, tlvf::mac_to_string(value));
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              int8_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(int8_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              int16_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(int16_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              int32_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(int32_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              int64_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(int64_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              uint8_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(uint8_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}
bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              uint16_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(uint16_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              uint32_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(uint32_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              uint64_t *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(uint64_t, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              double *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(double, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              bool *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = 0;
        return false;
    }
    *param_val = amxc_var_constcast(bool, &ret_val);
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              std::string *param_val)
{
    AmxGuard guard;
    amxc_var_t ret_val;
    amxc_var_init(&ret_val);
    amxd_object_t *obj = find_object(obj_path);
    if (!obj) {
        LOG(ERROR) << "Failed to find \"" << obj_path << "\"";
        return false;
    }
    amxd_status_t status = amxd_object_get_param(obj, param_name.c_str(), &ret_val);

    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path;
        *param_val = "";
        return false;
    }
    *param_val = std::string(amxc_var_constcast(cstring_t, &ret_val));
    amxc_var_clean(&ret_val);
    return true;
}

bool AmbiorixImpl::read_param(const std::string &obj_path, const std::string &param_name,
                              sMacAddr *param_val)
{
    AmxGuard guard;
    std::string mac_string;
    bool str_ret_val = read_param(obj_path, param_name, &mac_string);
    if (!str_ret_val) {
        *param_val = beerocks::net::network_utils::ZERO_MAC;
        return false;
    }
    bool mac_is_valid = tlvf::mac_from_string(param_val->oct, mac_string);
    if (!mac_is_valid) {
        LOG(ERROR) << "Failed to get param [" << param_name << "] of object: " << obj_path
                   << ". Object is not a MAC Address";
        *param_val = beerocks::net::network_utils::ZERO_MAC;
        return false;
    }
    return true;
}

std::unique_ptr<AmbiorixTrans> AmbiorixImpl::create_transaction(const std::string &path)
{
    // The way we create and initialize AmbiorixTransImpl is awful,
    // but we dont have much choise as it should meet the following requirmnets:
    // 1. Use existing prepare_transaction method of AmbiorixImpl to avoid code duplication.
    // 2. Do not move amxd_trans_t object(changing its address causes segfault).
    // 2. Support the possibility of fail to create.
    // If you have any ideas on how to make it better, you are welcome to share them.
    AmxGuard guard;
    std::unique_ptr<AmbiorixTransImpl> trans(new AmbiorixTransImpl());
    if (!prepare_transaction(path, trans->transaction)) {
        LOG(ERROR) << "Failed to create transaction for " << path;
        return nullptr;
    }
    trans->is_initialized = true;

    return trans;
}

std::string AmbiorixImpl::add_instance(const std::string &relative_path)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    uint32_t index;

    auto object = prepare_transaction(relative_path, transaction);
    if (!object) {
        LOG(ERROR) << "Couldn't find the object for: " << relative_path;
        return {};
    }

    auto status = amxd_trans_add_inst(&transaction, 0, NULL);
    if (status != amxd_status_ok) {
        LOG(ERROR) << "Failed to add instance for: " << relative_path
                   << " status: " << amxd_status_string(status);
    }

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Failed to apply transaction for: " << relative_path;
        return {};
    }

    index = amxd_object_get_index(transaction.current);
    if (!index) {
        LOG(ERROR) << "Failed to get index for object: " << transaction.current->name;
    }

    LOG(DEBUG) << "Instance " << transaction.current->name << " added for: " << relative_path;
    return relative_path + "." + std::to_string(index);
}

bool AmbiorixImpl::remove_instance(const std::string &relative_path, uint32_t index)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);
    if (!object) {
        LOG(ERROR) << "Couldn't find the object for: " << relative_path;
        return false;
    }

    amxd_object_for_each(instance, it, object)
    {
        auto inst               = amxc_llist_it_get_data(it, amxd_object_t, it);
        auto current_inst_index = amxd_object_get_index(inst);
        if (current_inst_index == index) {
            amxd_trans_del_inst(&transaction, amxd_object_get_index(inst), NULL);
            break;
        }
    }

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Failed to apply transaction for: " << relative_path;
        return false;
    }

    LOG(DEBUG) << "Instance removed for: " << relative_path << "." << index;
    return true;
}

uint32_t AmbiorixImpl::get_instance_index(const std::string &specific_path, const std::string &key)
{
    AmxGuard guard;
    uint32_t index = 0;

    auto object = amxd_dm_findf(Amxrt::getDatamodel(), specific_path.c_str(), key.c_str());
    if (!object) {
        return index;
    }

    index = amxd_object_get_index(object);
    if (!index) {
        return index;
    }

    return index;
}

std::string AmbiorixImpl::get_datamodel_time_format()
{

    amxc_ts_t datamodel_time;

    if (amxc_ts_now(&datamodel_time)) {
        LOG(ERROR) << "Failed to get current time in data model format.";
        return "";
    }

    const size_t buf_size = 64;
    char buf[buf_size];

    if (!amxc_ts_format(&datamodel_time, buf, buf_size)) {
        LOG(ERROR) << "Failed to get date and time in RFC 3339 format.";
        return "";
    }

    std::string result_time = buf;
    return result_time;
}

bool AmbiorixImpl::set_current_time(const std::string &path_to_object, const std::string &param)
{
    auto time_stamp = get_datamodel_time_format();

    if (time_stamp.empty()) {
        LOG(ERROR) << "Failed to get Date and Time in RFC 3339 format.";
        return false;
    }
    if (!set(path_to_object, param, time_stamp)) {
        LOG(ERROR) << "Failed to set " << path_to_object << "." << param << ": " << time_stamp;
        return false;
    }
    return true;
}

bool AmbiorixImpl::set_time(const std::string &path_to_object, const std::string &time_stamp)
{
    std::string time_stamp_local(time_stamp);

    amxc_ts_t time;
    if (amxc_ts_parse(&time, time_stamp.c_str(), time_stamp.size()) != 0) {
        LOG(ERROR) << " time_stamp: " << time_stamp << " does not contain a valid unix epoch time!";
        return false;
    }

    if (!set(path_to_object, "TimeStamp", time_stamp_local)) {
        LOG(ERROR) << "Failed to set " << path_to_object << ".TimeStamp";
        return false;
    }
    return true;
}

bool AmbiorixImpl::send_event(const std::string &object_path, const std::string &event_name,
                              const std::map<std::string, std::string> &args)
{
    amxd_object_t *obj = find_object(object_path);
    if (!obj) {
        LOG(ERROR) << "send_event: object not found path=" << object_path;
        return false;
    }

    amxc_var_t notif;
    amxc_var_init(&notif);
    amxc_var_set_type(&notif, AMXC_VAR_ID_HTABLE);
    for (const auto &kv : args) {
        amxc_var_add_key(cstring_t, &notif, kv.first.c_str(), kv.second.c_str());
    }

    // amxd_object_trigger_signal returns void
    amxd_object_trigger_signal(obj, event_name.c_str(), &notif);
    amxc_var_clean(&notif);

    LOG(INFO) << "send_event: emitted " << event_name << " on " << object_path;
    return true;
}

bool AmbiorixImpl::remove_all_instances(const std::string &relative_path)
{
    AmxGuard guard;
    amxd_trans_t transaction;
    auto object = prepare_transaction(relative_path, transaction);
    if (!object) {
        LOG(ERROR) << "Couldn't find the object for: " << relative_path;
        return false;
    }

    amxd_object_for_each(instance, it, object)
    {
        auto inst = amxc_llist_it_get_data(it, amxd_object_t, it);
        amxd_trans_del_inst(&transaction, amxd_object_get_index(inst), nullptr);
    }

    if (!apply_transaction(transaction)) {
        LOG(ERROR) << "Failed to apply transaction for: " << relative_path;
        return false;
    }

    LOG(DEBUG) << "All instances removed for: " << relative_path;
    return true;
}

AmbiorixImpl::~AmbiorixImpl()
{
    AmxGuard guard;
    remove_event_loop();
    remove_signal_loop();
    for (size_t i = 0; i < m_bus_ctx_vect.size(); i++) {
        amxb_free(&m_bus_ctx_vect.at(i));
    }
}

} // namespace nbapi
} // namespace beerocks
