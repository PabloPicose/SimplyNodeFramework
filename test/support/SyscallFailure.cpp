#include "SyscallFailure.h"

#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>

namespace {

std::atomic<int> gErrorCode{0};
std::atomic<Syscall> gCall{Syscall::Accept};
std::atomic<int> gSkipped{0};
std::atomic<int> gAttempts{0};

bool fails(Syscall call)
{
    const int errorCode = gErrorCode;
    if (errorCode == 0 || gCall != call || gSkipped.fetch_sub(1) > 0) {
        return false;
    }
    gSkipped = 0;
    ++gAttempts;
    errno = errorCode;
    return true;
}

}  // namespace

SyscallFailure::SyscallFailure(Syscall call, int errorCode, int skipped)
{
    gAttempts = 0;
    gSkipped = skipped;
    gCall = call;
    gErrorCode = errorCode;
}

SyscallFailure::~SyscallFailure() { gErrorCode = 0; }

int SyscallFailure::attempts() const { return gAttempts; }

// These take the place of the ones in libc for the whole executable.
extern "C" {

int accept4(int fd, sockaddr* address, socklen_t* length, int flags)
{
    return fails(Syscall::Accept) ? -1 : static_cast<int>(::syscall(SYS_accept4, fd, address, length, flags));
}

int epoll_ctl(int epollFd, int operation, int fd, epoll_event* event) noexcept
{
    if (operation == EPOLL_CTL_ADD && fails(Syscall::EpollAdd)) {
        return -1;
    }
    return static_cast<int>(::syscall(SYS_epoll_ctl, epollFd, operation, fd, event));
}

int pipe2(int fds[2], int flags) noexcept
{
    return fails(Syscall::Pipe) ? -1 : static_cast<int>(::syscall(SYS_pipe2, fds, flags));
}

int socket(int domain, int type, int protocol) noexcept
{
    return fails(Syscall::Socket) ? -1 : static_cast<int>(::syscall(SYS_socket, domain, type, protocol));
}

}  // extern "C"
