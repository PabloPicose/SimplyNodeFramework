#include "SNFCore/FileDescriptor.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>

namespace snf {

FileDescriptor FileDescriptor::open(const char* path, int flags, mode_t mode) noexcept
{
    int fd = -1;
    do {
        fd = ::open(path, flags | O_CLOEXEC, mode);
    } while (fd < 0 && errno == EINTR);
    return FileDescriptor(fd);
}

void FileDescriptor::reset(int fd) noexcept
{
    // close() is not retried: the descriptor is released even when it fails.
    if (m_fd >= 0 && m_fd != fd) {
        ::close(m_fd);
    }
    m_fd = fd;
}

ssize_t FileDescriptor::read(void* buffer, std::size_t size) const noexcept
{
    ssize_t result = 0;
    do {
        result = ::read(m_fd, buffer, size);
    } while (result < 0 && errno == EINTR);
    return result;
}

bool FileDescriptor::writeAll(const void* data, std::size_t size) const noexcept
{
    const auto* bytes = static_cast<const char*>(data);
    while (size > 0) {
        const ssize_t written = ::write(m_fd, bytes, size);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        bytes += written;
        size -= static_cast<std::size_t>(written);
    }
    return true;
}

bool FileDescriptor::setBlocking(int fd, bool blocking) noexcept
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }

    return ::fcntl(fd, F_SETFL, blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK)) == 0;
}

}  // namespace snf
