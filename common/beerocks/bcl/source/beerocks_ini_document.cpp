/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_ini_document.h>

#include <bcl/beerocks_string_utils.h>
#include <mapf/common/secure_clear.h>

#include <utility>

namespace beerocks {

using mapf::crypto::secure_clear;

IniDocument::~IniDocument() { clear(); }

IniDocument::IniDocument(IniDocument &&other) noexcept : m_lines(std::move(other.m_lines))
{
    other.m_lines.clear();
}

IniDocument &IniDocument::operator=(IniDocument &&other) noexcept
{
    if (this != &other) {
        clear();
        m_lines = std::move(other.m_lines);
        other.m_lines.clear();
    }
    return *this;
}

void IniDocument::parse(const std::string &text)
{
    clear();
    std::string section;
    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        Line line;
        line.raw = text.substr(start, end - start);
        start    = end + 1;
        if (!line.raw.empty() && line.raw.back() == '\r') {
            line.raw.pop_back();
        }

        std::string trimmed = string_utils::trimmed_substr(line.raw);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
            line.type = eLineType::OTHER;
        } else if (trimmed.front() == '[' && trimmed.back() == ']') {
            section      = string_utils::trimmed_substr(trimmed.substr(1, trimmed.size() - 2));
            line.type    = eLineType::SECTION;
            line.section = section;
        } else {
            const auto eq = trimmed.find('=');
            if (eq != std::string::npos && eq > 0) {
                line.type         = eLineType::ENTRY;
                line.section      = section;
                line.key          = string_utils::trimmed_substr(trimmed.substr(0, eq));
                std::string value = trimmed.substr(eq + 1);
                line.value        = string_utils::trimmed_substr(value);
                secure_clear(value);
            }
        }
        secure_clear(trimmed);
        m_lines.push_back(std::move(line));
    }
}

bool IniDocument::get(const std::string &section, const std::string &key, std::string &value) const
{
    for (const auto &line : m_lines) {
        if (line.type == eLineType::ENTRY && line.section == section && line.key == key) {
            value = line.value;
            return true;
        }
    }
    return false;
}

bool IniDocument::has_section(const std::string &section) const
{
    for (const auto &line : m_lines) {
        if (line.type == eLineType::SECTION && line.section == section) {
            return true;
        }
    }
    return false;
}

void IniDocument::set(const std::string &section, const std::string &key, const std::string &value)
{
    // One past the last SECTION/ENTRY line of the section; 0 means the section is absent.
    size_t insert_at = 0;
    for (size_t i = 0; i < m_lines.size(); ++i) {
        auto &line = m_lines[i];
        if (line.type == eLineType::OTHER || line.section != section) {
            continue;
        }
        if (line.type == eLineType::ENTRY && line.key == key) {
            secure_clear(line.value);
            line.value    = value;
            line.modified = true;
            return;
        }
        insert_at = i + 1;
    }

    Line entry;
    entry.type     = eLineType::ENTRY;
    entry.section  = section;
    entry.key      = key;
    entry.value    = value;
    entry.modified = true;

    if (insert_at == 0 && !section.empty()) {
        Line header;
        header.type    = eLineType::SECTION;
        header.section = section;
        header.raw     = "[" + section + "]";
        m_lines.push_back(std::move(header));
        insert_at = m_lines.size();
    }
    // A first key of section "" goes to the top, before any section header.
    m_lines.insert(m_lines.begin() + insert_at, std::move(entry));
}

bool IniDocument::erase(const std::string &section, const std::string &key)
{
    bool removed = false;
    for (auto it = m_lines.begin(); it != m_lines.end();) {
        if (it->type == eLineType::ENTRY && it->section == section && it->key == key) {
            secure_clear(it->value);
            secure_clear(it->raw);
            it      = m_lines.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    return removed;
}

std::string IniDocument::serialize() const
{
    std::string out;
    for (const auto &line : m_lines) {
        if (line.modified) {
            // append() avoids temporaries holding copies of the value.
            out.append(line.key).append(1, '=').append(line.value);
        } else {
            out += line.raw;
        }
        out += '\n';
    }
    return out;
}

void IniDocument::clear()
{
    for (auto &line : m_lines) {
        secure_clear(line.value);
        secure_clear(line.raw);
    }
    m_lines.clear();
}

} // namespace beerocks
