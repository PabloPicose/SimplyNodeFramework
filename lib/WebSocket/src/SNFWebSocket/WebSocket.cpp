#include "SNFWebSocket/WebSocket.h"

#ifndef __EMSCRIPTEN__
#include "SNFNetwork/TcpSocket.h"
#endif

#include "SNFWebSocket/WebSocketBackend.h"

#include <utility>

namespace snf {

WebSocket::WebSocket(Node* parent)
    : Node(parent), m_backend(websocket::detail::createWebSocketBackend(*this))
{
}

#ifndef __EMSCRIPTEN__
WebSocket::WebSocket(std::unique_ptr<TcpSocket> acceptedSocket, Node* parent)
    : Node(parent),
      m_backend(websocket::detail::createWebSocketNativeBackend(*this, std::move(acceptedSocket)))
{
}
#endif

WebSocket::~WebSocket()
{
    close();
}

void WebSocket::connectToHost(const HostAddress& address, std::uint16_t port, const std::string& path)
{
    m_backend->connectToHost(address, port, path);
}

#ifdef SNF_HAS_SSL
void WebSocket::connectToHostEncrypted(const HostAddress& address,
                                       std::uint16_t port,
                                       const std::string& path,
                                       const std::string& peerVerifyName)
{
    m_backend->connectToHostEncrypted(address, port, path, peerVerifyName);
}

void WebSocket::setSslConfiguration(SslConfiguration configuration)
{
    m_backend->setSslConfiguration(std::move(configuration));
}

void WebSocket::ignoreSslErrors() { m_backend->ignoreSslErrors(); }

void WebSocket::ignoreSslErrors(std::vector<SslError> errors) { m_backend->ignoreSslErrors(std::move(errors)); }
#endif

#ifdef __EMSCRIPTEN__
void WebSocket::connectToCurrentOrigin(const std::string& path)
{
    m_backend->connectToCurrentOrigin(path);
}

void WebSocket::connectToCurrentHost(std::uint16_t port, const std::string& path)
{
    m_backend->connectToCurrentHost(port, path);
}
#endif

namespace {
Result<void, NetworkError> noBackend()
{
    return Result<void, NetworkError>::err({NetworkError::Code::NotConnected, "The WebSocket has no backend", 0});
}
}  // namespace

Result<void, NetworkError> WebSocket::sendTextMessage(const std::string& message)
{
    return m_backend ? m_backend->sendTextMessage(message) : noBackend();
}

Result<void, NetworkError> WebSocket::sendBinaryMessage(const std::vector<std::uint8_t>& data)
{
    return m_backend ? m_backend->sendBinaryMessage(data) : noBackend();
}

Result<void, NetworkError> WebSocket::ping(const std::vector<std::uint8_t>& payload)
{
    return m_backend ? m_backend->ping(payload) : noBackend();
}

void WebSocket::close()
{
    if (m_backend) {
        m_backend->close();
    }
}

bool WebSocket::isOpen() const
{
    return m_backend && m_backend->isOpen();
}

bool WebSocket::isValid() const
{
    return m_backend && m_backend->isValid();
}

WebSocketState WebSocket::state() const
{
    return m_backend ? m_backend->state() : WebSocketState::Closed;
}

HostAddress WebSocket::peerAddress() const
{
    return m_backend ? m_backend->peerAddress() : HostAddress();
}

std::uint16_t WebSocket::peerPort() const
{
    return m_backend ? m_backend->peerPort() : 0;
}

std::size_t WebSocket::bytesToWrite() const
{
    return m_backend ? m_backend->bytesToWrite() : 0;
}

void WebSocket::beginServerConnection(std::string initialData)
{
    m_backend->beginServerConnection(std::move(initialData));
}

}  // namespace snf
