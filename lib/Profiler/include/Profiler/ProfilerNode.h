#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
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

    /// The heap usage of the last ten minutes as a "memhist" message, for who
    /// connects later. Thread-safe.
    std::string memoryHistory() const;

    /// The last events drained, also those that nobody was there to see, as "spans"
    /// messages. The "first" of each message tells which ones a client already has.
    /// Thread-safe.
    std::vector<std::string> eventHistory() const;

    /// Pre-serialized JSON messages consumed by ProfilerServer.
    snf::Signal<std::string> broadcastMessage;

private:
    void publish(const std::string& message);
    void rememberEvents();
    void rememberMemory(const MemSnapshot& snapshot, uint64_t ts_ns);

    struct MemPoint {
        uint64_t ts_ns;
        MemSnapshot snapshot;
    };

    std::atomic<int> m_consumers{0};
    mutable std::mutex m_historyMutex;       ///< Of the two histories.
    std::vector<TraceEvent> m_eventHistory;  ///< Circular: event N is at N % capacity.
    uint64_t m_eventCount = 0;               ///< Drained since the start.
    std::vector<MemPoint> m_history;         ///< Circular. Reserved at once.
    size_t m_historyNext = 0;                ///< The oldest, once it is full.
    std::vector<TraceEvent> m_events;  ///< Reused drain buffer.
    std::unique_ptr<detail::TraceRecorder> m_recorder;  ///< Null when not recording.
};

} // namespace snf::profiler
