#pragma once
#include <cstdint>
#include <map>
#include <string>

namespace snf::profiler::detail {

/// Names the current thread unless it already has a name.
void setDefaultThreadName(const char* name);

/// Turns the current thread into that of the profiler, for as long as it lives: what it
/// allocates and the turns of its EventLoop are not of the application, and do not show.
void becomeProfilerThread();
bool isProfilerThread();

/// While one lives, the ThreadPool threads that start are of the profiler.
struct StartingProfilerThread {
    StartingProfilerThread();
    ~StartingProfilerThread();
};

/// False in the first turn of the EventLoop of a ThreadPool thread: it only tells the pool
/// that it is ready, and would show a row in the timeline for each thread nobody uses.
/// Call it once at the beginning of each turn.
bool turnBegins();
/// Whether turnBegins() was true for the turn that ends.
bool turnEnds();

/// Lets the CPU usage of the current thread be measured, whether or not it has a name.
void registerThread();

/// CPU time used so far by each registered thread that is still running, in nanoseconds.
std::map<uint32_t, uint64_t> threadCpuTimes();

/// {"type":"threads","names":{"<tid>":"<name>"},"about":{"<tid>":["<line>",..]}} with
/// every thread that has a name or a description.
std::string serializeThreadNames();

/// CPU time in a line of /proc/<pid>/task/<tid>/stat.
bool parseThreadStat(const std::string& line, uint64_t ticksPerSecond, uint64_t& time);

/// True once after any thread was named, renamed or described.
bool takeThreadNamesChanged();

}  // namespace snf::profiler::detail
