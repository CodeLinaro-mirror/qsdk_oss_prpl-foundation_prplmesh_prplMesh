/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef AMBIORIX_H
#define AMBIORIX_H

#include "tlvf/common/sMacAddr.h"
#include <easylogging++.h>
#include <map>
#include <string>

namespace beerocks {
namespace nbapi {

class AmbiorixTrans {
public:
    AmbiorixTrans()                      = default;
    AmbiorixTrans(const AmbiorixTrans &) = delete;
    AmbiorixTrans &operator=(const AmbiorixTrans &) = delete;
    virtual ~AmbiorixTrans()                        = default;

    /**
     * Applies queued changes. Object can not be used anymore after calling apply().
     *
     * @return true on success, false otherwise.
     */
    virtual bool apply() = 0;

    /**
     * Set functions queues set operatio but does not perform it.
     */
    virtual bool set(const char *name, int8_t value)             = 0;
    virtual bool set(const char *name, int16_t value)            = 0;
    virtual bool set(const char *name, int32_t value)            = 0;
    virtual bool set(const char *name, int64_t value)            = 0;
    virtual bool set(const char *name, uint8_t value)            = 0;
    virtual bool set(const char *name, uint16_t value)           = 0;
    virtual bool set(const char *name, uint32_t value)           = 0;
    virtual bool set(const char *name, uint64_t value)           = 0;
    virtual bool set(const char *name, float value)              = 0;
    virtual bool set(const char *name, double value)             = 0;
    virtual bool set(const char *name, bool value)               = 0;
    virtual bool set(const char *name, const std::string &value) = 0;
    virtual bool set(const char *name, sMacAddr value)           = 0;
    template <typename T> bool set(const char *name, T value)    = delete;

    bool set(const std::string &name, int8_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, int16_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, int32_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, int64_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, uint8_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, uint16_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, uint32_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, uint64_t value) { return set(name.c_str(), value); };
    bool set(const std::string &name, float value) { return set(name.c_str(), value); };
    bool set(const std::string &name, double value) { return set(name.c_str(), value); };
    bool set(const std::string &name, bool value) { return set(name.c_str(), value); };
    bool set(const std::string &name, const std::string &value)
    {
        return set(name.c_str(), value);
    };
    bool set(const std::string &name, sMacAddr value) { return set(name.c_str(), value); };
    template <typename T> bool set(const std::string &name, T value) = delete;
};

/**
 * @class Ambiorix
 * @brief Interface for AmbiorixImpl and AmbiorixDummy classes
 */
class Ambiorix {
public:
    Ambiorix(){};
    Ambiorix(const Ambiorix &) = delete;
    Ambiorix &operator=(const Ambiorix &) = delete;
    virtual ~Ambiorix()                   = 0;

    /**
     * @brief Check whether the local data model contains an object, without logging absence.
     *
     * Implementations without a local data model return false.
     */
    virtual bool has_object(const std::string &) { return false; }

    /**
     * @brief Set the value to the object variable.
     *
     * @param relative_path Path to the object in datamodel (example: "Device.WiFi.DataElements.Network").
     * @param parameter The parameter to be set (example: "ID").
     * @param value Value which need to set.
     * @return True on success and false otherwise.
     */
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const std::string &value) = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const int8_t &value)      = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const int16_t &value)     = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const int32_t &value)     = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const int64_t &value)     = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const uint8_t &value)     = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const uint16_t &value)    = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const uint32_t &value)    = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const uint64_t &value)    = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const bool &value)        = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const double &value)      = 0;
    virtual bool set(const std::string &relative_path, const std::string &parameter,
                     const sMacAddr &value)    = 0;
    /**
     * @brief Set multiple string parameters in one data model operation.
     *
     * AmbiorixImpl applies all values in one transaction. The fallback preserves
     * compatibility with implementations that only provide individual setters.
     */
    virtual bool set_strings(const std::string &relative_path,
                             const std::map<std::string, std::string> &values)
    {
        for (const auto &value : values) {
            if (!set(relative_path, value.first, value.second)) {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Reads and returns the value of the paramater from the given object.
     * 
     * @param[in] obj_path Path to the object in datamodel (example: "Device.WiFi.DataElements.Network").
     * @param[in] param_name The parameter to be read (example: "ID").
     * @param[out] param_val The value of the parameter.
     * @return True on success, false otherwise.
    */
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            int8_t *param_val)      = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            int16_t *param_val)     = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            int32_t *param_val)     = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            int64_t *param_val)     = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            uint8_t *param_val)     = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            uint16_t *param_val)    = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            uint32_t *param_val)    = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            uint64_t *param_val)    = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            double *param_val)      = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            bool *param_val)        = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            std::string *param_val) = 0;
    virtual bool read_param(const std::string &obj_path, const std::string &param_name,
                            sMacAddr *param_val)    = 0;
    /**
     * @brief Create a AmbiorixTrans object for a dm path.
     *
     * @param path path to the object in datamodel
     * @return valid AmbiorixTrans or nullptr if the path isn't found.
     */
    virtual std::unique_ptr<AmbiorixTrans> create_transaction(const std::string &path) = 0;

    /* @brief Add instance to the data model object with type list
     *
     * @param relative_path Path to the object with type list in datamodel (example: "Device.WiFi.DataElements.Network.Device").
     * @return Path to recently added object on success, empty string otherwise
     */
    virtual std::string add_instance(const std::string &relative_path) = 0;

    /**
     * @brief Remove instance from the data model object with type list
     *
     * @param relative_path Path to the object with type list in datamodel (example: "Device.WiFi.DataElements.Network.Device").
     * @param index Number of instance which should be remove.
     * @return True on success and false otherwise.
     */
    virtual bool remove_instance(const std::string &relative_path, uint32_t index) = 0;

    /**
     * @brief Get instance index by ID.
     *
     * @param specific_path Path to the object specific key (example: "Device.[ID == '%s'].").
     * @param key String which contains ID, for example it can be a MAC address.
     * @return Instance index on success and 0 otherwise.
     */
    virtual uint32_t get_instance_index(const std::string &specific_path,
                                        const std::string &key) = 0;

    /**
     * @brief Get Date and Time in the Ambiorix data model format (RFC3339): "2020-08-31T11:22:39Z".
     *
     * @return String with date and time in the Ambiorix data model format.
     */
    virtual std::string get_datamodel_time_format() = 0;

    /**
     * @brief Remove all instances from the data model object which name starts with given relative path
     *
     * @param relative_path Path to the object with type list in datamodel (example: "Device.WiFi.DataElements.Network.Device").
     * @return True on success and false otherwise.
     */
    virtual bool remove_all_instances(const std::string &relative_path) = 0;

    /**
     * @brief Instantiate optional sub-object.
     *
     * The subobject must be defined as a mib in the odl file. The name of the mib must be the same as
     * the name of the subobject, and it must contain only a single object definition.
     *
     * @param path_to_obj path to the object in datamodel (example: "Device.WiFi.DataElements.Network").
     * @param subobject_name name of optional subobject to instantiate (example: "HTCapabilities").
     * @return true if subobject successfully added, false otherwise
     */
    virtual bool add_optional_subobject(const std::string &path_to_obj,
                                        const std::string &subobject_name) = 0;

    /**
     * @brief Remove optional sub-object.
     *
     * The subobject must be defined as a mib in the odl file. The name of the mib must be the same as
     * the name of the subobject, and it must contain only a single object definition.
     *
     * @param path_to_obj path to the object in datamodel (example: "Device.WiFi.DataElements.Network").
     * @param subobject_name name of optional subobject to be removed (example: "HTCapabilities").
     * @return true if subobject successfully removed, false otherwise
     */
    virtual bool remove_optional_subobject(const std::string &path_to_obj,
                                           const std::string &subobject_name) = 0;

    /**
     * @brief Set current data and time in RFC 3339 format.
     *
     * @param path_to_object Path to NBAPI object which has parameter object.
     * @param param parameter name which is TimeStamp as default.
     * @return True if date and time successfully set, false otherwise.
     */
    virtual bool set_current_time(const std::string &path_to_object,
                                  const std::string &param = "TimeStamp") = 0;
    /**
     * @brief Set field 'TimeStamp'  in RFC 3339 format.
     *
     * @param path_to_object Path to NBAPI object which has parameter object 'TimeStamp'
     * @param param time_stamp specific time_stamp, by default, it will use the actual time.
     * @return True if date and time successfully set, false otherwise.
     */
    virtual bool set_time(const std::string &path_to_object, const std::string &time_stamp) = 0;

    /**
     * @brief Trigger a custom Ambiorix/USP event on an object.
     *
     * @param object_path Path to NBAPI object (e.g. Device.WiFi.DataElements.Network.Device.{i}.).
     * @param event_name Event name (e.g. "ExchangeTerminated!").
     * @param args Event argument name/value pairs (e.g. ResultCode -> Exchange_Terminated).
     * @return True if the event was triggered successfully, false otherwise.
     */
    virtual bool send_event(const std::string &object_path, const std::string &event_name,
                            const std::map<std::string, std::string> &args) = 0;
};

inline Ambiorix::~Ambiorix() {}

} // namespace nbapi
} // namespace beerocks

#endif
