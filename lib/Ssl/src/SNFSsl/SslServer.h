#pragma once

/**
 * @file SslServer.h
 * @brief TLS server.
 * @ingroup SNFSsl
 */

#include <chrono>
#include <string>
#include <vector>

#include "SNFCore/NodePtr.h"
#include "SNFNetwork/TcpServer.h"
#include "SNFSsl/SslConfiguration.h"
#include "SNFSsl/SslSocket.h"

namespace snf {

/**
 * @class SslServer
 * @ingroup SNFSsl
 * @brief A `TcpServer` whose pending connections are already encrypted.
 *
 * `newConnection` is emitted when a handshake succeeds, and every socket
 * returned by `nextPendingConnection()` is an `SslSocket`. It may already hold
 * data, so call `readAll()` after connecting to `readyRead`.
 *
 * A failed or timed out handshake deletes the socket and emits `errorOccurred`.
 * Handshakes in progress count against `maxPendingConnections()`.
 *
 * @code
 * snf::SslConfiguration configuration;
 * configuration.localCertificateChain = snf::SslCertificate::fromFile("server.pem");
 * configuration.privateKey = snf::SslKey::fromFile("server.key");
 *
 * snf::SslServer server;
 * server.setSslConfiguration(configuration);
 * server.listen(snf::HostAddress::AnyIPv4, 8443);
 * server.newConnection.connect([&]() {
 *     auto* peer = static_cast<snf::SslSocket*>(server.nextPendingConnection());
 * });
 * @endcode
 */
class SslServer : public TcpServer
{
public:
    explicit SslServer(Node* parent = nullptr);
    ~SslServer() override;

    /** @brief Sets the configuration of the connections accepted from now on. */
    void setSslConfiguration(SslConfiguration configuration);
    const SslConfiguration& sslConfiguration() const;

    /** @brief Sets how long a handshake may take. Zero or less means no limit. Default: 5 s. */
    void setHandshakeTimeout(std::chrono::milliseconds timeout);
    std::chrono::milliseconds handshakeTimeout() const;

    /**
     * @brief Emitted synchronously when a handshake starts.
     *
     * Connect here to the socket's `sslErrors` to inspect or ignore errors of
     * client certificates. The socket belongs to the server until it is returned
     * by `nextPendingConnection()`; a slot must not `delete` the server.
     */
    Signal<SslSocket*> startedEncryptionHandshake;

protected:
    /** @cond INTERNAL */
    TcpSocket* createSocket(int acceptedFd) override;
    void incomingConnection(TcpSocket* socket) override;
    std::size_t queuedConnections() const override;
    /** @endcond */

private:
    void abortHandshake(SslSocket* socket, const std::string& reason);

private:
    SslConfiguration m_configuration;
    std::chrono::milliseconds m_handshakeTimeout{5000};
    std::vector<NodePtr<SslSocket>> m_handshakes;
};

}  // namespace snf
