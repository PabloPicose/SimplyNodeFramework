#pragma once

/**
 * @file TcpServer.h
 * @brief Non-blocking TCP server that accepts inbound connections.
 * @ingroup SNFNetwork_TCP
 */

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

#include "SNFNetwork/AcceptPause.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFNetwork/IOEvent.h"
#include "SNFNetwork/TcpSocket.h"

namespace snf {

/**
 * @class TcpServer
 * @ingroup SNFNetwork_TCP
 * @brief Listens for incoming TCP connections and queues them for acceptance.
 *
 * After calling `listen()`, the server watches its listening socket via the
 * owner thread's `EventLoop`. When a client connects, `newConnection` is
 * emitted. Retrieve the accepted socket with `nextPendingConnection()`.
 *
 * The accepted `TcpSocket*` is unparented (root node). The caller is
 * responsible for its lifetime: either adopt it into a node tree or
 * `delete`/`deleteLater()` it when done.
 *
 * @code
 * snf::TcpServer server;
 * server.listen(snf::HostAddress::AnyIPv4, 8080);
 *
 * server.newConnection.connect([&]() {
 *     snf::TcpSocket* peer = server.nextPendingConnection();
 *     peer->readyRead.connect([peer]() { peer->write(peer->readAll()); });
 *     peer->disconnected.connect([peer]() { peer->deleteLater(); });
 * });
 * @endcode
 */
class TcpServer : public IOEvent
{
public:
    /** @brief Constructs a TcpServer, optionally attaching it to @p parent. */
    explicit TcpServer(Node* parent = nullptr);
    ~TcpServer() override;

    /**
     * @brief Starts listening for connections on the given address and port.
     * @param address Local address to bind (e.g. `HostAddress::AnyIPv4`).
     * @param port    Port number; pass 0 to let the OS pick an ephemeral port.
     * @return `Ok`, or a `NetworkError`: `ResolveFailed` for a bad host,
     *         `AddressInUse`, `AddressNotAvailable` or `PermissionDenied` from
     *         `bind()`, `SocketFailed` for the other system calls. A failure is
     *         also emitted through `errorOccurred`. Called from a thread other
     *         than the owner's, it runs on the owner's thread and waits for the
     *         result; if the owner does not run it within 2 seconds nothing is
     *         done and the result is `Unknown`.
     */
    Result<void, NetworkError> listen(const HostAddress& address, std::uint16_t port);

    /** @brief Overload accepting a raw host string. @return The same as the overload with a HostAddress. */
    Result<void, NetworkError> listen(const std::string& address, std::uint16_t port);

    /**
     * @brief Stops listening and releases the socket.
     *
     * Pending connections that have already been accepted internally but not
     * yet retrieved via `nextPendingConnection()` are discarded.
     */
    void close();

    /** @brief Returns `true` if the server is currently listening. */
    bool isListening() const;

    /** @brief Returns `true` if at least one accepted connection is queued. */
    bool hasPendingConnections() const;

    /**
     * @brief Returns the next accepted `TcpSocket`, or `nullptr` if the
     *        queue is empty.
     *
     * Ownership transfers to the caller. The socket is a root node;
     * call `deleteLater()` or `delete` when finished with it.
     */
    TcpSocket* nextPendingConnection();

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

    /** @brief Returns the port the server is bound to, or 0 if not listening. */
    std::uint16_t serverPort() const;

    /** @brief Returns the local address the server is bound to. */
    std::string serverAddress() const;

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

    /**
     * @brief Creates the socket for an accepted connection.
     * @param acceptedFd Connected, non-blocking descriptor. The returned socket owns it.
     * @return A heap-allocated socket, which the server adopts as a child.
     *         Never `nullptr`.
     */
    virtual TcpSocket* createSocket(int acceptedFd);

    /**
     * @brief Handles a socket returned by `createSocket()`, already a child of the server.
     *
     * The default queues it at once. An override that has to prepare the socket
     * first calls `addPendingConnection()` when it is ready, or deletes it.
     */
    virtual void incomingConnection(TcpSocket* socket);

    /** @brief Queues @p socket, a child of the server, and emits `newConnection`. */
    void addPendingConnection(TcpSocket* socket);

    /**
     * @brief Connections counted against `maxPendingConnections()`.
     *
     * Overrides add the sockets they are still preparing, and call
     * `updateAccepting()` when one of them is dropped.
     */
    virtual std::size_t queuedConnections() const;

    /** @brief Accepts connections only while `queuedConnections()` is below `maxPendingConnections()`. */
    void updateAccepting();

private:
    void acceptPendingConnections();
    bool pauseAccepting();  // Whether it is a new pause, to report.
    void emitNewConnection();
    void emitErrorOccurred(std::string message);
    NetworkError failWithErrno(const std::string& prefix, int errorCode);

private:
    mutable std::mutex m_mutex;
    detail::AcceptPause m_acceptPause;
    std::deque<TcpSocket*> m_pendingConnections;
    std::size_t m_maxPendingConnections = 30;
    bool m_listening = false;
    std::uint16_t m_serverPort = 0;
    std::string m_serverAddress;
};

}  // namespace snf
