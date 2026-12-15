#pragma once

#include "SNFNetwork/HostAddress.h"
#include "SNFWebSocket/WebSocket.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace snf {

class TcpSocket;

namespace websocket::detail {

class WebSocketBackend
{
public:
    virtual ~WebSocketBackend() = default;

    virtual void connectToHost(const HostAddress& address, std::uint16_t port, const std::string& path) = 0;
    /** @return `Ok`, or `NotConnected` or `SendFailed` (a partial write counts as `SendFailed`). */
    virtual Result<void, NetworkError> sendTextMessage(const std::string& message) = 0;
    /** @return The same as sendTextMessage(). */
    virtual Result<void, NetworkError> sendBinaryMessage(const std::vector<std::uint8_t>& data) = 0;
    /** @return As sendTextMessage(), plus `MessageTooLarge` (payload over 125 bytes) and `Unsupported` (browser). */
    virtual Result<void, NetworkError> ping(const std::vector<std::uint8_t>& payload) = 0;
    virtual void close() = 0;

    virtual bool isOpen() const = 0;
    virtual bool isValid() const = 0;
    virtual WebSocketState state() const = 0;
    virtual HostAddress peerAddress() const = 0;
    virtual std::uint16_t peerPort() const = 0;
    virtual std::size_t bytesToWrite() const { return 0; }

#ifdef __EMSCRIPTEN__
    virtual void connectToCurrentOrigin(const std::string& path) = 0;
    virtual void connectToCurrentHost(std::uint16_t port, const std::string& path) = 0;
#endif

#ifdef SNF_HAS_SSL
    virtual void connectToHostEncrypted(const HostAddress& address,
                                        std::uint16_t port,
                                        const std::string& path,
                                        const std::string& peerVerifyName) = 0;
    virtual void setSslConfiguration(SslConfiguration configuration) = 0;
    virtual void ignoreSslErrors() = 0;
    virtual void ignoreSslErrors(std::vector<SslError> errors) = 0;
#endif

    // initialData: bytes that followed the Upgrade request in the same read.
    virtual void beginServerConnection(std::string initialData) = 0;
};

std::unique_ptr<WebSocketBackend> createWebSocketBackend(WebSocket& owner);

#ifndef __EMSCRIPTEN__
std::unique_ptr<WebSocketBackend> createWebSocketNativeBackend(WebSocket& owner,
                                                               std::unique_ptr<TcpSocket> acceptedSocket);
#endif

}  // namespace websocket::detail

}  // namespace snf
