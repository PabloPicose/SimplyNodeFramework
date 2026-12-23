/**
 * @file StreamDevice.h
 * @brief Buffered, event-driven byte stream over a file descriptor.
 */

#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#include "SNFCore/ByteArray.h"
#include "SNFCore/Connection.h"
#include "SNFCore/IODevice.h"

namespace snf {

class IOEvent;

/**
 * @brief Common behaviour of the classes that exchange a stream of bytes through a descriptor.
 *
 * Owns the descriptor, the read buffer, the write queue and the connection state. Subclasses open
 * the descriptor and hand it over with openDescriptor() or adoptDescriptor().
 *
 * Calls made from outside the owner of the node are posted to it. Signals are delivered in a later
 * turn of the owner, unless the subclass calls setDirectSignals().
 */
class StreamDevice : public IODevice
{
public:
    ~StreamDevice() override;

    void setBlocking(bool blocking);

    bool isBlocking() const;

    /** @brief The descriptor in use, or -1. */
    int descriptor() const;

    /** @brief Sends what the peer accepts without waiting, then closes. */
    void close() override;

    /** @brief Whether the device is connected. */
    bool isOpen() const override;

    std::size_t bytesAvailable() const override;

    /** @brief The message of the last `errorOccurred`, or empty. */
    std::string errorString() const override;

    /**
     * @brief Queues @p data to be written.
     * @return The accepted bytes: all of them, or 0 if the device is not connected or connecting.
     */
    std::size_t write(ByteArray data) override;

    std::size_t write(const std::vector<std::uint8_t>& data);

    std::size_t write(const std::string& data);

    std::size_t bytesToWrite() const;

    /** @brief Takes the received bytes. */
    ByteArray readAll() override;

    Signal<> connected;                 ///< Emitted when the connection is established.
    Signal<> disconnected;              ///< Emitted when the connection is closed.

protected:
    enum class StreamState {
        Disconnected,
        Connecting,
        Connected,
        Error,
    };

    explicit StreamDevice(bool blocking = false, Node* parent = nullptr);

    /** @brief Constructs a non-blocking device, child of @p parent. */
    explicit StreamDevice(Node* parent);

    /** @brief Any other pointer, also to a class only declared so far, would silently convert to `blocking`. */
    template <typename T, std::enable_if_t<! std::is_convertible_v<T*, Node*>, int> = 0>
    explicit StreamDevice(T* notANode, Node* parent = nullptr) = delete;

    void update() override;

    StreamState streamState() const;

    void setStreamState(StreamState state);

    /** @brief Applies the blocking mode to @p fd and takes it. Closes it and returns false on failure. */
    bool openDescriptor(int fd);

    /**
     * @brief Takes an already connected descriptor, without emitting `connected`.
     * @return False if it cannot be used: it is closed and the error is reported.
     */
    bool adoptDescriptor(int fd);

    /** @brief Closes the descriptor, keeping the state and the buffers. */
    void releaseDescriptor();

    /**
     * @brief Waits for a non-blocking connect() to complete.
     * @return False, with the cause in `errno` and the state unchanged, if the descriptor cannot be watched.
     */
    bool waitForConnection();

    /** @brief Enters the connected state and emits `connected`. Fails like waitForConnection(). */
    bool applyConnectedState();

    /** @brief Closes because of the peer or an error: received bytes can still be read. */
    void applyDisconnectedState(bool emitSignal);

    /** @brief Enters the error state and emits `errorOccurred`. */
    void failWithErrno(const std::string& prefix, int errorCode);

    void emitErrorOccurred(std::string message);

    /** @brief Called when a pending connect() fails. By default reports it and disconnects. */
    virtual void onConnectFailed(int errorCode);

    /** @brief Called when writing fails. By default reports it and disconnects. */
    virtual void onWriteFailed(int errorCode);

    /** @brief Emits the signals from the call that causes them instead of in a later turn. */
    void setDirectSignals() { m_directSignals = true; }

    /** @brief False for a descriptor that can only be written. Set it before opening. */
    void setReadable(bool readable) { m_readable = readable; }

    /** @brief Reads and delivers what is available now. */
    void readAvailable();

    /** @brief One write attempt; with @p dontWait it must not block. send(2) by default. */
    virtual ssize_t writeSome(int fd, const void* data, std::size_t size, bool dontWait);

    /** @brief One read attempt, which must not block. recv(2) by default. */
    virtual ssize_t readSome(int fd, void* buffer, std::size_t size);

    virtual ByteArray decodeIncoming(ByteArray data);

    virtual ByteArray encodeOutgoing(ByteArray data);

    virtual void onConnectionEstablished();

    virtual void onAboutToClose();

    virtual void onConnectionClosed();

    /** @brief From decodeIncoming(): deliver what was decoded, then disconnect. */
    void closeAfterDelivery();

    virtual void onBytesSent(std::size_t wireBytes);

    /** @brief Queues bytes that do not go through encodeOutgoing(). */
    void writeRaw(ByteArray data);

    void notifyBytesWritten(std::size_t written);

private:
    class Watcher;

    void handleEvents(std::uint32_t nativeEvents);
    void handleWatchFailure(int errorCode);
    bool enterWatchedState(StreamState state);
    bool flushPendingWrites();
    void handleReadable();
    void handleWritable();
    void deliverAndDisconnect(bool hasNewData);
    void drainWriteQueue();
    bool transitionToDisconnected(bool emitSignal);
    void updateInterestForState();
    void postSignal(Signal<> StreamDevice::* signal);
    void emitBytesWritten(std::size_t written);

private:
    Watcher* m_watcher = nullptr;  ///< Child node: moves and dies with this one.
    mutable std::mutex m_mutex;
    bool m_blocking = false;
    bool m_closeAfterDelivery = false;  ///< Owner thread only.
    bool m_directSignals = false;
    bool m_readable = true;
    std::uint64_t m_descriptorChanges = 0;  ///< Owner thread only.
    bool m_flushing = false;                ///< Owner thread only: reporting sent bytes.
    StreamState m_state = StreamState::Disconnected;
    std::string m_errorString;
    ByteArray::Storage m_readBuffer;
    std::deque<ByteArray> m_writeQueue;
};

}  // namespace snf
