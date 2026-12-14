#pragma once

/**
 * @file TcpSocket.h
 * @brief Non-blocking TCP client socket and accepted-connection socket.
 * @ingroup SNFNetwork_TCP
 */

#include "SNFNetwork/ByteArray.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFNetwork/IOEvent.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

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
class TcpSocket : public IOEvent
{
public:
    /**
     * @brief Constructs a new client TCP socket.
     * @param blocking If `true`, operations block until complete. Default: `false`.
     * @param parent   Optional parent node.
     */
    explicit TcpSocket(bool blocking = false, Node* parent = nullptr);

    /**
     * @brief Wraps an already-connected file descriptor (used by `TcpServer`).
     * @param adoptedFd An open, connected socket file descriptor.
     * @param blocking  Whether the fd should be set to blocking mode.
     * @param parent    Optional parent node.
     */
    explicit TcpSocket(int adoptedFd, bool blocking = false, Node* parent = nullptr);
    ~TcpSocket() override;

    /** @brief Switches the socket between blocking and non-blocking mode. */
    void setBlocking(bool blocking);

    /** @brief Returns `true` if the socket is in blocking mode. */
    bool isBlocking() const;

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

    /**
     * @brief Closes the connection and resets the socket to `Disconnected`.
     *
     * `disconnected` is emitted if the socket was connected.
     */
    void close();

    /**
     * @brief Queues @p data for asynchronous transmission.
     * @return Number of bytes accepted into the write buffer.
     */
    std::size_t write(ByteArray data);

    /** @brief Overload accepting an unsigned-byte vector. */
    std::size_t write(const std::vector<std::uint8_t>& data);

    /** @brief Overload accepting a UTF-8 string. */
    std::size_t write(const std::string& data);

    /**
     * @brief Returns the number of queued bytes not yet handed to the kernel.
     *
     * `close()` tries once to send them and discards the rest; callers that need
     * a graceful shutdown can wait for `bytesWritten` until this returns 0.
     */
    std::size_t bytesToWrite() const;

    /**
     * @brief Reads and returns all data currently in the read buffer.
     *
     * Typically called from a `readyRead` slot. Returns an empty vector if
     * no data is available.
     */
    ByteArray readAll();

    /** @brief Returns the current connection state. */
    TcpSocketState state() const;

    /** @brief Returns the connected peer address, or an empty address if disconnected. */
    HostAddress peerAddress() const;

    /** @brief Returns the connected peer port, or 0 if disconnected. */
    std::uint16_t peerPort() const;

    Signal<>            connected;     ///< Emitted when the TCP handshake completes.
    Signal<>            disconnected;  ///< Emitted when the connection is closed.
    Signal<>            readyRead;     ///< Emitted when data is available in the read buffer.
    Signal<std::size_t> bytesWritten;  ///< Emitted with the number of bytes successfully sent.
    Signal<std::string> errorOccurred; ///< Emitted with a message when an error occurs.

protected:
    /** @cond INTERNAL */
    void handleEvents(std::uint32_t nativeEvents) override;
    /** @endcond */

    /**
     * @brief Transforms bytes received from the network before they are buffered.
     * @return Bytes to append to the read buffer. An empty result emits no `readyRead`.
     */
    virtual ByteArray decodeIncoming(ByteArray data);

    /**
     * @brief Transforms bytes passed to `write()` before they are queued for sending.
     * @return Bytes to send. Return an empty array to hold the data back.
     */
    virtual ByteArray encodeOutgoing(ByteArray data);

    /** @brief Called when the connection is established, before `connected` is emitted. */
    virtual void onConnectionEstablished();

    /**
     * @brief Called by `close()` on a connected socket, while `writeRaw()` still works.
     */
    virtual void onAboutToClose();

    /**
     * @brief Called once when a connecting or connected socket stops being so,
     *        whether it was closed, lost or failed.
     */
    virtual void onConnectionClosed();

    /**
     * @brief Ends the connection once the current `decodeIncoming()` result has
     *        been buffered, as if the peer had closed it.
     * @note Only meaningful when called from `decodeIncoming()`.
     */
    void closeAfterDelivery();

    /**
     * @brief Called when @p wireBytes have been sent. The default emits `bytesWritten`.
     *
     * Subclasses that change the data size override this and report the
     * application byte count through `notifyBytesWritten()`.
     */
    virtual void onBytesSent(std::size_t wireBytes);

    /**
     * @brief Queues bytes for sending without passing them through `encodeOutgoing()`.
     * @note Must be called on the owner thread.
     */
    void writeRaw(ByteArray data);

    /** @brief Emits `bytesWritten` with @p written. */
    void notifyBytesWritten(std::size_t written);

private:
    void connectNextCandidate(int lastError);
    bool flushPendingWrites();
    void handleReadable();
    void deliverAndDisconnect(bool hasNewData);
    void drainWriteQueue();
    void handleWritable();
    void applyConnectedState();
    void applyDisconnectedState(bool emitSignal);
    bool transitionToDisconnected(bool emitSignal);
    void failWithErrno(const std::string& prefix, int errorCode);
    void updateInterestForState();
    void emitConnected();
    void emitDisconnected();
    void emitReadyRead();
    void emitBytesWritten(std::size_t written);
    void emitErrorOccurred(std::string message);
    void adoptConnectedDescriptor(int fd);

private:
    mutable std::mutex m_mutex;
    bool m_blocking = false;
    bool m_closeAfterDelivery = false;  ///< Owner thread only.
    TcpSocketState m_state = TcpSocketState::Disconnected;
    ByteArray::Storage m_readBuffer;
    std::deque<ByteArray> m_writeQueue;
    std::vector<sockaddr_storage> m_candidates;  ///< Resolved addresses. Owner thread only.
    std::size_t m_nextCandidate = 0;             ///< Owner thread only.
};

}  // namespace snf
