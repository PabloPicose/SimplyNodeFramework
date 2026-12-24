#include "Counters.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string_view>

#include "Profiler/Macros.h"
#include "Profiler/MemoryTracker.h"
#include "Profiler/Serialization.h"

namespace snf::profiler::detail {

namespace {

constexpr size_t kMaxCounters = 64;
constexpr size_t kMaxPoints = 6000;  // of each: ten minutes if it never stops changing

struct Counter {
    CounterPoint pending;
    bool changed = false;
    std::deque<CounterPoint> history;
};

std::mutex g_countersMutex;
std::map<std::string, Counter, std::less<>> g_counters;
bool g_warned = false;

void appendNumber(std::string& out, double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.15g", value);
    out += text;
}

}  // namespace

void setCounter(std::string_view name, double value)
{
    if (! std::isfinite(value)) return;  // JSON has no way to say it
    const MemoryTracker::Uncounted uncounted;
    std::lock_guard<std::mutex> lock(g_countersMutex);
    auto it = g_counters.find(name);
    if (it == g_counters.end()) {
        if (g_counters.size() >= kMaxCounters) {
            if (! g_warned)
                std::fprintf(stderr,
                             "[SNFProfiler] too many different names in TRACE_COUNTER: ignoring the new ones\n");
            g_warned = true;
            return;
        }
        it = g_counters.emplace(std::string(name), Counter{}).first;
    }
    Counter& counter = it->second;
    CounterPoint& point = counter.pending;
    point.low = counter.changed ? std::min(point.low, value) : value;
    point.high = counter.changed ? std::max(point.high, value) : value;
    point.value = value;
    point.timestamp_ns = now_ns();
    counter.changed = true;
}

std::vector<NamedPoint> drainCounters()
{
    std::vector<NamedPoint> points;
    std::lock_guard<std::mutex> lock(g_countersMutex);
    for (auto& [name, counter] : g_counters) {
        if (! counter.changed) continue;
        counter.changed = false;
        if (counter.history.size() >= kMaxPoints) counter.history.pop_front();
        counter.history.push_back(counter.pending);
        points.push_back({name, counter.pending});
    }
    return points;
}

std::vector<NamedPoint> counterHistory()
{
    std::vector<NamedPoint> points;
    std::lock_guard<std::mutex> lock(g_countersMutex);
    for (const auto& [name, counter] : g_counters)
        for (const CounterPoint& point : counter.history) points.push_back({name, point});
    return points;
}

std::vector<NamedPoint> lastCounters()
{
    std::vector<NamedPoint> points;
    std::lock_guard<std::mutex> lock(g_countersMutex);
    for (const auto& [name, counter] : g_counters)
        if (! counter.history.empty()) points.push_back({name, counter.history.back()});
    return points;
}

void forgetCounters()
{
    std::lock_guard<std::mutex> lock(g_countersMutex);
    g_counters.clear();
    g_warned = false;
}

std::string serializeCounters(const std::vector<NamedPoint>& points)
{
    std::string out = R"({"type":"counters","points":[)";
    bool first = true;
    for (const auto& [name, point] : points) {
        if (! first) out += ',';
        first = false;
        out += R"({"name":)";
        appendJsonText(out, name);
        out += R"(,"ts":)";
        out += std::to_string(point.timestamp_ns);
        out += R"(,"v":)";
        appendNumber(out, point.value);
        if (point.low < point.high) {
            out += R"(,"lo":)";
            appendNumber(out, point.low);
            out += R"(,"hi":)";
            appendNumber(out, point.high);
        }
        out += '}';
    }
    return out + "]}";
}

}  // namespace snf::profiler::detail
