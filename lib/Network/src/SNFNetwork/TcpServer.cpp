#include "SNFNetwork/TcpServer.h"

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>

#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/NodePtr.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFNetwork/OwnerCall.h"

namespace snf {

namespace {

// The kernel lowers it to net.core.somaxconn. SOMAXCONN is only 128 in the headers of older systems.
constexpr int kListenBacklog = std::numeric_limits<int>::max();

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

}  // namespace

TcpServer::TcpServer(Node* parent) : IOEvent(parent)
{
    setInterest(IOEventFlags::Read | IOEventFlags::Error | IOEventFlags::HangUp);
}

TcpServer::~TcpServer()
{
    close();

    std::deque<TcpSocket*> pending;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        pending.swap(m_pendingConnections);
    }

    for (TcpSocket* socket : pending) {
        delete socket;
    }
}

Result<void, NetworkError> TcpServer::listen(const HostAddress& address, std::uint16_t port)
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        using Res = Result<void, NetworkError>;
        return detail::invokeOnOwnerThreadAndWait<Res>(
            owner,
            [self = NodePtr<TcpServer>(this), address, port]() {
                return self ? self->listen(address, port)
                            : Res::err({NetworkError::Code::NotConnected, "The server no longer exists", 0});
            },
            Res::err({NetworkError::Code::Unknown, "The owner thread did not run listen() in time", 0}));
    }

    close();

    auto resolved = address.resolve(port, HostResolveMode::Bind);
    if (resolved.isErr()) {
        NetworkError error = resolved.error();
        error.message = "Failed to resolve listen host '" + address.host() + "': " + error.message;
        emitErrorOccurred(error.message);
        return Result<void, NetworkError>::err(std::move(error));
    }
    const std::vector<sockaddr_storage> candidates = std::move(resolved).value();

    int fd = -1;
    int lastError = EADDRNOTAVAIL;

    for (const sockaddr_storage& candidate : candidates) {
        const sockaddr* bindAddress = reinterpret_cast<const sockaddr*>(&candidate);
        const int candidateFd = ::socket(bindAddress->sa_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (candidateFd < 0) {
            lastError = errno;
            continue;
        }

        int reuseAddress = 1;
        if (::setsockopt(candidateFd, SOL_SOCKET, SO_REUSEADDR, &reuseAddress, sizeof(reuseAddress)) < 0) {
            lastError = errno;
            ::close(candidateFd);
            continue;
        }

        if (setBlockingMode(candidateFd, false) < 0) {
            lastError = errno;
            ::close(candidateFd);
            continue;
        }

        if (::bind(candidateFd, reinterpret_cast<const sockaddr*>(bindAddress), socketAddressLength(candidate)) < 0) {
            lastError = errno;
            ::close(candidateFd);
            continue;
        }

        if (::listen(candidateFd, kListenBacklog) < 0) {
            lastError = errno;
            ::close(candidateFd);
            continue;
        }

        fd = candidateFd;
        break;
    }

    if (fd < 0) {
        return Result<void, NetworkError>::err(failWithErrno("listen() failed", lastError));
    }

    sockaddr_storage actualAddress{};
    socklen_t actualAddressLength = sizeof(actualAddress);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&actualAddress), &actualAddressLength) < 0) {
        const int errorCode = errno;
        ::close(fd);
        return Result<void, NetworkError>::err(failWithErrno("getsockname() failed", errorCode));
    }

    setDescriptor(fd);
    updateAccepting();
    if (const int errorCode = tryStart(); errorCode != 0) {
        setDescriptor(-1);
        return Result<void, NetworkError>::err(failWithErrno("Failed to watch the listening socket", errorCode));
    }

    std::uint16_t actualPort = 0;
    if (actualAddress.ss_family == AF_INET) {
        actualPort = ntohs(reinterpret_cast<const sockaddr_in*>(&actualAddress)->sin_port);
    } else if (actualAddress.ss_family == AF_INET6) {
        actualPort = ntohs(reinterpret_cast<const sockaddr_in6*>(&actualAddress)->sin6_port);
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listening = true;
        m_serverPort = actualPort;
        m_serverAddress = address.host();
    }

    return Result<void, NetworkError>::ok();
}

Result<void, NetworkError> TcpServer::listen(const std::string& address, std::uint16_t port)
{
    return listen(HostAddress(address), port);
}

void TcpServer::close()
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        owner->post([self = NodePtr<TcpServer>(this)]() {
            if (self) {
                self->close();
            }
        });
        return;
    }

    stop();
    setDescriptor(-1);
    m_acceptPause.finish();

    std::deque<TcpSocket*> pending;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listening = false;
        m_serverPort = 0;
        m_serverAddress.clear();
        pending.swap(m_pendingConnections);
    }

    for (TcpSocket* socket : pending) {
        delete socket;
    }
}

bool TcpServer::isListening() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_listening;
}

bool TcpServer::hasPendingConnections() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_pendingConnections.empty();
}

TcpSocket* TcpServer::nextPendingConnection()
{
    if (const Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        return nullptr;
    }

    TcpSocket* socket = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pendingConnections.empty()) {
            return nullptr;
        }

        socket = m_pendingConnections.front();
        m_pendingConnections.pop_front();
        socket->setParent(nullptr);
    }

    updateAccepting();
    return socket;
}

void TcpServer::setMaxPendingConnections(std::size_t maxPendingConnections)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_maxPendingConnections = maxPendingConnections == 0 ? 1 : maxPendingConnections;
    }

    updateAccepting();
}

std::size_t TcpServer::maxPendingConnections() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_maxPendingConnections;
}

std::uint16_t TcpServer::serverPort() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverPort;
}

std::string TcpServer::serverAddress() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverAddress;
}

void TcpServer::handleEvents(std::uint32_t nativeEvents)
{
    IOEvent::handleEvents(nativeEvents);

    if ((nativeEvents & EPOLLIN) != 0u) {
        acceptPendingConnections();
    }

    if ((nativeEvents & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) != 0u) {
        close();
    }
}

void TcpServer::acceptPendingConnections()
{
    const int listenFd = descriptor();
    if (listenFd < 0) {
        return;
    }

    while (true) {
        if (queuedConnections() >= maxPendingConnections()) {
            updateAccepting();
            return;
        }

        sockaddr_in peerAddress{};
        socklen_t peerLength = sizeof(peerAddress);
        const int acceptedFd = ::accept4(listenFd,
                                         reinterpret_cast<sockaddr*>(&peerAddress),
                                         &peerLength,
                                         SOCK_NONBLOCK | SOCK_CLOEXEC);

        if (acceptedFd < 0) {
            const int errorCode = errno;
            if (errorCode == EINTR) {
                continue;
            }
            if (errorCode == EAGAIN || errorCode == EWOULDBLOCK) {
                // The kernel reserves the descriptor before it looks at the queue: there was one.
                m_acceptPause.finish();
                return;
            }

            if (detail::AcceptPause::isNeededFor(errorCode)) {
                if (! pauseAccepting()) {
                    return;
                }
            }

            failWithErrno("accept4() failed", errorCode);
            return;
        }

        TcpSocket* acceptedSocket = createSocket(acceptedFd);
        if (acceptedSocket->descriptor() < 0) {
            // It could not be watched. The next ones would fail too: leave them in the kernel's queue.
            const std::string reason = acceptedSocket->errorString();
            delete acceptedSocket;
            if (pauseAccepting()) {
                emitErrorOccurred("Accepted connection dropped: " + reason);
            }
            return;
        }
        m_acceptPause.finish();
        acceptedSocket->setParent(this);

        // An override may run slots that close or destroy the server.
        const NodePtr<TcpServer> self(this);
        incomingConnection(acceptedSocket);
        if (! self || descriptor() != listenFd) {
            return;
        }
    }
}

void TcpServer::incomingConnection(TcpSocket* socket) { addPendingConnection(socket); }

void TcpServer::addPendingConnection(TcpSocket* socket)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingConnections.push_back(socket);
    }

    emitNewConnection();
}

std::size_t TcpServer::queuedConnections() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pendingConnections.size();
}

bool TcpServer::pauseAccepting()
{
    const bool isFirst = m_acceptPause.begin(this, [this]() {
        updateAccepting();
        // Not left to the watch: with an empty queue it would not tell that resources are back.
        acceptPendingConnections();
    });
    updateAccepting();
    return isFirst;
}

void TcpServer::handleWatchFailure(int errorCode)
{
    // Closed first: a slot may destroy the server.
    close();
    failWithErrno("Failed to watch the listening socket", errorCode);
}

void TcpServer::updateAccepting()
{
    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        owner->post([self = NodePtr<TcpServer>(this)]() {
            if (self) {
                self->updateAccepting();
            }
        });
        return;
    }

    // The watch is level-triggered: connections that waited meanwhile are reported when Read is back.
    const IOEventFlags always = IOEventFlags::Error | IOEventFlags::HangUp;
    const bool accepting = ! m_acceptPause.isActive() && queuedConnections() < maxPendingConnections();
    setInterest(accepting ? always | IOEventFlags::Read : always);
}

TcpSocket* TcpServer::createSocket(int acceptedFd) { return new TcpSocket(acceptedFd, false); }

void TcpServer::emitNewConnection()
{
    if (Executor* owner = ownerExecutor()) {
        detail::postToNodeOwner(NodePtr<TcpServer>(this), [](TcpServer& self) { self.newConnection.emit(); });
        return;
    }

    newConnection.emit();
}

void TcpServer::emitErrorOccurred(std::string message)
{
    if (Executor* owner = ownerExecutor()) {
        detail::postToNodeOwner(NodePtr<TcpServer>(this),
                                [message = std::move(message)](TcpServer& self) { self.errorOccurred.emit(message); });
        return;
    }

    errorOccurred.emit(message);
}

NetworkError TcpServer::failWithErrno(const std::string& prefix, int errorCode)
{
    NetworkError error = NetworkError::fromErrno(errorCode, prefix);
    emitErrorOccurred(error.message);
    return error;
}

}  // namespace snf
