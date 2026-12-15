#include "SNFCore/Pipe.h"

#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>

namespace snf {

Pipe::Pipe(Node* parent) : StreamDevice(false, parent) { setDirectSignals(); }

Pipe::~Pipe() { close(); }

void Pipe::openForReading(int fd)
{
    close();
    setReadable(true);
    adoptDescriptor(fd);
}

void Pipe::openForWriting(int fd)
{
    close();
    setReadable(false);
    adoptDescriptor(fd);
}

bool Pipe::isOpen() const { return streamState() == StreamState::Connected; }

void Pipe::readPending() { readAvailable(); }

ssize_t Pipe::writeSome(int fd, const void* data, std::size_t size, bool /*dontWait*/)
{
    // There is no MSG_NOSIGNAL for pipes: hold SIGPIPE back in this thread and discard the one
    // that this write raises.
    sigset_t pipeSignal;
    sigemptyset(&pipeSignal);
    sigaddset(&pipeSignal, SIGPIPE);
    sigset_t previousMask;
    ::pthread_sigmask(SIG_BLOCK, &pipeSignal, &previousMask);
    sigset_t pending;
    ::sigpending(&pending);
    const bool wasPending = sigismember(&pending, SIGPIPE) == 1;

    const ssize_t written = ::write(fd, data, size);
    const int errorCode = errno;

    if (written < 0 && errorCode == EPIPE && ! wasPending) {
        const timespec noWait{};
        ::sigtimedwait(&pipeSignal, nullptr, &noWait);
    }
    ::pthread_sigmask(SIG_SETMASK, &previousMask, nullptr);

    errno = errorCode;
    return written;
}

ssize_t Pipe::readSome(int fd, void* buffer, std::size_t size)
{
    // read() would wait on a blocking pipe with nothing to deliver.
    pollfd ready{fd, POLLIN, 0};
    if (::poll(&ready, 1, 0) == 0) {
        errno = EAGAIN;
        return -1;
    }
    return ::read(fd, buffer, size);
}

void Pipe::onWriteFailed(int errorCode)
{
    // The reader going away is how a pipe ends, not an error.
    if (errorCode == EPIPE) {
        applyDisconnectedState(true);
        return;
    }
    StreamDevice::onWriteFailed(errorCode);
}

}  // namespace snf
