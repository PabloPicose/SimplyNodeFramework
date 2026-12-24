#pragma once

/**
 * @file SqlConnectionPool.h
 * @brief Asynchronous pool of SQL connections.
 * @ingroup SNFDatabase
 */

#include <SNFCore/AsyncResult.h>
#include <SNFCore/Connection.h>
#include <SNFCore/NodePtr.h>
#include <SNFCore/ThreadPool.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "SNFDatabase/SqlDatabase.h"

namespace snf {

class EventLoop;

/**
 * @brief Outcome of a job run by SqlConnectionPool.
 * @ingroup SNFDatabase
 *
 * An error is set when the connection could not be opened, the pool rejected or dropped the job, or the job
 * threw; its text is the message. Errors of the queries made by the job are the job's to report, through its
 * return value or by throwing.
 */
template <typename T>
using SqlPoolResult = Result<T, std::string>;

/**
 * @class SqlConnectionPool
 * @ingroup SNFDatabase
 * @brief Runs database jobs on a fixed set of threads, each with its own connection.
 *
 * `submit()` never blocks. The job runs on a thread of the pool and its result
 * is delivered to the receiver node inside its owner (EventLoop or TaskPool
 * strand), like a queued signal. Connections never leave their thread.
 *
 * @code
 * snf::SqlConnectionPool pool(
 *     [options]() { return std::make_unique<snf::MySqlDatabase>(options); });
 *
 * // Inside a method of a node:
 * pool.submit(
 *     this,
 *     [id](snf::SqlDatabase& database) {
 *         snf::SqlQuery query(database);
 *         if (! query.prepare("SELECT name FROM users WHERE id = ?") || ! query.bindValue(0, id)
 *             || ! query.exec() || ! query.next()) {
 *             throw std::runtime_error(query.errorString());
 *         }
 *         return query.value(0);
 *     },
 *     [this](snf::SqlPoolResult<std::string> result) { show(result); });
 * @endcode
 *
 * Rules for a job:
 * - It must not keep the database, or a query of it, after returning.
 * - A transaction starts and ends inside one job. One left open is rolled back.
 * - Other session state (variables, temporary tables) stays on that connection.
 * - Jobs of a pool with more than one connection run concurrently and in no
 *   guaranteed order, unless they are submitted with the same key.
 *
 * Jobs with the same key never run at the same time and run in submission order.
 * A job whose key is running waits without blocking a thread nor the jobs with
 * other keys. An empty key means no ordering.
 *
 * SQLite allows one writer at a time: use one connection, or have the factory
 * open the database and set `PRAGMA busy_timeout`.
 *
 * `Application::quit()` does not stop the threads of the pool, so it can still
 * be shut down, running the queued jobs, after it.
 *
 * The pool must be destroyed before the Application, and not from one of its
 * own jobs.
 */
class SqlConnectionPool
{
public:
    /**
     * @brief Creates a connection, with no parent node. Called on a pool thread.
     *
     * The pool opens it before running a job, and calls `open()` again before
     * each later one, which reconnects a lost MySQL connection.
     */
    using Factory = std::function<std::unique_ptr<SqlDatabase>()>;

    struct Options {
        std::size_t maxConnections = 4;  ///< Threads and connections; at least 1.
        std::size_t maxQueued = 1000;    ///< Jobs waiting for a connection; 0 means no limit.
    };

    explicit SqlConnectionPool(Factory factory);
    SqlConnectionPool(Factory factory, Options options);
    ~SqlConnectionPool();

    SqlConnectionPool(const SqlConnectionPool&) = delete;
    SqlConnectionPool& operator=(const SqlConnectionPool&) = delete;

    /**
     * @brief Queues @p work and delivers its result to @p done. Thread-safe.
     *
     * @param receiver Node that gets the result. It must be alive during this
     *                 call; if it is destroyed later the result is dropped.
     * @param work     `T(SqlDatabase&)`, run on a pool thread.
     * @param done     `void(SqlPoolResult<T>)`, run inside the receiver's owner.
     * @return `false`, and nothing runs, if the receiver is null, the queue is
     *         full or the pool is shut down.
     */
    template <typename Receiver, typename Work, typename Done>
    bool submit(Receiver* receiver, Work work, Done done)
    {
        return submit(std::string(), receiver, std::move(work), std::move(done));
    }

    /** @brief Same, after the jobs submitted before with the same @p key. Thread-safe. */
    template <typename Receiver, typename Work, typename Done>
    bool submit(std::string key, Receiver* receiver, Work work, Done done)
    {
        using T = std::decay_t<std::invoke_result_t<Work&, SqlDatabase&>>;
        using Result = SqlPoolResult<T>;

        if (receiver == nullptr) {
            return false;
        }

        auto finished = std::make_shared<Signal<std::shared_ptr<Result>>>();
        finished->connect(
            NodePtr<Receiver>(receiver),
            [done = std::move(done)](Receiver&, std::shared_ptr<Result> result) mutable { done(std::move(*result)); },
            ConnectionType::Queued);

        return enqueue(std::move(key), makeJob(std::move(work), [finished](std::shared_ptr<Result> result) {
                           finished->emit(std::move(result));
                       }));
    }

    /**
     * @brief Queues @p work and returns its result, to chain with `then()`. Thread-safe.
     *
     * If the job is rejected (queue full or pool shut down) the result carries
     * an error. A continuation that uses the pool needs it to outlive the
     * continuation's context node, or to be owned by that node.
     *
     * @param work `T(SqlDatabase&)`, run on a pool thread.
     */
    template <typename Work>
    auto submit(Work work)
    {
        return submit(std::string(), std::move(work));
    }

    /** @brief Same, after the jobs submitted before with the same @p key. Thread-safe. */
    template <typename Work>
    auto submit(std::string key, Work work)
    {
        using T = std::decay_t<std::invoke_result_t<Work&, SqlDatabase&>>;
        using Result = SqlPoolResult<T>;

        AsyncPromise<Result> promise;
        const bool accepted =
            enqueue(std::move(key), makeJob(std::move(work), [promise](std::shared_ptr<Result> result) {
                        promise.resolve(std::move(*result));
                    }));
        if (! accepted) {
            promise.resolve(Result::err("The database pool rejected the job"));
        }
        return promise.result();
    }

    /** @brief Jobs accepted and not finished yet. Thread-safe. */
    std::size_t pendingCount() const;

    /**
     * @brief Blocks until no job is queued or running, without closing the pool. Thread-safe.
     *
     * On `true` the results of those jobs are already posted to their receivers, which `pendingCount()` does not
     * tell: it goes down before the delivery. A receiver still has to run its loop to get them. The jobs dropped by
     * a `shutdown(timeout)` in progress on another thread are the exception: they may be delivered later.
     *
     * Jobs submitted during the wait are waited for too.
     *
     * @return `false` if @p timeout passes first.
     * @throws std::logic_error if called from a job of this pool, which would wait for itself.
     */
    bool waitForIdle(std::chrono::milliseconds timeout);

    /**
     * @brief Rejects new jobs, runs the accepted ones and closes the connections.
     *
     * Blocks until done. The destructor calls it.
     */
    void shutdown();

    /**
     * @brief Like shutdown(), but the jobs still queued after @p timeout are not run.
     *
     * Each dropped job delivers a result with an error. A job already running cannot be interrupted, so the call
     * still waits for it. A call made while another thread is in shutdown() waits for that one.
     *
     * @return `false` if jobs were dropped.
     */
    bool shutdown(std::chrono::milliseconds timeout);

private:
    using Delivery = std::function<void()>;
    using Job = std::function<Delivery(SqlDatabase*, const std::string&)>;

    struct QueuedJob {
        std::string key;  ///< Empty: no ordering.
        Job job;
        std::uint64_t queuedAt = 0;  ///< For the profiler.
    };

    struct Worker {
        std::thread::id thread;
        EventLoop* loop = nullptr;
        std::unique_ptr<SqlDatabase> database;  ///< Only touched on the worker thread.
        bool busy = false;
    };

    // Wraps @p work into a job whose delivery calls @p deliver with the result.
    template <typename Work, typename Deliver>
    static Job makeJob(Work work, Deliver deliver)
    {
        using T = std::decay_t<std::invoke_result_t<Work&, SqlDatabase&>>;
        using Result = SqlPoolResult<T>;

        return [work = std::move(work), deliver = std::move(deliver)](SqlDatabase* database,
                                                                      const std::string& openError) mutable {
            auto result = std::make_shared<Result>(runWork(work, database, openError));
            return Delivery([deliver, result]() { deliver(result); });
        };
    }

    // Runs @p work on @p database, or fails with @p openError if there is none.
    template <typename Work>
    static auto runWork(Work& work, SqlDatabase* database, const std::string& openError)
    {
        using T = std::decay_t<std::invoke_result_t<Work&, SqlDatabase&>>;
        using Result = SqlPoolResult<T>;

        if (database == nullptr) {
            return Result::err(openError);
        }

        try {
            if constexpr (std::is_void_v<T>) {
                work(*database);
                return Result::ok();
            } else {
                return Result::ok(work(*database));
            }
        } catch (const std::exception& exception) {
            return Result::err(*exception.what() != '\0' ? std::string(exception.what()) : "Database job failed");
        } catch (...) {
            return Result::err("Database job failed");
        }
    }

    bool enqueue(std::string key, Job job);
    // The first queued job whose key is not running. Needs m_mutex.
    std::deque<QueuedJob>::iterator nextRunnable();
    // Posts runNext() to an idle worker, if any. Needs m_mutex.
    void wakeIdleWorker();
    // No job queued, running or being delivered. Needs m_mutex.
    bool isIdle() const;
    // Waits on m_idle until isIdle() or @p timeout. @p lock holds m_mutex.
    bool waitUntilIdle(std::unique_lock<std::mutex>& lock, std::chrono::milliseconds timeout);
    bool stop(std::optional<std::chrono::milliseconds> timeout);
    void runNext(std::size_t index);
    std::string openConnection(Worker& worker);

    const Factory m_factory;
    const Options m_options;
    ThreadPool m_threads;
    std::vector<Worker> m_workers;

    mutable std::mutex m_mutex;
    std::condition_variable m_idle;
    std::deque<QueuedJob> m_queue;
    std::unordered_set<std::string> m_runningKeys;
    std::size_t m_running = 0;
    bool m_stopping = false;
    std::mutex m_shutdownMutex;
};

}  // namespace snf
