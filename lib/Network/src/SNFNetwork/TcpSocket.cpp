#include "SNFNetwork/TcpSocket.h"

#include "SNFCore/Executor.h"
#include "SNFCore/NodePtr.h"
#include "SNFNetwork/HostAddress.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <utility>

namespace snf {

namespace {

socklen_t socketAddressLength(const sockaddr_storage& address)
{
    if (address.ss_family == AF_INET6) {
        return static_cast<socklen_t>(sizeof(sockaddr_in6));
    }
    return static_cast<socklen_t>(sizeof(sockaddr_in));
}

bool peerEndpoint(int fd, std::string& address, std::uint16_t& port)
{
    address.clear();
    port = 0;

    if (fd < 0) {
        return false;
    }

    sockaddr_storage storage{};
    socklen_t storageLength = sizeof(storage);
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&storage), &storageLength) != 0) {
        return false;
    }

    char buffer[INET6_ADDRSTRLEN] = {};
    if (storage.ss_family == AF_INET) {
        const auto* ipv4 = reinterpret_cast<const sockaddr_in*>(&storage);
        if (! ::inet_ntop(AF_INET, &ipv4->sin_addr, buffer, sizeof(buffer))) {
            return false;
        }
        address = buffer;
        port = ntohs(ipv4->sin_port);
        return true;
    }

    if (storage.ss_family == AF_INET6) {
        const auto* ipv6 = reinterpret_cast<const sockaddr_in6*>(&storage);
        if (! ::inet_ntop(AF_INET6, &ipv6->sin6_addr, buffer, sizeof(buffer))) {
            return false;
        }
        address = buffer;
        port = ntohs(ipv6->sin6_port);
        return true;
    }

    return false;
}

}  // namespace

TcpSocket::TcpSocket(bool blocking, Node* parent) : StreamDevice(blocking, parent) {}

TcpSocket::TcpSocket(Node* parent) : TcpSocket(false, parent) {}

TcpSocket::TcpSocket(int adoptedFd, bool blocking, Node* parent) : StreamDevice(blocking, parent)
{
    adoptDescriptor(adoptedFd);
}

TcpSocket::TcpSocket(int adoptedFd, Node* parent) : TcpSocket(adoptedFd, false, parent) {}

TcpSocket::~TcpSocket() { close(); }

void TcpSocket::connectToHost(const HostAddress& hostAddress, std::uint16_t port)
{
    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        owner->post([self = NodePtr<TcpSocket>(this), hostAddress, port]() {
            if (self) {
                self->connectToHost(hostAddress, port);
            }
        });
        return;
    }

    close();

    m_candidates.clear();
    auto resolved = hostAddress.resolve(port, HostResolveMode::Connect);
    if (resolved.isErr()) {
        setStreamState(StreamState::Error);
        emitErrorOccurred("Failed to resolve host '" + hostAddress.host() + "': " + resolved.error().message);
        return;
    }
    m_candidates = std::move(resolved).value();

    m_nextCandidate = 0;
    connectNextCandidate(EHOSTUNREACH);
}

void TcpSocket::connectNextCandidate(int lastError)
{
    while (m_nextCandidate < m_candidates.size()) {
        const sockaddr_storage candidate = m_candidates[m_nextCandidate++];
        const sockaddr* address = reinterpret_cast<const sockaddr*>(&candidate);

        // Drop the descriptor of the previous attempt.
        releaseDescriptor();

        const int fd = ::socket(address->sa_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            lastError = errno;
            continue;
        }

        if (! openDescriptor(fd)) {
            lastError = errno;
            continue;
        }

        const int result = ::connect(fd, address, socketAddressLength(candidate));
        if (result == 0) {
            if (applyConnectedState()) {
                return;
            }
        } else if (errno == EINPROGRESS && ! isBlocking()) {
            if (waitForConnection()) {
                return;
            }
        }

        lastError = errno;
    }

    if (state() == TcpSocketState::Connecting) {
        StreamDevice::onConnectFailed(lastError);
        return;
    }

    failWithErrno("connect() failed", lastError);
    close();
}

void TcpSocket::onConnectFailed(int errorCode) { connectNextCandidate(errorCode); }

TcpSocketState TcpSocket::state() const { return static_cast<TcpSocketState>(streamState()); }

void TcpSocket::connectToHost(const std::string& host, std::uint16_t port) { connectToHost(HostAddress(host), port); }

HostAddress TcpSocket::peerAddress() const
{
    std::string address;
    std::uint16_t port = 0;
    if (! peerEndpoint(descriptor(), address, port)) {
        return HostAddress();
    }

    return HostAddress(address);
}

std::uint16_t TcpSocket::peerPort() const
{
    std::string address;
    std::uint16_t port = 0;
    if (! peerEndpoint(descriptor(), address, port)) {
        return 0;
    }

    return port;
}

}  // namespace snf
