#include "SNFDatabase/SqlConnectionPool.h"

#include <algorithm>
#include <future>
#include <stdexcept>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/ProfilerHooks.h"

namespace snf {

SqlConnectionPool::SqlConnectionPool(Factory factory)
    : SqlConnectionPool(std::move(factory), Options{})
{
}

SqlConnectionPool::SqlConnectionPool(Factory factory, Options options)
    : m_factory(std::move(factory)),
      m_options(options),
      m_threads(std::max<std::size_t>(1, options.maxConnections), ThreadPool::OnQuit::KeepWorkersRunning, "sql")
{
    Application* application = Application::instance();
    if (application == nullptr) {
        throw std::runtime_error("SqlConnectionPool needs an Application");
    }

    // Jobs are posted to a chosen loop, so that a slow one does not delay those that another thread could run.
    for (const std::thread::id id : m_threads.workerThreadIds()) {
        Worker worker;
        worker.thread = id;
        worker.loop = application->getEventLoopByThreadId(id);
        m_workers.push_back(std::move(worker));
    }
}

SqlConnectionPool::~SqlConnectionPool()
{
    shutdown();
}

std::size_t SqlConnectionPool::pendingCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_queue.size() + m_running;
}

bool SqlConnectionPool::waitForIdle(std::chrono::milliseconds timeout)
{
    const auto isCaller = [](const Worker& worker) { return worker.thread == std::this_thread::get_id(); };
    if (std::any_of(m_workers.begin(), m_workers.end(), isCaller)) {
        throw std::logic_error("SqlConnectionPool::waitForIdle() called from one of its own jobs");
    }

    std::unique_lock<std::mutex> lock(m_mutex);
    return waitUntilIdle(lock, timeout);
}

bool SqlConnectionPool::isIdle() const
{
    // A worker stays busy until it has delivered the result of its job.
    return m_queue.empty() && std::none_of(m_workers.begin(), m_workers.end(), [](const Worker& w) { return w.busy; });
}

bool SqlConnectionPool::waitUntilIdle(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout)
{
    // Bounded, so that a huge timeout does not overflow the deadline.
    const std::chrono::milliseconds limit = std::chrono::hours(24 * 365);
    return m_idle.wait_for(lock, std::min(timeout, limit), [this]() { return isIdle(); });
}

bool SqlConnectionPool::enqueue(std::string key, Job job)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_stopping || m_workers.empty()) {
        return false;
    }

    if (m_options.maxQueued != 0 && m_queue.size() + m_running >= m_workers.size() + m_options.maxQueued) {
        return false;
    }

    m_queue.push_back({std::move(key), std::move(job), profiler::detail::workQueued()});
    wakeIdleWorker();
    return true;
}

std::deque<SqlConnectionPool::QueuedJob>::iterator SqlConnectionPool::nextRunnable()
{
    return std::find_if(m_queue.begin(), m_queue.end(), [this](const QueuedJob& queued) {
        return queued.key.empty() || m_runningKeys.count(queued.key) == 0;
    });
}

void SqlConnectionPool::wakeIdleWorker()
{
    for (std::size_t i = 0; i < m_workers.size(); ++i) {
        if (! m_workers[i].busy) {
            m_workers[i].busy = true;
            m_workers[i].loop->post([this, i]() { runNext(i); });
            return;
        }
    }
}

void SqlConnectionPool::runNext(std::size_t index)
{
    Worker& worker = m_workers[index];
    QueuedJob next;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto runnable = nextRunnable();
        if (runnable == m_queue.end()) {
            worker.busy = false;
            m_idle.notify_all();
            return;
        }
        next = std::move(*runnable);
        m_queue.erase(runnable);
        if (! next.key.empty()) {
            m_runningKeys.insert(next.key);
        }
        ++m_running;
        // A released key can leave more runnable jobs than this worker takes.
        if (nextRunnable() != m_queue.end()) {
            wakeIdleWorker();
        }
    }

    Delivery deliver;
    {
        const profiler::detail::WorkScope profiled("job", next.queuedAt);
        const std::string error = openConnection(worker);
        deliver = next.job(error.empty() ? worker.database.get() : nullptr, error);

        // Before delivering, so that the receiver does not find the locks of an unfinished transaction.
        if (error.empty() && ! worker.database->rollbackIfInTransaction()) {
            worker.database->close();
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        --m_running;
    }
    deliver();

    // After delivering, so that the results of a key arrive in order.
    if (! next.key.empty()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_runningKeys.erase(next.key);
    }

    // Posted again rather than looped, so that the thread's timers keep running between jobs.
    worker.loop->post([this, index]() { runNext(index); });
}

std::string SqlConnectionPool::openConnection(Worker& worker)
{
    try {
        if (! worker.database) {
            worker.database = m_factory ? m_factory() : nullptr;
        }
    } catch (const std::exception& exception) {
        return std::string("Cannot create the database connection: ") + exception.what();
    }

    if (! worker.database) {
        return "Cannot create the database connection";
    }

    if (worker.database->open()) {
        return {};
    }

    const std::string& error = worker.database->errorString();
    return error.empty() ? "Cannot open the database connection" : error;
}

void SqlConnectionPool::shutdown() { stop(std::nullopt); }

bool SqlConnectionPool::shutdown(std::chrono::milliseconds timeout) { return stop(timeout); }

bool SqlConnectionPool::stop(std::optional<std::chrono::milliseconds> timeout)
{
    std::deque<QueuedJob> dropped;
    std::unique_lock<std::mutex> shutdownLock(m_shutdownMutex);
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return true;
        }
        m_stopping = true;
        if (timeout && ! waitUntilIdle(lock, *timeout)) {
            dropped.swap(m_queue);
        }
        m_idle.wait(lock, [this]() { return isIdle(); });
    }

    // Nodes are destroyed on their own thread.
    for (Worker& worker : m_workers) {
        std::promise<void> destroyed;
        worker.loop->post([&worker, &destroyed]() {
            worker.database.reset();
            destroyed.set_value();
        });
        destroyed.get_future().wait();
    }

    m_threads.shutdown();

    // Unlocked: a continuation may run inside the delivery and call the pool.
    shutdownLock.unlock();
    for (QueuedJob& queued : dropped) {
        queued.job(nullptr, "The database pool shut down before running the job")();
    }
    return dropped.empty();
}

}  // namespace snf
