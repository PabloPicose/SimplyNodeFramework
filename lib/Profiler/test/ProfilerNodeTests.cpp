// ProfilerNodeTests.cpp — integration tests for drain-timer and chunk flush.
// Uses the globally auto-initialised ProfilerNode that Application creates via
// detail::init().  We access it through the getter exposed in integration.h.

#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/ProfilerNode.h"
#include "Profiler/TraceBuffer.h"
#include "Profiler/TraceEvent.h"
#include "Profiler/integration.h"
#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Logging.h"
#include "SNFCore/Timer.h"
#include "SNFJson/JsonArray.h"
#include "SNFJson/JsonDocument.h"
#include "SNFJson/JsonObject.h"

using namespace snf;
using namespace snf::profiler;
using namespace std::chrono_literals;

namespace {

// ── Fixture ───────────────────────────────────────────────────────────────────

class ProfilerNodeFixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        m_app = new Application(0, nullptr);
        // The tests read broadcastMessage directly, without a dashboard.
        snf::profiler::detail::profilerNode()->addConsumer();
    }

    void TearDown() override
    {
        delete m_app;
        m_app = nullptr;
    }

    // Run the main event loop until 'done' is true or 'timeout' expires.
    // Stops by posting to the MAIN thread's EventLoop (same thread as the test).
    void runUntil(std::atomic<bool>& done, std::chrono::milliseconds timeout)
    {
        EventLoop* mainLoop = m_app->getOrCreateCurrentThreadEventLoop();

        // Exactly one stop per call: a second one (e.g. from an extra
        // watchdog timer) would stay queued and end the next run() at once.
        // The watcher stops the loop when done or at the deadline.
        // Poll in a background thread; stop main loop once condition is met.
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

    Application* m_app = nullptr;
};

// ── Helpers ───────────────────────────────────────────────────────────────────

// ProfilerNode lives in the ThreadPool, so broadcastMessage is emitted from a
// worker thread and keeps firing until Application is destroyed in TearDown().
// Slots therefore share their state through a shared_ptr (never by reference
// to test locals) and are disconnected when the test body ends.
struct BroadcastProbe {
    std::atomic<bool> done{false};
    std::atomic<int>  count{0};
    std::mutex        mutex;
    std::string       firstMessage;  // guarded by mutex
};

class ScopedConnection
{
public:
    explicit ScopedConnection(Connection connection) : m_connection(std::move(connection)) {}
    ~ScopedConnection() { m_connection.disconnect(); }
    ScopedConnection(const ScopedConnection&) = delete;
    ScopedConnection& operator=(const ScopedConnection&) = delete;

private:
    Connection m_connection;
};

static void pushEvents(int n,
                       const char* cat  = "test_cat",
                       const char* name = "test_fn")
{
    for (int i = 0; i < n; ++i) {
        TraceEvent e{};
        e.timestamp_ns  = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        e.thread_id     = static_cast<uint32_t>(
            std::hash<std::thread::id>{}(std::this_thread::get_id()));
        e.phase         = (i % 2 == 0) ? EventPhase::BEGIN : EventPhase::END;
        e.category      = cat;
        e.name          = name;
        e.payload_bytes = 0;
        TraceBuffer::current().push(e);
    }
}

// ── Tests ─────────────────────────────────────────────────────────────────────

TEST_F(ProfilerNodeFixture, GlobalProfilerNodeExists)
{
    EXPECT_NE(snf::profiler::detail::profilerNode(), nullptr);
}

TEST_F(ProfilerNodeFixture, BroadcastMessageSignalFiresAfterChunkFull)
{
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(pn->broadcastMessage.connect([probe](const std::string& /*msg*/) {
        probe->count.fetch_add(1);
        probe->done.store(true);
    }));

    // Push more than PROFILER_CHUNK_SIZE events to trigger a flush.
    pushEvents(PROFILER_CHUNK_SIZE + 10);

    runUntil(probe->done, 400ms);

    EXPECT_TRUE(probe->done.load())
        << "broadcastMessage was never emitted within 400 ms";
    EXPECT_GT(probe->count.load(), 0);
}

TEST_F(ProfilerNodeFixture, BroadcastMessageContainsValidJson)
{
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(pn->broadcastMessage.connect([probe](const std::string& msg) {
        std::lock_guard<std::mutex> lock(probe->mutex);
        if (!probe->done.load()) {
            // Publish the message before the flag the main thread waits on.
            probe->firstMessage = msg;
            probe->done.store(true);
        }
    }));

    pushEvents(PROFILER_CHUNK_SIZE + 5);

    runUntil(probe->done, 400ms);

    ASSERT_TRUE(probe->done.load()) << "no broadcast within 400 ms";
    std::string firstMsg;
    {
        std::lock_guard<std::mutex> lock(probe->mutex);
        firstMsg = probe->firstMessage;
    }
    EXPECT_FALSE(firstMsg.empty());
    EXPECT_EQ(firstMsg.front(), '{');
    EXPECT_NE(firstMsg.find("\"type\""), std::string::npos);
}

// Serializing for nobody would only disturb the application being measured.
TEST_F(ProfilerNodeFixture, NothingIsBroadcastWithoutConsumers)
{
    auto* pn = snf::profiler::detail::profilerNode();
    pn->removeConsumer();

    auto probe = std::make_shared<BroadcastProbe>();
    std::this_thread::sleep_for(200ms);  // a tick that already saw the consumer has ended
    ScopedConnection connection(
        pn->broadcastMessage.connect([probe](const std::string&) { probe->count.fetch_add(1); }));
    pushEvents(10);
    runUntil(probe->done, 400ms);
    EXPECT_EQ(probe->count.load(), 0);

    // The buffers were emptied all the same.
    std::vector<TraceEvent> left;
    TraceBuffer::current().drain(left);
    for (const TraceEvent& e : left) EXPECT_STRNE(e.category, "test_cat");
}

// Returns the first "marks" message that contains `text`.
std::string waitForMark(ProfilerNodeFixture& fixture, const std::string& text, const std::function<void()>& produce)
{
    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(
        snf::profiler::detail::profilerNode()->broadcastMessage.connect([probe, text](const std::string& msg) {
            std::lock_guard<std::mutex> lock(probe->mutex);
            if (! probe->done.load() && msg.find("\"type\":\"marks\"") != std::string::npos &&
                msg.find(text) != std::string::npos) {
                probe->firstMessage = msg;
                probe->done.store(true);
            }
        }));
    produce();
    fixture.runUntil(probe->done, 1s);
    std::lock_guard<std::mutex> lock(probe->mutex);
    return probe->firstMessage;
}

JsonObject findEvent(const std::string& message, const std::string& text)
{
    JsonDocument doc;
    EXPECT_TRUE(doc.loadFromString(message)) << doc.errorText() << "\n" << message;
    const JsonArray events = doc.object()["events"].asArray();
    for (std::size_t i = 0; i < events.size(); ++i) {
        JsonObject event = events.value(i).asObject();
        if (event["text"].asString().find(text) != std::string::npos) return event;
    }
    ADD_FAILURE() << "no event with " << text << " in " << message;
    return {};
}

TEST_F(ProfilerNodeFixture, MarkKeepsItsDynamicText)
{
    const uint64_t before = snf::profiler::detail::now_ns();
    const std::string message = waitForMark(*this, "paco", []() {
        const std::string id = "paco";
        TRACE_MARK("clients", "connected: " + id);
    });
    ASSERT_FALSE(message.empty()) << "the mark did not arrive";

    JsonObject event = findEvent(message, "paco");
    EXPECT_EQ(event["kind"].asString(), "mark");
    EXPECT_EQ(event["cat"].asString(), "clients");
    EXPECT_EQ(event["text"].asString(), "connected: paco");
    EXPECT_EQ(event["tid"].asUInt64(), snf::profiler::detail::tid());
    EXPECT_GE(event["ts"].asUInt64(), before);
    EXPECT_LE(event["ts"].asUInt64(), snf::profiler::detail::now_ns());
}

TEST_F(ProfilerNodeFixture, LogMessagesBecomeMarks)
{
    const uint64_t before = snf::profiler::detail::now_ns();
    const std::string message = waitForMark(*this, "from the logger", []() { sWarning() << "from the logger " << 42; });
    ASSERT_FALSE(message.empty()) << "the log did not arrive";

    JsonObject event = findEvent(message, "from the logger");
    EXPECT_EQ(event["kind"].asString(), "log");
    EXPECT_EQ(event["level"].asString(), "WARNING");
    EXPECT_EQ(event["text"].asString(), "from the logger 42");
    EXPECT_EQ(event["cat"].asString().rfind("ProfilerNodeTests.cpp:", 0), 0u) << event["cat"].asString();
    // The thread that logged, not the one of the logger, and the time it did.
    EXPECT_EQ(event["tid"].asUInt64(), snf::profiler::detail::tid());
    EXPECT_GE(event["ts"].asUInt64() + 5000000u, before);  // two clocks are read: allow 5 ms
    EXPECT_LE(event["ts"].asUInt64(), snf::profiler::detail::now_ns());
}

// A browser closes the WebSocket if a text frame is not valid UTF-8.
TEST_F(ProfilerNodeFixture, InvalidUtf8InMarkIsReplaced)
{
    const std::string message = waitForMark(*this, "raw", []() { TRACE_MARK("bytes", "raw \xFF\xC3 \xC3\xB1"); });
    ASSERT_FALSE(message.empty());
    EXPECT_EQ(findEvent(message, "raw")["text"].asString(), "raw \xEF\xBF\xBD\xEF\xBF\xBD \xC3\xB1");
}

TEST(ProfilerRecord, TraceFileIsWrittenOnlyWhenRequested)
{
    const std::string path = ::testing::TempDir() + "snf_record_" + std::to_string(::getpid()) + ".json";
    SNF_PROFILER_RECORD(path);
    {
        Application app(0, nullptr);
        TRACE_MARK("record", "without any dashboard");
        std::this_thread::sleep_for(350ms);
    }
    SNF_PROFILER_RECORD("");

    std::ifstream file(path);
    ASSERT_TRUE(file.is_open());
    const std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_NE(content.find("without any dashboard"), std::string::npos) << content;
    EXPECT_NE(content.find("\"type\":\"mem\""), std::string::npos);
    ::unlink(path.c_str());

    {
        Application app(0, nullptr);
        std::this_thread::sleep_for(250ms);
    }
    EXPECT_NE(::access(path.c_str(), F_OK), 0) << "recorded without being asked";
}

TEST_F(ProfilerNodeFixture, MacroEventsReachBroadcast)
{
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(pn->broadcastMessage.connect([probe](const std::string& msg) {
        if (msg.find("\"type\":\"spans\"") != std::string::npos) {
            probe->count.fetch_add(1);
            probe->done.store(true);
        }
    }));

    for (int i = 0; i < static_cast<int>(PROFILER_CHUNK_SIZE) + 5; ++i) {
        TRACE_EVENT_BEGIN("macro_cat", "macro_fn");
        TRACE_EVENT_END("macro_cat");
    }

    runUntil(probe->done, 500ms);

    EXPECT_GT(probe->count.load(), 0)
        << "no 'span' JSON messages broadcast within 500 ms";
}

// The dashboard reads every "ts" as nanoseconds (mem and sys already are), so a
// span must carry its TraceEvent timestamp unchanged.
TEST_F(ProfilerNodeFixture, SpanTimestampIsInNanoseconds)
{
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(pn->broadcastMessage.connect([probe](const std::string& msg) {
        std::lock_guard<std::mutex> lock(probe->mutex);
        if (!probe->done.load() && msg.find("\"name\":\"units_probe\"") != std::string::npos) {
            probe->firstMessage = msg;
            probe->done.store(true);
        }
    }));

    constexpr uint64_t kTsNs = 1234567890123ULL;
    for (int i = 0; i < static_cast<int>(PROFILER_CHUNK_SIZE) + 1; ++i) {
        TraceEvent e{};
        e.timestamp_ns = kTsNs;
        e.thread_id    = 7;
        e.phase        = EventPhase::BEGIN;
        e.category     = "units";
        e.name         = "units_probe";
        TraceBuffer::current().push(e);
    }

    runUntil(probe->done, 500ms);

    ASSERT_TRUE(probe->done.load()) << "no units_probe span within 500 ms";
    std::lock_guard<std::mutex> lock(probe->mutex);
    EXPECT_NE(probe->firstMessage.find("\"ts\":1234567890123,"), std::string::npos)
        << probe->firstMessage;
}

// A quiet application never fills a chunk; its events must still reach the
// dashboard after a short delay.
TEST_F(ProfilerNodeFixture, FewEventsAreFlushedByTime)
{
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(pn->broadcastMessage.connect([probe](const std::string& msg) {
        if (msg.find("\"name\":\"few_events\"") != std::string::npos)
            probe->done.store(true);
    }));

    pushEvents(3, "few", "few_events");
    runUntil(probe->done, 400ms);

    EXPECT_TRUE(probe->done.load()) << "3 events were not flushed within 400 ms";
}

TEST_F(ProfilerNodeFixture, MemSnapshotBroadcastAfterFlush)
{
    auto* pn = snf::profiler::detail::profilerNode();
    ASSERT_NE(pn, nullptr);

    auto probe = std::make_shared<BroadcastProbe>();
    ScopedConnection connection(pn->broadcastMessage.connect([probe](const std::string& msg) {
        if (msg.find("\"type\":\"mem\"") != std::string::npos)
            probe->done.store(true);
    }));

    pushEvents(PROFILER_CHUNK_SIZE + 1);
    runUntil(probe->done, 500ms);

    EXPECT_TRUE(probe->done.load())
        << "no 'mem' JSON snapshot broadcast within 500 ms";
}

} // namespace
