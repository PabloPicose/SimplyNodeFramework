// EventLoopProfilingTests.cpp
//
// Verifies that every EventLoop emits profiler trace spans covering its
// active-processing phase (tasks + timers + IO + node ticks) and that the
// idle/sleeping time is excluded from the measurement.
//
// Tests run inside SNFProfilerTests, which links SNFProfiler, so the strong
// hook implementations are active (no-op weak stubs do NOT apply here).

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include "Profiler/Macros.h"
#include "Profiler/ProfilerNode.h"
#include "Profiler/TraceBuffer.h"
#include "Profiler/TraceEvent.h"
#include "Profiler/integration.h"
#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/Runnable.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"
#include "SNFCore/Timer.h"

using namespace snf;
using namespace snf::profiler;
using namespace std::chrono_literals;

namespace {

// ── Helpers ───────────────────────────────────────────────────────────────────

// Helper Runnable used by worker-thread tests.
class LambdaRunnable final : public snf::Runnable
{
public:
    explicit LambdaRunnable(std::function<void()> body) : m_body(std::move(body)) {}
protected:
    void run() override { if (m_body) m_body(); }
private:
    std::function<void()> m_body;
};

// Drain all registered thread-local TraceBuffers and return the events.
static std::vector<TraceEvent> drainAll()
{
    std::vector<TraceEvent> out;
    TraceBuffer::drainAll(out);
    return out;
}

// Filter events by category and optionally by phase.
static std::vector<TraceEvent> filter(const std::vector<TraceEvent>& events,
                                      const char* cat,
                                      EventPhase ph)
{
    std::vector<TraceEvent> out;
    for (const auto& e : events) {
        if (e.category && std::string(e.category) == cat && e.phase == ph)
            out.push_back(e);
    }
    return out;
}

// ── Fixture ───────────────────────────────────────────────────────────────────

class EventLoopProfilingFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_app = new Application(0, nullptr);
        // Flush any bootstrap spans emitted during Application construction.
        drainAll();
    }

    void TearDown() override
    {
        delete m_app;
        m_app = nullptr;
    }

    // Post a task to the main-thread EventLoop and run until the task fires
    // or the timeout expires.
    void runMainUntilDone(std::atomic<bool>& done,
                          std::chrono::milliseconds timeout = 200ms)
    {
        EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();

        Timer guard;
        guard.setSingleShot(true);
        guard.timeout.connect([loop]() { loop->stop(); });
        guard.start(timeout);

        std::thread watcher([&]() {
            auto deadline = std::chrono::steady_clock::now() + timeout;
            while (!done.load() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(1ms);
            loop->stop();
        });

        loop->run();
        watcher.join();
    }

    Application* m_app = nullptr;
};

// ── Tests ─────────────────────────────────────────────────────────────────────

// Threads that nobody uses do not show, nor does that of the profiler.
TEST(EventLoopProfiling, StartingShowsNoThreads)
{
    drainAll();
    Application app(0, nullptr);
    std::this_thread::sleep_for(50ms);
    std::string history;
    for (const std::string& message : snf::profiler::detail::profilerNode()->eventHistory()) history += message;
    EXPECT_EQ(history.find("processing"), std::string::npos) << history;
    EXPECT_EQ(filter(drainAll(), "eventloop", EventPhase::BEGIN).size(), 0u);
}

// 1. The main-thread EventLoop emits a BEGIN span when it processes a task.
TEST_F(EventLoopProfilingFixture, MainLoopEmitsBeginSpanOnProcessing)
{
    std::atomic<bool> done{false};
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();
    loop->post([&done]() { done.store(true); });

    runMainUntilDone(done);

    auto events = drainAll();
    auto begins = filter(events, "eventloop", EventPhase::BEGIN);
    EXPECT_GE(begins.size(), 1u)
        << "Expected at least one eventloop/processing BEGIN span";
}

// 2. Every BEGIN span has a matching END span in the same thread.
TEST_F(EventLoopProfilingFixture, MainLoopEmitsMatchingEndSpan)
{
    std::atomic<bool> done{false};
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();
    loop->post([&done]() { done.store(true); });

    runMainUntilDone(done);

    auto events = drainAll();
    auto begins = filter(events, "eventloop", EventPhase::BEGIN);
    auto ends   = filter(events, "eventloop", EventPhase::END);

    EXPECT_GE(ends.size(), 1u) << "Expected at least one eventloop/processing END span";
    // There should be a balanced number of begins and ends.
    // (The last iteration's END may arrive on the next drain, so allow
    //  ends.size() to differ by at most 1.)
    EXPECT_LE(begins.size(), ends.size() + 1);
    EXPECT_LE(ends.size(),   begins.size() + 1);
}

// 3. Timestamps: the END span in each iteration comes after the BEGIN span.
TEST_F(EventLoopProfilingFixture, ProcessingEndTimestampNotBeforeBegin)
{
    std::atomic<bool> done{false};
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();
    loop->post([&done]() { done.store(true); });

    runMainUntilDone(done);

    auto events = drainAll();
    // Walk through the events in order; pair each BEGIN with the next END.
    uint64_t lastBeginTs = 0;
    bool seenBegin = false;
    for (const auto& e : events) {
        if (e.category && std::string(e.category) != "eventloop") continue;
        if (e.phase == EventPhase::BEGIN) {
            lastBeginTs = e.timestamp_ns;
            seenBegin   = true;
        } else if (e.phase == EventPhase::END && seenBegin) {
            EXPECT_GE(e.timestamp_ns, lastBeginTs)
                << "END timestamp must be >= BEGIN timestamp";
            seenBegin = false;
        }
    }
}

// 4. The thread ID recorded in processing spans matches the EventLoop owner.
TEST_F(EventLoopProfilingFixture, ProcessingSpanThreadIdMatchesOwner)
{
    std::atomic<bool> done{false};
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();

    // The main-thread EventLoop is owned by std::this_thread.
    uint32_t expectedTid = static_cast<uint32_t>(
        std::hash<std::thread::id>{}(std::this_thread::get_id()));

    loop->post([&done]() { done.store(true); });
    runMainUntilDone(done);

    auto events = drainAll();
    auto begins = filter(events, "eventloop", EventPhase::BEGIN);
    ASSERT_GE(begins.size(), 1u);

    // Spans of every thread are drained, and a ThreadPool worker may still be
    // emitting its own, so only require one from the owner thread.
    EXPECT_TRUE(std::any_of(begins.begin(), begins.end(), [expectedTid](const TraceEvent& e) {
        return e.thread_id == expectedTid;
    })) << "No processing span carries the owner thread's ID";
}

// 5. Worker threads (ThreadPool) each emit their own processing spans with
//    distinct thread IDs.
TEST_F(EventLoopProfilingFixture, WorkerThreadsEmitSpansWithDistinctThreadIds)
{
    std::atomic<int> completedTasks{0};
    const int kTasks = 4;
    ThreadPool* pool = ThreadPool::globalInstance();
    ASSERT_NE(pool, nullptr);

    for (int i = 0; i < kTasks; ++i) {
        ASSERT_TRUE(pool->start(std::make_shared<LambdaRunnable>([&completedTasks]() {
            // Do a tiny bit of work so the processing phase is non-trivial.
            std::this_thread::sleep_for(1ms);
            completedTasks.fetch_add(1);
        })));
    }
    pool->waitForDone();

    auto events = drainAll();
    auto begins = filter(events, "eventloop", EventPhase::BEGIN);

    // At least one processing span must have been emitted by worker threads.
    // Multiple tasks may be batched into a single event loop iteration (one
    // span per iteration, not per task), so we only assert >= 1.
    EXPECT_GE(begins.size(), 1u)
        << "Expected at least one processing span from worker threads";

    // The spans should come from at least 2 different thread IDs
    // (worker threads are distinct from the main thread).
    std::set<uint32_t> tids;
    uint32_t mainTid = static_cast<uint32_t>(
        std::hash<std::thread::id>{}(std::this_thread::get_id()));
    for (const auto& e : begins)
        if (e.thread_id != mainTid)
            tids.insert(e.thread_id);

    EXPECT_GE(tids.size(), 1u)
        << "Expected processing spans from at least one worker thread";
}

// The names of the BEGIN events of `tid`, with their depth: "0 processing,1 timer".
std::string outline(const std::vector<TraceEvent>& events, uint32_t tid)
{
    std::string text;
    for (const TraceEvent& e : events) {
        if (e.phase != EventPhase::BEGIN || e.thread_id != tid) continue;
        text += (text.empty() ? "" : ",") + std::to_string(e.depth) + ' ' + e.name;
    }
    return text;
}

// A timer shows without doing anything, with what its slots measure inside.
TEST_F(EventLoopProfilingFixture, TimerContainsWhatItsSlotMeasures)
{
    std::atomic<bool> done{false};
    Timer timer;
    timer.setSingleShot(true);
    timer.timeout.connect([&done]() {
        TRACE_EVENT("mine", "my slot");
        done.store(true);
    });
    timer.start(1ms);
    runMainUntilDone(done);

    const std::string seen = outline(drainAll(), snf::profiler::detail::tid());
    EXPECT_NE(seen.find("0 processing,1 timer,2 my slot"), std::string::npos) << seen;
}

// The same with a task, which also says how long it was in the queue.
TEST_F(EventLoopProfilingFixture, TaskContainsWhatItMeasuresAndItsTimeInTheQueue)
{
    TaskPool pool(1);
    uint32_t tid = 0;
    ASSERT_TRUE(pool.start([&tid]() {
        tid = snf::profiler::detail::tid();
        std::this_thread::sleep_for(30ms);
    }));
    ASSERT_TRUE(pool.start([]() { throw std::runtime_error("the bar ends all the same"); }));
    ASSERT_TRUE(pool.start([]() { TRACE_EVENT("mine", "my task"); }));
    pool.waitForDone();

    const auto events = drainAll();
    EXPECT_EQ(outline(events, tid), "0 task,0 task,0 task,1 my task");
    const auto queued = filter(events, "snf", EventPhase::QUEUED);
    ASSERT_EQ(queued.size(), 3u);
    EXPECT_LT(queued[0].queued_ns, 25'000'000u);
    EXPECT_GE(queued[2].queued_ns, 25'000'000u);
}

TEST_F(EventLoopProfilingFixture, ThreadPoolTasksShowToo)
{
    uint32_t tid = 0;
    ThreadPool* pool = ThreadPool::globalInstance();
    ASSERT_TRUE(pool->start(std::make_shared<LambdaRunnable>([&tid]() {
        tid = snf::profiler::detail::tid();
        TRACE_EVENT("mine", "my task");
    })));
    pool->waitForDone();
    const std::string seen = outline(drainAll(), tid);
    EXPECT_NE(seen.find("1 task,2 my task"), std::string::npos) << seen;
}

class Sensor final : public PooledNode
{
public:
    Signal<int> data;
};

class Screen final : public PooledNode
{
public:
    void paint(int)
    {
        TRACE_EVENT("mine", "paint");
        tid = snf::profiler::detail::tid();
        done.store(true);
    }
    std::atomic<uint32_t> tid{0};
    std::atomic<bool> done{false};
};

// A slot shows when it is queued, not when emit() calls it.
TEST_F(EventLoopProfilingFixture, QueuedSlotShowsWithItsTimeInTheQueue)
{
    Sensor sensor;
    Screen screen;
    auto direct = sensor.data.connect(NodePtr<Screen>(&screen), &Screen::paint);
    sensor.data.emit(1);
    EXPECT_EQ(outline(drainAll(), snf::profiler::detail::tid()), "0 paint");
    direct.disconnect();

    screen.done.store(false);
    sensor.data.connect(NodePtr<Screen>(&screen), &Screen::paint, ConnectionType::Queued);
    sensor.data.emit(2);
    std::this_thread::sleep_for(20ms);
    runMainUntilDone(screen.done);
    const auto events = drainAll();
    const std::string seen = outline(events, snf::profiler::detail::tid());
    EXPECT_NE(seen.find("0 processing,1 slot,2 paint"), std::string::npos) << seen;
    const auto queued = filter(events, "snf", EventPhase::QUEUED);
    ASSERT_EQ(queued.size(), 1u);
    EXPECT_GE(queued[0].queued_ns, 15'000'000u);
}

// The slots of a PooledNode run in any thread of the pool, without an EventLoop.
TEST_F(EventLoopProfilingFixture, SlotsOfPooledNodesShow)
{
    Sensor sensor;
    auto* screen = new Screen();
    ASSERT_TRUE(screen->moveToTaskPool());
    sensor.data.connect(NodePtr<Screen>(screen), &Screen::paint);
    sensor.data.emit(1);
    m_app->taskPool()->waitForDone();
    ASSERT_TRUE(screen->done.load());
    const std::string seen = outline(drainAll(), screen->tid);
    EXPECT_NE(seen.find("0 slot,1 paint"), std::string::npos) << seen;
    screen->deleteLater();
    m_app->taskPool()->waitForDone();
}

// 6. runPendingWork() also emits a processing span.
TEST_F(EventLoopProfilingFixture, RunPendingWorkEmitsProcessingSpan)
{
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();

    std::atomic<bool> taskRan{false};
    loop->post([&taskRan]() { taskRan.store(true); });

    // runPendingWork is a single non-blocking pass — no sleeping.
    loop->runPendingWork();
    ASSERT_TRUE(taskRan.load());

    auto events = drainAll();
    auto begins = filter(events, "eventloop", EventPhase::BEGIN);
    auto ends   = filter(events, "eventloop", EventPhase::END);

    EXPECT_GE(begins.size(), 1u) << "runPendingWork must emit BEGIN span";
    EXPECT_GE(ends.size(),   1u) << "runPendingWork must emit END span";
}

// 7. Multiple calls to runPendingWork() each produce their own span pair.
TEST_F(EventLoopProfilingFixture, MultipleRunPendingWorkCallsProduceMultipleSpans)
{
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();

    for (int i = 0; i < 3; ++i)
        loop->runPendingWork();

    auto events = drainAll();
    auto begins = filter(events, "eventloop", EventPhase::BEGIN);

    EXPECT_GE(begins.size(), 3u)
        << "Three runPendingWork calls must emit at least 3 BEGIN spans";
}

// 8. Span category is exactly "eventloop" and name (for BEGIN) is "processing".
TEST_F(EventLoopProfilingFixture, SpanCategoryAndNameAreCorrect)
{
    EventLoop* loop = m_app->getOrCreateCurrentThreadEventLoop();
    loop->runPendingWork();

    auto events = drainAll();
    bool foundBegin = false, foundEnd = false;
    for (const auto& e : events) {
        if (!e.category) continue;
        if (std::string(e.category) != "eventloop") continue;
        if (e.phase == EventPhase::BEGIN) {
            foundBegin = true;
            EXPECT_STREQ(e.name, "processing");
        }
        if (e.phase == EventPhase::END) {
            foundEnd = true;
        }
    }
    EXPECT_TRUE(foundBegin) << "Expected BEGIN span with cat=eventloop";
    EXPECT_TRUE(foundEnd)   << "Expected END span with cat=eventloop";
}

} // namespace
