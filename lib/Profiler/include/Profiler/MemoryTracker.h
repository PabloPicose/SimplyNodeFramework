#pragma once
#include <cstddef>
#include <cstdint>

namespace snf::profiler {

/**
 * @brief Current memory usage snapshot gathered by the profiler.
 */
struct MemSnapshot {
    size_t live_count;
    size_t live_bytes;
    size_t peak_bytes;
    size_t high_bytes = 0;  ///< The most since the previous MemoryTracker::sample().
};

/**
 * @brief Tracks heap allocations made through operator new while enabled.
 *
 * Linking SNFProfiler replaces the global operator new/delete. Every block
 * carries a 16-byte header with its size and the tracking session it was
 * allocated in, so counting needs no lock and no lookup table. A block
 * allocated while tracking was disabled, or in an earlier session, is not
 * subtracted when freed.
 *
 * live_count and live_bytes are exact. peak_bytes is refreshed on every
 * snapshot() and whenever a thread's allocations grow by 64 KB, so a spike
 * shorter than that may be underestimated by up to 64 KB per thread.
 */
class MemoryTracker {
public:
    /// Starts a new tracking session with zeroed counters (no-op if enabled).
    static void enable();

    /// Stops tracking. Safe to call while other threads allocate.
    static void disable();

    /// Returns whether tracking is currently active.
    static bool isEnabled();

    /// Returns the current session's counters, or zeros when disabled.
    static MemSnapshot snapshot();

    /// The same, and starts a new interval for high_bytes. With one caller, called
    /// periodically, the largest high_bytes is the peak: it tells when it was.
    static MemSnapshot sample();

    /**
     * @brief While one exists, what its thread allocates is not counted.
     *
     * For the profiler itself: sending the dashboard to a browser takes more memory
     * than many applications, and it would show as a peak of theirs.
     */
    class Uncounted
    {
    public:
        Uncounted();
        ~Uncounted();
        Uncounted(const Uncounted&) = delete;
        Uncounted& operator=(const Uncounted&) = delete;
    };

private:
    MemoryTracker() = delete;
};

} // namespace snf::profiler
