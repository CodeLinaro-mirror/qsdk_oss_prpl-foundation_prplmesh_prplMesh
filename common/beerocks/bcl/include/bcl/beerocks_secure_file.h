/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _BEEROCKS_SECURE_FILE_H_
#define _BEEROCKS_SECURE_FILE_H_

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string>

namespace beerocks {

/**
 * @brief Overwrite a string that holds a secret with zeros, then clear it.
 *
 * The whole capacity is overwritten through a volatile pointer so the compiler
 * cannot drop the writes.
 *
 * @param[in,out] secret String to wipe; empty on return.
 */
void secure_wipe(std::string &secret);

/**
 * @brief Owner-only file that holds secrets, such as a DPP key store.
 *
 * read() refuses symlinks and non-regular files and has a size limit.
 * write() is atomic: the content goes to "<path>.tmp" (mode 0600, never a
 * followed symlink), is fsync'ed and renamed over the path, and then the
 * directory is fsync'ed. The temp file is removed if a step fails.
 *
 * The object holds only the path. The caller owns the content and wipes it.
 */
class SecureFile {
public:
    /** @brief Default size limit for read(). */
    static constexpr size_t k_default_max_size = 64 * 1024;

    /** @brief Result of read(). */
    enum class eReadResult : uint8_t {
        OK,        ///< content holds the whole file
        NOT_FOUND, ///< the file does not exist
        TOO_LARGE, ///< the file is larger than the limit; content is empty
        FAILED,    ///< I/O error, symlink or not a regular file; see error
    };

    /**
     * @brief Create a handle for a file. Nothing is opened or created yet.
     *
     * @param[in] path File path.
     * @param[in] max_size Largest file that read() accepts.
     */
    explicit SecureFile(std::string path, size_t max_size = k_default_max_size);

    /**
     * @brief Get the file path.
     *
     * @return The file path.
     */
    const std::string &path() const { return m_path; }

    /**
     * @brief Read the whole file.
     *
     * A file that the group or others can access is tightened to 0600, and
     * warning says so.
     *
     * @param[out] content File content; wiped and empty unless OK.
     * @param[out] error Reason for FAILED; empty otherwise.
     * @param[out] warning Non-fatal note (permission fix); empty otherwise.
     * @return Read result.
     */
    eReadResult read(std::string &content, std::string &error, std::string &warning) const;

    /**
     * @brief Atomically replace the file with content.
     *
     * A missing parent directory is created (0755); its own parent must exist.
     *
     * @param[in] content New file content.
     * @param[out] error Reason for the failure; set only on failure.
     * @return true on success, false otherwise.
     */
    bool write(const std::string &content, std::string &error) const;

    /**
     * @brief Delete the file. A missing file is not an error.
     *
     * @param[out] error Reason for the failure; set only on failure.
     * @return true on success, false otherwise.
     */
    bool remove(std::string &error) const;

private:
    std::string m_path; ///< File path
    size_t m_max_size;  ///< Largest file that read() accepts, in bytes
};

/**
 * @brief Get the name of a read result, for logs.
 *
 * @param[in] result Read result.
 * @return Name of the read result, or "UNKNOWN" for an unknown value.
 */
const char *to_string(SecureFile::eReadResult result);

} // namespace beerocks

#endif // _BEEROCKS_SECURE_FILE_H_
