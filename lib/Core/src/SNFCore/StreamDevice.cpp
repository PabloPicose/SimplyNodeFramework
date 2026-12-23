#include "SNFCore/StreamDevice.h"

#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <utility>

#include "SNFCore/Executor.h"
#include "SNFCore/FileDescriptor.h"
#include "SNFCore/IOEvent.h"
#include "SNFCore/NodePtr.h"

namespace snf {

/** @brief Forwards the raw readiness of the descriptor, so that one wakeup is handled as a whole. */
class StreamDevice::Watcher final : public IOEvent
{
public:
    explicit Watcher(StreamDevice* device) : IOEvent(device), m_device(device) {}

    using IOEvent::tryStart;

private:
    void handleEvents(std::uint32_t nativeEvents) override { m_device->handleEvents(nativeEvents); }
    void handleWatchFailure(int errorCode) override { m_device->handleWatchFailure(errorCode); }

    StreamDevice* m_device;
};

StreamDevice::StreamDevice(bool blocking, Node* parent) : IODevice(parent), m_blocking(blocking)
{
    m_watcher = new Watcher(this);
    m_watcher->setInterest(IOEventFlags::Read | IOEventFlags::Error | IOEventFlags::HangUp);
}

StreamDevice::StreamDevice(Node* parent) : StreamDevice(false, parent) {}

StreamDevice::~StreamDevice() = default;

void StreamDevice::update() {}

int StreamDevice::descriptor() const { return m_watcher->descriptor(); }

StreamDevice::StreamState StreamDevice::streamState() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

void StreamDevice::setStreamState(StreamState state)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_state = state;
}

bool StreamDevice::openDescriptor(int fd)
{
    if (! FileDescriptor::setBlocking(fd, isBlocking())) {
        const int errorCode = errno;
        ::close(fd);
        errno = errorCode;
        return false;
    }

    ++m_descriptorChanges;
    m_watcher->setDescriptor(fd);
    return true;
}

bool StreamDevice::adoptDescriptor(int fd)
{
    if (fd < 0) {
        failWithErrno("Invalid adopted descriptor", EINVAL);
        return false;
    }

    if (! openDescriptor(fd)) {
        failWithErrno("Failed to configure adopted descriptor", errno);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_readBuffer.clear();
    }
    if (! enterWatchedState(StreamState::Connected)) {
        const int errorCode = errno;
        releaseDescriptor();
        failWithErrno("Failed to watch adopted descriptor", errorCode);
        return false;
    }
    return true;
}

bool StreamDevice::enterWatchedState(StreamState state)
{
    const StreamState previous = streamState();
    setStreamState(state);
    // Set even if the flags are the default ones: a reused device may have other ones.
    updateInterestForState();
    const int errorCode = m_watcher->tryStart();
    if (errorCode != 0) {
        setStreamState(previous);
        errno = errorCode;
        return false;
    }
    return true;
}

void StreamDevice::releaseDescriptor()
{
    ++m_descriptorChanges;
    m_watcher->stop();
    m_watcher->setDescriptor(-1);
}

bool StreamDevice::waitForConnection() { return enterWatchedState(StreamState::Connecting); }

void StreamDevice::handleWatchFailure(int errorCode)
{
    // Without readiness events the device would stay silent for ever.
    const NodePtr<StreamDevice> self(this);
    emitErrorOccurred(std::string("Failed to watch the descriptor: ") + std::strerror(errorCode));
    if (self) {
        applyDisconnectedState(true);
    }
}

void StreamDevice::onConnectFailed(int errorCode)
{
    // Keep the state, so that `disconnected` follows the error.
    emitErrorOccurred(std::string("connect() failed: ") + std::strerror(errorCode));
    applyDisconnectedState(true);
}

void StreamDevice::onWriteFailed(int errorCode)
{
    // Not failWithErrno(): leaving Connected first would suppress `disconnected`.
    emitErrorOccurred(std::string("send() failed: ") + std::strerror(errorCode));
    applyDisconnectedState(true);
}

void StreamDevice::readAvailable()
{
    if (streamState() == StreamState::Connected) {
        handleReadable();
    }
}

ssize_t StreamDevice::writeSome(int fd, const void* data, std::size_t size, bool dontWait)
{
    int flags = MSG_NOSIGNAL;
    if (dontWait) {
        flags = static_cast<int>(static_cast<unsigned>(flags) | static_cast<unsigned>(MSG_DONTWAIT));
    }
    return ::send(fd, data, size, flags);
}

ssize_t StreamDevice::readSome(int fd, void* buffer, std::size_t size)
{
    // The caller reads until there is nothing left, also on a blocking socket.
    return ::recv(fd, buffer, size, MSG_DONTWAIT);
}

void StreamDevice::handleEvents(std::uint32_t nativeEvents)
{
    constexpr std::uint32_t failureEvents = EPOLLERR | EPOLLHUP | EPOLLRDHUP;

    if (streamState() == StreamState::Connecting) {
        if ((nativeEvents & (failureEvents | EPOLLOUT)) == 0u) {
            return;
        }

        int socketError = 0;
        socklen_t length = sizeof(socketError);
        const int fd = descriptor();
        if (fd < 0 || ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socketError, &length) < 0) {
            socketError = errno;
        }

        if (socketError != 0) {
            onConnectFailed(socketError);
        } else if (! applyConnectedState()) {
            onConnectFailed(errno);
        }
        return;
    }

    // A peer that writes and closes right away delivers its last bytes in the
    // same wakeup as the hang-up. Drain them first; handleReadable() reports
    // the disconnect itself once the read returns 0.
    if (m_readable && (nativeEvents & (EPOLLIN | failureEvents)) != 0u && streamState() == StreamState::Connected) {
        const NodePtr<StreamDevice> self(this);
        const std::uint64_t changes = m_descriptorChanges;
        handleReadable();
        // A slot may have reopened the device: the rest of this wakeup belongs to the old descriptor.
        if (! self || changes != m_descriptorChanges || streamState() != StreamState::Connected) {
            return;
        }
    }

    if ((nativeEvents & failureEvents) != 0u) {
        applyDisconnectedState(true);
        return;
    }

    if ((nativeEvents & EPOLLOUT) != 0u && streamState() == StreamState::Connected) {
        handleWritable();
    }
}

void StreamDevice::setBlocking(bool blocking)
{
    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        owner->post([self = NodePtr<StreamDevice>(this), blocking]() {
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

    if (fd >= 0 && ! FileDescriptor::setBlocking(fd, blocking)) {
        failWithErrno("Failed to set socket mode", errno);
    }
}

bool StreamDevice::isBlocking() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_blocking;
}

void StreamDevice::close()
{
    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        owner->post([self = NodePtr<StreamDevice>(this)]() {
            if (self) {
                self->close();
            }
        });
        return;
    }

    if (streamState() == StreamState::Connected) {
        onAboutToClose();
        drainWriteQueue();
    }

    // False if a send failure above already disconnected.
    const bool shouldEmit = transitionToDisconnected(true);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_readBuffer.clear();
    }
    releaseDescriptor();

    if (shouldEmit) {
        postSignal(&StreamDevice::disconnected);
    }
}

std::size_t StreamDevice::write(ByteArray data)
{
    if (data.remainingSize() == 0) {
        return 0;
    }

    const std::size_t acceptedBytes = data.remainingSize();

    if (Executor* owner = ownerExecutor(); owner && ! owner->isCurrent()) {
        const bool canQueue = [this]() {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_state == StreamState::Connected || m_state == StreamState::Connecting;
        }();

        if (! canQueue) {
            return 0;
        }

        owner->post([self = NodePtr<StreamDevice>(this), pending = std::move(data)]() mutable {
            if (self) {
                self->write(std::move(pending));
            }
        });
        return acceptedBytes;
    }

    {
        const StreamState current = streamState();
        if (current != StreamState::Connected && current != StreamState::Connecting) {
            return 0;
        }
    }

    writeRaw(encodeOutgoing(std::move(data)));
    return acceptedBytes;
}

std::size_t StreamDevice::write(const std::vector<std::uint8_t>& data) { return write(ByteArray(data)); }

std::size_t StreamDevice::write(const std::string& data) { return write(ByteArray(data)); }

void StreamDevice::writeRaw(ByteArray data)
{
    if (data.remainingSize() == 0) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_state != StreamState::Connected && m_state != StreamState::Connecting) {
            return;
        }
        m_writeQueue.push_back(std::move(data));
    }

    const NodePtr<StreamDevice> self(this);
    flushPendingWrites();
    if (self) {
        updateInterestForState();
    }
}

ByteArray StreamDevice::decodeIncoming(ByteArray data) { return data; }

ByteArray StreamDevice::encodeOutgoing(ByteArray data) { return data; }

void StreamDevice::onConnectionEstablished() {}

void StreamDevice::onConnectionClosed() {}

void StreamDevice::closeAfterDelivery() { m_closeAfterDelivery = true; }

void StreamDevice::onAboutToClose() {}

void StreamDevice::onBytesSent(std::size_t wireBytes) { emitBytesWritten(wireBytes); }

void StreamDevice::notifyBytesWritten(std::size_t written) { emitBytesWritten(written); }

std::size_t StreamDevice::bytesToWrite() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::size_t total = 0;
    for (const ByteArray& chunk : m_writeQueue) {
        total += chunk.remainingSize();
    }
    return total;
}

bool StreamDevice::isOpen() const { return streamState() == StreamState::Connected; }

std::size_t StreamDevice::bytesAvailable() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_readBuffer.size();
}

std::string StreamDevice::errorString() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_errorString;
}

ByteArray StreamDevice::readAll()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    ByteArray::Storage output;
    output.swap(m_readBuffer);
    return ByteArray(std::move(output));
}

bool StreamDevice::flushPendingWrites()
{
    // Sending while connecting would consume the connect() error. A write from a `bytesWritten`
    // slot only queues: the loop sends it in a later turn, so that such calls do not nest.
    const int fd = descriptor();
    if (m_flushing || fd < 0 || streamState() != StreamState::Connected) {
        return false;
    }

    std::size_t sent = 0;
    int writeError = 0;
    bool drained = false;
    while (true) {
        const std::byte* remainingData = nullptr;
        std::size_t remainingSize = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            while (! m_writeQueue.empty() && m_writeQueue.front().fullyConsumed()) {
                m_writeQueue.pop_front();
            }

            if (m_writeQueue.empty()) {
                drained = true;
                break;
            }

            remainingData = m_writeQueue.front().remainingData();
            remainingSize = m_writeQueue.front().remainingSize();
        }

        const ssize_t written = writeSome(fd, remainingData, remainingSize, false);
        if (written > 0) {
            std::lock_guard<std::mutex> lock(m_mutex);
            const std::size_t consumed = static_cast<std::size_t>(written);
            sent += consumed;
            if (! m_writeQueue.empty()) {
                m_writeQueue.front().advance(consumed);
                if (m_writeQueue.front().fullyConsumed()) {
                    m_writeQueue.pop_front();
                }
            }
            continue;
        }

        if (written < 0 && errno == EINTR) {
            continue;
        }

        if (written >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            writeError = errno;
        }
        break;
    }

    // Reported once, after the loop: a slot may close, reopen or destroy the device.
    const std::uint64_t changes = m_descriptorChanges;
    if (sent > 0) {
        const NodePtr<StreamDevice> self(this);
        m_flushing = true;
        onBytesSent(sent);
        if (! self) {
            return false;
        }
        m_flushing = false;
    }

    if (writeError != 0 && changes == m_descriptorChanges) {
        onWriteFailed(writeError);
    }
    return drained;
}

void StreamDevice::handleReadable()
{
    const int fd = descriptor();
    if (fd < 0) {
        return;
    }

    ByteArray::Storage received;
    bool peerClosed = false;
    int readError = 0;
    std::byte buffer[4096];
    while (true) {
        const ssize_t readBytes = readSome(fd, buffer, sizeof(buffer));
        if (readBytes > 0) {
            received.insert(received.end(), buffer, buffer + readBytes);
            continue;
        }

        if (readBytes == 0) {
            peerClosed = true;
            break;
        }

        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }

        if (errno == EINTR) {
            continue;
        }

        readError = errno;
        break;
    }

    bool appended = false;
    m_closeAfterDelivery = false;
    if (! received.empty()) {
        const NodePtr<StreamDevice> self(this);
        ByteArray decoded = decodeIncoming(ByteArray(std::move(received)));

        // decodeIncoming() may have closed or destroyed the socket.
        if (! self || streamState() != StreamState::Connected) {
            return;
        }

        if (decoded.remainingSize() > 0) {
            const std::byte* begin = decoded.remainingData();
            std::lock_guard<std::mutex> lock(m_mutex);
            m_readBuffer.insert(m_readBuffer.end(), begin, begin + decoded.remainingSize());
            appended = true;
        }
    }

    if (readError != 0) {
        emitErrorOccurred(std::string("recv() failed: ") + std::strerror(readError));
        deliverAndDisconnect(appended);
        return;
    }

    if (peerClosed || m_closeAfterDelivery) {
        deliverAndDisconnect(appended);
        return;
    }

    if (appended) {
        postSignal(&StreamDevice::readyRead);
    }
}

void StreamDevice::deliverAndDisconnect(bool hasNewData)
{
    // Disconnect first, so a readyRead slot can safely reconnect this socket.
    const bool shouldEmit = transitionToDisconnected(true);
    releaseDescriptor();

    const NodePtr<StreamDevice> self(this);
    if (hasNewData) {
        postSignal(&StreamDevice::readyRead);
    }
    if (shouldEmit && self) {
        postSignal(&StreamDevice::disconnected);
    }
}

void StreamDevice::drainWriteQueue()
{
    const int fd = descriptor();
    std::lock_guard<std::mutex> lock(m_mutex);
    while (fd >= 0 && ! m_writeQueue.empty()) {
        ByteArray& front = m_writeQueue.front();
        if (front.fullyConsumed()) {
            m_writeQueue.pop_front();
            continue;
        }

        const ssize_t written = writeSome(fd, front.remainingData(), front.remainingSize(), true);
        if (written > 0) {
            front.advance(static_cast<std::size_t>(written));
        } else if (written == 0 || errno != EINTR) {
            return;
        }
    }
}

void StreamDevice::handleWritable()
{
    const NodePtr<StreamDevice> self(this);
    flushPendingWrites();
    if (self) {
        updateInterestForState();
    }
}

bool StreamDevice::applyConnectedState()
{
    if (! enterWatchedState(StreamState::Connected)) {
        return false;
    }

    onConnectionEstablished();
    postSignal(&StreamDevice::connected);

    flushPendingWrites();
    updateInterestForState();
    return true;
}

void StreamDevice::applyDisconnectedState(bool emitSignal)
{
    // Remote close or error: keep bytes that were already received so that a
    // readyRead/disconnected slot can still read them.
    const bool shouldEmit = transitionToDisconnected(emitSignal);

    releaseDescriptor();

    if (shouldEmit) {
        postSignal(&StreamDevice::disconnected);
    }
}

bool StreamDevice::transitionToDisconnected(bool emitSignal)
{
    bool wasActive = false;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        changed = m_state != StreamState::Disconnected;
        wasActive = m_state == StreamState::Connected || m_state == StreamState::Connecting;
        m_state = StreamState::Disconnected;
        m_writeQueue.clear();
    }

    if (changed) {
        onConnectionClosed();
    }

    return emitSignal && wasActive;
}

void StreamDevice::failWithErrno(const std::string& prefix, int errorCode)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state = StreamState::Error;
    }

    emitErrorOccurred(prefix + ": " + std::strerror(errorCode));
}

void StreamDevice::updateInterestForState()
{
    IOEventFlags flags = IOEventFlags::Error | IOEventFlags::HangUp;

    if (streamState() == StreamState::Connecting) {
        flags |= IOEventFlags::Write;
    }

    if (streamState() == StreamState::Connected) {
        if (m_readable) {
            flags |= IOEventFlags::Read;
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        if (! m_writeQueue.empty()) {
            flags |= IOEventFlags::Write;
        }
    }

    m_watcher->setInterest(flags);
}

void StreamDevice::postSignal(Signal<> StreamDevice::* signal)
{
    if (Executor* owner = ownerExecutor(); owner && ! m_directSignals) {
        detail::postToNodeOwner(NodePtr<StreamDevice>(this), [signal](StreamDevice& self) { (self.*signal).emit(); });
        return;
    }

    (this->*signal).emit();
}

void StreamDevice::emitBytesWritten(std::size_t written)
{
    if (Executor* owner = ownerExecutor(); owner && ! m_directSignals) {
        detail::postToNodeOwner(NodePtr<StreamDevice>(this),
                                [written](StreamDevice& self) { self.bytesWritten.emit(written); });
        return;
    }

    bytesWritten.emit(written);
}

void StreamDevice::emitErrorOccurred(std::string message)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_errorString = message;
    }

    if (Executor* owner = ownerExecutor(); owner && ! m_directSignals) {
        detail::postToNodeOwner(NodePtr<StreamDevice>(this), [message = std::move(message)](StreamDevice& self) {
            self.errorOccurred.emit(message);
        });
        return;
    }

    errorOccurred.emit(message);
}

}  // namespace snf
