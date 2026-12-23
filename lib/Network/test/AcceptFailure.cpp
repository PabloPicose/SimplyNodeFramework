#include "AcceptFailure.h"

#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>

namespace {

std::atomic<int> gErrorCode{0};
std::atomic<int> gAttempts{0};

}  // namespace

AcceptFailure::AcceptFailure(int errorCode)
{
    gAttempts = 0;
    gErrorCode = errorCode;
}

AcceptFailure::~AcceptFailure() { gErrorCode = 0; }

int AcceptFailure::attempts() const { return gAttempts; }

// Takes the place of the one in libc for the whole executable.
extern "C" int accept4(int fd, sockaddr* address, socklen_t* length, int flags)
{
    if (const int errorCode = gErrorCode; errorCode != 0) {
        ++gAttempts;
        errno = errorCode;
        return -1;
    }
    return static_cast<int>(::syscall(SYS_accept4, fd, address, length, flags));
}
