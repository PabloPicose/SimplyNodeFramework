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
    VerifyNone,  ///< Accept any certificate. The connection can be intercepted.
    VerifyPeer,  ///< Require a trusted certificate matching the peer name.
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
    bool useSystemCaCertificates = true;
    SslPeerVerifyMode peerVerifyMode = SslPeerVerifyMode::VerifyPeer;
    SslProtocol minimumProtocol = SslProtocol::Tls12;
    /** @brief ALPN protocols to offer, most preferred first. */
    std::vector<std::string> alpnProtocols;
};

}  // namespace snf
