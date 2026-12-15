#pragma once

/**
 * @file HostAddress.h
 * @brief Host address representation and resolution helper.
 * @ingroup SNFNetwork_Util
 */

#include <SNFCore/Result.h>
#include <SNFNetwork/NetworkError.h>

#include <cstdint>
#include <string>
#include <vector>

struct sockaddr_storage;

namespace snf {

/**
 * @enum HostResolveMode
 * @ingroup SNFNetwork_Util
 * @brief Selects whether the address should be resolved for connecting or binding.
 */
enum class HostResolveMode {
    Connect, ///< Resolve for outgoing connections.
    Bind,    ///< Resolve for server-side binding.
};

/**
 * @class HostAddress
 * @ingroup SNFNetwork_Util
 * @brief Wraps a hostname or IP address string and resolves it to
 *        `sockaddr_storage` entries when the platform supports native
 *        socket-style resolution.
 *
 * Several common addresses are provided as static constants:
 * @code
 * HostAddress::LocalHost     // "127.0.0.1"
 * HostAddress::LocalHostIPv6 // "::1"
 * HostAddress::AnyIPv4       // "0.0.0.0"  (bind to all IPv4 interfaces)
 * HostAddress::AnyIPv6       // "::"       (bind to all IPv6 interfaces)
 * @endcode
 */
class HostAddress final
{
public:
    /** @brief Constructs a HostAddress from a hostname or IP string. */
    explicit HostAddress(std::string host = {});

    static const HostAddress LocalHost;     ///< IPv4 loopback: `127.0.0.1`.
    static const HostAddress LocalHostIPv6; ///< IPv6 loopback: `::1`.
    static const HostAddress AnyIPv4;       ///< Bind to all IPv4 interfaces: `0.0.0.0`.
    static const HostAddress AnyIPv6;       ///< Bind to all IPv6 interfaces: `::`.  

    /** @brief Returns the raw hostname/IP string. */
    const std::string& host() const;

    /** @brief Returns the host string in display/serialization form. */
    std::string toString() const;

    /** @brief Returns `true` if no host string has been set. */
    bool isEmpty() const;

    /**
     * @brief Returns true if the stored host is syntactically valid.
     *
     * Validation is local and deterministic: it accepts IPv4 literals, IPv6
     * literals, and ASCII DNS hostnames. It does not perform DNS resolution,
     * so an otherwise valid hostname may still fail in `resolve()`.
     */
    bool isValid() const;

    /**
     * @brief Validates a host string without constructing a HostAddress.
     *
     * Empty strings are considered invalid here. `resolve()` still supports an
     * empty host for `HostResolveMode::Bind`, where it maps to the system's
     * passive wildcard address.
     */
    static bool isValidHost(const std::string& host);

    /**
     * @brief Resolves the host string to a list of `sockaddr_storage` entries.
     *
     * Native builds use the platform resolver. WebAssembly/browser builds do
     * not perform DNS-style native resolution here; numeric IPv4/IPv6 literals
     * are converted locally, while hostnames return a clear failure so browser
     * APIs such as WebSocket can resolve them through their URL layer.
     *
     * @param port Port number to embed in the resolved addresses.
     * @param mode `Connect` or `Bind`; affects `AI_PASSIVE` hint.
     * @return The resolved addresses (never empty), or a `NetworkError`:
     *         `InvalidAddress` for an empty host in `Connect` mode,
     *         `ResolveFailed` (with the `getaddrinfo()` code in `sysError`) when
     *         resolution fails or returns nothing, and `Unsupported` for a
     *         hostname in WebAssembly builds.
     */
    Result<std::vector<sockaddr_storage>, NetworkError> resolve(std::uint16_t port, HostResolveMode mode) const;

private:
    std::string m_host;
};

}  // namespace snf
