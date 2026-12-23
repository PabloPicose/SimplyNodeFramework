#pragma once

/**
 * @file LocalServer.h
 * @brief Non-blocking Unix domain socket server.
 * @ingroup SNFNetwork_Unix
 */

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>

#include "SNFCore/Result.h"
#include "SNFNetwork/AcceptPause.h"
#include "SNFNetwork/IOEvent.h"
#include "SNFNetwork/LocalSocket.h"
#include "SNFNetwork/NetworkError.h"

namespace snf {

/**
 * @class LocalServer
 * @ingroup SNFNetwork_Unix
 * @brief Listens on a Unix domain socket path and queues inbound connections.
 *
 * `LocalServer` mirrors the API of `TcpServer` for Unix domain sockets.
 * The socket file is created at the path passed to `listen()` and is
 * automatically removed when `close()` is called or the server is destroyed.
 *
 * @code
 * snf::LocalServer server;
 * server.listen("/tmp/my_app.sock");
 *
 * server.newConnection.connect([&]() {
 *     snf::LocalSocket* peer = server.nextPendingConnection();
 *     peer->readyRead.connect([peer]() { peer->write(peer->readAll()); });
 *     peer->disconnected.connect([peer]() { peer->deleteLater(); });
 * });
 * @endcode
 */
class LocalServer final : public IOEvent
{
public:
    /** @brief Constructs a LocalServer, optionally attaching it to @p parent. */
    explicit LocalServer(Node* parent = nullptr);
    ~LocalServer() override;

    /**
     * @brief Starts listening on the Unix domain socket at @p path.
     *
     * Creates the socket file. A file already at @p path is removed first, so
     * the last server to listen wins.
     *
     * @param path Filesystem path for the Unix domain socket.
     * @return `Ok`, or a `NetworkError`: `PathTooLong`, or the system error of
     *         `socket()`, `bind()` or `listen()`. A failure is also emitted
     *         through `errorOccurred`. Called from a thread other than the
     *         owner's, it runs on the owner's thread and waits for the result;
     *         if the owner does not run it within 2 seconds nothing is done and
     *         the result is `Unknown`.
     */
    Result<void, NetworkError> listen(const std::string& path);

    /**
     * @brief Stops listening and removes the socket file.
     */
    void close();

    /** @brief Returns `true` if the server is currently listening. */
    bool isListening() const;

    /** @brief Returns `true` if at least one accepted connection is queued. */
    bool hasPendingConnections() const;

    /**
     * @brief Returns the next accepted `LocalSocket`, or `nullptr` if the
     *        queue is empty.
     *
     * Ownership transfers to the caller.
     */
    LocalSocket* nextPendingConnection();

    /**
     * @brief Sets the maximum number of accepted connections to queue internally.
     *
     * With the queue full the server stops accepting: further connections wait in
     * the kernel's queue until `nextPendingConnection()` makes room. None is closed.
     *
     * Defaults to 30.
     */
    void setMaxPendingConnections(std::size_t maxPendingConnections);

    /** @brief Returns the configured pending-connection queue limit. */
    std::size_t maxPendingConnections() const;

    /** @brief Returns the filesystem path the server is bound to. */
    std::string serverPath() const;

    Signal<>            newConnection;  ///< Emitted when a new connection is ready to accept.

    /**
     * @brief Emitted with a message when a socket error occurs.
     *
     * When the process or the system runs out of descriptors or memory, the server stops
     * accepting and tries again every second. The error is emitted once, not on every
     * attempt; the connections wait in the kernel's queue meanwhile. If what is missing are
     * epoll watches, each attempt drops the connection that it accepted.
     */
    Signal<std::string> errorOccurred;

protected:
    /** @cond INTERNAL */
    void handleEvents(std::uint32_t nativeEvents) override;
    void handleWatchFailure(int errorCode) override;
    /** @endcond */

private:
    void acceptPendingConnections();
    bool pauseAccepting();  // Whether it is a new pause, to report.
    bool isQueueFull() const;
    void updateAccepting();
    void emitNewConnection();
    void emitErrorOccurred(std::string message);
    NetworkError failWithErrno(const std::string& prefix, int errorCode);
    void unlinkPath();

private:
    mutable std::mutex m_mutex;
    detail::AcceptPause m_acceptPause;
    std::deque<LocalSocket*> m_pendingConnections;
    std::size_t m_maxPendingConnections = 30;
    bool m_listening = false;
    std::string m_serverPath;
};

}  // namespace snf
