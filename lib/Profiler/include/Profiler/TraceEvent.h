#pragma once
#include <cstddef>
#include <cstdint>

namespace snf::profiler {

/**
 * @brief Event phase encoded in the profiler trace stream.
 */
enum class EventPhase : uint8_t {
    BEGIN,
    END,
    INSTANT,
    ALLOC,
    FREE,
    QUEUED,  ///< After the BEGIN of a task: how long it waited in the queue of its pool.
};

/**
 * @brief Single trace or memory event emitted by the profiler runtime.
 *
 * The category and name pointers reference string literals and are not owned
 * by the event.
 */
struct TraceEvent {
    uint64_t   timestamp_ns;
    uint32_t   thread_id;
    EventPhase phase;
    uint16_t depth;            ///< Spans open in the thread around this one (BEGIN, END and QUEUED).
    const char* category;      ///< Category string literal, not owned.
    const char* name;          ///< Name string literal, not owned.
    union {
        size_t payload_bytes;  ///< Allocation size (ALLOC).
        uint64_t cpu_ns;       ///< CPU time used so far by the thread (BEGIN and END), 0 if unknown.
        uint64_t queued_ns;    ///< Time in the queue (QUEUED).
    };
};

} // namespace snf::profiler
