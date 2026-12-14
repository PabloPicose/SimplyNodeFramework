#pragma once

/**
 * @file EventLoop.h
 * @brief Per-thread event dispatcher: tasks, timers, and asynchronous I/O.
 * @ingroup SNFCore_Application
 */

#include <SNFCore/Executor.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <unordered_map>
#include <vector>

namespace snf {
class Node;
class TimeLapse;
class Timer;
class EpollPoller;

/**
 * @class EventLoop
 * @ingroup SNFCore_Application
 * @brief Drives the execution of tasks, timers, and I/O events on a single
 *        thread.
 *
 * Each thread that participates in the framework has at most one `EventLoop`.
 * The main thread's EventLoop is created by `Application`. Additional threads
 * obtain theirs via `Application::getOrCreateCurrentThreadEventLoop()`.
 *
 * The loop processes three kinds of work:
 * - **Tasks** — arbitrary `std::function<void()>` callables posted via `post()`.
 * - **Timers** — `Timer` objects scheduled via `scheduleTimer()`.
 * - **I/O** — file-descriptor readiness queued by the platform dispatcher.
 *
 * On native Linux builds, the loop itself sleeps in `epoll_wait()` until an fd
 * becomes ready, the next timer is due, or another thread wakes it. I/O
 * callbacks therefore run on the thread that owns the loop, and no helper
 * thread is involved. WebAssembly builds have no fd-based I/O.
 *
 * @note `EventLoop` is not part of the public library API that end-users
 *       call directly. Prefer `Application::run()`, `Timer`, and node signals
 *       for all application-level scheduling.
 */
class EventLoop final : public Executor
{
public:
    /** @brief Callable type for tasks posted to the EventLoop. */
    using Task = Executor::Task;

    EventLoop();
    ~EventLoop() override;

    /**
     * @brief Posts a task to be executed on this EventLoop's thread.
     *
     * Thread-safe: may be called from any thread. The task is delivered by the
     * owning event loop thread.
     */
    void post(Task t) override;

    /** @brief Enqueues @p node for deferred deletion on the next iteration. */
    void enqueueDelete(Node* node) override;

    /** @brief Registers @p node so it receives per-iteration `run()` calls. */
    void addNode(Node* node) override;

    /** @brief Unregisters @p node from per-iteration `run()` calls. */
    void removeNode(Node* node) override;

    /** @brief Adds @p node to the root-node list managed by this EventLoop. */
    void addRootNode(Node* node) override;

    /** @brief Removes @p node from the root-node list. */
    void removeRootNode(Node* node) override;

    /** @brief Returns the number of root nodes registered with this EventLoop. */
    std::size_t getRootNodesCount() const;

    /** @brief Returns the root node at @p index. */
    Node* getRootNode(std::size_t index) const;

    /** @brief Returns the number of root nodes pending deferred deletion. */
    std::size_t getRootNodesToDeleteCount() const;

    /**
     * @brief Starts the event loop and blocks until `stop()` is called.
     *
     * Processes tasks, due timers, queued I/O callbacks, and root nodes. When
     * idle, the loop sleeps on a condition variable until there is work to do.
     */
    void run();

    /**
     * @brief Performs a single non-blocking pass of the event loop.
     *
     * Drains the task queue, fires any due timers, delivers any queued I/O
     * callbacks, and ticks all root nodes — then returns
     * immediately without waiting for future work.
     *
     * This is the intended integration point for WebAssembly builds, where
     * the browser controls the event loop and supplies a per-frame callback
     * (see `SNFWidgets::WebApplicationNode`).  Calling `run()` in that
     * context would spin-poll because the Emscripten I/O stub returns
     * immediately from every `wait()` call.
     *
     * Safe to call from the owner thread only.
     */
    void runPendingWork();

    /**
     * @brief Requests the event loop to exit after the current iteration.
     *
     * Thread-safe. The loop will finish processing the current set of
     * ready events before returning from `run()`.
     */
    void stop();

    /**
     * @brief Schedules @p timer to fire at @p deadline.
     *
     * Called internally by `Timer::start()`. @p generation is used to
     * discard stale callbacks after a timer has been restarted.
     */
    void scheduleTimer(Timer* timer, std::chrono::steady_clock::time_point deadline, std::uint64_t generation) override;

    /** @brief Cancels a previously scheduled timer. Called by `Timer::stop()`. */
    void cancelTimer(Timer* timer) override;

    /** @brief `steady_clock::now()`, or the manual time once enableManualTime() was called. */
    std::chrono::steady_clock::time_point now() const override;

    /**
     * @brief Stops the time of this loop's timers: from now on it only moves with advanceTime().
     *
     * Meant for tests, which can then check timeouts without waiting. It affects only the timers owned by this loop
     * (not those of a `PooledNode`) and cannot be undone. With manual time `run()` does not wake up for timers: the
     * thread that owns the loop drives them with advanceTime().
     */
    void enableManualTime();

    /**
     * @brief Moves the manual time forward by @p delay, firing the due timers in deadline order.
     *
     * Pending tasks run before the time moves and after each step, so a timer started from a callback also fires if
     * it becomes due within @p delay. A repeating timer with a zero interval fires once per simulated millisecond.
     * Single-shot timers with a zero interval started at the last instant also fire, up to a chain of 1000. Does
     * nothing without enableManualTime(). Owner thread only.
     */
    void advanceTime(std::chrono::milliseconds delay);

    /**
     * @brief Registers an epoll interest set for file descriptor @p fd.
     * @param fd       The file descriptor to watch.
     * @param events   Epoll event flags (e.g. `EPOLLIN | EPOLLOUT`).
     * @param callback Invoked with the ready event mask when events arrive.
     */
    void registerIO(int fd, std::uint32_t events, std::function<void(std::uint32_t)> callback) override;

    /** @brief Updates the epoll interest set for an already-registered @p fd. */
    void modifyIO(int fd, std::uint32_t events) override;

    /** @brief Removes @p fd from epoll watch. */
    void unregisterIO(int fd) override;

    /** @brief Returns `true` if @p fd is currently watched by this EventLoop. */
    bool hasIOWatch(int fd) const override;

    /** @brief Returns `true` if the calling thread is the owner thread of this EventLoop. */
    bool isInThisThread() const noexcept;

    /** @brief Returns the ID of the thread that owns this EventLoop. */
    std::thread::id ownerThreadId() const noexcept;

    /**
     * @brief Returns `true` while the owner thread is inside run().
     *
     * Used to detect nodes destroyed from a foreign thread while their owner
     * loop may be ticking them.
     */
    bool isRunning() const noexcept;

    /**
     * @brief Marks the loop as finished: its thread will not run it again.
     *
     * Thread-safe. Only a new ThreadPool worker that reuses the thread id, and
     * so the loop, clears the mark. `ThreadPool::shutdown()` retires its
     * worker loops before stopping them. `Node::moveToThread()` refuses a
     * retired target, so no node is stranded on a loop that no longer runs.
     */
    void retire() noexcept;

    /** @brief Returns `true` once retire() has been called. */
    bool isRetired() const noexcept override;

    // ── Executor ────────────────────────────────────────────────────────────

    /** @brief Same as isInThisThread(): the loop runs everything on its owner thread. */
    bool isCurrent() const noexcept override { return isInThisThread(); }
    bool deferUntilTaskEnds(Task task) override;
    /** @cond INTERNAL */
    void beginTask() override;
    void endTask() override;
    /** @endcond */

    /** @brief Same as isRunning(). */
    bool isActive() const noexcept override { return isRunning(); }

    /** @brief Returns `this`. */
    EventLoop* eventLoop() noexcept override { return this; }

    /** @copydoc eventLoop() */
    const EventLoop* eventLoop() const noexcept override { return this; }

    /** @brief Returns the number of nodes pending deferred deletion. */
    std::size_t pendingDeleteCount() const;

    /** @brief Returns the total number of nodes registered with this EventLoop. */
    std::size_t registeredNodesCount() const;

    /** @brief Returns the number of active (scheduled) timers. */
    std::size_t activeTimerCount() const;

    /** @brief Returns the age in nanoseconds since this loop last did work. */
    std::uint64_t lastActivityAgeNanoseconds() const;

    /** @brief Returns the duration in nanoseconds of the last loop pass. */
    std::uint64_t lastIterationDurationNanoseconds() const;

    /**
     * @brief Returns `true` if there are no pending tasks, deletes, or
     *        due timers.
     */
    bool hasPendingWork() const;

private:
    friend class Application;

    bool hasPendingWorkLocked() const;
    bool hasQueuedWork() const;
    bool hasDueSingleShotTimer() const;
    void drainQueuedWork();
    bool popNextTask(Task& task);
    template <typename Work>
    void dispatch(Work&& work);
    std::vector<detail::PendingDelete> takePendingDeletes();

    struct TimerEntry {
        Timer* timer = nullptr;
        std::chrono::steady_clock::time_point deadline{};
        std::uint64_t generation = 0;
    };

    bool nextTimerDeadlineLocked(std::chrono::steady_clock::time_point& deadline) const;
    std::vector<TimerEntry> takeDueTimers(std::chrono::steady_clock::time_point now);
    void dispatchDueTimers();

    struct IOWatchEntry {
        std::uint32_t events = 0;
        std::function<void(std::uint32_t)> callback;
        std::uint64_t generation = 0;  // Tells a watch apart from a later one on the same fd.
    };

    struct ReadyIOEntry {
        int fd = -1;
        std::uint32_t events = 0;
        std::uint64_t generation = 0;
    };

    std::vector<ReadyIOEntry> pollReadyIO();
    int waitTimeoutMsLocked() const;

private:
    mutable std::mutex m_mutex;
    std::queue<Task> m_tasks;
    std::vector<detail::PendingDelete> m_nodesToDelete;
    int m_dispatching = 0;          // only the loop's thread, as the next one
    std::vector<Task> m_afterTask;  // see deferUntilTaskEnds()
    std::vector<Node*> m_nodes;
    std::vector<Node*> m_rootNodes;
    std::vector<TimerEntry> m_timers;
    std::unordered_map<int, IOWatchEntry> m_ioWatches;
    std::unique_ptr<EpollPoller> m_ioPoller;
    std::uint64_t m_ioGeneration = 0;
    bool m_stop = false;
    std::atomic_bool m_manualTime{false};
    // Time since the epoch of steady_clock; only meaningful with m_manualTime.
    std::atomic<std::chrono::steady_clock::rep> m_manualNow{0};
    std::atomic_bool m_running{false};
    std::atomic_bool m_retired{false};
    bool m_stopsOnQuit = true;  // Guarded by the Application's event-loop mutex.
    const std::thread::id m_owner;
    TimeLapse* m_timeLapse = nullptr;
};
}  // namespace snf
