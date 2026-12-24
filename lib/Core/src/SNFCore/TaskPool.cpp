#include "SNFCore/TaskPool.h"

#include <algorithm>
#include <exception>
#include <stdexcept>

#include "SNFCore/Application.h"
#include "SNFCore/IoService.h"
#include "SNFCore/Logging.h"
#include "SNFCore/ProfilerHooks.h"
#include "SNFCore/Strand.h"
#include "SNFCore/TimerService.h"

namespace snf {

namespace {

// The pool whose worker is the current thread, or null.
thread_local const TaskPool* t_currentPool = nullptr;

}  // namespace

TaskPool::TaskPool(std::size_t maxThreadCount)
    : m_timerService(std::make_unique<detail::TimerService>()), m_ioService(std::make_unique<detail::IoService>())
{
#ifdef SNF_PLATFORM_WEB
    // Emscripten single-threaded build: no std::thread. Zero workers, so
    // start() rejects every task.
    (void)maxThreadCount;
#else
    maxThreadCount = std::max<std::size_t>(1, maxThreadCount);
    m_workers.reserve(maxThreadCount);
    for (std::size_t i = 0; i < maxThreadCount; ++i) {
        m_workers.emplace_back([this, i]() {
            snf::profiler::detail::onWorkerThreadStarted("task", i);
            workerLoop();
        });
    }
#endif
}

TaskPool::~TaskPool() { shutdown(); }

TaskPool* TaskPool::globalInstance()
{
    const Application* app = Application::instance();
    return app ? app->taskPool() : nullptr;
}

std::size_t TaskPool::defaultThreadCount()
{
#ifdef SNF_PLATFORM_WEB
    return 0;
#else
    const unsigned int hardwareThreads = std::thread::hardware_concurrency();
    return std::max<std::size_t>(1, hardwareThreads);
#endif
}

bool TaskPool::isWorkerThread() { return t_currentPool != nullptr; }

bool TaskPool::isOwnWorkerThread() const { return t_currentPool == this; }

Result<void, PoolError> TaskPool::start(std::shared_ptr<Runnable> runnable)
{
    if (! runnable) {
        return Result<void, PoolError>::err(PoolError::NullTask);
    }
    return start(Task([runnable = std::move(runnable)]() { runnable->execute(); }));
}

Result<void, PoolError> TaskPool::start(Task task)
{
    using Res = Result<void, PoolError>;
    if (! task) {
        return Res::err(PoolError::NullTask);
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return Res::err(PoolError::Stopped);
        }
        if (m_workers.empty()) {
            return Res::err(PoolError::NoWorkers);
        }
        m_queue.push_back({std::move(task), snf::profiler::detail::workQueued(), false});
    }
    m_workAvailable.notify_one();
    return Res::ok();
}

void TaskPool::waitForDone()
{
    if (isOwnWorkerThread()) {
        throw std::logic_error("TaskPool::waitForDone() called from one of its own workers");
    }
    std::unique_lock<std::mutex> lock(m_mutex);
    m_done.wait(lock, [this]() { return m_queue.empty() && m_activeTasks == 0; });
}

void TaskPool::shutdown()
{
    if (isOwnWorkerThread()) {
        throw std::logic_error("TaskPool::shutdown() called from one of its own workers");
    }

    // Held for the whole call: a concurrent caller waits here until the
    // first one has joined the workers, so every caller returns with the
    // pool stopped (not only the one that took the workers).
    std::lock_guard<std::mutex> shutdownLock(m_shutdownMutex);

    // Pooled timers and socket watches stop before the queue drains, so no
    // timeout fires and no I/O callback is queued once shutdown has started.
    m_timerService->stop();
    m_ioService->stop();

    std::vector<std::thread> workers;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        workers.swap(m_workers);
    }
    m_workAvailable.notify_all();

    // Workers drain the queue before leaving (see workerLoop()). Each one is
    // joined exactly once: the list was taken out of m_workers above.
    for (std::thread& worker : workers) {
        worker.join();
    }

    // A post from outside can queue a drain after the last worker has left:
    // drop it, or waitForDone() would wait for it forever.
    std::deque<QueuedTask> dropped;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_joined = true;
        dropped.swap(m_queue);
    }
    m_done.notify_all();

    // No worker can run a strand any more: destroy the pooled nodes left.
    std::vector<detail::Strand*> strands;
    {
        std::unique_lock<std::mutex> lock(m_strandMutex);
        // A reserved strand is receiving nodes: wait until they are on it. The
        // caller's own reservations (shutdown() from a move hook) cannot be.
        m_strandReleased.wait(lock, [this]() {
            return std::none_of(m_strands.begin(), m_strands.end(), [](const std::unique_ptr<detail::Strand>& strand) {
                return std::any_of(strand->m_reservedBy.begin(), strand->m_reservedBy.end(), [](std::thread::id id) {
                    return id != std::this_thread::get_id();
                });
            });
        });
        strands.resize(m_strands.size());
        std::transform(m_strands.begin(), m_strands.end(), strands.begin(),
                       [](const std::unique_ptr<detail::Strand>& strand) { return strand.get(); });
    }
    for (detail::Strand* strand : strands) {
        strand->destroyRemainingNodes();
    }
}

std::size_t TaskPool::armedTimerCount() const { return m_timerService->armedCount(); }

std::size_t TaskPool::ioWatchCount() const { return m_ioService->watchCount(); }

std::size_t TaskPool::strandCount() const
{
    std::lock_guard<std::mutex> lock(m_strandMutex);
    return m_strands.size();
}

detail::Strand* TaskPool::acquireStrand()
{
    // Checked under the strand mutex, so that shutdown() sees the reservation.
    std::lock_guard<std::mutex> lock(m_strandMutex);
    {
        std::lock_guard<std::mutex> queueLock(m_mutex);
        if (m_stopping || m_workers.empty()) {
            return nullptr;
        }
    }
    detail::Strand* strand = nullptr;
    if (! m_freeStrands.empty()) {
        strand = m_freeStrands.back();
        m_freeStrands.pop_back();
    } else {
        m_strands.push_back(std::make_unique<detail::Strand>(*this));
        strand = m_strands.back().get();
    }
    strand->m_free = false;
    strand->m_reservedBy.push_back(std::this_thread::get_id());
    return strand;
}

bool TaskPool::reserveStrand(detail::Strand* strand)
{
    std::lock_guard<std::mutex> lock(m_strandMutex);
    {
        std::lock_guard<std::mutex> queueLock(m_mutex);
        if (m_stopping || m_workers.empty()) {
            return false;
        }
    }
    if (strand->m_free) {
        strand->m_free = false;
        m_freeStrands.erase(std::remove(m_freeStrands.begin(), m_freeStrands.end(), strand), m_freeStrands.end());
    }
    strand->m_reservedBy.push_back(std::this_thread::get_id());
    return true;
}

void TaskPool::releaseStrandReservation(detail::Strand* strand)
{
    std::lock_guard<std::mutex> lock(m_strandMutex);
    auto& owners = strand->m_reservedBy;
    if (const auto own = std::find(owners.begin(), owners.end(), std::this_thread::get_id()); own != owners.end()) {
        owners.erase(own);
    } else if (! owners.empty()) {
        owners.pop_back();
    }
    m_strandReleased.notify_all();
    if (strand->isRecyclable()) {
        strand->m_free = true;
        m_freeStrands.push_back(strand);
    }
}

void TaskPool::recycleStrandIfIdle(detail::Strand* strand)
{
    std::lock_guard<std::mutex> lock(m_strandMutex);
    if (strand->isRecyclable()) {
        strand->m_free = true;
        m_freeStrands.push_back(strand);
    }
}

bool TaskPool::enqueueStrandDrain(detail::Strand* strand)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_joined || (m_workers.empty() && ! m_stopping)) {
            return false;
        }
        m_queue.push_back({[strand]() { strand->drain(); }, 0, true});
    }
    m_workAvailable.notify_one();
    return true;
}

std::size_t TaskPool::maxThreadCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_workers.size();
}

std::vector<std::thread::id> TaskPool::workerThreadIds() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::thread::id> ids(m_workers.size());
    std::transform(m_workers.begin(), m_workers.end(), ids.begin(), [](const std::thread& worker) {
        return worker.get_id();
    });
    return ids;
}

std::size_t TaskPool::activeTaskCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_activeTasks;
}

std::size_t TaskPool::queuedTaskCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.size();
}

void TaskPool::workerLoop()
{
    t_currentPool = this;

    for (;;) {
        QueuedTask task;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_workAvailable.wait(lock, [this]() { return m_stopping || ! m_queue.empty(); });
            if (m_queue.empty()) {
                break;  // stopping and nothing left to run
            }
            task = std::move(m_queue.front());
            m_queue.pop_front();
            ++m_activeTasks;
        }

        try {
            if (task.isStrandDrain) {
                task.run();
            } else {
                const snf::profiler::detail::WorkScope profiled("task", task.queuedAt);
                task.run();
            }
        } catch (const std::exception& error) {
            sError() << "TaskPool: task threw an exception: " << error.what();
        } catch (...) {
            sError() << "TaskPool: task threw a non-standard exception";
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_activeTasks;
            if (m_queue.empty() && m_activeTasks == 0) {
                m_done.notify_all();
            }
        }
    }

    t_currentPool = nullptr;
}

}  // namespace snf
