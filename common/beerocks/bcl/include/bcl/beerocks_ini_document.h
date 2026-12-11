/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BEEROCKS_INI_DOCUMENT_H_
#define _BEEROCKS_INI_DOCUMENT_H_

#include <ostream>
#include <string>
#include <vector>

namespace beerocks {

/**
 * @brief Small INI document that edits a file without losing its other content.
 *
 * Lines it does not understand (comments, blank lines, garbage) are kept
 * verbatim and written back by serialize(). Keys before the first section
 * belong to the section "". Values may hold secrets: all strings are wiped
 * on clear(), on destruction and on move assignment.
 */
class IniDocument {
public:
    IniDocument() = default;
    ~IniDocument();
    IniDocument(const IniDocument &) = delete;
    IniDocument &operator=(const IniDocument &) = delete;
    IniDocument(IniDocument &&other) noexcept;
    IniDocument &operator=(IniDocument &&other) noexcept;

    /**
     * @brief Replace the document with the parsed text.
     *
     * Parsing never fails: lines that are not '[section]' or 'key=value'
     * are kept as they are. A trailing '\r' on each line is dropped.
     */
    void parse(const std::string &text);

    /**
     * @brief Look up the first key in section.
     *
     * @param[out] value Trimmed value; unchanged if not found.
     * @return true if found.
     */
    bool get(const std::string &section, const std::string &key, std::string &value) const;

    /**
     * @brief Set key in section.
     *
     * Updates the first match, else adds the key at the end of the section,
     * else appends the section with the key.
     */
    void set(const std::string &section, const std::string &key, const std::string &value);

    /** @brief Remove every occurrence of key in section. @return true if any was removed. */
    bool erase(const std::string &section, const std::string &key);

    /** @return The document text; every line ends with '\n'. */
    std::string serialize() const;

    /** @brief Wipe and remove all lines. */
    void clear();

    /** @return true if the document has no lines. */
    bool empty() const { return m_lines.empty(); }

private:
    enum class eLineType { OTHER, SECTION, ENTRY };

    struct Line {
        eLineType type = eLineType::OTHER;
        std::string section;
        std::string key;
        std::string value;
        std::string raw;
        bool modified = false;
    };

    std::vector<Line> m_lines;
};

} // namespace beerocks

#endif // _BEEROCKS_INI_DOCUMENT_H_
