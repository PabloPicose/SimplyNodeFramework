#include "SNFExperimental/AsyncTaskSequence.h"

#include <algorithm>
#include <functional>
#include <queue>
#include <utility>

namespace snf {
namespace {

class SequenceRunnable final : public Runnable
{
public:
    SequenceRunnable(std::shared_ptr<AsyncTask> task,
                     AsyncTaskContext input,
                     std::function<void(AsyncTaskContext, std::exception_ptr)> onFinished)
        : m_task(std::move(task)), m_input(std::move(input)), m_onFinished(std::move(onFinished))
    {
    }

protected:
    void run() override
    {
        AsyncTaskContext output;
        std::exception_ptr error;
        if (m_task) {
            output = m_task->execute(m_input, error);
        }
        if (m_onFinished) {
            m_onFinished(std::move(output), std::move(error));
        }
    }

private:
    std::shared_ptr<AsyncTask> m_task;
    AsyncTaskContext m_input;
    std::function<void(AsyncTaskContext, std::exception_ptr)> m_onFinished;
};

}  // namespace

AsyncTaskSequence::AsyncTaskSequence() = default;

AsyncTaskSequence::~AsyncTaskSequence()
{
    wait();
}

AsyncTaskSequence::TaskId AsyncTaskSequence::addTask(std::shared_ptr<AsyncTask> task)
{
    if (! task) {
        return invalidTaskId;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_running) {
        return invalidTaskId;
    }

    const TaskId id = m_tasks.size();
    m_tasks.push_back(TaskNode{std::move(task)});
    return id;
}

Result<void, SequenceError> AsyncTaskSequence::addDependency(TaskId dependency, TaskId dependent)
{
    using Res = Result<void, SequenceError>;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_running) {
        return Res::err(SequenceError::AlreadyRunning);
    }
    if (! isValidTaskId(dependency) || ! isValidTaskId(dependent)) {
        return Res::err(SequenceError::UnknownTask);
    }
    if (dependency == dependent) {
        return Res::err(SequenceError::SelfDependency);
    }

    auto& dependents = m_tasks[dependency].dependents;
    if (std::find(dependents.begin(), dependents.end(), dependent) != dependents.end()) {
        return Res::ok();
    }

    dependents.push_back(dependent);
    m_tasks[dependent].dependencies.push_back(dependency);
    return Res::ok();
}

bool AsyncTaskSequence::hasValidGraph() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return hasValidGraphLocked();
}

Result<void, SequenceError> AsyncTaskSequence::start(ThreadPool* pool)
{
    using Res = Result<void, SequenceError>;

    std::vector<TaskId> readyTasks;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_running) {
            return Res::err(SequenceError::AlreadyRunning);
        }
        if (! pool) {
            return Res::err(SequenceError::NullPool);
        }
        if (! hasValidGraphLocked()) {
            return Res::err(SequenceError::InvalidGraph);
        }

        m_pool = pool;
        m_running = true;
        m_finished = false;
        m_remainingTasks = m_tasks.size();
        m_finishedTasks = 0;
        m_failedTasks = 0;

        for (TaskId id = 0; id < m_tasks.size(); ++id) {
            TaskNode& node = m_tasks[id];
            node.pendingDependencies = node.dependencies.size();
            node.scheduled = false;
            node.done = false;
            node.error = nullptr;
            node.output = AsyncTaskContext();
            if (node.pendingDependencies == 0) {
                node.scheduled = true;
                readyTasks.push_back(id);
            }
        }
    }

    for (const TaskId id : readyTasks) {
        scheduleTask(id);
    }
    return Res::ok();
}

void AsyncTaskSequence::wait()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    m_done.wait(lock, [this]() { return ! m_running && m_activeCallbacks == 0; });
}

bool AsyncTaskSequence::isRunning() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_running;
}

bool AsyncTaskSequence::isFinished() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_finished;
}

std::size_t AsyncTaskSequence::taskCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_tasks.size();
}

std::size_t AsyncTaskSequence::finishedTaskCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_finishedTasks;
}

std::size_t AsyncTaskSequence::failedTaskCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_failedTasks;
}

std::exception_ptr AsyncTaskSequence::taskError(TaskId taskId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return isValidTaskId(taskId) ? m_tasks[taskId].error : nullptr;
}

AsyncTaskContext AsyncTaskSequence::output(TaskId taskId) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return isValidTaskId(taskId) ? m_tasks[taskId].output : AsyncTaskContext();
}

bool AsyncTaskSequence::isValidTaskId(TaskId id) const
{
    return id < m_tasks.size();
}

bool AsyncTaskSequence::hasValidGraphLocked() const
{
    if (m_tasks.empty()) {
        return false;
    }

    std::vector<std::size_t> incoming(m_tasks.size(), 0);
    for (TaskId id = 0; id < m_tasks.size(); ++id) {
        for (const TaskId dependent : m_tasks[id].dependents) {
            if (dependent >= m_tasks.size()) {
                return false;
            }
            ++incoming[dependent];
        }
    }

    std::queue<TaskId> ready;
    for (TaskId id = 0; id < incoming.size(); ++id) {
        if (incoming[id] == 0) {
            ready.push(id);
        }
    }

    std::size_t visited = 0;
    while (! ready.empty()) {
        const TaskId id = ready.front();
        ready.pop();
        ++visited;

        for (const TaskId dependent : m_tasks[id].dependents) {
            --incoming[dependent];
            if (incoming[dependent] == 0) {
                ready.push(dependent);
            }
        }
    }

    return visited == m_tasks.size();
}

AsyncTaskContext AsyncTaskSequence::buildInputForTaskLocked(TaskId id) const
{
    AsyncTaskContext input;
    if (! isValidTaskId(id)) {
        return input;
    }

    for (const TaskId dependency : m_tasks[id].dependencies) {
        const AsyncTaskContext& dependencyOutput = m_tasks[dependency].output;
        input.setDependencyOutput(dependency, dependencyOutput);
        input.mergeFrom(dependencyOutput);
    }

    return input;
}

void AsyncTaskSequence::scheduleTask(TaskId id)
{
    std::shared_ptr<AsyncTask> task;
    AsyncTaskContext input;
    ThreadPool* pool = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (! m_running || ! isValidTaskId(id)) {
            return;
        }
        task = m_tasks[id].task;
        input = buildInputForTaskLocked(id);
        pool = m_pool;
    }

    auto runnable = std::make_shared<SequenceRunnable>(
        std::move(task),
        std::move(input),
        [this, id](AsyncTaskContext output, std::exception_ptr error) {
            onTaskFinished(id, std::move(output), std::move(error));
        });

    // The pool refusing the task is a failure of that task, not an empty success.
    PoolError refusal = PoolError::Stopped;
    bool refused = ! pool;
    if (pool) {
        const auto started = pool->start(std::move(runnable));
        if (started.isErr()) {
            refused = true;
            refusal = started.error();
        }
    }
    if (refused) {
        onTaskFinished(id, AsyncTaskContext(), std::make_exception_ptr(refusal));
    }
}

void AsyncTaskSequence::collectCancelledLocked(TaskId origin, std::vector<TaskId>& cancelled)
{
    const std::exception_ptr cancelError = std::make_exception_ptr(DependencyFailedError{origin});

    std::queue<TaskId> pending;
    pending.push(origin);
    while (! pending.empty()) {
        const TaskId current = pending.front();
        pending.pop();
        for (const TaskId dependent : m_tasks[current].dependents) {
            TaskNode& node = m_tasks[dependent];
            if (node.done) {
                continue;
            }
            node.done = true;
            node.error = cancelError;
            ++m_failedTasks;
            --m_remainingTasks;
            cancelled.push_back(dependent);
            pending.push(dependent);
        }
    }
}

void AsyncTaskSequence::onTaskFinished(TaskId id, AsyncTaskContext output, std::exception_ptr error)
{
    std::vector<TaskId> readyTasks;
    std::vector<TaskId> cancelledTasks;
    bool graphFinished = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (! m_running || ! isValidTaskId(id) || m_tasks[id].done) {
            return;
        }

        ++m_activeCallbacks;
        m_tasks[id].done = true;
        --m_remainingTasks;

        if (error) {
            m_tasks[id].error = error;
            ++m_failedTasks;
            collectCancelledLocked(id, cancelledTasks);
        } else {
            m_tasks[id].output = std::move(output);
            ++m_finishedTasks;

            for (const TaskId dependent : m_tasks[id].dependents) {
                TaskNode& node = m_tasks[dependent];
                if (node.done) {
                    continue;  // Cancelled by another dependency that failed.
                }
                if (node.pendingDependencies > 0) {
                    --node.pendingDependencies;
                }
                if (node.pendingDependencies == 0 && ! node.scheduled) {
                    node.scheduled = true;
                    readyTasks.push_back(dependent);
                }
            }
        }

        if (m_remainingTasks == 0) {
            m_running = false;
            m_finished = true;
            graphFinished = true;
        }
    }

    // A handler that throws must not break the bookkeeping below: the next tasks still have to be
    // scheduled and wait() still has to return. Its exception is discarded.
    const auto emitSafely = [](const auto& emit) {
        try {
            emit();
        } catch (...) {
        }
    };

    if (error) {
        emitSafely([&]() { taskFailed.emit(id); });
        for (const TaskId cancelled : cancelledTasks) {
            emitSafely([&]() { taskFailed.emit(cancelled); });
        }
    } else {
        emitSafely([&]() { taskFinished.emit(id); });
    }

    for (const TaskId readyTask : readyTasks) {
        scheduleTask(readyTask);
    }

    if (graphFinished) {
        emitSafely([&]() { finished.emit(); });
    }

    // Last use of this object: wait() cannot return before this lock is released.
    std::lock_guard<std::mutex> lock(m_mutex);
    --m_activeCallbacks;
    m_done.notify_all();
}

}  // namespace snf
