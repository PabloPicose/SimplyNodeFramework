#include "Profiler/ProfilerNode.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>
#include <utility>

#include "Marks.h"
#include "Profiler/Macros.h"
#include "Profiler/ProfilerServer.h"
#include "Profiler/Serialization.h"
#include "Profiler/SysMonitor.h"
#include "Profiler/TraceBuffer.h"
#include "SNFCore/Timer.h"

namespace snf::profiler {

ProfilerNode::ProfilerNode(snf::Node* parent, const std::string& traceFile) : snf::Node(parent)
{
    if (! traceFile.empty()) {
        m_traceFile.open(traceFile, std::ios::trunc);
        if (m_traceFile.is_open())
            std::fprintf(stderr, "[SNFProfiler] recording to %s\n", traceFile.c_str());
        else
            std::fprintf(stderr, "[SNFProfiler] cannot record to %s\n", traceFile.c_str());
    }

    auto* timer = new snf::Timer(this);
    timer->timeout.connect([this]() { drainAndProcess(); });
    timer->start(std::chrono::milliseconds(PROFILER_FLUSH_INTERVAL_MS));
    // Placement only: if no worker is available the node keeps working on its current thread.
    (void) moveToThreadPool();
}

ProfilerNode::~ProfilerNode() {
    if (m_traceFile.is_open())
        m_traceFile.close();
}

void ProfilerNode::publish(const std::string& message)
{
    if (m_consumers.load(std::memory_order_relaxed) > 0) broadcastMessage.emit(message);
}

void ProfilerNode::drainAndProcess() {
    // One message per batch, not per event: each message is a task on the
    // server's EventLoop and a WebSocket frame, and every loop wake-up is
    // itself traced.
    m_events.clear();
    TraceBuffer::drainAll(m_events);
    // The first message of the tick carries the losses; one is sent even
    // without events so that a full buffer never goes unnoticed.
    uint64_t dropped = TraceBuffer::takeDroppedAll();
    std::vector<detail::Mark> marks;
    const uint64_t droppedMarks = detail::drainMarks(marks);

    // Nobody is looking: the buffers had to be emptied, but serializing would
    // only disturb the application being measured.
    const bool recording = m_traceFile.is_open();
    if (! recording && m_consumers.load(std::memory_order_relaxed) == 0) return;

    size_t first = 0;
    do {
        const size_t count = std::min<size_t>(PROFILER_CHUNK_SIZE, m_events.size() - first);
        if (count == 0 && dropped == 0) break;
        if (recording) {
            for (size_t i = first; i < first + count; ++i)
                m_traceFile << detail::serializeEvent(m_events[i]) << '\n';
        }
        publish(detail::serializeEventBatch(m_events.data() + first, count, dropped));
        dropped = 0;
        first += count;
    } while (first < m_events.size());

    if (! marks.empty() || droppedMarks != 0) {
        const std::string marksJson = detail::serializeMarks(marks, droppedMarks);
        if (recording) m_traceFile << marksJson << '\n';
        publish(marksJson);
    }

    // Sent on every tick, even without events, so the memory graph keeps moving.
    const uint64_t ts_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    std::string memJson = detail::serializeMemSnapshot(MemoryTracker::snapshot(), ts_ns);
    if (recording) m_traceFile << memJson << '\n';
    publish(memJson);
}

} // namespace snf::profiler

// ── Auto-init / shutdown wired to Application ────────────────────────────────
namespace snf::profiler::detail {

static ProfilerNode*   g_profilerNode   = nullptr;
static ProfilerServer* g_profilerServer = nullptr;
static SysMonitor*     g_sysMonitor     = nullptr;
static uint16_t g_port = ProfilerServer::kDefaultPort;
static std::string g_traceFile;

namespace {
uint64_t nowNs()
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                     .count());
}

uint32_t currentThreadId()
{
    return static_cast<uint32_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}
}  // namespace

void init() {
    if (g_profilerNode) return;

    MemoryTracker::enable();

    g_profilerNode = new ProfilerNode(nullptr, g_traceFile);
    g_sysMonitor     = new SysMonitor();
    g_profilerServer = new ProfilerServer(g_profilerNode, g_sysMonitor, nullptr, g_port);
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

void setTraceFile(std::string path)
{
    if (g_profilerNode) {
        std::fprintf(stderr, "[SNFProfiler] SNF_PROFILER_RECORD ignored: call it before creating the Application\n");
        return;
    }
    g_traceFile = std::move(path);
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
    delete g_profilerServer;  g_profilerServer = nullptr;
    delete g_sysMonitor;      g_sysMonitor     = nullptr;
    delete g_profilerNode;    g_profilerNode   = nullptr;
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
    TraceEvent e{};
    e.timestamp_ns  = nowNs();
    e.thread_id     = currentThreadId();
    e.phase         = EventPhase::BEGIN;
    e.category      = "eventloop";
    e.name          = "processing";
    e.payload_bytes = 0;
    TraceBuffer::current().push(e);
}

void onEventLoopProcessingEnd()
{
    TraceEvent e{};
    e.timestamp_ns  = nowNs();
    e.thread_id     = currentThreadId();
    e.phase         = EventPhase::END;
    e.category      = "eventloop";
    e.name          = "";
    e.payload_bytes = 0;
    TraceBuffer::current().push(e);
}

} // namespace snf::profiler::detail
