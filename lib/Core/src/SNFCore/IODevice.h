/**
 * @file IODevice.h
 * @brief Common interface of the classes that read and write bytes.
 */

#pragma once

#include <cstddef>
#include <string>

#include "SNFCore/ByteArray.h"
#include "SNFCore/Connection.h"
#include "SNFCore/Node.h"

namespace snf {

/**
 * @brief Base of File and StreamDevice: what code needs to move bytes without knowing where they go.
 *
 * It holds only what every device can do. Opening is not part of it, because a file is opened with
 * a mode and a socket connects. A device that has no notion of "data arrived" (File) never emits
 * `readyRead`.
 *
 * Call write() and readAll() from the thread that owns the node. StreamDevice posts calls made from
 * elsewhere to the owner; File does not.
 */
class IODevice : public Node
{
public:
    ~IODevice() override = default;

    /** @brief Whether the device can be read from or written to now. */
    virtual bool isOpen() const = 0;

    /**
     * @brief Closes the device.
     *
     * A StreamDevice sends what the peer accepts without waiting and then closes; a File closes at once.
     */
    virtual void close() = 0;

    /** @brief Writes @p data. Returns the accepted bytes, 0 if the device does not accept them. */
    virtual std::size_t write(ByteArray data) = 0;

    /** @brief Takes everything that can be read now. Empty if there is nothing or on failure. */
    virtual ByteArray readAll() = 0;

    /** @brief Bytes that readAll() would return now. */
    virtual std::size_t bytesAvailable() const = 0;

    /** @brief Describes the last error of the device, or is empty if there was none. */
    virtual std::string errorString() const = 0;

    Signal<> readyRead;                 ///< Emitted when data is available. Never emitted by File.
    Signal<std::size_t> bytesWritten;   ///< Emitted with the number of bytes successfully written.
    Signal<std::string> errorOccurred;  ///< Emitted with a message when an error occurs.

protected:
    explicit IODevice(Node* parent = nullptr) : Node(parent) {}
};

}  // namespace snf
