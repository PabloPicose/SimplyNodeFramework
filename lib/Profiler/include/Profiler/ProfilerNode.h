#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "MemoryTracker.h"
#include "SNFCore/Connection.h"
#include "SNFCore/Node.h"
#include "TraceEvent.h"

/// Maximum number of events in one "spans" message.
#ifndef PROFILER_CHUNK_SIZE
#define PROFILER_CHUNK_SIZE 1024
#endif

/// How often the ring buffers are drained and sent, in milliseconds.
#ifndef PROFILER_FLUSH_INTERVAL_MS
#define PROFILER_FLUSH_INTERVAL_MS 100
#endif

namespace snf::profiler::detail {
class TraceRecorder;
}

namespace snf::profiler {

struct SysSample;

/**
 * @brief Drains profiler buffers and serializes them for the dashboard.
 */
class ProfilerNode : public snf::Node {
public:
    /// Creates a profiler node attached to @p parent.
    explicit ProfilerNode(snf::Node* parent = nullptr);
    /// The same, and also writes everything to @p recorder.
    ProfilerNode(snf::Node* parent, std::unique_ptr<detail::TraceRecorder> recorder);
    ~ProfilerNode() override;

    void update() override {}

    /// Drains every ring buffer and emits the events as "spans" messages of at
    /// most PROFILER_CHUNK_SIZE events, followed by one "mem" message.
    /// Marks and logs go in a "marks" message, only if there are any.
    /// Runs every PROFILER_FLUSH_INTERVAL_MS. With no consumer and no recording
    /// the events are discarded without being serialized.
    void drainAndProcess();

    /// Adds a system sample to the recording, if there is one.
    void recordSystemSample(const SysSample& sample);

    /// Whoever reads broadcastMessage must register: nothing is emitted while
    /// there are no consumers. Thread-safe.
    void addConsumer() { m_consumers.fetch_add(1, std::memory_order_relaxed); }
    void removeConsumer() { m_consumers.fetch_sub(1, std::memory_order_relaxed); }

    /// Pre-serialized JSON messages consumed by ProfilerServer.
    snf::Signal<std::string> broadcastMessage;

private:
    void publish(const std::string& message);

    std::atomic<int> m_consumers{0};
    std::vector<TraceEvent> m_events;  ///< Reused drain buffer.
    std::unique_ptr<detail::TraceRecorder> m_recorder;  ///< Null when not recording.
};

} // namespace snf::profiler
