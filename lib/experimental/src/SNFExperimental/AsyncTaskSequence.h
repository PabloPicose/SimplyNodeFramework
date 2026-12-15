#pragma once

/**
 * @file AsyncTaskSequence.h
 * @brief Dependency graph scheduler for AsyncTask instances.
 * @ingroup SNFExperimental
 */

#include <SNFCore/Connection.h>
#include <SNFCore/Result.h>
#include <SNFCore/ThreadPool.h>
#include <SNFExperimental/AsyncTask.h>

#include <condition_variable>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <vector>

namespace snf {

/**
 * @enum SequenceError
 * @ingroup SNFExperimental
 * @brief Why AsyncTaskSequence::start() or addDependency() refused.
 */
enum class SequenceError
{
    AlreadyRunning,  ///< The sequence is running: neither the graph nor start() can change.
    NullPool,        ///< start() got no pool.
    InvalidGraph,    ///< The graph is empty or has a cycle.
    UnknownTask,     ///< A task id that addTask() never returned.
    SelfDependency,  ///< A task cannot depend on itself.
};

/**
 * @struct DependencyFailedError
 * @ingroup SNFExperimental
 * @brief Why a task never ran: a task it depends on, directly or not, failed.
 *
 * It is the value held by AsyncTaskSequence::taskError() of a cancelled task.
 */
struct DependencyFailedError
{
    std::size_t origin;  ///< The task that failed first. It is not itself a cancelled task.
};

/**
 * @class AsyncTaskSequence
 * @ingroup SNFExperimental
 * @brief Runs a directed acyclic graph of AsyncTask nodes on a ThreadPool.
 *
 * Dependencies are expressed as "dependency must finish before dependent".
 * Multiple roots and multiple terminal tasks are valid. The sequence emits
 * finished() when every scheduled task has completed or failed.
 *
 * A task fails when its run() throws or when the pool refuses it (a PoolError). Its
 * dependents, direct or not, are cancelled: they never run and fail with a
 * DependencyFailedError that names the first failure. A failure does not stop the
 * branches that do not depend on it. Use taskError(), failedTaskCount() and taskFailed().
 *
 * An exception thrown by a handler of finished(), taskFinished() or taskFailed() is discarded:
 * it never stops the sequence. The same AsyncTask object may be added as several nodes.
 */
class AsyncTaskSequence
{
public:
    using TaskId = std::size_t;
    static constexpr TaskId invalidTaskId = static_cast<TaskId>(-1);

    AsyncTaskSequence();
    ~AsyncTaskSequence();

    AsyncTaskSequence(const AsyncTaskSequence&) = delete;
    AsyncTaskSequence& operator=(const AsyncTaskSequence&) = delete;

    TaskId addTask(std::shared_ptr<AsyncTask> task);
    /**
     * @brief Makes @p dependent wait for @p dependency. A repeated edge is accepted and ignored.
     * @return `Ok`, or `AlreadyRunning`, `UnknownTask` or `SelfDependency`. A cycle is not found here but by start().
     */
    Result<void, SequenceError> addDependency(TaskId dependency, TaskId dependent);

    /** @brief Returns whether the graph is non-empty and acyclic. */
    bool hasValidGraph() const;

    /**
     * @brief Starts every task whose dependencies are done, on @p pool.
     * @return `Ok`, or `AlreadyRunning`, `NullPool` or `InvalidGraph`. A task that the pool refuses later
     *         fails with its PoolError, see taskError().
     */
    Result<void, SequenceError> start(ThreadPool* pool = ThreadPool::globalInstance());
    /**
     * @brief Blocks until the run is over and every signal it emits has returned.
     *
     * When wait() returns, finished(), taskFinished() and taskFailed() handlers are done,
     * so the sequence and the objects those handlers use may be destroyed. Do not call it
     * from a handler of this sequence: it would wait for itself.
     */
    void wait();

    bool isRunning() const;
    bool isFinished() const;
    std::size_t taskCount() const;
    /** @brief Tasks that completed without failing. */
    std::size_t finishedTaskCount() const;
    /** @brief Tasks that failed, cancelled ones included. finishedTaskCount() plus this is taskCount() once finished. */
    std::size_t failedTaskCount() const;

    /**
     * @brief Why @p taskId failed, or an empty pointer if it did not (or is unknown, or not done yet).
     *
     * It holds the exception run() threw, a PoolError if the pool refused the task, or a
     * DependencyFailedError if the task was cancelled.
     */
    std::exception_ptr taskError(TaskId taskId) const;

    /** @brief Returns the output context produced by @p taskId. */
    AsyncTaskContext output(TaskId taskId) const;

    Signal<> finished;
    Signal<TaskId> taskFinished;  ///< A task completed without failing.
    Signal<TaskId> taskFailed;    ///< A task failed or was cancelled. Never together with taskFinished.

private:
    struct TaskNode
    {
        std::shared_ptr<AsyncTask> task;
        std::vector<TaskId> dependents;
        std::vector<TaskId> dependencies;
        AsyncTaskContext output;
        std::size_t pendingDependencies = 0;
        bool scheduled = false;
        bool done = false;
        std::exception_ptr error;
    };

    bool isValidTaskId(TaskId id) const;
    bool hasValidGraphLocked() const;
    AsyncTaskContext buildInputForTaskLocked(TaskId id) const;
    void scheduleTask(TaskId id);
    void onTaskFinished(TaskId id, AsyncTaskContext output, std::exception_ptr error);
    /** Marks every not-done dependent of @p origin, transitively, as failed by DependencyFailedError. */
    void collectCancelledLocked(TaskId origin, std::vector<TaskId>& cancelled);

    mutable std::mutex m_mutex;
    std::condition_variable m_done;
    std::vector<TaskNode> m_tasks;
    ThreadPool* m_pool = nullptr;
    std::size_t m_remainingTasks = 0;
    std::size_t m_finishedTasks = 0;
    std::size_t m_failedTasks = 0;
    std::size_t m_activeCallbacks = 0;  ///< onTaskFinished() calls that have not returned yet.
    bool m_running = false;
    bool m_finished = false;
};

}  // namespace snf
