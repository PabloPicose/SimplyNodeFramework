#include "SNFNetwork/UdpSocket.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <optional>

#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/NodePtr.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFNetwork/OwnerCall.h"

namespace snf {

namespace {

int setBlockingMode(int fd, bool blocking)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }

    const int nextFlags = blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK);
    return ::fcntl(fd, F_SETFL, nextFlags);
}

socklen_t socketAddressLength(const sockaddr_storage& address)
{
    if (address.ss_family == AF_INET6) {
        return static_cast<socklen_t>(sizeof(sockaddr_in6));
    }
    return static_cast<socklen_t>(sizeof(sockaddr_in));
}

std::string addressToString(const sockaddr_storage& addr)
{
    char buffer[INET6_ADDRSTRLEN];
    std::memset(buffer, 0, sizeof(buffer));

    if (addr.ss_family == AF_INET) {
        const sockaddr_in* sin = reinterpret_cast<const sockaddr_in*>(&addr);
        if (::inet_ntop(AF_INET, &sin->sin_addr, buffer, sizeof(buffer))) {
            return std::string(buffer);
        }
    } else if (addr.ss_family == AF_INET6) {
        const sockaddr_in6* sin6 = reinterpret_cast<const sockaddr_in6*>(&addr);
        if (::inet_ntop(AF_INET6, &sin6->sin6_addr, buffer, sizeof(buffer))) {
            return std::string(buffer);
        }
    }

    return {};
}

std::uint16_t addressToPort(const sockaddr_storage& addr)
{
    if (addr.ss_family == AF_INET) {
        const sockaddr_in* sin = reinterpret_cast<const sockaddr_in*>(&addr);
        return ::ntohs(sin->sin_port);
    }

    if (addr.ss_family == AF_INET6) {
        const sockaddr_in6* sin6 = reinterpret_cast<const sockaddr_in6*>(&addr);
        return ::ntohs(sin6->sin6_port);
    }

    return 0;
}

std::string destinationOf(msghdr& message)
{
    for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr; header = CMSG_NXTHDR(&message, header)) {
        char buffer[INET6_ADDRSTRLEN] = {};
        if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_PKTINFO) {
            in_pktinfo info;
            std::memcpy(&info, CMSG_DATA(header), sizeof(info));
            if (::inet_ntop(AF_INET, &info.ipi_addr, buffer, sizeof(buffer))) {
                return buffer;
            }
        } else if (header->cmsg_level == IPPROTO_IPV6 && header->cmsg_type == IPV6_PKTINFO) {
            in6_pktinfo info;
            std::memcpy(&info, CMSG_DATA(header), sizeof(info));
            if (::inet_ntop(AF_INET6, &info.ipi6_addr, buffer, sizeof(buffer))) {
                return buffer;
            }
        }
    }
    return {};
}

}  // namespace

UdpSocket::UdpSocket(bool blocking, Node* parent) : IOEvent(parent), m_blocking(blocking)
{
    setInterest(IOEventFlags::Read | IOEventFlags::Error);
}

UdpSocket::UdpSocket(Node* parent) : UdpSocket(false, parent) {}

UdpSocket::~UdpSocket() { transitionToUnbound(); }

void UdpSocket::setBlocking(bool blocking)
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        owner->post([self = NodePtr<UdpSocket>(this), blocking]() {
            if (self) {
                self->setBlocking(blocking);
            }
        });
        return;
    }

    int fd = -1;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blocking = blocking;
        fd = descriptor();
    }

    if (fd >= 0 && setBlockingMode(fd, blocking) < 0) {
        failWithErrno("Failed to set socket mode", errno);
    }
}

bool UdpSocket::isBlocking() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_blocking;
}

void UdpSocket::setReuseAddress(bool reuse)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_reuseAddress = reuse;
}

bool UdpSocket::reuseAddress() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_reuseAddress;
}

Result<void, NetworkError> UdpSocket::bind(const HostAddress& hostAddress, std::uint16_t port)
{
    using Res = Result<void, NetworkError>;
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        return detail::invokeOnOwnerThreadAndWait<Res>(
            owner,
            [self = NodePtr<UdpSocket>(this), hostAddress, port]() {
                return self ? self->bind(hostAddress, port)
                            : Res::err({NetworkError::Code::NotConnected, "The socket no longer exists", 0});
            },
            Res::err({NetworkError::Code::Unknown, "The owner thread did not run bind() in time", 0}));
    }

    transitionToUnbound();

    auto resolved = hostAddress.resolve(port, HostResolveMode::Bind);
    if (resolved.isErr()) {
        NetworkError error = resolved.error();
        error.message = "Failed to resolve bind address: " + error.message;
        transitionToError();
        emitErrorOccurred(error.message);
        return Res::err(std::move(error));
    }
    const std::vector<sockaddr_storage> candidates = std::move(resolved).value();

    int lastError = EHOSTUNREACH;

    for (const sockaddr_storage& candidate : candidates) {
        const sockaddr* address = reinterpret_cast<const sockaddr*>(&candidate);
        const int fd = ::socket(address->sa_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            lastError = errno;
            continue;
        }

        if (setBlockingMode(fd, isBlocking()) < 0) {
            lastError = errno;
            ::close(fd);
            continue;
        }

        // Only on request: with SO_REUSEADDR, Linux lets two UDP sockets bind the same address and port.
        if (reuseAddress()) {
            int reuse = 1;
            if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
                lastError = errno;
                ::close(fd);
                continue;
            }
        }

        // Asks for the destination address of what is received. Without it that address is just unknown.
        const int packetInfo = 1;
        if (address->sa_family == AF_INET6) {
            ::setsockopt(fd, IPPROTO_IPV6, IPV6_RECVPKTINFO, &packetInfo, sizeof(packetInfo));
        }
        // A dual-stack socket also receives IPv4, so this one is asked on both families.
        ::setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &packetInfo, sizeof(packetInfo));

        setDescriptor(fd);

        const socklen_t addrLen = socketAddressLength(candidate);
        const int result = ::bind(fd, address, addrLen);
        if (result == 0) {
            // Retrieve the actual bound port (useful if port 0 was passed)
            sockaddr_storage boundAddr;
            socklen_t boundAddrLen = sizeof(boundAddr);
            if (::getsockname(fd, reinterpret_cast<sockaddr*>(&boundAddr), &boundAddrLen) == 0) {
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    m_boundPort = addressToPort(boundAddr);
                }
            }

            lastError = applyBoundState();
            if (lastError == 0) {
                return Res::ok();
            }
            transitionToUnbound();
            continue;
        }

        lastError = errno;
        setDescriptor(-1);
    }

    NetworkError error = NetworkError::fromErrno(lastError, "bind() failed");
    transitionToError();
    emitErrorOccurred(error.message);
    return Res::err(std::move(error));
}

void UdpSocket::close()
{
    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        owner->post([self = NodePtr<UdpSocket>(this)]() {
            if (self) {
                self->close();
            }
        });
        return;
    }

    transitionToUnbound();
}

std::uint16_t UdpSocket::boundPort() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_boundPort;
}

std::size_t UdpSocket::sendDatagram(const std::vector<std::uint8_t>& data,
                                     const HostAddress& destAddress,
                                     std::uint16_t destPort)
{
    return sendDatagram(Span<const std::byte>(reinterpret_cast<const std::byte*>(data.data()), data.size()),
                        destAddress, destPort);
}

std::size_t UdpSocket::sendDatagram(Span<const std::byte> data,
                                     const HostAddress& destAddress,
                                     std::uint16_t destPort)
{
    if (data.empty()) {
        return 0;
    }

    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        const bool canQueue = [this]() {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_state == UdpSocketState::Bound;
        }();

        if (!canQueue) {
            return 0;
        }

        const ByteArray::Storage pending(data.begin(), data.end());
        owner->post([self = NodePtr<UdpSocket>(this), pending, destAddress, destPort]() {
            if (self) {
                self->sendDatagram(Span<const std::byte>(pending.data(), pending.size()), destAddress, destPort);
            }
        });
        return data.size();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_state != UdpSocketState::Bound) {
            return 0;
        }
    }

    auto resolved = destAddress.resolve(destPort, HostResolveMode::Connect);
    if (resolved.isErr()) {
        transitionToError();
        emitErrorOccurred("Failed to resolve destination address: " + resolved.error().message);
        return 0;
    }
    const std::vector<sockaddr_storage> candidates = std::move(resolved).value();

    NetworkError lastError{NetworkError::Code::SendFailed, "No address candidates", 0};
    for (const sockaddr_storage& candidate : candidates) {
        auto sent = sendDatagramToAddress(data, candidate);
        if (sent.isOk()) {
            return data.size();
        }
        lastError = sent.error();
    }

    // A full send buffer is momentary: the datagram is lost but the socket stays usable.
    if (lastError.code != NetworkError::Code::WouldBlock) {
        transitionToError();
    }
    emitErrorOccurred("sendto() failed on all candidates: " + lastError.message);
    return 0;
}

std::size_t UdpSocket::sendDatagram(const std::string& data, const HostAddress& destAddress, std::uint16_t destPort)
{
    return sendDatagram(Span<const std::byte>(reinterpret_cast<const std::byte*>(data.data()), data.size()),
                        destAddress, destPort);
}

bool UdpSocket::hasPendingDatagram() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_pendingDatagrams.empty();
}

NetworkDatagram UdpSocket::pendingDatagram()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_pendingDatagrams.empty()) {
        return NetworkDatagram();
    }

    NetworkDatagram result = m_pendingDatagrams.front();
    m_pendingDatagrams.pop();
    return result;
}

bool UdpSocket::joinMulticastGroup(const HostAddress& groupAddress, const HostAddress& interfaceAddress)
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        return detail::invokeOnOwnerThreadAndWait(
            owner,
            [self = NodePtr<UdpSocket>(this), groupAddress, interfaceAddress]() {
                return self ? self->joinMulticastGroup(groupAddress, interfaceAddress) : false;
            },
            false);
    }

    const int fd = descriptor();
    if (fd < 0) {
        emitErrorOccurred("Cannot change a multicast group: the socket is not bound");
        return false;
    }

    auto groupResolved = groupAddress.resolve(0, HostResolveMode::Connect);
    if (groupResolved.isErr()) {
        emitErrorOccurred("Failed to resolve multicast group: " + groupResolved.error().message);
        return false;
    }

    auto interfaceResolved = interfaceAddress.resolve(0, HostResolveMode::Bind);
    if (interfaceResolved.isErr()) {
        emitErrorOccurred("Failed to resolve multicast interface: " + interfaceResolved.error().message);
        return false;
    }

    const std::vector<sockaddr_storage>& groupCandidates = groupResolved.value();
    const std::vector<sockaddr_storage>& interfaceCandidates = interfaceResolved.value();

    const sockaddr_storage& group = groupCandidates[0];
    const sockaddr_storage& iface = interfaceCandidates[0];

    if (group.ss_family == AF_INET && iface.ss_family == AF_INET) {
        struct ip_mreq mreq;
        const sockaddr_in* group_in = reinterpret_cast<const sockaddr_in*>(&group);
        const sockaddr_in* iface_in = reinterpret_cast<const sockaddr_in*>(&iface);

        mreq.imr_multiaddr = group_in->sin_addr;
        mreq.imr_interface = iface_in->sin_addr;

        if (::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
            emitErrorOccurred(NetworkError::fromErrno(errno, "IP_ADD_MEMBERSHIP").message);
            return false;
        }
        return true;
    }

    if (group.ss_family == AF_INET6 && iface.ss_family == AF_INET6) {
        struct ipv6_mreq mreq6;
        const sockaddr_in6* group_in6 = reinterpret_cast<const sockaddr_in6*>(&group);
        const sockaddr_in6* iface_in6 = reinterpret_cast<const sockaddr_in6*>(&iface);

        mreq6.ipv6mr_multiaddr = group_in6->sin6_addr;
        mreq6.ipv6mr_interface = iface_in6->sin6_scope_id;

        if (::setsockopt(fd, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, &mreq6, sizeof(mreq6)) < 0) {
            emitErrorOccurred(NetworkError::fromErrno(errno, "IPV6_ADD_MEMBERSHIP").message);
            return false;
        }
        return true;
    }

    emitErrorOccurred("Multicast group and interface must both be IPv4 or both IPv6");
    return false;
}

bool UdpSocket::leaveMulticastGroup(const HostAddress& groupAddress, const HostAddress& interfaceAddress)
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        return detail::invokeOnOwnerThreadAndWait(
            owner,
            [self = NodePtr<UdpSocket>(this), groupAddress, interfaceAddress]() {
                return self ? self->leaveMulticastGroup(groupAddress, interfaceAddress) : false;
            },
            false);
    }

    const int fd = descriptor();
    if (fd < 0) {
        emitErrorOccurred("Cannot change a multicast group: the socket is not bound");
        return false;
    }

    auto groupResolved = groupAddress.resolve(0, HostResolveMode::Connect);
    if (groupResolved.isErr()) {
        emitErrorOccurred("Failed to resolve multicast group: " + groupResolved.error().message);
        return false;
    }

    auto interfaceResolved = interfaceAddress.resolve(0, HostResolveMode::Bind);
    if (interfaceResolved.isErr()) {
        emitErrorOccurred("Failed to resolve multicast interface: " + interfaceResolved.error().message);
        return false;
    }

    const std::vector<sockaddr_storage>& groupCandidates = groupResolved.value();
    const std::vector<sockaddr_storage>& interfaceCandidates = interfaceResolved.value();

    const sockaddr_storage& group = groupCandidates[0];
    const sockaddr_storage& iface = interfaceCandidates[0];

    if (group.ss_family == AF_INET && iface.ss_family == AF_INET) {
        struct ip_mreq mreq;
        const sockaddr_in* group_in = reinterpret_cast<const sockaddr_in*>(&group);
        const sockaddr_in* iface_in = reinterpret_cast<const sockaddr_in*>(&iface);

        mreq.imr_multiaddr = group_in->sin_addr;
        mreq.imr_interface = iface_in->sin_addr;

        if (::setsockopt(fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
            emitErrorOccurred(NetworkError::fromErrno(errno, "IP_DROP_MEMBERSHIP").message);
            return false;
        }
        return true;
    }

    if (group.ss_family == AF_INET6 && iface.ss_family == AF_INET6) {
        struct ipv6_mreq mreq6;
        const sockaddr_in6* group_in6 = reinterpret_cast<const sockaddr_in6*>(&group);
        const sockaddr_in6* iface_in6 = reinterpret_cast<const sockaddr_in6*>(&iface);

        mreq6.ipv6mr_multiaddr = group_in6->sin6_addr;
        mreq6.ipv6mr_interface = iface_in6->sin6_scope_id;

        if (::setsockopt(fd, IPPROTO_IPV6, IPV6_DROP_MEMBERSHIP, &mreq6, sizeof(mreq6)) < 0) {
            emitErrorOccurred(NetworkError::fromErrno(errno, "IPV6_DROP_MEMBERSHIP").message);
            return false;
        }
        return true;
    }

    emitErrorOccurred("Multicast group and interface must both be IPv4 or both IPv6");
    return false;
}

UdpSocketState UdpSocket::state() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

void UdpSocket::handleEvents(std::uint32_t nativeEvents)
{
    IOEvent::handleEvents(nativeEvents);

    if ((nativeEvents & (EPOLLERR | EPOLLHUP)) != 0u) {
        failWithErrno("Socket error condition", ECONNABORTED);
        transitionToError();
        return;
    }

    if ((nativeEvents & EPOLLIN) != 0u && state() == UdpSocketState::Bound) {
        handleReadable();
    }

    if ((nativeEvents & EPOLLOUT) != 0u && state() == UdpSocketState::Bound) {
        handleWritable();
    }
}

Result<void, NetworkError> UdpSocket::sendDatagramToAddress(Span<const std::byte> data,
                                                            const sockaddr_storage& destAddress)
{
    using Res = Result<void, NetworkError>;
    const int fd = descriptor();
    if (fd < 0) {
        return Res::err({NetworkError::Code::NotConnected, "The socket is not bound", 0});
    }

    const socklen_t addrLen = socketAddressLength(destAddress);
    const sockaddr* addr = reinterpret_cast<const sockaddr*>(&destAddress);

    const ssize_t sent = ::sendto(fd, data.data(), data.size(), MSG_NOSIGNAL, addr, addrLen);

    if (sent > 0) {
        emitBytesWritten(static_cast<std::size_t>(sent));
        return Res::ok();
    }

    if (sent < 0) {
        return Res::err(NetworkError::fromErrno(errno, "sendto() failed"));
    }

    return Res::err({NetworkError::Code::SendFailed, "sendto() sent no bytes", 0});
}

void UdpSocket::handleReadable()
{
    const int fd = descriptor();
    if (fd < 0) {
        return;
    }

    bool appended = false;
    std::uint8_t buffer[4096];
    sockaddr_storage senderAddr;

    while (true) {
        std::memset(&senderAddr, 0, sizeof(senderAddr));

        iovec payload{buffer, sizeof(buffer)};
        alignas(cmsghdr) std::uint8_t control[512];
        msghdr message{};
        message.msg_name = &senderAddr;
        message.msg_namelen = sizeof(senderAddr);
        message.msg_iov = &payload;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);

        const ssize_t readBytes = ::recvmsg(fd, &message, MSG_DONTWAIT);

        if (readBytes > 0) {
            std::string senderHost = addressToString(senderAddr);
            std::uint16_t senderPort = addressToPort(senderAddr);

            NetworkDatagram datagram(ByteArray(buffer, static_cast<std::size_t>(readBytes)), senderHost, senderPort,
                                     destinationOf(message));

            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_pendingDatagrams.push(datagram);
            }
            appended = true;
            continue;
        }

        if (readBytes == 0) {
            break;
        }

        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }

        if (errno == EINTR) {
            continue;
        }

        failWithErrno("recvmsg() failed", errno);
        break;
    }

    if (appended) {
        emitReadyRead();
    }
}

void UdpSocket::handleWritable()
{
    // UDP is typically ready to write immediately after bind().
    // This handler is a placeholder for future optimizations.
    updateInterestForState();
}

int UdpSocket::applyBoundState()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state = UdpSocketState::Bound;
    }

    updateInterestForState();
    return tryStart();
}

void UdpSocket::handleWatchFailure(int errorCode)
{
    transitionToUnbound();
    failWithErrno("Failed to watch the socket", errorCode);
}

void UdpSocket::failWithErrno(const std::string& prefix, int errorCode)
{
    transitionToError();
    emitErrorOccurred(prefix + ": " + std::strerror(errorCode));
}

void UdpSocket::updateInterestForState()
{
    IOEventFlags flags = IOEventFlags::Error;

    if (state() == UdpSocketState::Bound) {
        flags |= IOEventFlags::Read;
    }

    setInterest(flags);
}

void UdpSocket::emitReadyRead()
{
    if (Executor* owner = ownerExecutor()) {
        std::uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            generation = m_generation;
        }
        detail::postToNodeOwner(NodePtr<UdpSocket>(this), [generation](UdpSocket& self) {
            {
                std::lock_guard<std::mutex> lock(self.m_mutex);
                if (self.m_generation != generation) {
                    return;
                }
            }
            self.readyRead.emit();
        });
        return;
    }

    readyRead.emit();
}

void UdpSocket::emitBytesWritten(std::size_t written)
{
    if (Executor* owner = ownerExecutor()) {
        detail::postToNodeOwner(NodePtr<UdpSocket>(this),
                                [written](UdpSocket& self) { self.bytesWritten.emit(written); });
        return;
    }

    bytesWritten.emit(written);
}

void UdpSocket::emitErrorOccurred(std::string message)
{
    if (Executor* owner = ownerExecutor()) {
        detail::postToNodeOwner(NodePtr<UdpSocket>(this),
                                [message = std::move(message)](UdpSocket& self) { self.errorOccurred.emit(message); });
        return;
    }

    errorOccurred.emit(message);
}

void UdpSocket::transitionToError()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_state = UdpSocketState::Error;
}

void UdpSocket::transitionToUnbound()
{
    stop();
    setDescriptor(-1);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state = UdpSocketState::Unbound;
        m_boundPort = 0;
        ++m_generation;
        std::queue<NetworkDatagram> empty;
        m_pendingDatagrams.swap(empty);
    }
}

}  // namespace snf
