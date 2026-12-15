#pragma once

/**
 * @file HttpClient.h
 * @brief Asynchronous HTTP/1.1 client.
 * @ingroup SNFHttpClient
 */

#include "SNFCore/Connection.h"
#include "SNFCore/Node.h"
#include "SNFCore/Result.h"
#include "SNFCore/Timer.h"
#include "SNFHttpClient/HttpResponseParser.h"
#include "SNFHttpServer/HttpResponse.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace snf {

class TcpSocket;

/**
 * @struct HttpClientRequest
 * @ingroup SNFHttpClient
 * @brief One request to be sent by an HttpClient.
 */
struct HttpClientRequest
{
    std::string   method = "GET"; ///< HTTP method, in upper case.
    std::string   host;           ///< Hostname or IP address, without brackets.
    std::uint16_t port = 80;      ///< TCP port.
    std::string   path = "/";     ///< Path and query, already URL-encoded.
    /**
     * @brief Additional headers.
     *
     * `Host`, `Content-Length` and `Connection: close` are added by the client
     * unless given here (names compared without case).
     */
    std::map<std::string, std::string> headers;
    std::string body;             ///< Request body.
};

/**
 * @enum HttpClientError
 * @ingroup SNFHttpClient
 * @brief Why a request ended without a response.
 */
enum class HttpClientError
{
    None,           ///< No error.
    InvalidRequest, ///< The request cannot be written as HTTP.
    Resolve,        ///< The host name could not be resolved.
    Connect,        ///< No address of the host accepted the connection.
    Disconnected,   ///< The connection broke before the response was complete.
    Protocol,       ///< The server answered something that is not HTTP.
    Timeout,        ///< The request did not complete in time.
    Busy,           ///< send() was called while another request was running.
};

/**
 * @class HttpClient
 * @ingroup SNFHttpClient
 * @brief Sends HTTP/1.1 requests from inside the event loop.
 *
 * One request at a time, one connection per request. No TLS, no redirects, no
 * connection reuse. Any status code, errors such as 404 included, is delivered
 * by `finished`; `errorOccurred` means there is no response at all. Exactly one
 * of the two is emitted for each accepted request, never from inside send().
 *
 * The name resolution uses HostAddress::resolve(), which blocks the thread
 * while it runs and is not covered by the timeout until it returns.
 *
 * To be used from its owner thread. From a slot, destroy it with
 * `deleteLater()`; sending the next request from a slot is allowed.
 *
 * @code
 * HttpClient client;
 * client.finished.connect([](const HttpResponse& response) {
 *     std::cout << response.statusCode << " " << response.body << "\n";
 * });
 * client.errorOccurred.connect([](const std::string& error) {
 *     std::cerr << error << "\n";
 * });
 *
 * HttpClientRequest request;
 * request.host = "localhost";
 * request.port = 8080;
 * request.path = "/api/status";
 * if (client.send(request).isErr()) {
 *     // Busy: wait for finished or errorOccurred.
 * }
 * @endcode
 */
class HttpClient : public Node
{
public:
    /** @brief Constructs a client, optionally attaching it to @p parent. */
    explicit HttpClient(Node* parent = nullptr);
    ~HttpClient() override;

    /** @brief Node update method (required by Node interface). */
    void update() override {}

    /** @brief Maximum time of a whole request; zero disables it. Default: 30 s. */
    void setTimeout(Timer::Duration timeout) { _timeout = timeout; }

    /** @brief Returns the maximum time of a request. */
    Timer::Duration timeout() const { return _timeout; }

    /**
     * @brief Starts a request.
     * @return `Ok`, or `HttpClientError::Busy`, with nothing done or emitted,
     *         if one is already running. Every other failure arrives later
     *         through `errorOccurred`.
     */
    Result<void, HttpClientError> send(const HttpClientRequest& request);

    /** @brief Drops the running request; no signal is emitted for it. */
    void abort();

    /** @brief Returns `true` while a request is running. */
    bool isBusy() const { return _busy; }

    /** @brief Kind of the last error, or `None`; cleared by send(). */
    HttpClientError error() const { return _error; }

    Signal<HttpResponse> finished;      ///< A complete response was received.
    Signal<std::string>  errorOccurred; ///< There is no response; see error().

private:
    void _start();
    void _connectNext();
    void _onReadyRead();
    void _onClosed(const std::string& reason);
    void _dropSocket();
    void _succeed();
    void _fail(HttpClientError error, const std::string& message);
    std::string _endpoint() const;

    HttpClientRequest        _request;
    HttpResponseParser       _parser;
    Timer*                   _timer = nullptr;
    TcpSocket*               _socket = nullptr;
    std::vector<Connection>  _slots;     ///< Connections of the current socket.
    std::vector<std::string> _addresses; ///< Numeric addresses of the host.
    std::size_t              _nextAddress = 0;
    Timer::Duration          _timeout{30000};
    HttpClientError          _error = HttpClientError::None;
    std::uint64_t            _generation = 0; ///< Discards posted starts of old requests.
    bool                     _busy = false;
    bool                     _connected = false;
};

} // namespace snf
