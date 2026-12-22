#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"
#include "SNFCore/Timer.h"
#include "SNFHttpClient/HttpClient.h"
#include "SNFHttpClient/HttpResponseParser.h"
#include "SNFHttpServer/HttpServer.h"
#include "SNFNetwork/TcpServer.h"
#include "SNFNetwork/TcpSocket.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class HttpClientTest : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    // Sends @p request and runs the loop until it ends (or a 5 s watchdog).
    void run(HttpClient& client, const HttpClientRequest& request)
    {
        client.finished.connect([this](const HttpResponse& result) {
            response = result;
            ++responses;
            app->quit();
        });
        client.errorOccurred.connect([this](const std::string& message) {
            error = message;
            ++errors;
            app->quit();
        });
        Timer::singleShot(5000ms, [this]() { app->quit(); });
        ASSERT_TRUE(client.send(request));
        EXPECT_EQ(responses + errors, 0); // Nothing is emitted from send().
        app->run();
    }

    static HttpClientRequest requestTo(std::uint16_t port, const std::string& path = "/")
    {
        HttpClientRequest request;
        request.host = "127.0.0.1";
        request.port = port;
        request.path = path;
        return request;
    }

    Application* app = nullptr;
    HttpResponse response;
    std::string  error;
    int          responses = 0;
    int          errors = 0;
};

// Server that writes each of @p parts in a different loop turn and then closes.
class RawServer
{
public:
    explicit RawServer(std::vector<std::string> parts, bool close = true)
        : _parts(std::move(parts)), _close(close)
    {
        _server.newConnection.connect([this]() {
            _socket = _server.nextPendingConnection();
            _socket->readyRead.connect([this]() {
                _socket->readAll();
                if (!_started && !_parts.empty())
                {
                    _started = true;
                    writeNext(0);
                }
            });
        });
        EXPECT_TRUE(_server.listen(HostAddress::LocalHost, 0));
    }

    std::uint16_t port() const { return _server.serverPort(); }

private:
    void writeNext(std::size_t index)
    {
        if (index == _parts.size())
        {
            if (_close)
                _socket->close();
            return;
        }
        _socket->write(_parts[index]);
        Timer::singleShot(10ms, [this, index]() { writeNext(index + 1); });
    }

    TcpServer                _server;
    TcpSocket*               _socket = nullptr;
    std::vector<std::string> _parts;
    bool                     _close;
    bool                     _started = false;
};

} // namespace

TEST_F(HttpClientTest, GetJson)
{
    HttpServer server;
    server.get("/api/prorads", [](const HttpRequest&) {
        HttpResponse resp;
        resp.json(R"({"ok":true})");
        return resp;
    });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    HttpClient client;
    run(client, requestTo(server.serverPort(), "/api/prorads"));

    ASSERT_EQ(responses, 1) << error;
    EXPECT_EQ(response.statusCode, 200);
    EXPECT_EQ(response.headers["Content-Type"], "application/json");
    EXPECT_EQ(response.body, R"({"ok":true})");
    EXPECT_FALSE(client.isBusy());
}

TEST_F(HttpClientTest, PostBodyArrivesWhole)
{
    const std::string body(512 * 1024, 'x');
    HttpRequest received;

    HttpServer server;
    server.post("/api/create", [&](const HttpRequest& req) {
        received = req;
        return HttpResponse(201);
    });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    HttpClient client;
    HttpClientRequest request = requestTo(server.serverPort(), "/api/create");
    request.method = "POST";
    request.body = body;
    run(client, request);

    ASSERT_EQ(responses, 1) << error;
    EXPECT_EQ(response.statusCode, 201);
    EXPECT_EQ(received.body, body);
    EXPECT_EQ(received.getHeader("Content-Length"), std::to_string(body.size()));
    EXPECT_EQ(received.getHeader("Connection"), "close");
    EXPECT_EQ(received.getHeader("Host"), "127.0.0.1:" + std::to_string(server.serverPort()));
}

TEST_F(HttpClientTest, CallerHeadersReplaceTheDefaults)
{
    HttpRequest received;
    HttpServer server;
    server.get("/", [&](const HttpRequest& req) {
        received = req;
        return HttpResponse();
    });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    HttpClient client;
    HttpClientRequest request = requestTo(server.serverPort());
    request.headers["host"] = "example";
    run(client, request);

    ASSERT_EQ(responses, 1) << error;
    EXPECT_EQ(received.getHeader("Host"), "example");
    EXPECT_EQ(received.headers.count("Host"), 0u);
}

TEST_F(HttpClientTest, ChunkedBodyInSeveralPieces)
{
    RawServer server({"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n", "6\r\nHello ",
                      "\r\n5;ext=1\r\nwor", "ld\r\n0\r\n", "X-Trailer: 1\r\n\r\n"},
                     false);

    HttpClient client;
    run(client, requestTo(server.port()));

    ASSERT_EQ(responses, 1) << error;
    EXPECT_EQ(response.body, "Hello world");
}

TEST_F(HttpClientTest, BodyUntilClose)
{
    RawServer server({"HTTP/1.1 200 OK\r\n\r\npart one, ", "part two"});

    HttpClient client;
    run(client, requestTo(server.port()));

    ASSERT_EQ(responses, 1) << error;
    EXPECT_EQ(response.body, "part one, part two");
}

TEST_F(HttpClientTest, HttpErrorCodesAreResponses)
{
    HttpServer server;
    server.get("/bad", [](const HttpRequest&) { return HttpResponse::badRequest("no"); });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    for (const auto& [path, status] : {std::pair{"/missing", 404}, std::pair{"/bad", 400}})
    {
        HttpClient client;
        responses = 0;
        run(client, requestTo(server.serverPort(), path));

        ASSERT_EQ(responses, 1) << error;
        EXPECT_EQ(response.statusCode, status);
        EXPECT_EQ(errors, 0);
    }
}

TEST_F(HttpClientTest, NobodyListeningIsAConnectError)
{
    std::uint16_t port = 0;
    {
        TcpServer server;
        ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));
        port = server.serverPort();
        server.close();
    }

    HttpClient client;
    run(client, requestTo(port));

    ASSERT_EQ(errors, 1);
    EXPECT_EQ(client.error(), HttpClientError::Connect);
    EXPECT_FALSE(error.empty());
}

TEST_F(HttpClientTest, SilentServerTimesOut)
{
    RawServer server({}, false);

    HttpClient client;
    client.setTimeout(200ms);
    const auto start = std::chrono::steady_clock::now();
    run(client, requestTo(server.port()));

    ASSERT_EQ(errors, 1);
    EXPECT_EQ(client.error(), HttpClientError::Timeout);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
}

TEST_F(HttpClientTest, TruncatedBodyIsAnError)
{
    RawServer server({"HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc"});

    HttpClient client;
    run(client, requestTo(server.port()));

    ASSERT_EQ(errors, 1);
    EXPECT_EQ(client.error(), HttpClientError::Disconnected);
}

TEST_F(HttpClientTest, NotHttpIsAProtocolError)
{
    RawServer server({"SSH-2.0-OpenSSH\r\n"});

    HttpClient client;
    run(client, requestTo(server.port()));

    ASSERT_EQ(errors, 1);
    EXPECT_EQ(client.error(), HttpClientError::Protocol);
}

TEST_F(HttpClientTest, HostName)
{
    HttpServer server;
    server.get("/", [](const HttpRequest&) { return HttpResponse(200, "hi"); });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    HttpClient client;
    HttpClientRequest request = requestTo(server.serverPort());
    request.host = "localhost";
    run(client, request);

    ASSERT_EQ(responses, 1) << error;
    EXPECT_EQ(response.body, "hi");
}

TEST_F(HttpClientTest, UnknownHostIsAResolveError)
{
    HttpClient client;
    HttpClientRequest request = requestTo(80);
    request.host = "no-such-host.invalid";
    run(client, request);

    ASSERT_EQ(errors, 1);
    EXPECT_EQ(client.error(), HttpClientError::Resolve);
}

TEST_F(HttpClientTest, HeaderInjectionIsRejected)
{
    HttpClient client;
    HttpClientRequest request = requestTo(80);
    request.headers["X-A"] = "1\r\nX-B: 2";
    run(client, request);

    ASSERT_EQ(errors, 1);
    EXPECT_EQ(client.error(), HttpClientError::InvalidRequest);
}

TEST_F(HttpClientTest, NextRequestFromTheFinishedSlot)
{
    HttpServer server;
    server.get("/", [](const HttpRequest&) { return HttpResponse(200, "hi"); });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    HttpClient client;
    const HttpClientRequest request = requestTo(server.serverPort());
    int count = 0;
    client.finished.connect([&](const HttpResponse&) {
        if (++count < 3)
            EXPECT_TRUE(client.send(request));
        else
            app->quit();
    });
    Timer::singleShot(5000ms, [this]() { app->quit(); });
    ASSERT_TRUE(client.send(request));
    const auto busy = client.send(request);
    ASSERT_TRUE(busy.isErr());
    EXPECT_EQ(busy.error(), HttpClientError::Busy);
    EXPECT_EQ(client.error(), HttpClientError::None);  // The running request is not touched.
    app->run();

    EXPECT_EQ(count, 3);
}

TEST(HttpResponseParserTest, ByteByByteWithInterimResponse)
{
    const std::string wire = "HTTP/1.1 100 Continue\r\n\r\n"
                             "HTTP/1.1 200\r\ncontent-length: 3\r\n\r\nabc";
    HttpResponseParser parser;
    for (const char c : wire)
        parser.feed(std::string_view(&c, 1));

    ASSERT_TRUE(parser.isComplete()) << parser.error();
    EXPECT_EQ(parser.response().statusCode, 200);
    EXPECT_EQ(parser.response().body, "abc");
}

TEST(HttpResponseParserTest, InvalidChunkSize)
{
    HttpResponseParser parser;
    parser.feed("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n");
    EXPECT_TRUE(parser.hasError());
}

// The client builds its own children in the constructor: it must not be handed
// over to another thread before that is done.
TEST_F(HttpClientTest, aClientBuiltWithAParentOnAnotherThreadIsItsChildAtOnce)
{
    ThreadPool pool(1);
    auto* parent = new TcpServer();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));

    // Stopped, so that the worker does not touch the parent while it gets a child.
    EventLoop* loop = parent->ownerEventLoop();
    std::promise<void> moved;
    loop->post([&moved]() { moved.set_value(); });
    moved.get_future().wait();
    loop->stop();
    while (loop->isRunning()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto* client = new HttpClient(parent);

    EXPECT_EQ(client->parent(), parent);
    EXPECT_EQ(client->ownerExecutor(), parent->ownerExecutor());
}

// send() starts the request in a later turn, on whatever owns the client then.
TEST_F(HttpClientTest, aRequestSentJustBeforeMovingRunsOnTheNewThread)
{
    ThreadPool pool(1);
    const std::thread::id worker = pool.workerThreadIds().at(0);
    auto* client = new HttpClient();
    std::atomic<bool> failed{false};
    std::atomic<bool> failedOnWorker{false};
    client->errorOccurred.connect([&](const std::string&) {
        failedOnWorker.store(std::this_thread::get_id() == worker);
        failed.store(true);
    });

    ASSERT_TRUE(client->send(HttpClientRequest{}));  // invalid: fails when it starts
    ASSERT_TRUE(client->moveToThread(worker));

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (! failed.load() && std::chrono::steady_clock::now() < deadline) {
        app->loopOnce();
    }
    ASSERT_TRUE(failed.load());
    EXPECT_TRUE(failedOnWorker.load());
    client->deleteLater();
    pool.shutdown();
}

namespace {

// Client in a subtree that can live in a TaskPool, with thread-safe counters.
class PooledClient final : public PooledNode
{
public:
    PooledClient() : client(new HttpClient(this))
    {
        client->finished.connect([this](const HttpResponse& result) {
            offOwner += ownerExecutor()->isCurrent() ? 0 : 1;
            ok += result.statusCode == 200 && result.body == "pong" ? 1 : 0;
            ++ended;
        });
        client->errorOccurred.connect([this](const std::string&) { ++ended; });
    }

    HttpClient* client;
    std::atomic<int> ok{0};
    std::atomic<int> ended{0};
    std::atomic<int> offOwner{0};
};

template <typename Condition>
bool loopUntil(Application* app, Condition condition)
{
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (! condition() && std::chrono::steady_clock::now() < deadline) {
        app->loopOnce();
        std::this_thread::sleep_for(1ms);
    }
    return condition();
}

}  // namespace

TEST_F(HttpClientTest, aClientInATaskPoolSendsRequestsFromItsStrand)
{
    HttpServer server;
    server.get("/ping", [](const HttpRequest&) {
        HttpResponse resp;
        resp.body = "pong";
        return resp;
    });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    TaskPool pool(2);
    auto* node = new PooledClient();
    ASSERT_TRUE(node->moveToTaskPool(&pool));

    for (int i = 1; i <= 3; ++i) {
        std::atomic<bool> sent{false};
        const HttpClientRequest request = requestTo(server.serverPort(), "/ping");
        node->ownerExecutor()->post([&, node]() { sent = static_cast<bool>(node->client->send(request)); });
        ASSERT_TRUE(loopUntil(app, [&]() { return node->ended == i; })) << i;
        EXPECT_TRUE(sent.load());
        EXPECT_EQ(node->ok.load(), i);
    }
    EXPECT_EQ(node->offOwner.load(), 0);
}

TEST_F(HttpClientTest, aRequestInFlightFinishesInTheTaskPool)
{
    TcpServer server;
    TcpSocket* peer = nullptr;
    bool requested = false;
    server.newConnection.connect([&]() {
        peer = server.nextPendingConnection();
        peer->readyRead.connect([&]() {
            peer->readAll();
            requested = true;
        });
    });
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));

    TaskPool pool(2);
    auto* node = new PooledClient();
    ASSERT_TRUE(node->client->send(requestTo(server.serverPort())));
    ASSERT_TRUE(loopUntil(app, [&]() { return requested; }));

    // Half of the response before the move and half after it.
    peer->write(std::string("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\npo"));
    for (int i = 0; i < 20; ++i) {
        app->loopOnce();
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_EQ(node->ended.load(), 0);
    ASSERT_TRUE(node->moveToTaskPool(&pool));
    peer->write(std::string("ng"));

    EXPECT_TRUE(loopUntil(app, [&]() { return node->ended == 1; }));
    EXPECT_EQ(node->ok.load(), 1);
    EXPECT_EQ(node->offOwner.load(), 0);
    delete peer;
}
