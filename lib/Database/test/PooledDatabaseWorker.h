#pragma once

#include "SNFCore/Connection.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/PooledNode.h"

#include <chrono>
#include <functional>
#include <future>
#include <memory>

namespace snf::test {

/// Pooled node that runs, inside its strand, the jobs a test sends to it.
class PooledDatabaseWorker final : public PooledNode
{
public:
    explicit PooledDatabaseWorker(std::shared_ptr<std::promise<void>> destroyed)
        : m_destroyed(std::move(destroyed))
    {
        job.connect(NodePtr<PooledDatabaseWorker>(this), &PooledDatabaseWorker::onJob, ConnectionType::Queued);
    }

    ~PooledDatabaseWorker() override { m_destroyed->set_value(); }

    Signal<std::function<void()>> job;

private:
    void onJob(std::function<void()> work) { work(); }

    std::shared_ptr<std::promise<void>> m_destroyed;
};

/// Owns a PooledDatabaseWorker and destroys it, and its database, inside the pool.
class PooledDatabaseHandle
{
public:
    PooledDatabaseHandle()
    {
        auto destroyed = std::make_shared<std::promise<void>>();
        m_destroyed = destroyed->get_future();
        m_worker = new PooledDatabaseWorker(std::move(destroyed));
    }

    ~PooledDatabaseHandle()
    {
        m_worker->deleteLater();
        m_destroyed.wait_for(std::chrono::seconds(5));
    }

    PooledDatabaseHandle(const PooledDatabaseHandle&) = delete;
    PooledDatabaseHandle& operator=(const PooledDatabaseHandle&) = delete;

    PooledDatabaseWorker* get() const { return m_worker; }

    /// Queues @p work on the worker; the future is ready when it has run.
    std::future<void> post(std::function<void()> work)
    {
        auto done = std::make_shared<std::promise<void>>();
        std::future<void> future = done->get_future();
        m_worker->job.emit([work = std::move(work), done]() {
            work();
            done->set_value();
        });
        return future;
    }

    /// Runs @p work inside the strand and waits for it.
    bool run(std::function<void()> work)
    {
        return post(std::move(work)).wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    }

private:
    PooledDatabaseWorker* m_worker = nullptr;
    std::future<void> m_destroyed;
};

}  // namespace snf::test
