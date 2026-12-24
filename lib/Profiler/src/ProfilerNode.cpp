#include "Profiler/ProfilerNode.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <memory>
#include <utility>

#include "Counters.h"
#include "Marks.h"
#include "Names.h"
#include "Profiler/Macros.h"
#include "Profiler/ProfilerServer.h"
#include "Profiler/Serialization.h"
#include "Profiler/SysMonitor.h"
#include "Profiler/TraceBuffer.h"
#include "SNFCore/Runnable.h"
#include "SNFCore/ThreadPool.h"
#include "SNFCore/Timer.h"
#include "TraceRecorder.h"

namespace snf::profiler {

// Ten minutes.
static constexpr size_t kMemoryHistory = 600'000 / PROFILER_FLUSH_INTERVAL_MS;
// 20 000 bars, 1.6 MB: as many as the dashboard keeps (MAX_SPANS).
static constexpr size_t kEventHistory = 40'000;

ProfilerNode::ProfilerNode(snf::Node* parent) : ProfilerNode(parent, nullptr) {}

ProfilerNode::ProfilerNode(snf::Node* parent, std::unique_ptr<detail::TraceRecorder> recorder)
    : snf::Node(parent), m_recorder(std::move(recorder))
{
    auto* timer = new snf::Timer(this);
    m_history.reserve(kMemoryHistory);
    m_eventHistory.reserve(kEventHistory);
    timer->timeout.connect([this]() { drainAndProcess(); });
    timer->start(std::chrono::milliseconds(PROFILER_FLUSH_INTERVAL_MS));
    // Placement only: if no worker is available the node keeps working on its current thread.
    if (! detail::isProfilerThread()) (void) moveToThreadPool();
}

ProfilerNode::~ProfilerNode()
{
    // What happened since the last tick.
    if (m_recorder) drainAndProcess();
}

void ProfilerNode::recordSystemSample(const SysSample& sample)
{
    if (m_recorder) m_recorder->write(detail::serializeSysSample(sample));
}

void ProfilerNode::publish(const std::string& message)
{
    if (m_consumers.load(std::memory_order_relaxed) > 0) broadcastMessage.emit(message);
}

void ProfilerNode::rememberEvents()
{
    std::lock_guard<std::mutex> lock(m_historyMutex);
    for (const TraceEvent& event : m_events) {
        if (m_eventHistory.size() < kEventHistory)
            m_eventHistory.push_back(event);
        else
            m_eventHistory[m_eventCount % kEventHistory] = event;
        ++m_eventCount;
    }
}

std::vector<std::string> ProfilerNode::eventHistory() const
{
    std::vector<TraceEvent> events;
    uint64_t first = 0;
    {
        std::lock_guard<std::mutex> lock(m_historyMutex);
        first = m_eventCount - m_eventHistory.size();
        events.reserve(m_eventHistory.size());
        for (uint64_t i = first; i < m_eventCount; ++i) events.push_back(m_eventHistory[i % kEventHistory]);
    }
    std::vector<std::string> messages;
    for (size_t i = 0; i < events.size(); i += PROFILER_CHUNK_SIZE) {
        const size_t count = std::min<size_t>(PROFILER_CHUNK_SIZE, events.size() - i);
        messages.push_back(detail::serializeEventBatch(events.data() + i, count, 0, first + i));
    }
    return messages;
}

void ProfilerNode::rememberMemory(const MemSnapshot& snapshot, uint64_t ts_ns)
{
    std::lock_guard<std::mutex> lock(m_historyMutex);
    if (m_history.size() < kMemoryHistory) {
        m_history.push_back({ts_ns, snapshot});
        return;
    }
    m_history[m_historyNext] = {ts_ns, snapshot};
    m_historyNext = (m_historyNext + 1) % kMemoryHistory;
}

std::string ProfilerNode::memoryHistory() const
{
    std::vector<MemPoint> points;
    {
        std::lock_guard<std::mutex> lock(m_historyMutex);
        points.reserve(m_history.size());
        const auto oldest = m_history.begin() + static_cast<std::ptrdiff_t>(m_historyNext);
        points.insert(points.end(), oldest, m_history.end());
        points.insert(points.end(), m_history.begin(), oldest);
    }
    std::string out = R"({"type":"memhist","samples":[)";
    for (size_t i = 0; i < points.size(); ++i) {
        if (i != 0) out += ',';
        out += detail::serializeMemSnapshot(points[i].snapshot, points[i].ts_ns);
    }
    return out + "]}";
}

void ProfilerNode::drainAndProcess()
{
    // One message per batch, not per event: each message is a task on the
    // server's EventLoop and a WebSocket frame, and every loop wake-up is
    // itself traced.
    m_events.clear();
    TraceBuffer::drainAll(m_events);
    const uint64_t firstEvent = m_eventCount;  // only this function changes it
    rememberEvents();
    // The first message of the tick carries the losses; one is sent even
    // without events so that a full buffer never goes unnoticed.
    uint64_t dropped = TraceBuffer::takeDroppedAll();
    std::vector<detail::Mark> marks;
    const uint64_t droppedMarks = detail::drainMarks(marks);

    const std::vector<detail::NamedPoint> counters = detail::drainCounters();

    const uint64_t ts_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const MemSnapshot memory = MemoryTracker::sample();
    rememberMemory(memory, ts_ns);

    // Nobody is looking: the buffers had to be emptied, but serializing would
    // only disturb the application being measured.
    const bool recording = m_recorder && m_recorder->isOpen();
    if (! recording && m_consumers.load(std::memory_order_relaxed) == 0) return;

    if (detail::takeThreadNamesChanged()) {
        const std::string names = detail::serializeThreadNames();
        if (recording) m_recorder->write(names);
        publish(names);
    }

    if (recording && dropped + droppedMarks != 0)
        m_recorder->write(R"({"type":"dropped","events":)" + std::to_string(dropped + droppedMarks) + '}');

    size_t first = 0;
    do {
        const size_t count = std::min<size_t>(PROFILER_CHUNK_SIZE, m_events.size() - first);
        if (count == 0 && dropped == 0) break;
        if (recording) {
            for (size_t i = first; i < first + count; ++i) m_recorder->write(detail::serializeEvent(m_events[i]));
        }
        publish(detail::serializeEventBatch(m_events.data() + first, count, dropped, firstEvent + first));
        dropped = 0;
        first += count;
    } while (first < m_events.size());

    if (! marks.empty() || droppedMarks != 0) {
        const std::string marksJson = detail::serializeMarks(marks, droppedMarks);
        // One per line, so that a block can end between any two.
        if (recording) {
            for (const detail::Mark& mark : marks) m_recorder->write(detail::serializeMarks({mark}, 0));
        }
        publish(marksJson);
    }

    if (! counters.empty()) {
        const std::string json = detail::serializeCounters(counters);
        if (recording) m_recorder->write(json);
        publish(json);
    }

    // Sent on every tick, even without events, so the memory graph keeps moving.
    std::string memJson = detail::serializeMemSnapshot(memory, ts_ns);
    if (recording) {
        m_recorder->write(memJson);
        m_recorder->flush();
    }
    publish(memJson);
}

} // namespace snf::profiler

// ── Auto-init / shutdown wired to Application ────────────────────────────────
namespace snf::profiler::detail {

static ProfilerNode*   g_profilerNode   = nullptr;
static ProfilerServer* g_profilerServer = nullptr;
static SysMonitor*     g_sysMonitor     = nullptr;
// The profiler works in a thread of its own, so that the application does not carry its
// work, and the dashboard answers also while the main thread is busy.
static std::unique_ptr<ThreadPool> g_thread;
static uint16_t g_port = ProfilerServer::kDefaultPort;
static RecordOptions g_recording;
static uint64_t g_recordingSession = 0;  ///< Different in each run: joins the blocks of one.

// Runs @p body in the thread of the profiler and waits for it.
static void runInProfilerThread(std::function<void()> body)
{
    class Task final : public Runnable
    {
    public:
        explicit Task(std::function<void()> body) : m_body(std::move(body)) {}

    protected:
        void run() override { m_body(); }

    private:
        std::function<void()> m_body;
    };
    if (g_thread->start(std::make_shared<Task>(std::move(body))).isErr()) return;
    g_thread->waitForDone();
}

// What every file of a recording starts with. "wall" (ms since the epoch) and "ts"
// (ns) are the same instant: they turn any other "ts" into a date.
static std::string recordingPrologue()
{
    const auto wall =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch());
    return R"({"type":"recording","version":1,"session":)" + std::to_string(g_recordingSession) + R"(,"wall":)" +
           std::to_string(wall.count()) + R"(,"ts":)" + std::to_string(now_ns()) + "}\n" + serializeThreadNames() +
           '\n' + serializeCounters(lastCounters()) + '\n';  // they may not change again in this file
}

const RecordOptions& recordOptions() { return g_recording; }

uint64_t recordingStarted() { return g_recordingSession / 1000; }

static std::unique_ptr<TraceRecorder> makeRecorder()
{
    if (g_recording.path.empty()) return nullptr;
    g_recordingSession = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count());
    return std::make_unique<TraceRecorder>(g_recording, recordingPrologue);
}

void init() {
    if (g_profilerNode) return;

    MemoryTracker::enable();
    setDefaultThreadName("main");
    addThreadInfo("The main thread: the one that created the Application");

    const MemoryTracker::Uncounted uncounted;
    // Application::quit() must not stop it: the application may go on, or run again.
    g_thread = std::make_unique<ThreadPool>(1, ThreadPool::OnQuit::KeepWorkersRunning, kProfilerRole);
    runInProfilerThread([]() {
        g_profilerNode = new ProfilerNode(nullptr, makeRecorder());
        g_sysMonitor = new SysMonitor();
        g_profilerServer = new ProfilerServer(g_profilerNode, g_sysMonitor, nullptr, g_port);
        if (! g_recording.path.empty()) {
            g_sysMonitor->sampleReady.connect(
                snf::NodePtr<ProfilerNode>(g_profilerNode),
                [](ProfilerNode& node, const SysSample& sample) { node.recordSystemSample(sample); },
                snf::ConnectionType::Queued);
        }
    });
    attachToLogger();
}

void setPort(uint16_t port)
{
    if (g_profilerServer) {
        std::fprintf(stderr,
                     "[SNFProfiler] SNF_PROFILER_SET_PORT(%u) ignored: call it before creating the Application\n",
                     static_cast<unsigned>(port));
        return;
    }
    g_port = port;
}

void setRecording(std::string path, uint64_t maxFileBytes, std::chrono::seconds maxAge, uint64_t maxTotalBytes)
{
    if (g_profilerNode) {
        std::fprintf(stderr, "[SNFProfiler] SNF_PROFILER_RECORD ignored: call it before creating the Application\n");
        return;
    }
    g_recording.path = std::move(path);
    g_recording.maxFileBytes = maxFileBytes;
    g_recording.maxAge = maxAge;
    g_recording.maxTotalBytes = maxTotalBytes;
}

void shutdown() {
    // Explicitly delete in reverse dependency order so signal connections
    // from ProfilerServer into ProfilerNode/SysMonitor are torn down first.
    // This must be called after the ThreadPool is stopped (workers joined)
    // but before m_eventLoops.clear(), so each node can still unregister
    // from its EventLoop in Node::~Node().
    // NOTE: MemoryTracker::disable() is NOT called here — it must happen
    // only after all EventLoop I/O threads have been joined (see disableMemoryTracker()).
    detachFromLogger();
    if (! g_thread) return;
    // In their own thread, where their sockets and timers are.
    runInProfilerThread([]() {
        delete std::exchange(g_profilerServer, nullptr);
        delete std::exchange(g_sysMonitor, nullptr);
        delete std::exchange(g_profilerNode, nullptr);
    });
    g_thread.reset();
    forgetCounters();
}

void disableMemoryTracker() {
    // Safe while other threads allocate: disabling only clears the session id.
    MemoryTracker::disable();
}

ProfilerNode*   profilerNode()   { return g_profilerNode; }
ProfilerServer* profilerServer() { return g_profilerServer; }
SysMonitor*     sysMonitor()     { return g_sysMonitor; }

void onEventLoopProcessingBegin()
{
    if (turnBegins()) beginSpan("eventloop", "processing");
}

void onEventLoopProcessingEnd()
{
    if (turnEnds()) endSpan("eventloop");
}

uint64_t workQueued() { return now_ns(); }

// What the application measures inside shows under these bars.
void onWorkBegin(const char* category, const char* name, uint64_t queuedAt)
{
    if (isProfilerThread()) return;
    beginSpan(category, name);
    if (queuedAt == 0) return;
    const uint64_t now = now_ns();
    TraceEvent event{};
    event.timestamp_ns = now;
    event.thread_id = tid();
    event.phase = EventPhase::QUEUED;
    event.depth = static_cast<uint16_t>(t_spanDepth - 1);
    event.category = category;
    event.name = name;
    event.queued_ns = now > queuedAt ? now - queuedAt : 0;
    TraceBuffer::current().push(event);
}

void onWorkEnd()
{
    if (! isProfilerThread()) endSpan("snf");
}

} // namespace snf::profiler::detail
