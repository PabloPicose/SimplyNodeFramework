#pragma once
#include "MemoryTracker.h"
#include "SysMonitor.h"
#include "TraceEvent.h"
#include <cstddef>
#include <cstdint>
#include <string>

/**
 * @brief JSON encoding of the profiler WebSocket stream.
 *
 * Every "ts" is a steady_clock timestamp in nanoseconds.
 */
namespace snf::profiler::detail {

/// Appends @p text as a JSON string literal; invalid UTF-8 becomes U+FFFD.
void appendJsonText(std::string& out, const std::string& text);

/// One trace event as a JSON object (an element of a "spans" message).
std::string serializeEvent(const TraceEvent& e);

/// @p count events as one "spans" message:
/// {"type":"spans","dropped":N,"events":[...]}, where @p dropped is the number
/// of events lost (ring buffer full) since the previous message.
/// @p first is the position of the first one among all the events of this run.
std::string serializeEventBatch(const TraceEvent* events, size_t count, uint64_t dropped = 0, uint64_t first = 0);

/// Heap usage as a "mem" message.
std::string serializeMemSnapshot(const MemSnapshot& snap, uint64_t ts_ns);

/// CPU, RAM and network usage of the host, those of this application, and the CPU of each thread, as a "sys" message.
std::string serializeSysSample(const SysSample& s);

} // namespace snf::profiler::detail
