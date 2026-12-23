/**
 * @file Pipe.h
 * @brief One end of a pipe as an event-driven stream.
 */

#pragma once

#include "SNFCore/StreamDevice.h"

namespace snf {

/**
 * @brief StreamDevice over the read or the write end of a pipe.
 *
 * Unlike the sockets, its signals are emitted directly, from the call or the event that causes
 * them, so that the data read by readPending() is delivered before it returns. Writing to a pipe
 * without readers closes it; it does not raise `SIGPIPE`.
 */
class Pipe final : public StreamDevice
{
public:
    explicit Pipe(Node* parent = nullptr);
    ~Pipe() override;

    /** @brief Takes ownership of the read end of a pipe, closing the current descriptor. False if it cannot be used. */
    bool openForReading(int fd);

    /** @brief Takes ownership of the write end of a pipe, closing the current descriptor. False if it cannot be used.
     */
    bool openForWriting(int fd);

    /** @brief Closes the descriptor like a peer that went away: the bytes not yet read stay readable. */
    void finish();

    /** @brief Reads what is available now, without waiting for the loop. Call it from the owner. */
    void readPending();

protected:
    ssize_t writeSome(int fd, const void* data, std::size_t size, bool dontWait) override;
    ssize_t readSome(int fd, void* buffer, std::size_t size) override;
    void onWriteFailed(int errorCode) override;
};

}  // namespace snf
