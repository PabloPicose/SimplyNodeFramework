#include "SNFNetwork/LocalSocket.h"

#include "SNFCore/Executor.h"
#include "SNFCore/NodePtr.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace snf {

namespace {

constexpr std::size_t kMaxUnixPathLength = sizeof(sockaddr_un::sun_path) - 1;

}  // namespace

LocalSocket::LocalSocket(bool blocking, Node* parent) : StreamDevice(blocking, parent) {}

LocalSocket::LocalSocket(Node* parent) : LocalSocket(false, parent) {}

LocalSocket::LocalSocket(int adoptedFd, bool blocking, Node* parent) : StreamDevice(blocking, parent)
{
    if (adoptedFd >= 0) {
        adoptDescriptor(adoptedFd);
    }
}

LocalSocket::LocalSocket(int adoptedFd, Node* parent) : LocalSocket(adoptedFd, false, parent) {}

LocalSocket::~LocalSocket() { close(); }

void LocalSocket::connectToPath(const std::string& path)
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        owner->post([self = NodePtr<LocalSocket>(this), path]() {
            if (self) {
                self->connectToPath(path);
            }
        });
        return;
    }

    if (path.size() > kMaxUnixPathLength) {
        setStreamState(StreamState::Error);
        emitErrorOccurred("UNIX socket path too long (max " + std::to_string(kMaxUnixPathLength) + " bytes): " + path);
        return;
    }

    close();

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        failWithErrno("socket() failed", errno);
        return;
    }

    if (! openDescriptor(fd)) {
        failWithErrno("Failed to set socket mode", errno);
        return;
    }

    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, path.c_str(), kMaxUnixPathLength);

    const int result = ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    if (result == 0) {
        if (applyConnectedState()) {
            return;
        }
    } else if (errno == EINPROGRESS && ! isBlocking()) {
        if (waitForConnection()) {
            return;
        }
    }

    const int errorCode = errno;
    releaseDescriptor();
    failWithErrno("connect() failed", errorCode);
}

LocalSocketState LocalSocket::state() const { return static_cast<LocalSocketState>(streamState()); }

}  // namespace snf
