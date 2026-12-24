// ProfilerServerTests.cpp — tests for the WebSocket broadcast server.
// Creates a fresh ProfilerServer instance on an OS-assigned port alongside
// the auto-initialised global one (port 8765) to avoid port conflicts.

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/MemoryTracker.h"
#include "Profiler/ProfilerNode.h"
#include "Profiler/ProfilerServer.h"
#include "Profiler/SysMonitor.h"
#include "Profiler/TraceBuffer.h"
#include "Profiler/TraceEvent.h"
#include "Profiler/integration.h"
#include "SNFCore/Application.h"
#include "SNFCore/Connection.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Timer.h"
#include "SNFWebSocket/WebSocket.h"
#include "SNFWebSocket/WebSocketServer.h"

using namespace snf;
using namespace snf::profiler;
using namespace std::chrono_literals;

namespace {

// ── Fixture ───────────────────────────────────────────────────────────────────

class ProfilerServerFixture : public ::testing::Test
{
public:
    void SetUp() override { m_app = new Application(0, nullptr); }

    void TearDown() override
    {
        for (auto* ws : m_clients) {
            if (ws) {
                ws->close();
                delete ws;
            }
        }
        m_clients.clear();
        delete m_app;
        m_app = nullptr;
    }

    void runUntil(std::atomic<bool>& done, std::chrono::milliseconds timeout)
    {
        EventLoop* mainLoop = m_app->getOrCreateCurrentThreadEventLoop();

        // Exactly one stop per call: a second one (e.g. from an extra
        // watchdog timer) would stay queued and end the next run() at once.
        // The watcher stops the loop when done or at the deadline.
        std::thread watcher([&]() {
            auto deadline = std::chrono::steady_clock::now() + timeout;
            while (!done.load() &&
                   std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(5ms);
            mainLoop->post([mainLoop]() { mainLoop->stop(); });
        });

        m_app->run();
        watcher.join();
    }

    Application*          m_app    = nullptr;
    std::vector<WebSocket*> m_clients;
};

// ── Tests ─────────────────────────────────────────────────────────────────────

TEST_F(ProfilerServerFixture, GlobalProfilerServerExists)
{
    EXPECT_NE(snf::profiler::detail::profilerServer(), nullptr);
}

TEST_F(ProfilerServerFixture, ClientReceivesHelloOnConnect)
{
    // Connect a raw WebSocket client to the globally auto-started server.
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);

    uint16_t port = server->port();
    ASSERT_GT(port, 0u) << "server must be listening on a valid port";

    auto received = std::make_shared<std::string>();
    auto gotMsg   = std::make_shared<std::atomic<bool>>(false);

    auto* client = new WebSocket();
    m_clients.push_back(client);

    auto c1 = client->textMessageReceived.connect([received, gotMsg](const std::string& msg) {
        if (!gotMsg->exchange(true))
            *received = msg;
    });

    auto c2 = client->errorOccurred.connect([gotMsg](const std::string& err) {
        ADD_FAILURE() << "WebSocket client error: " << err;
        gotMsg->store(true);
    });

    client->connectToHost(HostAddress::LocalHost, port, "/ws");
    runUntil(*gotMsg, 2s);
    c1.disconnect(); c2.disconnect();

    ASSERT_TRUE(gotMsg->load()) << "no message received from ProfilerServer within 2s";
    EXPECT_NE(received->find("\"type\":\"hello\""), std::string::npos)
        << "first message must contain \"type\":\"hello\", got: " << *received;
    EXPECT_NE(received->find("\"version\""), std::string::npos);
    EXPECT_NE(received->find("\"capabilities\""), std::string::npos);
}

// The dashboard is embedded in the library and shares the port of the stream.
TEST_F(ProfilerServerFixture, ServesDashboardOnTheSamePort)
{
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);
    const uint16_t port = server->port();

    auto fetch = [&](const std::string& path) {
        auto response = std::make_shared<std::string>();
        std::atomic<bool> done{false};
        std::thread client([&]() {
            int s = ::socket(AF_INET, SOCK_STREAM, 0);
            timeval tv{2, 0};
            ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
                const std::string req = "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n";
                ::send(s, req.data(), req.size(), 0);
                char buf[4096];
                ssize_t n;
                while ((n = ::recv(s, buf, sizeof(buf), 0)) > 0) response->append(buf, static_cast<size_t>(n));
            }
            ::close(s);
            done.store(true);
        });
        runUntil(done, 5s);
        client.join();
        return *response;
    };

    const std::string index = fetch("/");
    EXPECT_NE(index.find(" 200 "), std::string::npos) << index;
    EXPECT_NE(index.find("Content-Type: text/html"), std::string::npos) << index;
    EXPECT_NE(index.find("<div id=\"root\">"), std::string::npos) << index;

    // Every file the page refers to must be embedded too.
    int references = 0;
    for (const std::string attribute : {"src=\"/", "href=\"/"}) {
        for (size_t pos = index.find(attribute); pos != std::string::npos; pos = index.find(attribute, pos + 1)) {
            const size_t begin = pos + attribute.size() - 1;
            const std::string path = index.substr(begin, index.find('"', begin) - begin);
            EXPECT_NE(fetch(path).find(" 200 "), std::string::npos) << path;
            ++references;
        }
    }
    EXPECT_GE(references, 1) << "expected at least the icon";
    // The script and the styles are inside, so that the page also opens from disk.
    EXPECT_EQ(index.find("src=\"/"), std::string::npos);
    EXPECT_NE(index.find("<script type=\"module\">"), std::string::npos);
    EXPECT_NE(index.find("<style>"), std::string::npos);

    EXPECT_NE(fetch("/missing").find(" 404 "), std::string::npos);
}

// A dashboard opened late still shows who connected before.
TEST_F(ProfilerServerFixture, LateClientReceivesEarlierMarksAndThreadNames)
{
    TRACE_MARK("clients", "early bird");
    std::thread([]() {
        SNF_PROFILER_THREAD_NAME("my-worker");
        SNF_PROFILER_THREAD_INFO("Does this");
        SNF_PROFILER_THREAD_INFO("Does that");
        SNF_PROFILER_THREAD_INFO("Does this");
    }).join();
    std::atomic<bool> never{false};
    runUntil(never, 300ms);  // drained by now, with nobody connected

    auto marks = std::make_shared<std::string>();
    auto threads = std::make_shared<std::string>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    auto* client = new WebSocket();
    m_clients.push_back(client);
    auto conn = client->textMessageReceived.connect([=](const std::string& msg) {
        if (msg.find("early bird") != std::string::npos) *marks = msg;
        if (msg.find("\"type\":\"threads\"") != std::string::npos) *threads = msg;
        if (! marks->empty() && ! threads->empty()) done->store(true);
    });
    client->connectToHost(HostAddress::LocalHost, snf::profiler::detail::profilerServer()->port(), "/ws");
    runUntil(*done, 2s);
    conn.disconnect();

    EXPECT_NE(marks->find("\"seq\":"), std::string::npos) << *marks;
    const std::string main = '"' + std::to_string(snf::profiler::detail::tid()) + "\":\"main\"";
    EXPECT_NE(threads->find(main), std::string::npos) << *threads;
    EXPECT_NE(threads->find("\"my-worker\""), std::string::npos) << *threads;
    EXPECT_NE(threads->find("\"pool-1\""), std::string::npos) << *threads;
    EXPECT_NE(threads->find("\"task-1\""), std::string::npos) << *threads;
    EXPECT_NE(threads->find(R"(["Does this","Does that"])"), std::string::npos) << *threads;
}

// The memory graph shows also what happened before the page was opened.
TEST_F(ProfilerServerFixture, LateClientReceivesEarlierMemory)
{
    std::atomic<bool> never{false};
    runUntil(never, 600ms);
    const uint64_t connectedAt = snf::profiler::detail::now_ns();

    auto history = std::make_shared<std::string>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    auto* client = new WebSocket();
    m_clients.push_back(client);
    auto conn = client->textMessageReceived.connect([=](const std::string& msg) {
        if (msg.find("\"type\":\"memhist\"") == std::string::npos) return;
        *history = msg;
        done->store(true);
    });
    client->connectToHost(HostAddress::LocalHost, snf::profiler::detail::profilerServer()->port(), "/ws");
    runUntil(*done, 2s);
    conn.disconnect();

    int earlier = 0;
    uint64_t last = 0;
    const std::string key = "\"ts\":";
    for (size_t pos = history->find(key); pos != std::string::npos; pos = history->find(key, pos + 1)) {
        const uint64_t ts = std::stoull(history->substr(pos + key.size()));
        EXPECT_GT(ts, last);
        last = ts;
        if (ts < connectedAt) ++earlier;
    }
    EXPECT_GE(earlier, 3) << *history;
}

TEST_F(ProfilerServerFixture, LateClientReceivesEarlierCounters)
{
    TRACE_COUNTER("early", 1);
    std::atomic<bool> never{false};
    runUntil(never, 300ms);
    TRACE_COUNTER("early", 2);
    runUntil(never, 300ms);

    auto counters = std::make_shared<std::string>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    auto* client = new WebSocket();
    m_clients.push_back(client);
    auto conn = client->textMessageReceived.connect([=](const std::string& msg) {
        if (msg.find("\"type\":\"counters\"") == std::string::npos) return;
        *counters = msg;
        done->store(true);
    });
    client->connectToHost(HostAddress::LocalHost, snf::profiler::detail::profilerServer()->port(), "/ws");
    runUntil(*done, 2s);
    conn.disconnect();
    EXPECT_NE(counters->find("\"v\":1}"), std::string::npos) << *counters;
    EXPECT_NE(counters->find("\"v\":2}"), std::string::npos) << *counters;
}

// The bars also start before the page was opened, and none comes twice.
TEST_F(ProfilerServerFixture, LateClientReceivesEarlierBars)
{
    {
        TRACE_EVENT("late", "before_connecting");
    }
    std::atomic<bool> never{false};
    runUntil(never, 300ms);

    struct Received {
        std::atomic<bool> history{false};
        std::atomic<bool> live{false};
        std::string all;
        uint64_t next = 0;
        bool gap = false;
    };
    auto received = std::make_shared<Received>();
    auto* client = new WebSocket();
    m_clients.push_back(client);
    auto conn = client->textMessageReceived.connect([received](const std::string& msg) {
        if (msg.find("\"type\":\"spans\"") == std::string::npos) return;
        const uint64_t first = std::stoull(msg.substr(msg.find("\"first\":") + 8));
        if (first > received->next) received->gap = true;
        uint64_t count = 0;
        for (size_t at = msg.find("\"ph\""); at != std::string::npos; at = msg.find("\"ph\"", at + 1)) ++count;
        received->next = std::max(received->next, first + count);
        received->all += msg;
        if (msg.find("before_connecting") != std::string::npos) received->history.store(true);
        if (msg.find("after_connecting") != std::string::npos) received->live.store(true);
    });
    client->connectToHost(HostAddress::LocalHost, snf::profiler::detail::profilerServer()->port(), "/ws");
    runUntil(received->history, 2s);
    ASSERT_TRUE(received->history.load());
    {
        TRACE_EVENT("late", "after_connecting");
    }
    runUntil(received->live, 2s);
    conn.disconnect();

    EXPECT_TRUE(received->live.load());
    EXPECT_FALSE(received->gap) << "the history and the stream do not join";
}

// Neither the turns of its loops nor its memory are of the application, and it answers
// while the main thread is busy.
TEST_F(ProfilerServerFixture, TheProfilerDoesNotShowInItsOwnData)
{
    const uint16_t port = snf::profiler::detail::profilerServer()->port();
    std::vector<TraceEvent> discarded;
    TraceBuffer::drainAll(discarded);
    const size_t before = MemoryTracker::snapshot().live_bytes;

    // The main loop does not run here.
    const int s = ::socket(AF_INET, SOCK_STREAM, 0);
    timeval limit{2, 0};
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ASSERT_EQ(::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
    const char request[] =
        "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    ASSERT_GT(::send(s, request, sizeof(request) - 1, 0), 0);
    char answer[64] = {};
    EXPECT_GT(::recv(s, answer, sizeof(answer) - 1, 0), 0);
    EXPECT_NE(std::string(answer).find(" 101 "), std::string::npos) << answer;
    std::this_thread::sleep_for(700ms);  // several turns of everything it does

    // Taken before allocating anything here.
    const size_t after = MemoryTracker::snapshot().live_bytes;
    EXPECT_LE(after, before);  // less if it returns what its thread took while starting
    std::vector<TraceEvent> events;
    TraceBuffer::drainAll(events);
    EXPECT_EQ(events.size(), 0u);
    ::close(s);
}

TEST(ProfilerPort, SetPortBeforeApplicationChoosesTheDashboardPort)
{
    // A port that was free a moment ago.
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    ASSERT_EQ(::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
    socklen_t length = sizeof(addr);
    ASSERT_EQ(::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &length), 0);
    const uint16_t wanted = ntohs(addr.sin_port);
    ::close(s);

    SNF_PROFILER_SET_PORT(wanted);
    {
        Application app(0, nullptr);
        ASSERT_NE(snf::profiler::detail::profilerServer(), nullptr);
        EXPECT_EQ(snf::profiler::detail::profilerServer()->port(), wanted);

        // Too late: the server is already running.
        ::testing::internal::CaptureStderr();
        SNF_PROFILER_SET_PORT(static_cast<uint16_t>(wanted + 1));
        EXPECT_NE(::testing::internal::GetCapturedStderr().find("ignored"), std::string::npos);
        EXPECT_EQ(snf::profiler::detail::profilerServer()->port(), wanted);
    }
    SNF_PROFILER_SET_PORT(ProfilerServer::kDefaultPort);
}

TEST_F(ProfilerServerFixture, HelloHandshakeContainsExpectedCapabilities)
{
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);

    uint16_t port = server->port();
    auto hello    = std::make_shared<std::string>();
    auto gotHello = std::make_shared<std::atomic<bool>>(false);

    auto* client = new WebSocket();
    m_clients.push_back(client);

    auto conn = client->textMessageReceived.connect([hello, gotHello](const std::string& msg) {
        if (!gotHello->exchange(true)) *hello = msg;
    });
    client->connectToHost(HostAddress::LocalHost, port, "/ws");
    runUntil(*gotHello, 2s);
    conn.disconnect();

    ASSERT_TRUE(gotHello->load());
    EXPECT_NE(hello->find("trace"),  std::string::npos);
    EXPECT_NE(hello->find("memory"), std::string::npos);
    EXPECT_NE(hello->find("sys"),    std::string::npos);
}

TEST_F(ProfilerServerFixture, MultipleClientsAllReceiveHello)
{
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);
    uint16_t port = server->port();

    constexpr int kClients = 3;
    auto helloCount = std::make_shared<std::atomic<int>>(0);
    auto allDone    = std::make_shared<std::atomic<bool>>(false);

    std::vector<Connection> conns;
    for (int i = 0; i < kClients; ++i) {
        auto* c = new WebSocket();
        m_clients.push_back(c);
        conns.push_back(c->textMessageReceived.connect([helloCount, allDone](const std::string& msg) {
            if (msg.find("\"type\":\"hello\"") != std::string::npos) {
                if (helloCount->fetch_add(1) + 1 >= kClients)
                    allDone->store(true);
            }
        }));
        c->connectToHost(HostAddress::LocalHost, port, "/ws");
    }

    runUntil(*allDone, 3s);
    for (auto& c : conns) c.disconnect();

    EXPECT_EQ(helloCount->load(), kClients)
        << "not all clients received hello within 3s";
}

TEST_F(ProfilerServerFixture, ClientReceivesSpanAfterChunkFlush)
{
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    uint16_t port = server->port();

    std::atomic<bool> connected{false};
    auto gotHello = std::make_shared<std::atomic<bool>>(false);
    auto gotSpan  = std::make_shared<std::atomic<bool>>(false);

    auto* client = new WebSocket();
    m_clients.push_back(client);

    auto c1 = client->connected.connect([&]() { connected.store(true); });
    auto c2 = client->textMessageReceived.connect([gotHello, gotSpan](const std::string& msg) {
        if (msg.find("\"type\":\"hello\"") != std::string::npos)
            gotHello->store(true);
        if (msg.find("\"type\":\"spans\"") != std::string::npos)
            gotSpan->store(true);
    });
    client->connectToHost(HostAddress::LocalHost, port, "/ws");

    // Wait for the hello message — this guarantees the server-side per-connection
    // WebSocket is in m_clients (hello is sent inside onNewConnection()).
    runUntil(connected, 2s);
    c1.disconnect();
    ASSERT_TRUE(connected.load()) << "client never connected";
    runUntil(*gotHello, 2s);
    ASSERT_TRUE(gotHello->load()) << "client never received hello";

    // Push a full chunk to trigger broadcast.
    for (int i = 0; i < static_cast<int>(PROFILER_CHUNK_SIZE) + 5; ++i) {
        TraceEvent e{};
        e.timestamp_ns  = 1000000u * static_cast<uint64_t>(i);
        e.thread_id     = 1;
        e.phase         = (i % 2 == 0) ? EventPhase::BEGIN : EventPhase::END;
        e.category      = "srv_test";
        e.name          = "srv_fn";
        e.payload_bytes = 0;
        TraceBuffer::current().push(e);
    }

    runUntil(*gotSpan, 3s);
    c2.disconnect();
    EXPECT_TRUE(gotSpan->load())
        << "client did not receive a 'span' message within 3 s";
}

// One WebSocket message per trace event: every message wakes the server's
// EventLoop, and each wake-up is itself traced. A quiet app streamed about 170
// messages per second (the profiler's own loops), and under load the main
// thread recorded thousands of loop iterations per second.
TEST_F(ProfilerServerFixture, QuietAppSendsFewMessages)
{
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);

    struct Counter {
        std::atomic<int>    messages{0};
        std::atomic<size_t> bytes{0};
    };
    auto counter  = std::make_shared<Counter>();
    auto gotHello = std::make_shared<std::atomic<bool>>(false);

    auto* client = new WebSocket();
    m_clients.push_back(client);
    auto conn = client->textMessageReceived.connect([counter, gotHello](const std::string& msg) {
        if (msg.find("\"type\":\"hello\"") != std::string::npos) {
            gotHello->store(true);
            return;
        }
        if (gotHello->load()) {
            counter->messages.fetch_add(1);
            counter->bytes.fetch_add(msg.size());
        }
    });
    client->connectToHost(HostAddress::LocalHost, server->port(), "/ws");
    runUntil(*gotHello, 2s);
    ASSERT_TRUE(gotHello->load());

    // One burst, then nothing: let it reach the client.
    for (int i = 0; i < static_cast<int>(PROFILER_CHUNK_SIZE) + 1; ++i) {
        TraceEvent e{};
        e.timestamp_ns = static_cast<uint64_t>(i);
        e.thread_id    = 1;
        e.phase        = EventPhase::INSTANT;
        e.category     = "burst";
        e.name         = "burst_fn";
        TraceBuffer::current().push(e);
    }
    std::atomic<bool> never{false};
    runUntil(never, 500ms);

    // Measure the quiet period that follows.
    counter->messages.store(0);
    counter->bytes.store(0);
    runUntil(never, 1500ms);
    conn.disconnect();

    // Expected: a few flushes per second plus a "sys" sample every 500 ms.
    EXPECT_LT(counter->messages.load(), 100) << counter->bytes.load() << " bytes";
    EXPECT_LT(counter->bytes.load(), 200u * 1024u);
}

TEST_F(ProfilerServerFixture, DisconnectedClientDoesNotCrash)
{
    auto* server = snf::profiler::detail::profilerServer();
    ASSERT_NE(server, nullptr);
    uint16_t port = server->port();

    auto connected    = std::make_shared<std::atomic<bool>>(false);
    auto disconnected = std::make_shared<std::atomic<bool>>(false);

    auto* client = new WebSocket();
    m_clients.push_back(client);

    auto c1 = client->connected.connect([connected]() { connected->store(true); });
    auto c2 = client->disconnected.connect([disconnected]() { disconnected->store(true); });

    client->connectToHost(HostAddress::LocalHost, port, "/ws");
    runUntil(*connected, 2s);
    c1.disconnect();
    ASSERT_TRUE(connected->load());

    client->close();
    runUntil(*disconnected, 5s);
    c2.disconnect();
    EXPECT_TRUE(disconnected->load());

    // After disconnect, push a chunk — must not crash.
    for (int i = 0; i < static_cast<int>(PROFILER_CHUNK_SIZE) + 1; ++i) {
        TraceEvent e{};
        e.phase    = EventPhase::INSTANT;
        e.category = "post_dc";
        e.name     = "fn";
        TraceBuffer::current().push(e);
    }
    // Let the drain fire once.
    std::this_thread::sleep_for(50ms);
    m_app->loopOnce();
    // If we reach here without crashing the test passes.
    SUCCEED();
}



// A client that stops reading (stalled tab, debugger break) must not make the
// server queue the whole stream in memory.
TEST_F(ProfilerServerFixture, SlowClientIsDisconnected)
{
    auto* pn = snf::profiler::detail::profilerNode();
    auto* sm = snf::profiler::detail::sysMonitor();
    ASSERT_NE(pn, nullptr);
    ASSERT_NE(sm, nullptr);

    auto* server = new ProfilerServer(pn, sm, nullptr, 0);
    server->setMaxPendingBytes(1024 * 1024);
    const uint16_t port = server->port();

    // Raw TCP client: WebSocket handshake, then it never reads again.
    auto handshakeDone = std::make_shared<std::atomic<bool>>(false);
    auto fd = std::make_shared<std::atomic<int>>(-1);
    std::thread rawClient([port, handshakeDone, fd]() {
        int s = ::socket(AF_INET, SOCK_STREAM, 0);
        int rcv = 4096;
        ::setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));
        timeval tv{2, 0};
        ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        sockaddr_in addr{};
        addr.sin_family      = AF_INET;
        addr.sin_port        = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::close(s);
            return;
        }
        const std::string req =
            "GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
            "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        ::send(s, req.data(), req.size(), 0);
        std::string resp;
        char c;
        while (resp.find("\r\n\r\n") == std::string::npos && ::recv(s, &c, 1, 0) == 1)
            resp += c;
        fd->store(s);
        handshakeDone->store(resp.find(" 101 ") != std::string::npos);
    });
    runUntil(*handshakeDone, 2s);
    rawClient.join();
    ASSERT_TRUE(handshakeDone->load()) << "handshake failed";

    // Wait until the server counts the client.
    std::atomic<bool> registered{false};
    Timer poll;
    auto pollConn = poll.timeout.connect([&]() { if (server->clientCount() == 1) registered.store(true); });
    poll.start(10ms);
    runUntil(registered, 2s);
    ASSERT_EQ(server->clientCount(), 1u);

    // About 19 MB of stream: far more than the socket buffers hold.
    static const char kLongName[] =
        "a_rather_long_span_name_so_that_every_event_takes_a_few_hundred_bytes_on_the_wire_"
        "a_rather_long_span_name_so_that_every_event_takes_a_few_hundred_bytes_on_the_wire_";
    for (int i = 0; i < 60000; ++i) {
        TraceEvent e{};
        e.thread_id = 1;
        e.phase     = EventPhase::INSTANT;
        e.category  = "slow";
        e.name      = kLongName;
        TraceBuffer::current().push(e);
    }

    std::atomic<bool> gone{false};
    pollConn.disconnect();
    pollConn = poll.timeout.connect([&]() { if (server->clientCount() == 0) gone.store(true); });
    runUntil(gone, 3s);
    poll.stop();
    pollConn.disconnect();

    EXPECT_EQ(server->clientCount(), 0u) << "the slow client is still being fed";
    ::close(fd->load());
    delete server;
}

} // namespace
