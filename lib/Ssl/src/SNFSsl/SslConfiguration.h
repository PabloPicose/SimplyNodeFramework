#pragma once

/**
 * @file SslConfiguration.h
 * @brief TLS settings of a socket.
 * @ingroup SNFSsl
 */

#include <string>
#include <vector>

#include "SNFSsl/SslCertificate.h"
#include "SNFSsl/SslKey.h"

namespace snf {

/** @brief Whether the peer certificate must be valid. */
enum class SslPeerVerifyMode {
    Auto,        ///< `VerifyPeer` on a client, `VerifyNone` on a server.
    VerifyNone,  ///< Accept any certificate. The connection can be intercepted.
    VerifyPeer,  ///< Require a trusted certificate; a client also matches the peer name.
};

/** @brief Lowest TLS version a connection accepts. */
enum class SslProtocol {
    Tls12,
    Tls13
};

/**
 * @struct SslConfiguration
 * @ingroup SNFSsl
 * @brief Plain settings struct, applied when the handshake is prepared.
 */
struct SslConfiguration {
    /** @brief Certificate to present, leaf first, then intermediates. */
    std::vector<SslCertificate> localCertificateChain;
    /** @brief Key matching the leaf of `localCertificateChain`. */
    SslKey privateKey;
    /** @brief Trusted roots, in addition to the system ones if enabled. */
    std::vector<SslCertificate> caCertificates;
    /** @brief Client only: a server trusts just `caCertificates` for client certificates. */
    bool useSystemCaCertificates = true;
    SslPeerVerifyMode peerVerifyMode = SslPeerVerifyMode::Auto;
    SslProtocol minimumProtocol = SslProtocol::Tls12;
    /**
     * @brief ALPN protocols, most preferred first.
     *
     * A client offers them. A server picks its first one that the client offers,
     * and fails the handshake if there is none.
     */
    std::vector<std::string> alpnProtocols;
};

}  // namespace snf
