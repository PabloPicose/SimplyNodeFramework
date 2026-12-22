#pragma once

/**
 * @file LocalSocket.h
 * @brief Non-blocking Unix domain socket client and accepted-connection socket.
 * @ingroup SNFNetwork_Unix
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

#include "SNFCore/StreamDevice.h"
#include "SNFNetwork/ByteArray.h"

namespace snf {

/**
 * @enum LocalSocketState
 * @ingroup SNFNetwork_Unix
 * @brief Lifecycle state of a `LocalSocket`.
 */
enum class LocalSocketState {
    Disconnected, ///< No active connection.
    Connecting,   ///< `connectToPath()` called; waiting for completion.
    Connected,    ///< Fully connected and ready for I/O.
    Error,        ///< An unrecoverable error occurred.
};

/**
 * @class LocalSocket
 * @ingroup SNFNetwork_Unix
 * @brief Non-blocking Unix domain socket for outgoing connections and accepted peers.
 *
 * `LocalSocket` mirrors `TcpSocket` for Unix domain sockets. Use
 * `connectToPath()` to connect to a `LocalServer`, or obtain an instance
 * from `LocalServer::nextPendingConnection()` for server-side peers.
 *
 * Data received before the peer closes the connection stays readable, and `close()` sends what the
 * peer accepts without waiting before closing.
 *
 * @note A `LocalSocket` is bound to its owner thread. Signals are delivered in a later turn of the
 *       owner, also the ones raised by a call made from it.
 */
class LocalSocket final : public StreamDevice
{
public:
    /**
     * @brief Constructs a new client Unix domain socket.
     * @param blocking Whether operations block until complete. Default: `false`.
     * @param parent   Optional parent node.
     */
    explicit LocalSocket(bool blocking = false, Node* parent = nullptr);

    /** @brief Constructs a non-blocking socket, child of @p parent. */
    explicit LocalSocket(Node* parent);

    /** @brief Any other pointer, also to a class only declared so far, would silently convert to `blocking`. */
    template <typename T, std::enable_if_t<! std::is_convertible_v<T*, Node*>, int> = 0>
    explicit LocalSocket(T* notANode, Node* parent = nullptr) = delete;

    /**
     * @brief Wraps an already-connected file descriptor (used by `LocalServer`).
     * @param adoptedFd An open, connected socket file descriptor.
     * @param blocking  Whether the fd should be set to blocking mode.
     * @param parent    Optional parent node.
     */
    explicit LocalSocket(int adoptedFd, bool blocking = false, Node* parent = nullptr);

    /** @brief Wraps an already-connected file descriptor, set to non-blocking mode, as a child of @p parent. */
    explicit LocalSocket(int adoptedFd, Node* parent);

    template <typename T, std::enable_if_t<! std::is_convertible_v<T*, Node*>, int> = 0>
    explicit LocalSocket(int adoptedFd, T* notANode, Node* parent = nullptr) = delete;

    ~LocalSocket() override;

    /**
     * @brief Initiates a non-blocking connection to the Unix domain socket
     *        at @p path.
     *
     * The `connected` signal is emitted when the connection is established.
     * If it fails, `errorOccurred` is emitted.
     */
    void connectToPath(const std::string& path);

    /** @brief Returns the current connection state. */
    LocalSocketState state() const;
};

}  // namespace snf
