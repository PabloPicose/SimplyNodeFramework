#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "SNFCore/LogLevel.h"

namespace snf::profiler::detail {

/// Something that happened at one instant: a TRACE_MARK or a log message.
struct Mark {
    uint64_t sequence = 0;      ///< 1, 2, 3...: tells apart marks received twice.
    uint64_t timestamp_ns = 0;  ///< steady_clock, like every other event.
    int64_t wall_ms = 0;        ///< Wall-clock time, milliseconds since the epoch.
    uint32_t thread_id = 0;
    bool isLog = false;
    LogLevel level = LogLevel::Info;  ///< Logs only.
    std::string category;             ///< Logs: "file:line".
    std::string text;
};

/// Moves the pending marks into @p out and returns how many were lost since the
/// previous call because the buffer was full.
uint64_t drainMarks(std::vector<Mark>& out);

/// The last marks, already drained or not, for a dashboard that connects late.
/// Those not drained yet will be sent again: the sequence tells.
std::vector<Mark> recentMarks();

/// Turns every message of the application's Logger into a mark.
void attachToLogger();
/// Also forgets the recent marks.
void detachFromLogger();

/// A "marks" message:
/// {"type":"marks","dropped":N,"events":[{"kind":"mark"|"log","seq":..,"ts":..,"wall":..,"tid":..,"cat":..,"text":..}]}
/// Logs also carry "level".
std::string serializeMarks(const std::vector<Mark>& marks, uint64_t dropped);

}  // namespace snf::profiler::detail
