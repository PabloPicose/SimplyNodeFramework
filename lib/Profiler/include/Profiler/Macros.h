#pragma once

#ifdef SNF_ENABLE_PROFILING
#include <time.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>

#include "TraceBuffer.h"
#include "TraceEvent.h"

namespace snf::profiler::detail {
    /// Returns a monotonic timestamp in nanoseconds.
    inline uint64_t now_ns() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    /// Returns the CPU time used so far by the current thread, in nanoseconds.
    inline uint64_t threadCpu_ns()
    {
        timespec time{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &time) != 0) return 0;
        return static_cast<uint64_t>(time.tv_sec) * 1'000'000'000u + static_cast<uint64_t>(time.tv_nsec);
    }
    /// Returns a hashed thread identifier for trace records.
    inline uint32_t tid() {
        return static_cast<uint32_t>(
            std::hash<std::thread::id>{}(std::this_thread::get_id()));
    }
    /// Implementation of SNF_PROFILER_SET_PORT.
    void setPort(uint16_t port);
    /// Implementation of SNF_PROFILER_RECORD.
    void setRecording(std::string path,
                      uint64_t maxFileBytes = 0,
                      std::chrono::seconds maxAge = {},
                      uint64_t maxTotalBytes = 0);
    /// Implementation of TRACE_MARK.
    void pushMark(const char* category, const std::string& text);
    /// Implementation of TRACE_COUNTER.
    void setCounter(std::string_view name, double value);
    /// Implementation of SNF_PROFILER_THREAD_NAME.
    void setThreadName(const std::string& name);
    /// Implementation of SNF_PROFILER_THREAD_INFO.
    void addThreadInfo(const std::string& text);

    /// Returns a copy of @p name that is never freed; equal names share one.
    const char* internName(const std::string& name);

    // Events only store pointers. String literals (and __func__) are used as they
    // are; any other text may be gone when the event is read, so it is interned.
    template <std::size_t N>
    const char* stableName(const char (&literal)[N])
    {
        return literal;
    }
    template <std::size_t N>
    const char* stableName(char (&buffer)[N])
    {
        return internName(buffer);
    }
    template <typename T, std::enable_if_t<std::is_pointer_v<T>, int> = 0>
    const char* stableName(const T& text)
    {
        return text ? internName(text) : "";
    }
    inline const char* stableName(const std::string& text) { return internName(text); }

    /// Spans currently open in this thread.
    inline thread_local uint16_t t_spanDepth = 0;

    // Both ends of a span carry its depth, so that losing one of them (full
    // buffer) does not shift the spans that follow.
    /// Opens a span. Both names must outlive the event (see stableName).
    inline void beginSpan(const char* category, const char* name)
    {
        TraceEvent e{};
        e.timestamp_ns = now_ns();
        e.thread_id = tid();
        e.phase = EventPhase::BEGIN;
        e.depth = t_spanDepth++;
        e.category = category;
        e.name = name;
        // The last thing here and the first in endSpan(), to count little of the profiler.
        e.cpu_ns = threadCpu_ns();
        TraceBuffer::current().push(e);
    }
    /// Closes the innermost span of this thread.
    inline void endSpan(const char* category)
    {
        const uint64_t cpu = threadCpu_ns();
        if (t_spanDepth > 0) --t_spanDepth;
        TraceEvent e{};
        e.cpu_ns = cpu;
        e.timestamp_ns = now_ns();
        e.thread_id = tid();
        e.phase = EventPhase::END;
        e.depth = t_spanDepth;
        e.category = category;
        e.name = "";
        TraceBuffer::current().push(e);
    }
}

/**
 * @brief RAII span guard used by TRACE_EVENT.
 */
namespace snf::profiler {
struct ScopeGuard {
    const char* category;
    ScopeGuard(const char* cat, const char* name, const char* /*file*/, int /*line*/) : category(cat) {
        detail::beginSpan(cat, name);
    }
    ~ScopeGuard() { detail::endSpan(category); }
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
};
}

/**
 * Chooses the port of the web dashboard (8765 by default, 0 for any free port).
 * Must run before the snf::Application is constructed, which starts the server;
 * later calls are ignored with a warning. If the port is in use, the dashboard
 * takes a free one and prints its URL.
 */
#define SNF_PROFILER_SET_PORT(_snf_port_) ::snf::profiler::detail::setPort(_snf_port_)

/**
 * SNF_PROFILER_RECORD(path [, maxFileBytes [, maxAge [, maxTotalBytes]]])
 *
 * Records the trace on disk, one JSON object per line, whether or not there is a
 * dashboard. Nothing is written unless this is used. Must run before the
 * snf::Application is constructed.
 *
 * With only a path, that file is replaced and grows without limit. With any limit
 * (0 disables each one) the trace is split into blocks next to it,
 * "trace-<UTC start>-<n>.json", and the oldest are deleted, also those of earlier
 * runs. Each block can be read on its own. For files of 50 MB, the last two days,
 * and never more than 2 GB:
 *
 *     SNF_PROFILER_RECORD("traces/trace.json", 50'000'000, std::chrono::hours(48), 2'000'000'000);
 *
 * When SNFProfiler is built with zlib the files are gzip and their names end in
 * ".gz"; the limits count bytes on disk. Open them with the "Recordings" button of
 * the dashboard, or without any application with share/SNFProfiler/snf-profiler.html.
 *
 * A busy application can produce hundreds of KB per second before compression: set
 * maxTotalBytes if the disk is small.
 */
#define SNF_PROFILER_RECORD(...) ::snf::profiler::detail::setRecording(__VA_ARGS__)

/**
 * Marks that something happened now, e.g. TRACE_MARK("clients", "connected: " + id).
 * The text is copied, so it can be built on the spot (up to 1 KB is kept). The
 * messages of snf::Logger appear as marks by themselves.
 */
#define TRACE_MARK(_snf_cat_, _snf_text_) ::snf::profiler::detail::pushMark(_snf_cat_, _snf_text_)

/**
 * Says how much there is of something now, e.g. TRACE_COUNTER("orders waiting", n).
 * The dashboard draws a graph for each name (up to 64), which keeps the value until
 * the next call. It takes one point every 100 ms, with the least and the most the
 * counter had in between, so it is cheap to call often.
 *
 * If several threads change the number, call it while holding the mutex that
 * protects the number: otherwise an old value can arrive last and stay.
 */
#define TRACE_COUNTER(_snf_name_, _snf_value_) \
    ::snf::profiler::detail::setCounter(_snf_name_, static_cast<double>(_snf_value_))

/**
 * Names the current thread in the dashboard. The main thread ("main") and the
 * threads of ThreadPool ("pool-1") and TaskPool ("task-1") are named already.
 */
#define SNF_PROFILER_THREAD_NAME(_snf_name_) ::snf::profiler::detail::setThreadName(_snf_name_)

/**
 * Says what the current thread is for, e.g. SNF_PROFILER_THREAD_INFO("Reads the
 * sensors"). The dashboard shows it when the mouse is over the name of the thread.
 *
 * Each different text adds a line, up to 10, because several nodes can share a thread
 * of the ThreadPool. Repeating one does nothing.
 */
#define SNF_PROFILER_THREAD_INFO(_snf_text_) ::snf::profiler::detail::addThreadInfo(_snf_text_)

// The guard name must be unique per use. Pasting needs two levels so that
// __COUNTER__ expands before ## (a direct _snf_scope_##__LINE__ yields the
// literal _snf_scope___LINE__ every time).
#  define SNF_PROFILER_CONCAT_IMPL(_a_, _b_) _a_##_b_
#  define SNF_PROFILER_CONCAT(_a_, _b_)      SNF_PROFILER_CONCAT_IMPL(_a_, _b_)
#  define SNF_PROFILER_SCOPE_VAR             SNF_PROFILER_CONCAT(_snf_scope_, __COUNTER__)

/// Starts a scope trace using the current function name.
#define TRACE_EVENT_1(_snf_cat_)                        \
    ::snf::profiler::ScopeGuard SNF_PROFILER_SCOPE_VAR( \
        ::snf::profiler::detail::stableName(_snf_cat_), __func__, __FILE__, __LINE__)

/// Starts a scope trace using an explicit span name: a literal, a const char* or a
/// std::string. Anything but a literal is copied once per different name (up to 10000).
#define TRACE_EVENT_2(_snf_cat_, _snf_name_)                                                            \
    ::snf::profiler::ScopeGuard SNF_PROFILER_SCOPE_VAR(::snf::profiler::detail::stableName(_snf_cat_),  \
                                                       ::snf::profiler::detail::stableName(_snf_name_), \
                                                       __FILE__,                                        \
                                                       __LINE__)

#  define TRACE_EVENT_GET_MACRO(_1, _2, MACRO, ...) MACRO
#  define TRACE_EVENT(...) TRACE_EVENT_GET_MACRO(__VA_ARGS__, TRACE_EVENT_2, TRACE_EVENT_1)(__VA_ARGS__)

/// Emits a BEGIN trace event.
#define TRACE_EVENT_BEGIN(_snf_cat_, _snf_name_)                                       \
    ::snf::profiler::detail::beginSpan(::snf::profiler::detail::stableName(_snf_cat_), \
                                       ::snf::profiler::detail::stableName(_snf_name_))

/// Emits an END trace event.
#define TRACE_EVENT_END(_snf_cat_) ::snf::profiler::detail::endSpan(::snf::profiler::detail::stableName(_snf_cat_))

/// Emits an allocation marker for the memory timeline.
#  define TRACE_MEMORY_ALLOC(_snf_ptr_, _snf_size_) \
    do { \
        ::snf::profiler::TraceEvent _e{}; \
        _e.timestamp_ns  = ::snf::profiler::detail::now_ns(); \
        _e.thread_id     = ::snf::profiler::detail::tid(); \
        _e.phase         = ::snf::profiler::EventPhase::ALLOC; \
        _e.category      = "memory"; \
        _e.name          = "alloc"; \
        _e.payload_bytes = (_snf_size_); \
        ::snf::profiler::TraceBuffer::current().push(_e); \
    } while(0)

/// Emits a free marker for the memory timeline.
#  define TRACE_MEMORY_FREE(_snf_ptr_) \
    do { \
        ::snf::profiler::TraceEvent _e{}; \
        _e.timestamp_ns  = ::snf::profiler::detail::now_ns(); \
        _e.thread_id     = ::snf::profiler::detail::tid(); \
        _e.phase         = ::snf::profiler::EventPhase::FREE; \
        _e.category      = "memory"; \
        _e.name          = "free"; \
        _e.payload_bytes = 0; \
        ::snf::profiler::TraceBuffer::current().push(_e); \
    } while(0)

#else // SNF_ENABLE_PROFILING not defined — all macros are no-ops

/// No-op when profiling is disabled. sizeof: the port counts as used, but is not evaluated.
#define SNF_PROFILER_SET_PORT(_snf_port_) \
    do {                                  \
        (void) sizeof(_snf_port_);        \
    } while (0)
/// No-op when profiling is disabled.
#define SNF_PROFILER_RECORD(...) \
    do {                         \
    } while (0)
/// No-op when profiling is disabled.
#define SNF_PROFILER_THREAD_NAME(...) \
    do {                              \
    } while (0)
/// No-op when profiling is disabled.
#define SNF_PROFILER_THREAD_INFO(...) \
    do {                              \
    } while (0)
/// No-op when profiling is disabled.
#define TRACE_MARK(...) \
    do {                \
    } while (0)
/// No-op when profiling is disabled. sizeof: the value counts as used, but is not evaluated.
#define TRACE_COUNTER(_snf_name_, _snf_value_) \
    do {                                       \
        (void) sizeof(_snf_value_);            \
    } while (0)
/// No-op when profiling is disabled.
#  define TRACE_EVENT(...)         do {} while(0)
/// No-op when profiling is disabled.
#  define TRACE_EVENT_BEGIN(...)   do {} while(0)
/// No-op when profiling is disabled.
#  define TRACE_EVENT_END(...)     do {} while(0)
/// No-op when profiling is disabled.
#  define TRACE_MEMORY_ALLOC(...) do {} while(0)
/// No-op when profiling is disabled.
#  define TRACE_MEMORY_FREE(...)  do {} while(0)

#endif // SNF_ENABLE_PROFILING
