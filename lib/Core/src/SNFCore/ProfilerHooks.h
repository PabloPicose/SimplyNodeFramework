#pragma once

// Internal, not installed: what SNFCore tells the profiler, so that it shows each
// timer and task without anything in the application.

#include <cstddef>
#include <cstdint>

namespace snf::profiler::detail {

// Weak no-ops in Application.cpp, overridden by the profiler library.
void onWorkerThreadStarted(const char* role, std::size_t index);
void onTimerBegin();
void onTimerEnd();
std::uint64_t taskQueued();  // the time now, or 0 without profiler
void onTaskBegin(std::uint64_t queuedAt);
void onTaskEnd();

/// Around the slots of a timeout.
struct TimerScope {
    TimerScope() { onTimerBegin(); }
    ~TimerScope() { onTimerEnd(); }
    TimerScope(const TimerScope&) = delete;
    TimerScope& operator=(const TimerScope&) = delete;
};

/// Around a task of a pool. @p queuedAt is what taskQueued() returned when it was queued.
struct TaskScope {
    explicit TaskScope(std::uint64_t queuedAt) { onTaskBegin(queuedAt); }
    ~TaskScope() { onTaskEnd(); }
    TaskScope(const TaskScope&) = delete;
    TaskScope& operator=(const TaskScope&) = delete;
};

}  // namespace snf::profiler::detail
