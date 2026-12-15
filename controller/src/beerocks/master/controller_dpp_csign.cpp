/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "controller_dpp_csign.h"

#include "db/db.h"
#include "dpp/dpp_internal.h"

#include <bcl/beerocks_ini_document.h>
#include <bcl/beerocks_os_utils.h>
#include <bcl/beerocks_secure_file.h>
#include <mapf/common/secure_clear.h>
#include <openssl/obj_mac.h>

#include <sys/stat.h>
#include <utility>

namespace son {
namespace controller_dpp {

namespace {

const std::string k_dpp_controller_keys_section = "dpp_controller_keys";
const std::string k_dpp_csign_key               = "csign_key";

/**
 * @brief Set csign_key in [dpp_controller_keys] and keep all other lines.
 *
 * A missing section is added at the end, after a blank line.
 *
 * @param[in] content Current store file content.
 * @param[in] has_section true if content already has [dpp_controller_keys].
 * @param[in] key_hex C-sign private key as hex.
 * @return Updated store file content.
 */
std::string with_csign_key(std::string content, bool has_section, const std::string &key_hex)
{
    if (!has_section && !content.empty()) {
        if (content.back() != '\n') {
            content += '\n';
        }
        content += '\n';
    }
    beerocks::IniDocument doc;
    doc.parse(content);
    mapf::crypto::secure_clear(content);
    doc.set(k_dpp_controller_keys_section, k_dpp_csign_key, key_hex);
    return doc.serialize();
}

} // namespace

bool load_dpp_configurator_csign_key(const db &database, DppKeyPtr &out, std::string &error)
{
    out.reset(nullptr);
    error.clear();

    std::string key_hex;
    mapf::crypto::SecureClearGuard<std::string> key_hex_guard(key_hex);
    if (!database.get_dpp_configurator_csign_key_hex(key_hex)) {
        // Fall back to reading the keystore file directly (same layout as startup load).
        beerocks::IniDocument doc;
        if (!db::read_dpp_store(doc)) {
            error = "Failed reading DPP keystore";
            return false;
        }
        if (!doc.has_section(k_dpp_controller_keys_section)) {
            error = "Missing [dpp_controller_keys] in DPP keystore";
            return false;
        }
        if (!doc.get(k_dpp_controller_keys_section, k_dpp_csign_key, key_hex) || key_hex.empty()) {
            error = "Missing csign_key in DPP keystore";
            return false;
        }
    }

    if (!parse_ec_private_key_hex(key_hex, out)) {
        error = "Invalid C-sign private key (expected EC private key DER hex)";
        return false;
    }

    return true;
}

bool generate_dpp_configurator_csign_key(bool &generated, std::string &error)
{
    generated = false;
    error.clear();

    const auto &path = db::get_dpp_store_path();
    if (path.empty()) {
        error = "DPP keystore path not set";
        return false;
    }
    std::string content;
    // Holds the whole keystore (C-sign and pp keys): wiped on every return path.
    mapf::crypto::SecureClearGuard<std::string> content_guard(content);
    // A missing keystore reads as empty and is created below.
    if (beerocks::os_utils::file_exists(path) && !db::read_dpp_store_file(path, content)) {
        error = "cannot read DPP keystore " + path;
        return false;
    }

    bool has_section = false;
    {
        beerocks::IniDocument doc;
        doc.parse(content);
        std::string existing;
        const bool has_key =
            doc.get(k_dpp_controller_keys_section, k_dpp_csign_key, existing) && !existing.empty();
        mapf::crypto::secure_clear(existing);
        if (has_key) {
            return true;
        }
        has_section = doc.has_section(k_dpp_controller_keys_section);
    }

    DppKeyPtr key;
    DppKeyPtr decoded;
    std::string key_hex;
    mapf::crypto::SecureClearGuard<std::string> key_hex_guard(key_hex);
    if (!generate_ec_key(NID_X9_62_prime256v1, key) ||
        !encode_ec_private_key_hex(key.get(), key_hex) ||
        !parse_ec_private_key_hex(key_hex, decoded)) {
        error = "P-256 C-sign key generation failed";
        return false;
    }

    // Unlike SecureFile::write(), never create a missing parent directory.
    const auto slash = path.find_last_of('/');
    struct stat dir_st;
    if (slash != std::string::npos && slash > 0 &&
        (stat(path.substr(0, slash).c_str(), &dir_st) != 0 || !S_ISDIR(dir_st.st_mode))) {
        error = "failed writing " + path + ": missing directory " + path.substr(0, slash);
        return false;
    }

    // All other lines are kept as they are.
    std::string updated = with_csign_key(std::move(content), has_section, key_hex);
    std::string write_error;
    const bool written = beerocks::SecureFile(path).write(updated, write_error);
    mapf::crypto::secure_clear(updated);
    if (!written) {
        error = "failed writing " + path + ": " + write_error;
        return false;
    }

    beerocks::IniDocument stored;
    std::string stored_hex;
    const bool matches = db::read_dpp_store(stored) &&
                         stored.get(k_dpp_controller_keys_section, k_dpp_csign_key, stored_hex) &&
                         stored_hex == key_hex;
    mapf::crypto::secure_clear(stored_hex);
    if (!matches) {
        error = "csign_key read back from " + path + " does not match the generated key";
        return false;
    }

    generated = true;
    return true;
}

} // namespace controller_dpp
} // namespace son
