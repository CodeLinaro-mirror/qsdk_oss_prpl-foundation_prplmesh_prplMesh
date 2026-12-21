/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "dpp_enrollee_keystore.h"

#include <bcl/beerocks_ini_document.h>
#include <bcl/beerocks_string_utils.h>
#include <mapf/common/dpp_uri.h>
#include <mapf/common/utils.h>

#include <utility>

namespace beerocks {
namespace dpp_enrollee {

namespace {

constexpr char k_store_file[] = "share/prplmesh_dpp_enrollee_keystore";
constexpr char k_section[]    = "dpp_enrollee_keys";
constexpr char k_key_name[]   = "bootstrap_key";

using mapf::crypto::EcCurve;
using mapf::crypto::EcKey;
using mapf::crypto::secure_clear;

} // namespace

const char *to_string(eKeyStoreResult result)
{
    switch (result) {
    case eKeyStoreResult::LOADED:
        return "LOADED";
    case eKeyStoreResult::CREATED:
        return "CREATED";
    case eKeyStoreResult::REPLACED_CORRUPT:
        return "REPLACED_CORRUPT";
    case eKeyStoreResult::READ_ERROR:
        return "READ_ERROR";
    case eKeyStoreResult::WRITE_ERROR:
        return "WRITE_ERROR";
    case eKeyStoreResult::INVALID_PATH:
        return "INVALID_PATH";
    }
    return "UNKNOWN";
}

bool is_success(eKeyStoreResult result)
{
    return result == eKeyStoreResult::LOADED || result == eKeyStoreResult::CREATED ||
           result == eKeyStoreResult::REPLACED_CORRUPT;
}

std::string build_store_content(const std::string &private_key_hex)
{
    IniDocument doc;
    doc.set(k_section, k_key_name, private_key_hex);
    return doc.serialize(); // the document wipes its copy of the key
}

bool parse_store_content(const std::string &content, std::string &private_key_hex)
{
    IniDocument doc;
    doc.parse(content);
    if (!doc.get(k_section, k_key_name, private_key_hex)) {
        secure_clear(private_key_hex);
        return false;
    }
    return !private_key_hex.empty();
}

std::string DppEnrolleeKeyStore::default_path()
{
    const auto install_path = mapf::utils::get_install_path();
    if (install_path.empty()) {
        return std::string();
    }
    return install_path + k_store_file;
}

DppEnrolleeKeyStore::DppEnrolleeKeyStore(std::string path) : m_path(std::move(path)), m_file(m_path)
{
}

void DppEnrolleeKeyStore::clear()
{
    m_key = EcKey(); // EVP_PKEY_free clears the private scalar
    m_public_key_der.clear();
    m_pkhash_hex.clear();
}

bool DppEnrolleeKeyStore::use_key(EcKey key)
{
    std::vector<uint8_t> der;
    std::vector<uint8_t> hash;
    // TODO: support P-384 and higher bootstrapping keys; only P-256 for now.
    if (!key || key.curve() != EcCurve::P256 || !key.has_private_key() ||
        !key.public_der(EcKey::PointFormat::Compressed, der) || !key.public_key_hash(hash)) {
        return false;
    }
    m_pkhash_hex     = string_utils::bytes_to_hex_string(hash.data(), hash.size());
    m_public_key_der = std::move(der);
    m_key            = std::move(key);
    return true;
}

eKeyStoreResult DppEnrolleeKeyStore::load_or_create(std::string &message)
{
    message.clear();
    if (m_key) {
        return eKeyStoreResult::LOADED;
    }
    if (m_path.empty()) {
        message = "no DPP enrollee key store path (install path unknown); no /tmp fallback";
        return eKeyStoreResult::INVALID_PATH;
    }

    std::string content;
    std::string warning;
    const auto read_result = m_file.read(content, message, warning);
    if (read_result == SecureFile::eReadResult::FAILED) {
        return eKeyStoreResult::READ_ERROR; // keep the file; retry on a later pass
    }
    // TOO_LARGE is invalid content: it is replaced like any other corrupt store.
    const bool existed = read_result != SecureFile::eReadResult::NOT_FOUND;
    if (read_result == SecureFile::eReadResult::OK) {
        std::string hex;
        EcKey key;
        const bool ok = parse_store_content(content, hex) &&
                        EcKey::from_private_hex(EcCurve::P256, hex, key) && use_key(std::move(key));
        secure_clear(hex);
        secure_clear(content);
        if (ok) {
            message = std::move(warning);
            return eKeyStoreResult::LOADED;
        }
    }
    return create_and_store(existed, message);
}

eKeyStoreResult DppEnrolleeKeyStore::create_and_store(bool replacing, std::string &message)
{
    EcKey key;
    std::string hex;
    // TODO: support P-384 and higher bootstrapping keys; only P-256 for now.
    if (!EcKey::generate(EcCurve::P256, key) || !key.private_hex(hex)) {
        secure_clear(hex);
        message = "cannot generate a P-256 key";
        return eKeyStoreResult::WRITE_ERROR;
    }
    message.clear();
    std::string new_content = build_store_content(hex);
    bool stored             = m_file.write(new_content, message);
    secure_clear(new_content);
    if (stored) {
        std::string back;
        std::string back_hex;
        std::string back_warning;
        stored = m_file.read(back, message, back_warning) == SecureFile::eReadResult::OK &&
                 parse_store_content(back, back_hex) && back_hex == hex;
        secure_clear(back);
        secure_clear(back_hex);
        if (!stored && message.empty()) {
            message = "read-back of " + m_path + " does not match the written key";
        }
    }
    secure_clear(hex);
    if (!stored || !use_key(std::move(key))) {
        if (message.empty()) {
            message = "cannot use the new key";
        }
        return eKeyStoreResult::WRITE_ERROR;
    }
    if (replacing) {
        message = "invalid key store " + m_path +
                  " was replaced; reprovision this agent's DPP URI on the Controller";
        return eKeyStoreResult::REPLACED_CORRUPT;
    }
    message.clear();
    return eKeyStoreResult::CREATED;
}

bool DppEnrolleeKeyStore::get_private_key_hex(std::string &out) const
{
    out.clear();
    return m_key && m_key.private_hex(out);
}

bool DppEnrolleeKeyStore::matches(const std::string &uri) const
{
    if (!m_key) {
        return false;
    }
    mapf::dpp::BootstrapUri parsed;
    std::string error;
    return mapf::dpp::BootstrapUri::parse(uri, parsed, error) && parsed.matches(m_key);
}

std::string DppEnrolleeKeyStore::bootstrap_uri() const
{
    mapf::dpp::BootstrapUri uri;
    if (!m_key || !uri.set_public_key(m_key)) {
        return std::string();
    }
    uri.set_version(2);
    return uri.to_string();
}

} // namespace dpp_enrollee
} // namespace beerocks
