#pragma once

// Internal, not installed: what the libraries tell the profiler, so that it shows
// what SNF runs without anything in the application.

#include <cstddef>
#include <cstdint>

namespace snf::profiler::detail {

// Weak no-ops in Application.cpp, overridden by the profiler library.

/// Names the current thread `role-<index + 1>`.
void onWorkerThreadStarted(const char* role, std::size_t index);
/// The time now, for whatever is left in a queue, or 0 without profiler.
std::uint64_t workQueued();
/// @p category and @p name must be literals. @p queuedAt is what workQueued() returned, or 0 if it
/// was in no queue. The dashboard can hide the category "snf": what only wraps code of the application.
void onWorkBegin(const char* category, const char* name, std::uint64_t queuedAt);
void onWorkEnd();

/// A bar of the timeline: "timer", "task"...
struct WorkScope {
    explicit WorkScope(const char* name, std::uint64_t queuedAt = 0, const char* category = "snf")
    {
        onWorkBegin(category, name, queuedAt);
    }
    ~WorkScope() { onWorkEnd(); }
    WorkScope(const WorkScope&) = delete;
    WorkScope& operator=(const WorkScope&) = delete;
};

}  // namespace snf::profiler::detail
