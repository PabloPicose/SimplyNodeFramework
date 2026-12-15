#include "SNFHttpClient/HttpClient.h"

#include "SNFCore/Executor.h"
#include "SNFCore/NodePtr.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFNetwork/TcpSocket.h"

#include <netdb.h>
#include <sys/socket.h>

#include <algorithm>
#include <cctype>

namespace snf {

namespace {

bool equalsIgnoreCase(const std::string& a, const std::string& b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

bool hasHeader(const HttpClientRequest& request, const std::string& name)
{
    return std::any_of(request.headers.begin(), request.headers.end(),
                       [&name](const auto& header) { return equalsIgnoreCase(header.first, name); });
}

// Rejects anything that would break the request line or inject header lines.
bool isValidRequest(const HttpClientRequest& request)
{
    const auto isToken = [](const std::string& text) {
        return !text.empty() && std::none_of(text.begin(), text.end(), [](unsigned char c) {
            return c <= ' ' || c == 127;
        });
    };
    const auto isOneLine = [](const std::string& text) {
        return text.find_first_of(std::string("\r\n\0", 3)) == std::string::npos;
    };

    if (!isToken(request.method) || !isToken(request.host) || !isToken(request.path) ||
        request.path.front() != '/')
        return false;

    return std::all_of(request.headers.begin(), request.headers.end(), [&](const auto& header) {
        return isToken(header.first) && header.first.find(':') == std::string::npos &&
               isOneLine(header.second);
    });
}

std::string serialize(const HttpClientRequest& request)
{
    std::string out = request.method + " " + request.path + " HTTP/1.1\r\n";

    if (!hasHeader(request, "Host"))
    {
        const bool ipv6 = request.host.find(':') != std::string::npos;
        out += "Host: " + (ipv6 ? "[" + request.host + "]" : request.host);
        if (request.port != 80)
            out += ":" + std::to_string(request.port);
        out += "\r\n";
    }

    const bool expectsBody =
        request.method == "POST" || request.method == "PUT" || request.method == "PATCH";
    if (!hasHeader(request, "Content-Length") && (expectsBody || !request.body.empty()))
        out += "Content-Length: " + std::to_string(request.body.size()) + "\r\n";

    if (!hasHeader(request, "Connection"))
        out += "Connection: close\r\n";

    for (const auto& [name, value] : request.headers)
        out += name + ": " + value + "\r\n";

    out += "\r\n";
    out += request.body;
    return out;
}

} // namespace

HttpClient::HttpClient(Node* parent) : Node(parent)
{
    _timer = new Timer(this);
    _timer->setSingleShot(true);
    _timer->timeout.connect([this]() {
        _fail(HttpClientError::Timeout, "Request to " + _endpoint() + " timed out after " +
                                            std::to_string(_timeout.count()) + " ms");
    });
}

HttpClient::~HttpClient()
{
    // The socket is a child and dies after this body: its slots must not run.
    for (Connection& slot : _slots)
        slot.disconnect();
}

Result<void, HttpClientError> HttpClient::send(const HttpClientRequest& request)
{
    if (_busy)
        return Result<void, HttpClientError>::err(HttpClientError::Busy);

    _busy = true;
    _error = HttpClientError::None;
    _request = request;
    const std::uint64_t generation = ++_generation;

    if (_timeout > Timer::Duration::zero())
        _timer->start(_timeout);

    // Posted so that no signal is emitted from inside send().
    detail::postToNodeOwner(NodePtr<HttpClient>(this), [generation](HttpClient& self) {
        if (self._busy && self._generation == generation) self._start();
    });
    return Result<void, HttpClientError>::ok();
}

void HttpClient::abort()
{
    if (!_busy)
        return;

    _busy = false;
    ++_generation;
    _timer->stop();
    _dropSocket();
}

void HttpClient::_start()
{
    if (!isValidRequest(_request))
    {
        _fail(HttpClientError::InvalidRequest, "Invalid HTTP request");
        return;
    }

    auto resolvedResult = HostAddress(_request.host).resolve(_request.port, HostResolveMode::Connect);
    if (resolvedResult.isErr())
    {
        _fail(HttpClientError::Resolve,
              "Failed to resolve host '" + _request.host + "': " + resolvedResult.error().message);
        return;
    }
    const std::vector<sockaddr_storage>& resolved = resolvedResult.value();

    // A non-blocking TcpSocket only tries the first address of a name, so the
    // addresses are tried here one by one ("localhost" may give ::1 first).
    _addresses.clear();
    _nextAddress = 0;
    for (const sockaddr_storage& address : resolved)
    {
        char host[NI_MAXHOST] = {};
        if (::getnameinfo(reinterpret_cast<const sockaddr*>(&address), sizeof(address), host,
                          sizeof(host), nullptr, 0, NI_NUMERICHOST) == 0)
            _addresses.emplace_back(host);
    }

    _connectNext();
}

void HttpClient::_connectNext()
{
    _dropSocket();

    if (_nextAddress >= _addresses.size())
    {
        _fail(HttpClientError::Connect, "Failed to connect to " + _endpoint());
        return;
    }

    _connected = false;
    _parser.reset(_request.method == "HEAD");
    _socket = new TcpSocket(false, this);

    _slots.push_back(_socket->connected.connect([this]() {
        _connected = true;
        _socket->write(serialize(_request));
    }));
    _slots.push_back(_socket->readyRead.connect([this]() { _onReadyRead(); }));
    _slots.push_back(_socket->disconnected.connect([this]() { _onClosed({}); }));
    _slots.push_back(_socket->errorOccurred.connect(
        [this](const std::string& message) { _onClosed(message); }));

    _socket->connectToHost(_addresses[_nextAddress++], _request.port);
}

void HttpClient::_onReadyRead()
{
    const ByteArray data = _socket->readAll();
    const auto view = data.bytesView();
    _parser.feed({reinterpret_cast<const char*>(view.data()), view.size()});

    if (_parser.hasError())
        _fail(HttpClientError::Protocol,
              "Invalid response from " + _endpoint() + ": " + _parser.error());
    else if (_parser.isComplete())
        _succeed();
}

// The socket closed (empty @p reason) or failed.
void HttpClient::_onClosed(const std::string& reason)
{
    if (!_connected)
    {
        _connectNext();
        return;
    }

    // A server may answer and close without reading the whole request, so the
    // bytes already received are looked at before giving up.
    const ByteArray data = _socket->readAll();
    const auto view = data.bytesView();
    _parser.feed({reinterpret_cast<const char*>(view.data()), view.size()});

    // A failure is not an orderly close: it cannot mark the end of the body.
    if (_parser.isComplete() || (reason.empty() && _parser.finishOnClose()))
        _succeed();
    else if (_parser.hasError())
        _fail(HttpClientError::Protocol,
              "Invalid response from " + _endpoint() + ": " + _parser.error());
    else
        _fail(HttpClientError::Disconnected,
              "Connection to " + _endpoint() + " closed before the response was complete" +
                  (reason.empty() ? "" : ": " + reason));
}

void HttpClient::_dropSocket()
{
    for (Connection& slot : _slots)
        slot.disconnect();
    _slots.clear();

    if (_socket)
    {
        // This may run inside a signal of the socket: delete it later.
        _socket->close();
        _socket->deleteLater();
        _socket = nullptr;
    }
}

// _succeed() and _fail() emit last: a slot may start the next request.
void HttpClient::_succeed()
{
    const HttpResponse response = _parser.response();
    abort();
    finished.emit(response);
}

void HttpClient::_fail(HttpClientError error, const std::string& message)
{
    abort();
    _error = error;
    errorOccurred.emit(message);
}

std::string HttpClient::_endpoint() const
{
    return _request.host + ":" + std::to_string(_request.port);
}

} // namespace snf
