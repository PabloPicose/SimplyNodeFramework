#pragma once

/**
 * @file TcpSocket.h
 * @brief Non-blocking TCP client socket and accepted-connection socket.
 * @ingroup SNFNetwork_TCP
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

#include "SNFCore/StreamDevice.h"
#include "SNFNetwork/ByteArray.h"
#include "SNFNetwork/HostAddress.h"

struct sockaddr_storage;

namespace snf {

/**
 * @enum TcpSocketState
 * @ingroup SNFNetwork_TCP
 * @brief Lifecycle state of a `TcpSocket`.
 */
enum class TcpSocketState {
    Disconnected, ///< No active connection.
    Connecting,   ///< `connect()` called; waiting for completion.
    Connected,    ///< Fully connected and ready for I/O.
    Error,        ///< An unrecoverable error occurred.
};

/**
 * @class TcpSocket
 * @ingroup SNFNetwork_TCP
 * @brief Non-blocking TCP socket for outgoing connections and accepted peers.
 *
 * `TcpSocket` can be used in two ways:
 * - **Client** — call `connectToHost()` to initiate an outgoing TCP connection.
 * - **Server-side peer** — obtained from `TcpServer::nextPendingConnection()`;
 *   the socket is already in the `Connected` state.
 *
 * All operations are non-blocking by default (`blocking = false`). Data
 * readiness is signalled via `readyRead`. Outgoing data is buffered and
 * flushed asynchronously; completion is notified via `bytesWritten`.
 *
 * Data received before the peer closes the connection stays readable: `readyRead`
 * is emitted before `disconnected`, and the buffer is only discarded by `close()`
 * or a new `connectToHost()`.
 *
 * Subclasses can layer a protocol (such as TLS) on top of the connection by
 * overriding the protected hooks. All hooks run on the owner thread. A subclass
 * that overrides `onAboutToClose()` must call `close()` in its own destructor,
 * because `~TcpSocket()` can only reach the base implementation.
 *
 * @note A `TcpSocket` is bound to its owner thread. All signal emissions and
 *       I/O callbacks occur on that thread.
 */
class TcpSocket : public StreamDevice
{
public:
    /**
     * @brief Constructs a new client TCP socket.
     * @param blocking If `true`, operations block until complete. Default: `false`.
     * @param parent   Optional parent node.
     */
    explicit TcpSocket(bool blocking = false, Node* parent = nullptr);

    /** @brief Constructs a non-blocking socket, child of @p parent. */
    explicit TcpSocket(Node* parent);

    /** @brief Any other pointer, also to a class only declared so far, would silently convert to `blocking`. */
    template <typename T, std::enable_if_t<! std::is_convertible_v<T*, Node*>, int> = 0>
    explicit TcpSocket(T* notANode, Node* parent = nullptr) = delete;

    /**
     * @brief Wraps an already-connected file descriptor (used by `TcpServer`).
     * @param adoptedFd An open, connected socket file descriptor.
     * @param blocking  Whether the fd should be set to blocking mode.
     * @param parent    Optional parent node.
     */
    explicit TcpSocket(int adoptedFd, bool blocking = false, Node* parent = nullptr);

    /** @brief Wraps an already-connected file descriptor, set to non-blocking mode, as a child of @p parent. */
    explicit TcpSocket(int adoptedFd, Node* parent);

    template <typename T, std::enable_if_t<! std::is_convertible_v<T*, Node*>, int> = 0>
    explicit TcpSocket(int adoptedFd, T* notANode, Node* parent = nullptr) = delete;

    ~TcpSocket() override;

    /**
     * @brief Initiates a non-blocking connection to @p hostAddress on @p port.
     *
     * Every address @p hostAddress resolves to is tried in order. The `connected`
     * signal is emitted when the TCP handshake completes. If all of them fail,
     * `errorOccurred` is emitted, followed by `disconnected` when the failure
     * was only known after this call returned.
     */
    void connectToHost(const HostAddress& hostAddress, std::uint16_t port);

    /** @brief Overload accepting a raw host string. */
    void connectToHost(const std::string& host, std::uint16_t port);

    /** @brief Returns the current connection state. */
    TcpSocketState state() const;

    /** @brief Returns the connected peer address, or an empty address if disconnected. */
    HostAddress peerAddress() const;

    /** @brief Returns the connected peer port, or 0 if disconnected. */
    std::uint16_t peerPort() const;

protected:
    void onConnectFailed(int errorCode) override;

private:
    void connectNextCandidate(int lastError);

private:
    std::vector<sockaddr_storage> m_candidates;  ///< Resolved addresses. Owner thread only.
    std::size_t m_nextCandidate = 0;             ///< Owner thread only.
};

}  // namespace snf
