#include "SNFNetwork/LocalServer.h"

#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>

#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/NodePtr.h"
#include "SNFNetwork/OwnerCall.h"

namespace snf {

namespace {

// The kernel lowers it to net.core.somaxconn. SOMAXCONN is only 128 in the headers of older systems.
constexpr int kListenBacklog = std::numeric_limits<int>::max();

constexpr std::size_t kMaxUnixPathLength = sizeof(sockaddr_un::sun_path) - 1;

}  // namespace

LocalServer::LocalServer(Node* parent) : IOEvent(parent)
{
    setInterest(IOEventFlags::Read | IOEventFlags::Error | IOEventFlags::HangUp);
}

LocalServer::~LocalServer()
{
    close();

    std::deque<LocalSocket*> pending;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        pending.swap(m_pendingConnections);
    }

    for (LocalSocket* socket : pending) {
        delete socket;
    }
}

Result<void, NetworkError> LocalServer::listen(const std::string& path)
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        using Res = Result<void, NetworkError>;
        return detail::invokeOnOwnerThreadAndWait<Res>(
            owner,
            [self = NodePtr<LocalServer>(this), path]() {
                return self ? self->listen(path)
                            : Res::err({NetworkError::Code::NotConnected, "The server no longer exists", 0});
            },
            Res::err({NetworkError::Code::Unknown, "The owner thread did not run listen() in time", 0}));
    }

    if (path.size() > kMaxUnixPathLength) {
        NetworkError error{NetworkError::Code::PathTooLong,
                           "UNIX socket path too long (max " + std::to_string(kMaxUnixPathLength) + " bytes): " + path,
                           ENAMETOOLONG};
        emitErrorOccurred(error.message);
        return Result<void, NetworkError>::err(std::move(error));
    }

    close();

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return Result<void, NetworkError>::err(failWithErrno("socket() failed", errno));
    }

    // Remove stale socket file if it exists.
    ::unlink(path.c_str());

    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, path.c_str(), kMaxUnixPathLength);

    if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0) {
        const int errorCode = errno;
        ::close(fd);
        return Result<void, NetworkError>::err(failWithErrno("bind() failed", errorCode));
    }

    if (::listen(fd, kListenBacklog) < 0) {
        const int errorCode = errno;
        ::unlink(path.c_str());
        ::close(fd);
        return Result<void, NetworkError>::err(failWithErrno("listen() failed", errorCode));
    }

    // Set non-blocking after binding so accept4 can use SOCK_NONBLOCK per-client.
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    setDescriptor(fd);
    updateAccepting();
    if (const int errorCode = tryStart(); errorCode != 0) {
        setDescriptor(-1);
        ::unlink(path.c_str());
        return Result<void, NetworkError>::err(failWithErrno("Failed to watch the listening socket", errorCode));
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_listening = true;
        m_serverPath = path;
    }

    return Result<void, NetworkError>::ok();
}

void LocalServer::close()
{
    if (Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        owner->post([self = NodePtr<LocalServer>(this)]() {
            if (self) {
                self->close();
            }
        });
        return;
    }

    stop();
    setDescriptor(-1);
    m_acceptPause.finish();

    std::deque<LocalSocket*> pending;
    std::string pathToUnlink;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_listening) {
            return;
        }
        m_listening = false;
        pathToUnlink = std::move(m_serverPath);
        m_serverPath.clear();
        pending.swap(m_pendingConnections);
    }

    for (LocalSocket* socket : pending) {
        delete socket;
    }

    if (!pathToUnlink.empty()) {
        ::unlink(pathToUnlink.c_str());
    }
}

bool LocalServer::isListening() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_listening;
}

bool LocalServer::hasPendingConnections() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return !m_pendingConnections.empty();
}

LocalSocket* LocalServer::nextPendingConnection()
{
    if (const Executor* owner = ownerExecutor(); owner && !owner->isCurrent()) {
        return nullptr;
    }

    LocalSocket* socket = nullptr;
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

void LocalServer::setMaxPendingConnections(std::size_t maxPendingConnections)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_maxPendingConnections = maxPendingConnections == 0 ? 1 : maxPendingConnections;
    }

    updateAccepting();
}

std::size_t LocalServer::maxPendingConnections() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_maxPendingConnections;
}

std::string LocalServer::serverPath() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverPath;
}

void LocalServer::handleEvents(std::uint32_t nativeEvents)
{
    IOEvent::handleEvents(nativeEvents);

    if ((nativeEvents & EPOLLIN) != 0u) {
        acceptPendingConnections();
    }

    if ((nativeEvents & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) != 0u) {
        close();
    }
}

void LocalServer::acceptPendingConnections()
{
    const int listenFd = descriptor();
    if (listenFd < 0) {
        return;
    }

    while (true) {
        if (isQueueFull()) {
            updateAccepting();
            return;
        }

        const int acceptedFd = ::accept4(listenFd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);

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

        auto* acceptedSocket = new LocalSocket(acceptedFd, false, this);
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
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_pendingConnections.push_back(acceptedSocket);
        }

        // A slot may close or destroy the server.
        const NodePtr<LocalServer> self(this);
        emitNewConnection();
        if (! self || descriptor() != listenFd) {
            return;
        }
    }
}

bool LocalServer::isQueueFull() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pendingConnections.size() >= m_maxPendingConnections;
}

bool LocalServer::pauseAccepting()
{
    const bool isFirst = m_acceptPause.begin(this, [this]() {
        updateAccepting();
        // Not left to the watch: with an empty queue it would not tell that resources are back.
        acceptPendingConnections();
    });
    updateAccepting();
    return isFirst;
}

void LocalServer::handleWatchFailure(int errorCode)
{
    // Closed first: a slot may destroy the server.
    close();
    failWithErrno("Failed to watch the listening socket", errorCode);
}

void LocalServer::updateAccepting()
{
    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        owner->post([self = NodePtr<LocalServer>(this)]() {
            if (self) {
                self->updateAccepting();
            }
        });
        return;
    }

    // The watch is level-triggered: connections that waited meanwhile are reported when Read is back.
    const IOEventFlags always = IOEventFlags::Error | IOEventFlags::HangUp;
    const bool accepting = ! m_acceptPause.isActive() && ! isQueueFull();
    setInterest(accepting ? always | IOEventFlags::Read : always);
}

void LocalServer::emitNewConnection()
{
    newConnection.emit();
}

void LocalServer::emitErrorOccurred(std::string message)
{
    errorOccurred.emit(std::move(message));
}

NetworkError LocalServer::failWithErrno(const std::string& prefix, int errorCode)
{
    NetworkError error = NetworkError::fromErrno(errorCode, prefix);
    emitErrorOccurred(error.message);
    return error;
}

void LocalServer::unlinkPath()
{
    std::string path;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        path = m_serverPath;
    }
    if (!path.empty()) {
        ::unlink(path.c_str());
    }
}

}  // namespace snf
