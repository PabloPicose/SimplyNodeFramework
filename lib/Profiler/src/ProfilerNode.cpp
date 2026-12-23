#include "Profiler/ProfilerNode.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <utility>

#include "Marks.h"
#include "Names.h"
#include "Profiler/Macros.h"
#include "Profiler/ProfilerServer.h"
#include "Profiler/Serialization.h"
#include "Profiler/SysMonitor.h"
#include "Profiler/TraceBuffer.h"
#include "SNFCore/Timer.h"
#include "TraceRecorder.h"

namespace snf::profiler {

ProfilerNode::ProfilerNode(snf::Node* parent) : ProfilerNode(parent, nullptr) {}

ProfilerNode::ProfilerNode(snf::Node* parent, std::unique_ptr<detail::TraceRecorder> recorder)
    : snf::Node(parent), m_recorder(std::move(recorder))
{
    auto* timer = new snf::Timer(this);
    timer->timeout.connect([this]() { drainAndProcess(); });
    timer->start(std::chrono::milliseconds(PROFILER_FLUSH_INTERVAL_MS));
    // Placement only: if no worker is available the node keeps working on its current thread.
    (void) moveToThreadPool();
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
        publish(detail::serializeEventBatch(m_events.data() + first, count, dropped));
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

    // Sent on every tick, even without events, so the memory graph keeps moving.
    const uint64_t ts_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    std::string memJson = detail::serializeMemSnapshot(MemoryTracker::snapshot(), ts_ns);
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
static uint16_t g_port = ProfilerServer::kDefaultPort;
static RecordOptions g_recording;
static uint64_t g_recordingSession = 0;  ///< Different in each run: joins the blocks of one.

// What every file of a recording starts with. "wall" (ms since the epoch) and "ts"
// (ns) are the same instant: they turn any other "ts" into a date.
static std::string recordingPrologue()
{
    const auto wall =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch());
    return R"({"type":"recording","version":1,"session":)" + std::to_string(g_recordingSession) + R"(,"wall":)" +
           std::to_string(wall.count()) + R"(,"ts":)" + std::to_string(now_ns()) + "}\n" + serializeThreadNames() +
           '\n';
}

const RecordOptions& recordOptions() { return g_recording; }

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

    g_profilerNode = new ProfilerNode(nullptr, makeRecorder());
    g_sysMonitor     = new SysMonitor();
    g_profilerServer = new ProfilerServer(g_profilerNode, g_sysMonitor, nullptr, g_port);
    if (! g_recording.path.empty()) {
        g_sysMonitor->sampleReady.connect(
            snf::NodePtr<ProfilerNode>(g_profilerNode),
            [](ProfilerNode& node, SysSample sample) { node.recordSystemSample(sample); },
            snf::ConnectionType::Queued);
    }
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

void onEventLoopProcessingBegin() { beginSpan("eventloop", "processing"); }

void onEventLoopProcessingEnd() { endSpan("eventloop"); }

} // namespace snf::profiler::detail
