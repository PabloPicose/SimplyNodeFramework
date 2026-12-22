#include "SNFSsl/SslServer.h"

#include <algorithm>
#include <memory>
#include <utility>

#include "SNFCore/Timer.h"

namespace snf {

SslServer::SslServer(Node* parent) : TcpServer(parent) {}

SslServer::~SslServer() = default;

void SslServer::setSslConfiguration(SslConfiguration configuration) { m_configuration = std::move(configuration); }

const SslConfiguration& SslServer::sslConfiguration() const { return m_configuration; }

void SslServer::setHandshakeTimeout(std::chrono::milliseconds timeout) { m_handshakeTimeout = timeout; }

std::chrono::milliseconds SslServer::handshakeTimeout() const { return m_handshakeTimeout; }

TcpSocket* SslServer::createSocket(int acceptedFd) { return new SslSocket(acceptedFd); }

void SslServer::incomingConnection(TcpSocket* accepted)
{
    auto* socket = static_cast<SslSocket*>(accepted);
    socket->setSslConfiguration(m_configuration);
    m_handshakes.emplace_back(socket);

    // Disconnected again when the handshake ends, before the user gets the socket.
    struct Watch {
        Connection encrypted;
        Connection error;
        Connection disconnected;
        NodePtr<Timer> timer{nullptr};

        void end()
        {
            encrypted.disconnect();
            error.disconnect();
            disconnected.disconnect();
            if (timer) {
                timer->stop();
                timer->deleteLater();
            }
        }
    };
    const auto watch = std::make_shared<Watch>();
    const NodePtr<SslServer> server(this);
    const NodePtr<SslSocket> peer(socket);

    watch->encrypted = socket->encrypted.connect(server, [peer, watch](SslServer& self) {
        if (! peer) {
            return;
        }
        watch->end();
        auto& pending = self.m_handshakes;
        pending.erase(std::remove_if(pending.begin(),
                                     pending.end(),
                                     [&peer](const NodePtr<SslSocket>& other) { return other.get() == peer.get(); }),
                      pending.end());
        if (self.isListening()) {
            self.addPendingConnection(peer.get());
        } else {
            peer->deleteLater();
        }
    });

    watch->error = socket->errorOccurred.connect(server, [peer, watch](SslServer& self, const std::string& message) {
        if (peer && peer->state() != TcpSocketState::Connected) {
            watch->end();
            self.abortHandshake(peer.get(), message);
        }
    });

    watch->disconnected = socket->disconnected.connect(server, [peer, watch](SslServer& self) {
        if (peer) {
            watch->end();
            self.abortHandshake(peer.get(), "Connection closed during the TLS handshake");
        }
    });

    if (m_handshakeTimeout.count() > 0) {
        auto* timer = new Timer(socket);
        watch->timer = NodePtr<Timer>(timer);
        timer->setSingleShot(true);
        timer->timeout.connect(server, [peer, watch](SslServer& self) {
            if (peer) {
                watch->end();
                self.abortHandshake(peer.get(), "TLS handshake timed out");
            }
        });
        timer->start(m_handshakeTimeout);
    }

    socket->startServerEncryption();
    startedEncryptionHandshake.emit(socket);
}

std::size_t SslServer::queuedConnections() const
{
    const auto alive = std::count_if(m_handshakes.begin(), m_handshakes.end(), [](const NodePtr<SslSocket>& socket) {
        return static_cast<bool>(socket);
    });
    return TcpServer::queuedConnections() + static_cast<std::size_t>(alive);
}

void SslServer::abortHandshake(SslSocket* socket, const std::string& reason)
{
    m_handshakes.erase(
        std::remove_if(m_handshakes.begin(),
                       m_handshakes.end(),
                       [socket](const NodePtr<SslSocket>& other) { return ! other || other.get() == socket; }),
        m_handshakes.end());
    updateAccepting();
    socket->close();
    socket->deleteLater();
    errorOccurred.emit(reason);
}

}  // namespace snf
