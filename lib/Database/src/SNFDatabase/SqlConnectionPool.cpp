#include "SNFDatabase/SqlConnectionPool.h"

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"

#include <algorithm>
#include <future>
#include <stdexcept>

namespace snf {

SqlConnectionPool::SqlConnectionPool(Factory factory)
    : SqlConnectionPool(std::move(factory), Options{})
{
}

SqlConnectionPool::SqlConnectionPool(Factory factory, Options options)
    : m_factory(std::move(factory))
    , m_options(options)
    , m_threads(std::max<std::size_t>(1, options.maxConnections), ThreadPool::OnQuit::KeepWorkersRunning)
{
    Application* application = Application::instance();
    if (application == nullptr) {
        throw std::runtime_error("SqlConnectionPool needs an Application");
    }

    // Jobs are posted to a chosen loop, so that a slow one does not delay those that another thread could run.
    for (const std::thread::id id : m_threads.workerThreadIds()) {
        Worker worker;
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

bool SqlConnectionPool::enqueue(Job job)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_stopping || m_workers.empty()) {
        return false;
    }

    if (m_options.maxQueued != 0 && m_queue.size() + m_running >= m_workers.size() + m_options.maxQueued) {
        return false;
    }

    m_queue.push_back(std::move(job));
    for (std::size_t i = 0; i < m_workers.size(); ++i) {
        if (! m_workers[i].busy) {
            m_workers[i].busy = true;
            m_workers[i].loop->post([this, i]() { runNext(i); });
            break;
        }
    }
    return true;
}

void SqlConnectionPool::runNext(std::size_t index)
{
    Worker& worker = m_workers[index];
    Job job;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_queue.empty()) {
            worker.busy = false;
            m_idle.notify_all();
            return;
        }
        job = std::move(m_queue.front());
        m_queue.pop_front();
        ++m_running;
    }

    const std::string error = openConnection(worker);
    const Delivery deliver = job(error.empty() ? worker.database.get() : nullptr, error);

    // Before delivering, so that the receiver does not find the locks of an unfinished transaction.
    if (error.empty() && ! worker.database->rollbackIfInTransaction()) {
        worker.database->close();
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        --m_running;
    }
    deliver();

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

void SqlConnectionPool::shutdown()
{
    std::lock_guard<std::mutex> shutdownLock(m_shutdownMutex);
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return;
        }
        m_stopping = true;
        m_idle.wait(lock, [this]() {
            return m_queue.empty()
                && std::none_of(m_workers.begin(), m_workers.end(), [](const Worker& w) { return w.busy; });
        });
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
}

}  // namespace snf
