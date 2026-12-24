#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace snf::profiler::detail {

/// What a counter did between two drains: its last value, and the least and the most it had.
struct CounterPoint {
    uint64_t timestamp_ns = 0;  ///< Of the last value.
    double value = 0;
    double low = 0;
    double high = 0;
};

struct NamedPoint {
    std::string name;
    CounterPoint point;
};

/// One point for each counter that was set since the previous call. They stay in the history.
std::vector<NamedPoint> drainCounters();

/// The last points drained of every counter, for a dashboard that connects late.
std::vector<NamedPoint> counterHistory();
/// Only the last one of each, for the start of each file of a recording.
std::vector<NamedPoint> lastCounters();
void forgetCounters();

/// A "counters" message: {"type":"counters","points":[{"name":..,"ts":..,"v":..,"lo":..,"hi":..}]}
/// "lo" and "hi" are only there if it had other values.
std::string serializeCounters(const std::vector<NamedPoint>& points);

}  // namespace snf::profiler::detail
