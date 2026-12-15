#pragma once

/**
 * @file NetworkError.h
 * @brief Cause of a failed synchronous network operation.
 * @ingroup SNFNetwork_Util
 */

#include <cerrno>
#include <cstring>
#include <string>
#include <utility>

namespace snf {

/**
 * @struct NetworkError
 * @ingroup SNFNetwork_Util
 * @brief Why a synchronous network operation failed, returned inside a `Result`.
 *
 * `sysError` holds the `errno` value, or the `getaddrinfo()` code for
 * `Code::ResolveFailed`. It is 0 when the failure has no system cause.
 */
struct NetworkError {
    enum class Code {
        InvalidAddress,        ///< The host, path or port is empty or malformed.
        ResolveFailed,         ///< Name resolution failed or returned no address.
        AddressInUse,          ///< The address or port is already bound.
        AddressNotAvailable,   ///< The address does not belong to this machine.
        PermissionDenied,      ///< Not allowed to bind or send (for example a privileged port).
        PathTooLong,           ///< The local socket path does not fit in `sockaddr_un`.
        SocketFailed,          ///< `socket()`, `listen()` or another call failed.
        NotConnected,          ///< The socket is not connected or the connection is closed.
        MessageTooLarge,       ///< The message exceeds what the protocol or socket accepts.
        WouldBlock,            ///< Temporary failure: try again later.
        Unsupported,           ///< Not available on this platform or build.
        SendFailed,            ///< The data could not be sent.
        Unknown,
    };

    Code code = Code::Unknown;
    std::string message;  ///< Includes the context and, when known, the system error text.
    int sysError = 0;

    /** @brief Builds an error from an `errno` value; `context` prefixes the message. */
    static NetworkError fromErrno(int err, const std::string& context)
    {
        NetworkError error;
        error.sysError = err;
        error.message = context + ": " + std::strerror(err);

        switch (err) {
        case EADDRINUSE:
            error.code = Code::AddressInUse;
            break;
        case EADDRNOTAVAIL:
            error.code = Code::AddressNotAvailable;
            break;
        case EACCES:
        case EPERM:
            error.code = Code::PermissionDenied;
            break;
        case ENAMETOOLONG:
            error.code = Code::PathTooLong;
            break;
        case EAGAIN:
#if EWOULDBLOCK != EAGAIN
        case EWOULDBLOCK:
#endif
        case EINTR:
            error.code = Code::WouldBlock;
            break;
        case EMSGSIZE:
            error.code = Code::MessageTooLarge;
            break;
        case ENOTCONN:
        case EPIPE:
            error.code = Code::NotConnected;
            break;
        default:
            error.code = Code::SocketFailed;
            break;
        }
        return error;
    }
};

}  // namespace snf
