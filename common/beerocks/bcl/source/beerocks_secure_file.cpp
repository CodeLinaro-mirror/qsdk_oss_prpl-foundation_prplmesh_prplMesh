/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bcl/beerocks_secure_file.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <utility>

namespace beerocks {

namespace {

/** @brief File mode 0600: read and write for the owner only. */
constexpr mode_t k_owner_only = S_IRUSR | S_IWUSR;

/**
 * @brief Overwrite a buffer with zeros through a volatile pointer.
 *
 * @param[out] data Buffer to wipe.
 * @param[in] size Size of data in bytes.
 */
void secure_zero(void *data, size_t size)
{
    auto *bytes = static_cast<volatile unsigned char *>(data);
    while (size-- > 0) {
        *bytes++ = 0;
    }
}

/**
 * @brief Build an error message from an errno value.
 *
 * @param[in] what Action that failed, e.g. "cannot open".
 * @param[in] path Path the action was on.
 * @param[in] err errno value.
 * @return "<what> <path>: <strerror(err)>".
 */
std::string errno_text(const std::string &what, const std::string &path, int err)
{
    return what + " " + path + ": " + std::strerror(err);
}

/** @brief Owns a file descriptor and closes it when it goes out of scope. */
class FdGuard {
public:
    /**
     * @brief Take ownership of a file descriptor.
     *
     * @param[in] fd File descriptor. Negative for none.
     */
    explicit FdGuard(int fd) : m_fd(fd) {}

    /** @brief Close the file descriptor if it is still open. */
    ~FdGuard() { close_now(); }
    FdGuard(const FdGuard &) = delete;
    FdGuard &operator=(const FdGuard &) = delete;

    /**
     * @brief Get the file descriptor without giving up ownership.
     *
     * @return The file descriptor, or a negative value when there is none.
     */
    int get() const { return m_fd; }

    /**
     * @brief Check whether the guard holds a file descriptor.
     *
     * @return true if it holds one, false otherwise.
     */
    bool valid() const { return m_fd >= 0; }

    /**
     * @brief Close the file descriptor now.
     *
     * @return true if it was closed or there was none, false if close() failed
     * (matters after a write).
     */
    bool close_now()
    {
        const int fd = m_fd;
        m_fd         = -1;
        return fd < 0 || ::close(fd) == 0;
    }

private:
    int m_fd; ///< Owned file descriptor, negative when there is none
};

/**
 * @brief Get the directory part of a path.
 *
 * @param[in] path File path.
 * @return Directory part of path with a trailing '/', or "./" if there is none.
 */
std::string parent_dir(const std::string &path)
{
    const auto slash = path.rfind('/');
    return (slash == std::string::npos) ? std::string("./") : path.substr(0, slash + 1);
}

/**
 * @brief Create a directory (one level, 0755) if it is missing.
 *
 * @param[in] dir Directory path. Its parent must exist.
 * @param[out] error Reason for the failure; set only on failure.
 * @return true if dir exists or was created, false otherwise.
 */
bool ensure_dir(const std::string &dir, std::string &error)
{
    struct stat st = {};
    if (stat(dir.c_str(), &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            error = dir + " is not a directory";
            return false;
        }
        return true;
    }
    if (errno != ENOENT || mkdir(dir.c_str(), 0755) != 0) {
        error = errno_text("cannot use directory", dir, errno);
        return false;
    }
    return true;
}

/**
 * @brief Write all of content to fd, retrying on EINTR and short writes.
 *
 * @param[in] fd File descriptor open for writing.
 * @param[in] content Data to write.
 * @return true if everything was written, false otherwise.
 */
bool write_all(int fd, const std::string &content)
{
    size_t done = 0;
    while (done < content.size()) {
        const ssize_t n = ::write(fd, content.data() + done, content.size() - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

} // namespace

constexpr size_t SecureFile::k_default_max_size;

void secure_wipe(std::string &secret)
{
    // Overwrite the spare capacity too: an earlier, longer secret may still be there.
    secret.resize(secret.capacity());
    if (!secret.empty()) {
        secure_zero(&secret[0], secret.size());
    }
    secret.clear();
}

SecureFile::SecureFile(std::string path, size_t max_size)
    : m_path(std::move(path)), m_max_size(max_size)
{
}

SecureFile::eReadResult SecureFile::read(std::string &content, std::string &error,
                                         std::string &warning) const
{
    secure_wipe(content);
    error.clear();
    warning.clear();

    FdGuard fd(open(m_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (!fd.valid()) {
        const int err = errno;
        if (err == ENOENT) {
            return eReadResult::NOT_FOUND;
        }
        error = errno_text("cannot open", m_path, err);
        return eReadResult::FAILED;
    }
    struct stat st = {};
    if (fstat(fd.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
        error = m_path + " is not a readable regular file";
        return eReadResult::FAILED;
    }
    if ((st.st_mode & (S_IRWXG | S_IRWXO)) != 0) {
        if (fchmod(fd.get(), k_owner_only) != 0) {
            error = errno_text("cannot set 0600 on", m_path, errno);
            return eReadResult::FAILED;
        }
        warning = "tightened permissions of " + m_path + " to 0600";
    }

    // Reserve once so append() does not leave copies of the secret in freed buffers.
    content.reserve(std::min(static_cast<size_t>(st.st_size), m_max_size) + 1);

    char buf[512];
    auto result = eReadResult::OK;
    while (true) {
        const ssize_t n = ::read(fd.get(), buf, sizeof(buf));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0) {
            error  = errno_text("cannot read", m_path, errno);
            result = eReadResult::FAILED;
            break;
        }
        if (n == 0) {
            break;
        }
        if (content.size() + static_cast<size_t>(n) > m_max_size) {
            result = eReadResult::TOO_LARGE;
            break;
        }
        content.append(buf, static_cast<size_t>(n));
    }
    secure_zero(buf, sizeof(buf));
    if (result != eReadResult::OK) {
        secure_wipe(content);
    }
    return result;
}

bool SecureFile::write(const std::string &content, std::string &error) const
{
    const std::string dir = parent_dir(m_path);
    if (!ensure_dir(dir, error)) {
        return false;
    }

    const std::string tmp_path = m_path + ".tmp";
    FdGuard fd(open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW,
                    k_owner_only));
    if (!fd.valid()) {
        error = errno_text("cannot create", tmp_path, errno);
        return false;
    }
    // fchmod: O_CREAT does not change the mode of a file left over from an earlier run.
    bool ok = fchmod(fd.get(), k_owner_only) == 0;
    ok      = ok && write_all(fd.get(), content);
    ok      = ok && fsync(fd.get()) == 0;
    // Keep the errno of the failed step; close_now() may overwrite it.
    const int step_err = errno;
    const bool closed  = fd.close_now();
    if (!ok || !closed) {
        error = errno_text("cannot write", tmp_path, ok ? errno : step_err);
        unlink(tmp_path.c_str());
        return false;
    }
    if (std::rename(tmp_path.c_str(), m_path.c_str()) != 0) {
        error = errno_text("cannot rename to", m_path, errno);
        unlink(tmp_path.c_str());
        return false;
    }

    FdGuard dir_fd(open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (!dir_fd.valid()) {
        error = errno_text("cannot open directory", dir, errno);
        return false;
    }
    if (fsync(dir_fd.get()) != 0) {
        error = errno_text("cannot sync directory", dir, errno);
        return false;
    }
    return true;
}

bool SecureFile::remove(std::string &error) const
{
    if (unlink(m_path.c_str()) != 0 && errno != ENOENT) {
        error = errno_text("cannot remove", m_path, errno);
        return false;
    }
    return true;
}

const char *to_string(SecureFile::eReadResult result)
{
    switch (result) {
    case SecureFile::eReadResult::OK:
        return "OK";
    case SecureFile::eReadResult::NOT_FOUND:
        return "NOT_FOUND";
    case SecureFile::eReadResult::TOO_LARGE:
        return "TOO_LARGE";
    case SecureFile::eReadResult::FAILED:
        return "FAILED";
    }
    return "UNKNOWN";
}

} // namespace beerocks

