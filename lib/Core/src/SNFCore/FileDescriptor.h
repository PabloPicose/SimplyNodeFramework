/**
 * @file FileDescriptor.h
 * @brief Owning wrapper of a POSIX file descriptor.
 */

#pragma once

#include <sys/types.h>

#include <cstddef>

namespace snf {

/**
 * @brief Closes its descriptor on destruction and retries calls interrupted by a signal.
 *
 * Move-only. Not a Node: it has no thread affinity and no event loop.
 */
class FileDescriptor
{
public:
    FileDescriptor() noexcept = default;

    /** @brief Takes ownership of @p fd. A negative value means no descriptor. */
    explicit FileDescriptor(int fd) noexcept : m_fd(fd) {}

    ~FileDescriptor() { reset(); }

    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;

    FileDescriptor(FileDescriptor&& other) noexcept : m_fd(other.release()) {}

    FileDescriptor& operator=(FileDescriptor&& other) noexcept
    {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }

    /**
     * @brief open(2) with `O_CLOEXEC`, so that child processes do not inherit the file.
     * @return An invalid descriptor on failure, with `errno` set.
     */
    static FileDescriptor open(const char* path, int flags, mode_t mode = 0666) noexcept;

    int get() const noexcept { return m_fd; }

    bool isValid() const noexcept { return m_fd >= 0; }

    /** @brief Gives up ownership and returns the descriptor. */
    int release() noexcept
    {
        const int fd = m_fd;
        m_fd = -1;
        return fd;
    }

    /** @brief Closes the current descriptor, if any, and takes ownership of @p fd. */
    void reset(int fd = -1) noexcept;

    /** @brief Like read(2), retrying on `EINTR`. */
    ssize_t read(void* buffer, std::size_t size) const noexcept;

    /** @brief Writes all of @p data. False on failure, with `errno` set. */
    bool writeAll(const void* data, std::size_t size) const noexcept;

    /** @brief Sets or clears `O_NONBLOCK` on any descriptor. */
    static bool setBlocking(int fd, bool blocking) noexcept;

private:
    int m_fd = -1;
};

}  // namespace snf
