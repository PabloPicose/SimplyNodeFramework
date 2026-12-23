#pragma once

/**
 * @file WebSocket.h
 * @brief Event-driven WebSocket connection for local ws:// communication.
 * @ingroup SNFWebSocket
 */

#include "SNFCore/Connection.h"
#include "SNFCore/Node.h"
#include "SNFNetwork/HostAddress.h"
#ifdef SNF_HAS_SSL
#include "SNFSsl/SslConfiguration.h"
#include "SNFSsl/SslError.h"
#endif

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace snf {

class TcpSocket;

namespace websocket::detail {
class WebSocketBackend;
}  // namespace websocket::detail

enum class WebSocketState : std::uint8_t {
    Closed,
    Connecting,
    Open,
    Closing,
    Error,
};

/**
 * @class WebSocket
 * @ingroup SNFWebSocket
 * @brief Non-blocking WebSocket endpoint for `ws://` and `wss://` client and server-side connections.
 *
 * A `WebSocket` can initiate an outgoing connection with `connectToHost()`.
 * Instances returned by `WebSocketServer::nextPendingConnection()` are already
 * open and ready to exchange messages.
 */
class WebSocket : public Node
{
public:
    explicit WebSocket(Node* parent = nullptr);
    ~WebSocket() override;

    void update() override {}

    /**
     * @brief Connects to a `ws://` endpoint and starts the HTTP Upgrade handshake.
     * @param address Remote host/address.
     * @param port Remote TCP port.
     * @param path WebSocket resource path, usually `/`.
     */
    void connectToHost(const HostAddress& address, std::uint16_t port, const std::string& path = "/");

#ifdef SNF_HAS_SSL
    /**
     * @brief Connects to a `wss://` endpoint. Needs `SNF_ENABLE_SSL`.
     * @param address Remote host/address.
     * @param port Remote TCP port.
     * @param path WebSocket resource path.
     * @param peerVerifyName Name the certificate must match, if different from @p address.
     */
    void connectToHostEncrypted(const HostAddress& address,
                                std::uint16_t port,
                                const std::string& path = "/",
                                const std::string& peerVerifyName = {});

    /** @brief Sets the TLS settings used by the next `connectToHostEncrypted()`. */
    void setSslConfiguration(SslConfiguration configuration);

    /** @brief Accepts every verification error of the current or next handshake. */
    void ignoreSslErrors();

    /** @brief Accepts exactly these errors, on every handshake of this WebSocket. */
    void ignoreSslErrors(std::vector<SslError> errors);

    /**
     * @brief Emitted when the server certificate fails verification.
     *
     * Emitted synchronously during the handshake: call `ignoreSslErrors()` from
     * the slot to continue. A slot must not `delete` or reconnect the WebSocket.
     */
    Signal<std::vector<SslError>> sslErrors;
#endif

#ifdef __EMSCRIPTEN__
    /**
     * @brief Connects to the WebSocket endpoint at the browser page origin.
     *
     * Builds `ws://host:port/path` for pages loaded over HTTP and
     * `wss://host:port/path` for pages loaded over HTTPS, using
     * `window.location`. This is intended for applications where the same
     * server that serves the WebAssembly page also exposes the WebSocket
     * endpoint.
     */
    void connectToCurrentOrigin(const std::string& path = "/");

    /**
     * @brief Connects to a WebSocket endpoint on the browser page host and a custom port.
     *
     * This is useful when the WebAssembly page is served by an HTTP server but
     * the WebSocket server listens on a sibling port in the same process. The
     * host and security scheme are derived from `window.location`; @p port is
     * used for the WebSocket endpoint.
     */
    void connectToCurrentHost(std::uint16_t port, const std::string& path = "/");

    /** @brief Returns the current browser origin host, or an empty address outside a browser page. */
    static HostAddress currentOriginAddress();

    /** @brief Returns the current browser origin port, including 80/443 defaults when omitted. */
    static std::uint16_t currentOriginPort();

    /** @brief Returns true when the current browser page was loaded over HTTPS. */
    static bool currentOriginIsSecure();
#endif

    /**
     * @brief Sends a UTF-8 text message.
     * @return `Ok`, or a `NetworkError`: `NotConnected` if the socket is not
     *         open, `SendFailed` if the frame could not be queued.
     */
    Result<void, NetworkError> sendTextMessage(const std::string& message);

    /**
     * @brief Sends a binary message.
     * @return `Ok`, or a `NetworkError`: `NotConnected` or `SendFailed`, as sendTextMessage().
     */
    Result<void, NetworkError> sendBinaryMessage(const std::vector<std::uint8_t>& data);

    /**
     * @brief Sends a ping control frame.
     * @return `Ok`, or a `NetworkError`: `MessageTooLarge` if @p payload has more
     *         than 125 bytes, `NotConnected`, `SendFailed`, or `Unsupported` in
     *         browser builds, where pings are not available.
     */
    Result<void, NetworkError> ping(const std::vector<std::uint8_t>& payload = {});

    /** @brief Starts a graceful WebSocket close. */
    void close();

    /**
     * @brief Returns the bytes queued for sending that the transport has not
     * accepted yet.
     *
     * Grows when the peer reads slower than this side writes. Native builds
     * report the underlying TcpSocket queue. Emscripten builds return 0.
     */
    std::size_t bytesToWrite() const;

    bool isOpen() const;
    bool isValid() const;
    WebSocketState state() const;

    /**
     * @brief Returns the peer address for the current connection.
     *
     * Native builds query the underlying TCP socket when available. Emscripten
     * builds return the host passed to `connectToHost()`, because browsers do
     * not expose a socket-level peer address API.
     */
    HostAddress peerAddress() const;

    /**
     * @brief Returns the peer port, or 0 if no peer endpoint is known.
     */
    std::uint16_t peerPort() const;

    Signal<> connected;

    /**
     * @brief Emitted once when a connection that was open ends, for any reason.
     *
     * After a failure (connection reset, protocol error) it follows `errorOccurred`.
     * A connection attempt that fails with an error emits only `errorOccurred`.
     */
    Signal<> disconnected;

    Signal<std::string> textMessageReceived;
    Signal<std::vector<std::uint8_t>> binaryMessageReceived;
    Signal<std::vector<std::uint8_t>> pongReceived;

    /** @brief Emitted with a message when the connection, or the attempt to connect, fails. */
    Signal<std::string> errorOccurred;

private:
    friend class WebSocketServer;

#ifndef __EMSCRIPTEN__
    explicit WebSocket(std::unique_ptr<TcpSocket> acceptedSocket, Node* parent = nullptr);
#endif
    void beginServerConnection(std::string initialData = {});

private:
    std::unique_ptr<websocket::detail::WebSocketBackend> m_backend;
};

}  // namespace snf
