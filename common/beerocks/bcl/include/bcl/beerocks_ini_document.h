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
 * belong to the section "". Values may hold secrets: the values and the raw
 * line texts are wiped on clear(), on destruction and on move assignment.
 */
class IniDocument {
public:
    /** @brief Create an empty document. */
    IniDocument() = default;

    /** @brief Wipe all lines, as clear() does. */
    ~IniDocument();

    IniDocument(const IniDocument &) = delete;
    IniDocument &operator=(const IniDocument &) = delete;

    /**
     * @brief Take over the lines of another document.
     *
     * @param[in,out] other Document to move from. Empty afterwards.
     */
    IniDocument(IniDocument &&other) noexcept;

    /**
     * @brief Wipe this document, then take over the lines of another one.
     *
     * @param[in,out] other Document to move from. Empty afterwards.
     * @return This document.
     */
    IniDocument &operator=(IniDocument &&other) noexcept;

    /**
     * @brief Replace the document with the parsed text.
     *
     * Parsing never fails: lines that are not '[section]' or 'key=value'
     * are kept as they are. A trailing carriage return on each line is dropped.
     *
     * @param[in] text INI text. The caller owns it and wipes it.
     */
    void parse(const std::string &text);

    /**
     * @brief Look up the first key in section.
     *
     * @param[in] section Section name. "" for keys before the first section.
     * @param[in] key Key name.
     * @param[out] value Trimmed value; unchanged if not found.
     * @return true if found.
     */
    bool get(const std::string &section, const std::string &key, std::string &value) const;

    /** @return true if the document has a '[section]' header for section. */
    bool has_section(const std::string &section) const;

    /**
     * @brief Set key in section.
     *
     * Updates the first match, else adds the key at the end of the section,
     * else appends the section with the key.
     *
     * @param[in] section Section name. "" for keys before the first section.
     * @param[in] key Key name.
     * @param[in] value New value. The old value is wiped.
     */
    void set(const std::string &section, const std::string &key, const std::string &value);

    /**
     * @brief Remove every occurrence of key in section. Removed lines are wiped.
     *
     * @param[in] section Section name. "" for keys before the first section.
     * @param[in] key Key name.
     * @return true if any was removed, false otherwise.
     */
    bool erase(const std::string &section, const std::string &key);

    /**
     * @brief Write the document back as text.
     *
     * Unchanged lines are written as read. Lines changed by set() are written
     * as 'key=value'.
     *
     * @return The document text; every line ends with '\n'. It may hold
     * secrets, so the caller wipes it.
     */
    std::string serialize() const;

    /** @brief Wipe and remove all lines. */
    void clear();

    /**
     * @brief Check whether the document is empty.
     *
     * @return true if the document has no lines, false otherwise.
     */
    bool empty() const { return m_lines.empty(); }

private:
    /** @brief Kind of a parsed line. */
    enum class eLineType {
        OTHER,   ///< Comment, blank line or text that is not understood
        SECTION, ///< '[section]' header
        ENTRY    ///< 'key=value' entry
    };

    /** @brief One line of the document. */
    struct Line {
        eLineType type = eLineType::OTHER; ///< Kind of line
        std::string section;               ///< Section of an ENTRY, name of a SECTION
        std::string key;                   ///< Trimmed key of an ENTRY
        std::string value;                 ///< Trimmed value of an ENTRY
        std::string raw;                   ///< Line as read, CR stripped; empty for new entries
        bool modified = false;             ///< true if set() changed or added the line
    };

    std::vector<Line> m_lines; ///< Lines in file order
};

} // namespace beerocks

#endif // _BEEROCKS_INI_DOCUMENT_H_
