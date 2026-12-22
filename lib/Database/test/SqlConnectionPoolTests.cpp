#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "PooledDatabaseWorker.h"
#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/TempFile.h"
#include "SNFCore/Timer.h"
#include "SNFDatabase/SqlConnectionPool.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqliteDatabase.h"

using namespace snf;
using namespace std::chrono_literals;
using snf::test::PooledDatabaseHandle;

namespace {

class Receiver final : public Node
{
protected:
    void update() override {}
};

std::string scalar(SqlDatabase& database, const std::string& sql)
{
    SqlQuery query(database);
    if (! query.exec(sql) || ! query.next()) {
        throw std::runtime_error(query.errorString());
    }
    return query.value(0);
}

class SqlConnectionPoolTest : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = std::make_unique<Application>(0, nullptr);
        file = std::make_unique<TempFile>();
        ASSERT_TRUE(file->open());
        file->close();
        path = file->filePath();
        receiver = new Receiver();
    }

    void TearDown() override
    {
        delete receiver;
        file.reset();
        app.reset();
    }

    SqlConnectionPool::Factory factory()
    {
        return [this]() {
            ++created;
            return std::make_unique<SqliteDatabase>(path);
        };
    }

    template <typename Condition>
    bool loopUntil(Condition condition)
    {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (! condition() && std::chrono::steady_clock::now() < deadline) {
            app->loopOnce();
            std::this_thread::sleep_for(1ms);
        }
        return condition();
    }

    // Submits a job and runs the main loop until its result arrives.
    template <typename Work>
    auto run(SqlConnectionPool& pool, Work work)
    {
        using T = std::decay_t<std::invoke_result_t<Work&, SqlDatabase&>>;
        auto received = std::make_shared<std::optional<SqlPoolResult<T>>>();
        EXPECT_TRUE(pool.submit(
            receiver, std::move(work), [received](SqlPoolResult<T> result) { *received = std::move(result); }));
        EXPECT_TRUE(loopUntil([&]() { return received->has_value(); }));
        return received->has_value() ? std::move(**received) : SqlPoolResult<T>::err("The result was not delivered");
    }

    std::unique_ptr<Application> app;
    std::unique_ptr<TempFile> file;
    std::string path;
    Receiver* receiver = nullptr;
    std::atomic<int> created{0};
};

// Lets a test hold jobs inside the pool.
struct Gate {
    std::promise<void> open;
    std::shared_future<void> opened = open.get_future().share();
};

// Ends the test process, instead of hanging the run, if the scope does not finish in time.
class Watchdog
{
public:
    Watchdog() : m_thread([done = m_done.get_future()]() {
        if (done.wait_for(10s) == std::future_status::timeout) {
            std::fputs("Watchdog: the shutdown did not finish\n", stderr);
            std::abort();
        }
    })
    {
    }

    ~Watchdog()
    {
        m_done.set_value();
        m_thread.join();
    }

private:
    std::promise<void> m_done;
    std::thread m_thread;
};

}  // namespace

TEST_F(SqlConnectionPoolTest, RunsTheJobOffTheCallerThreadAndDeliversOnIt)
{
    SqlConnectionPool pool(factory());
    const auto caller = std::this_thread::get_id();
    std::thread::id deliveredOn;
    std::optional<SqlPoolResult<std::thread::id>> received;

    ASSERT_TRUE(pool.submit(
        receiver,
        [](SqlDatabase& database) {
            scalar(database, "SELECT 1");
            return std::this_thread::get_id();
        },
        [&](SqlPoolResult<std::thread::id> result) {
            deliveredOn = std::this_thread::get_id();
            received = std::move(result);
        }));
    EXPECT_FALSE(received.has_value());  // Never delivered inside submit().

    ASSERT_TRUE(loopUntil([&]() { return received.has_value(); }));
    ASSERT_TRUE(received->isOk()) << received->error();
    EXPECT_NE(received->value(), caller);
    EXPECT_EQ(deliveredOn, caller);
}

TEST_F(SqlConnectionPoolTest, ReusesAtMostMaxConnections)
{
    SqlConnectionPool pool(factory(), {2, 0});
    int received = 0;
    for (int i = 0; i < 50; ++i) {
        ASSERT_TRUE(pool.submit(
            receiver,
            [i](SqlDatabase& database) {
                SqlQuery query(database);
                if (! query.prepare("SELECT ?") || ! query.bindValue(0, i) || ! query.exec() || ! query.next()) {
                    throw std::runtime_error(query.errorString());
                }
                return query.value(0);
            },
            [&received, i](SqlPoolResult<std::string> result) {
                EXPECT_EQ(result.value(), std::to_string(i)) << result.error();
                ++received;
            }));
    }

    ASSERT_TRUE(loopUntil([&]() { return received == 50; }));
    EXPECT_LE(created.load(), 2);
    EXPECT_EQ(pool.pendingCount(), 0U);
}

TEST_F(SqlConnectionPoolTest, ASlowJobDoesNotDelayOthersThatHaveAFreeConnection)
{
    SqlConnectionPool pool(factory(), {2, 0});
    Gate gate;
    int slow = 0;
    ASSERT_TRUE(pool.submit(
        receiver, [opened = gate.opened](SqlDatabase&) { opened.wait(); }, [&](SqlPoolResult<void>) { ++slow; }));

    for (int i = 0; i < 5; ++i) {
        EXPECT_TRUE(run(pool, [](SqlDatabase&) { return 1; }).isOk());
    }
    EXPECT_EQ(slow, 0);

    gate.open.set_value();
    EXPECT_TRUE(loopUntil([&]() { return slow == 1; }));
}

TEST_F(SqlConnectionPoolTest, RejectsJobsWhenTheQueueIsFull)
{
    SqlConnectionPool pool(factory(), {1, 2});
    Gate gate;
    int received = 0;
    const auto submit = [&]() {
        return pool.submit(
            receiver, [opened = gate.opened](SqlDatabase&) { opened.wait(); }, [&](SqlPoolResult<void>) { ++received; });
    };

    EXPECT_TRUE(submit());  // Running.
    EXPECT_TRUE(submit());  // Waiting.
    EXPECT_TRUE(submit());  // Waiting.
    EXPECT_FALSE(submit());
    EXPECT_EQ(pool.pendingCount(), 3U);

    gate.open.set_value();
    ASSERT_TRUE(loopUntil([&]() { return received == 3; }));
    EXPECT_TRUE(submit());
}

TEST_F(SqlConnectionPoolTest, ReportsJobExceptionsAndKeepsWorking)
{
    SqlConnectionPool pool(factory(), {1, 0});

    const auto failed = run(pool, [](SqlDatabase& database) { return scalar(database, "SELECT * FROM missing"); });
    EXPECT_FALSE(failed.isOk());
    EXPECT_NE(failed.error().find("missing"), std::string::npos) << failed.error();

    EXPECT_EQ(run(pool, [](SqlDatabase&) -> int { throw std::runtime_error(""); }).error(), "Database job failed");
    EXPECT_EQ(run(pool, [](SqlDatabase&) -> int { throw 7; }).error(), "Database job failed");
    EXPECT_EQ(run(pool, [](SqlDatabase& database) { return scalar(database, "SELECT 5"); }).value(), "5");
}

TEST_F(SqlConnectionPoolTest, ReportsConnectionsThatCannotBeCreatedOrOpened)
{
    const std::vector<SqlConnectionPool::Factory> factories{
        nullptr,
        []() { return std::unique_ptr<SqlDatabase>(); },
        []() -> std::unique_ptr<SqlDatabase> { throw std::runtime_error("no factory"); },
        []() { return std::make_unique<SqliteDatabase>("/nonexistent/directory/db.sqlite"); },
    };

    for (const auto& broken : factories) {
        SqlConnectionPool pool(broken);
        bool ran = false;
        const auto result = run(pool, [&ran](SqlDatabase&) { ran = true; });
        EXPECT_FALSE(result.isOk());
        EXPECT_FALSE(ran);
    }
}

TEST_F(SqlConnectionPoolTest, RollsBackTransactionsLeftOpen)
{
    SqlConnectionPool pool(factory(), {1, 0});
    ASSERT_TRUE(run(pool, [](SqlDatabase& database) {
                    EXPECT_TRUE(database.execute("CREATE TABLE items (value INTEGER)"));
                }).isOk());

    EXPECT_TRUE(run(pool, [](SqlDatabase& database) {
        EXPECT_TRUE(database.execute("BEGIN"));
        EXPECT_TRUE(database.execute("INSERT INTO items VALUES (1)"));
    }));
    (void) run(pool, [](SqlDatabase& database) {  // throws on purpose: the job reports an error
        EXPECT_TRUE(database.execute("BEGIN"));
        EXPECT_TRUE(database.execute("INSERT INTO items VALUES (2)"));
        throw std::runtime_error("abandoned");
    });
    EXPECT_TRUE(run(pool, [](SqlDatabase& database) {
        EXPECT_TRUE(database.execute("BEGIN"));
        EXPECT_TRUE(database.execute("INSERT INTO items VALUES (3)"));
        EXPECT_TRUE(database.execute("COMMIT"));
    }));

    // Another connection sees only the committed row, and finds no lock.
    SqliteDatabase observer(path);
    ASSERT_TRUE(observer.open());
    EXPECT_EQ(scalar(observer, "SELECT group_concat(value) FROM items"), "3");
    EXPECT_TRUE(observer.execute("INSERT INTO items VALUES (4)")) << observer.errorString();
}

TEST_F(SqlConnectionPoolTest, DropsTheResultOfADestroyedReceiver)
{
    SqlConnectionPool pool(factory(), {1, 0});
    Gate gate;
    std::atomic<bool> ran{false};
    bool delivered = false;
    auto* shortLived = new Receiver();
    ASSERT_TRUE(pool.submit(
        shortLived,
        [&ran, opened = gate.opened](SqlDatabase&) {
            opened.wait();
            ran = true;
        },
        [&](SqlPoolResult<void>) { delivered = true; }));

    delete shortLived;
    gate.open.set_value();
    EXPECT_TRUE(run(pool, [](SqlDatabase&) {}).isOk());  // The only worker is past the first job.

    EXPECT_TRUE(ran.load());
    EXPECT_FALSE(delivered);
    EXPECT_FALSE(pool.submit(static_cast<Receiver*>(nullptr), [](SqlDatabase&) {}, [](SqlPoolResult<void>) {}));
}

TEST_F(SqlConnectionPoolTest, ChainsJobsOnTheContextThread)
{
    SqlConnectionPool pool(factory(), {1, 0});
    const auto caller = std::this_thread::get_id();
    std::vector<std::thread::id> threads;
    std::optional<SqlPoolResult<std::string>> received;

    pool.submit([](SqlDatabase& database) { return scalar(database, "SELECT 1"); })
        .then(receiver,
              [&](SqlPoolResult<std::string> first) {
                  threads.push_back(std::this_thread::get_id());
                  return pool.submit([value = first.value()](SqlDatabase& database) {
                      return scalar(database, "SELECT " + value + " + 1");
                  });
              })
        .then(receiver, [&](SqlPoolResult<std::string> second) {
            threads.push_back(std::this_thread::get_id());
            received = std::move(second);
        });

    ASSERT_TRUE(loopUntil([&]() { return received.has_value(); }));
    EXPECT_EQ(received->value(), "2");
    EXPECT_EQ(threads, (std::vector<std::thread::id>{caller, caller}));
}

TEST_F(SqlConnectionPoolTest, ChainedContinuationsGetErrors)
{
    std::vector<std::string> errors;
    const auto collect = [&](SqlPoolResult<void> result) { errors.push_back(result.error()); };

    SqlConnectionPool pool(factory(), {1, 0});
    pool.submit([](SqlDatabase&) { throw std::runtime_error("boom"); }).then(receiver, collect);
    ASSERT_TRUE(loopUntil([&]() { return errors.size() == 1; }));

    SqlConnectionPool broken([]() { return std::make_unique<SqliteDatabase>("/nonexistent/dir/db"); });
    broken.submit([](SqlDatabase&) {}).then(receiver, collect);
    ASSERT_TRUE(loopUntil([&]() { return errors.size() == 2; }));

    pool.shutdown();
    pool.submit([](SqlDatabase&) {}).then(receiver, collect);
    ASSERT_TRUE(loopUntil([&]() { return errors.size() == 3; }));

    EXPECT_EQ(errors[0], "boom");
    EXPECT_FALSE(errors[1].empty());
    EXPECT_EQ(errors[2], "The database pool rejected the job");
}

TEST_F(SqlConnectionPoolTest, CanBeDestroyedWithPendingContinuations)
{
    auto pool = std::make_unique<SqlConnectionPool>(factory(), SqlConnectionPool::Options{1, 0});
    int delivered = 0;
    for (int i = 0; i < 10; ++i) {
        pool->submit([](SqlDatabase&) {}).then(receiver, [&](SqlPoolResult<void>) { ++delivered; });
    }
    auto late = pool->submit([](SqlDatabase&) {});

    pool.reset();
    EXPECT_EQ(delivered, 0);
    std::move(late).then(receiver, [&](SqlPoolResult<void>) { ++delivered; });

    EXPECT_TRUE(loopUntil([&]() { return delivered == 11; }));
}

TEST_F(SqlConnectionPoolTest, DeliversInsideTheStrandOfAPooledNode)
{
    SqlConnectionPool pool(factory(), {2, 0});
    constexpr int kNodes = 20;
    std::vector<std::unique_ptr<PooledDatabaseHandle>> nodes;
    std::vector<std::future<bool>> results;

    for (int n = 0; n < kNodes; ++n) {
        nodes.push_back(std::make_unique<PooledDatabaseHandle>());
        auto* node = nodes.back()->get();
        ASSERT_TRUE(node->moveToTaskPool());

        auto done = std::make_shared<std::promise<bool>>();
        results.push_back(done->get_future());
        ASSERT_TRUE(nodes.back()->run([&pool, node, done, n]() {
            pool.submit(
                node,
                [n](SqlDatabase& database) { return scalar(database, "SELECT " + std::to_string(n)); },
                [node, done, n](SqlPoolResult<std::string> result) {
                    done->set_value(node->ownerExecutor()->isCurrent() && result.value() == std::to_string(n));
                });
        }));
    }

    for (auto& result : results) {
        ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
        EXPECT_TRUE(result.get());
    }
    EXPECT_LE(created.load(), 2);
}

TEST_F(SqlConnectionPoolTest, TimersOfAConnectionRunBetweenJobs)
{
    std::atomic<bool> fired{false};
    SqlConnectionPool pool(
        [&]() {
            auto database = std::make_unique<SqliteDatabase>(path);
            auto* timer = new Timer(database.get());
            timer->setInterval(1ms);
            timer->timeout.connect([&fired]() { fired = true; });
            timer->start();
            return database;
        },
        {1, 0});

    ASSERT_TRUE(run(pool, [](SqlDatabase&) {}).isOk());
    EXPECT_TRUE(loopUntil([&]() { return fired.load(); }));
}

TEST_F(SqlConnectionPoolTest, ShutdownRunsAcceptedJobsAndRejectsNewOnes)
{
    SqlConnectionPool pool(factory(), {2, 0});
    std::atomic<int> ran{0};
    int received = 0;
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(pool.submit(
            receiver,
            [&ran](SqlDatabase&) {
                std::this_thread::sleep_for(1ms);
                ++ran;
            },
            [&](SqlPoolResult<void>) { ++received; }));
    }

    pool.shutdown();
    pool.shutdown();

    EXPECT_EQ(ran.load(), 20);
    EXPECT_FALSE(pool.submit(receiver, [](SqlDatabase&) {}, [](SqlPoolResult<void>) {}));
    EXPECT_TRUE(loopUntil([&]() { return received == 20; }));
}

TEST_F(SqlConnectionPoolTest, ClosesAConnectionWhoseTransactionCannotBeRolledBack)
{
    // Fails the first rollback; the pool must not reuse that session as it is.
    class FailingRollback final : public SqliteDatabase
    {
    public:
        using SqliteDatabase::SqliteDatabase;

        bool rollbackIfInTransaction() override { return std::exchange(m_failed, true); }

    private:
        bool m_failed = false;
    };

    SqlConnectionPool pool([this]() { return std::make_unique<FailingRollback>(path); }, {1, 0});
    ASSERT_TRUE(run(pool, [](SqlDatabase& database) {
                    EXPECT_TRUE(database.execute("CREATE TEMP TABLE session (value)"));
                }).isOk());

    // A temporary table lives as long as the connection: gone means it was reopened.
    const auto count = run(pool, [](SqlDatabase& database) {
        return scalar(database, "SELECT COUNT(*) FROM sqlite_temp_master");
    });
    EXPECT_EQ(count.value(), "0") << count.error();
}

TEST_F(SqlConnectionPoolTest, ShutsDownAfterQuit)
{
    const Watchdog watchdog;
    std::thread::id destroyedOn;
    std::thread::id createdOn;
    class Tracked final : public SqliteDatabase
    {
    public:
        Tracked(const std::string& path, std::thread::id& destroyedOn) : SqliteDatabase(path), m_destroyedOn(destroyedOn) {}
        ~Tracked() override { m_destroyedOn = std::this_thread::get_id(); }

    private:
        std::thread::id& m_destroyedOn;
    };
    SqlConnectionPool pool(
        [&]() {
            createdOn = std::this_thread::get_id();
            return std::make_unique<Tracked>(path, destroyedOn);
        },
        {1, 0});
    ASSERT_TRUE(run(pool, [](SqlDatabase&) {}).isOk());

    app->quit();
    pool.shutdown();

    EXPECT_EQ(destroyedOn, createdOn);
    EXPECT_NE(destroyedOn, std::this_thread::get_id());
}

TEST_F(SqlConnectionPoolTest, ShutdownAfterQuitRunsRunningAndQueuedJobs)
{
    const Watchdog watchdog;
    SqlConnectionPool pool(factory(), {2, 0});
    Gate gate;
    std::atomic<int> started{0};
    std::atomic<int> ran{0};
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(pool.submit(
            receiver,
            [&, opened = gate.opened](SqlDatabase&) {
                ++started;
                opened.wait();
                ++ran;
            },
            [](SqlPoolResult<void>) {}));
    }
    ASSERT_TRUE(loopUntil([&]() { return started.load() == 2; }));

    app->quit();
    gate.open.set_value();
    pool.shutdown();

    EXPECT_EQ(ran.load(), 20);
}

TEST_F(SqlConnectionPoolTest, CanBeDestroyedAfterQuit)
{
    const Watchdog watchdog;
    std::atomic<int> ran{0};
    {
        SqlConnectionPool pool(factory(), {2, 0});
        ASSERT_TRUE(run(pool, [](SqlDatabase&) {}).isOk());
        app->quit();
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(pool.submit(receiver, [&ran](SqlDatabase&) { ++ran; }, [](SqlPoolResult<void>) {}));
        }
    }
    EXPECT_EQ(ran.load(), 5);
}

// The workers of the second pool may get the thread ids, and so the loops, of the first one.
TEST_F(SqlConnectionPoolTest, APoolCreatedAfterAnotherShutsDownAfterQuit)
{
    const Watchdog watchdog;
    { SqlConnectionPool first(factory(), {2, 0}); }
    SqlConnectionPool second(factory(), {2, 0});

    app->quit();
    ASSERT_TRUE(run(second, [](SqlDatabase&) {}).isOk());
    second.shutdown();
}

TEST_F(SqlConnectionPoolTest, RunsTheJobsOfAKeyOneAtATimeAndInOrder)
{
    SqlConnectionPool pool(factory(), {4, 0});
    std::atomic<int> active{0};
    std::atomic<bool> overlapped{false};
    std::vector<int> order;  // Only the job of the key touches it.
    std::vector<int> delivered;
    for (int i = 0; i < 30; ++i) {
        ASSERT_TRUE(pool.submit(
            "key",
            receiver,
            [&, i](SqlDatabase&) {
                if (++active != 1) {
                    overlapped = true;
                }
                std::this_thread::sleep_for(1ms);
                order.push_back(i);
                --active;
                return i;
            },
            [&](SqlPoolResult<int> result) { delivered.push_back(result.value()); }));
    }

    ASSERT_TRUE(loopUntil([&]() { return delivered.size() == 30; }));
    EXPECT_FALSE(overlapped.load());
    EXPECT_EQ(order, delivered);
    for (int i = 0; i < 30; ++i) {
        EXPECT_EQ(delivered[i], i);
    }
}

TEST_F(SqlConnectionPoolTest, ABlockedKeyDoesNotDelayOtherKeys)
{
    SqlConnectionPool pool(factory(), {2, 0});
    Gate gate;
    std::atomic<bool> secondRan{false};
    int received = 0;
    const auto count = [&](SqlPoolResult<void>) { ++received; };
    ASSERT_TRUE(pool.submit("a", receiver, [opened = gate.opened](SqlDatabase&) { opened.wait(); }, count));
    ASSERT_TRUE(pool.submit("a", receiver, [&](SqlDatabase&) { secondRan = true; }, count));
    EXPECT_EQ(pool.pendingCount(), 2U);

    for (const char* key : {"b", "c", ""}) {
        std::optional<SqlPoolResult<int>> result;
        pool.submit(key, [](SqlDatabase&) { return 1; }).then(receiver, [&](SqlPoolResult<int> r) { result = r; });
        ASSERT_TRUE(loopUntil([&]() { return result.has_value(); })) << key;
    }
    EXPECT_FALSE(secondRan.load());

    gate.open.set_value();
    EXPECT_TRUE(loopUntil([&]() { return received == 2; }));
    EXPECT_TRUE(secondRan.load());
}

TEST_F(SqlConnectionPoolTest, AJobThatFailsReleasesItsKey)
{
    SqlConnectionPool pool(factory(), {2, 0});
    SqlConnectionPool broken(nullptr);
    std::vector<std::string> errors;
    const auto collect = [&](SqlPoolResult<void> result) { errors.push_back(result.error()); };
    for (int i = 0; i < 2; ++i) {
        pool.submit("key", [](SqlDatabase&) { throw std::runtime_error("boom"); }).then(receiver, collect);
        broken.submit("key", [](SqlDatabase&) {}).then(receiver, collect);
    }

    EXPECT_TRUE(loopUntil([&]() { return errors.size() == 4; }));
}

TEST_F(SqlConnectionPoolTest, TimedShutdownRunsEveryJobWhenThereIsTime)
{
    SqlConnectionPool pool(factory(), {2, 0});
    std::atomic<int> ran{0};
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(pool.submit(i % 2 ? "a" : "", receiver, [&](SqlDatabase&) { ++ran; }, [](SqlPoolResult<void>) {}));
    }

    EXPECT_TRUE(pool.shutdown(std::chrono::milliseconds::max()));
    EXPECT_EQ(ran.load(), 10);
}

TEST_F(SqlConnectionPoolTest, TimedShutdownDropsQueuedJobsWithAnError)
{
    const Watchdog watchdog;
    SqlConnectionPool pool(factory(), {1, 0});
    Gate gate;
    std::atomic<bool> started{false};
    std::atomic<int> ran{0};
    std::vector<std::string> errors;
    const auto collect = [&](SqlPoolResult<void> result) {
        errors.push_back(result.isOk() ? std::string() : result.error());
    };
    ASSERT_TRUE(pool.submit(
        "a",
        receiver,
        [&, opened = gate.opened](SqlDatabase&) {
            started = true;
            opened.wait();
        },
        collect));
    ASSERT_TRUE(pool.submit("a", receiver, [&](SqlDatabase&) { ++ran; }, collect));
    ASSERT_TRUE(pool.submit(receiver, [&](SqlDatabase&) { ++ran; }, collect));
    ASSERT_TRUE(loopUntil([&]() { return started.load(); }));

    std::thread opener([&]() {
        std::this_thread::sleep_for(200ms);
        gate.open.set_value();
    });
    EXPECT_FALSE(pool.shutdown(10ms));
    opener.join();

    EXPECT_EQ(ran.load(), 0);
    ASSERT_TRUE(loopUntil([&]() { return errors.size() == 3; }));
    EXPECT_EQ(errors[0], "");
    EXPECT_FALSE(errors[1].empty());
    EXPECT_FALSE(errors[2].empty());
}

TEST_F(SqlConnectionPoolTest, WaitForIdleReturnsAtOnceWithoutJobs)
{
    SqlConnectionPool pool(factory());
    EXPECT_TRUE(pool.waitForIdle(0ms));
    EXPECT_TRUE(pool.waitForIdle(std::chrono::milliseconds::max()));

    pool.shutdown();
    EXPECT_TRUE(pool.waitForIdle(0ms));
}

TEST_F(SqlConnectionPoolTest, WaitForIdleReturnsWithEveryResultPosted)
{
    SqlConnectionPool pool(factory(), {4, 0});
    // Many short rounds: the window between the end of a job and its delivery is small.
    for (int round = 0; round < 500; ++round) {
        int received = 0;
        for (int i = 0; i < 4; ++i) {
            ASSERT_TRUE(pool.submit(
                i % 2 ? "key" : "", receiver, [](SqlDatabase&) {}, [&](SqlPoolResult<void>) { ++received; }));
        }
        ASSERT_TRUE(pool.waitForIdle(5s));
        EXPECT_EQ(received, 0);  // Posted, not run.

        // Behind the results in the queue of this thread.
        bool reached = false;
        app->getOrCreateCurrentThreadEventLoop()->post([&]() {
            reached = true;
            EXPECT_EQ(received, 4) << "round " << round;
        });
        ASSERT_TRUE(loopUntil([&]() { return reached && received == 4; }));
    }
}

TEST_F(SqlConnectionPoolTest, WaitForIdleTimesOutAndThePoolKeepsWorking)
{
    SqlConnectionPool pool(factory(), {1, 0});
    Gate gate;
    std::atomic<int> ran{0};
    const auto work = [&ran, opened = gate.opened](SqlDatabase&) {
        opened.wait();
        ++ran;
    };
    ASSERT_TRUE(pool.submit(receiver, work, [](SqlPoolResult<void>) {}));  // Running.
    ASSERT_TRUE(pool.submit(receiver, work, [](SqlPoolResult<void>) {}));  // Waiting.

    const auto begin = std::chrono::steady_clock::now();
    EXPECT_FALSE(pool.waitForIdle(50ms));
    EXPECT_GE(std::chrono::steady_clock::now() - begin, 50ms);
    EXPECT_FALSE(pool.waitForIdle(0ms));

    // Nothing was dropped nor closed.
    gate.open.set_value();
    EXPECT_TRUE(pool.waitForIdle(5s));
    EXPECT_EQ(ran.load(), 2);
    EXPECT_EQ(run(pool, [](SqlDatabase& database) { return scalar(database, "SELECT 5"); }).value(), "5");
    EXPECT_EQ(created.load(), 1);
}

TEST_F(SqlConnectionPoolTest, SeveralThreadsCanWaitForIdle)
{
    SqlConnectionPool pool(factory(), {2, 0});
    Gate gate;
    ASSERT_TRUE(
        pool.submit(receiver, [opened = gate.opened](SqlDatabase&) { opened.wait(); }, [](SqlPoolResult<void>) {}));

    std::vector<std::future<bool>> waiters;
    for (int i = 0; i < 4; ++i) {
        waiters.push_back(std::async(std::launch::async, [&pool]() { return pool.waitForIdle(5s); }));
    }
    EXPECT_EQ(waiters.front().wait_for(20ms), std::future_status::timeout);
    gate.open.set_value();
    for (std::future<bool>& waiter : waiters) {
        EXPECT_TRUE(waiter.get());
    }
}

TEST_F(SqlConnectionPoolTest, WaitForIdleCoversAReceiverInATaskPool)
{
    SqlConnectionPool pool(factory(), {4, 0});
    PooledDatabaseHandle handle;
    auto* node = handle.get();
    ASSERT_TRUE(node->moveToTaskPool());

    for (int round = 1; round <= 200; ++round) {
        std::atomic<int> received{0};
        std::atomic<int> offOwner{0};
        for (int i = 0; i < 4; ++i) {
            ASSERT_TRUE(pool.submit(
                node,
                [](SqlDatabase&) {},
                [&, node](SqlPoolResult<void>) {
                    offOwner += node->ownerExecutor()->isCurrent() ? 0 : 1;
                    ++received;
                }));
        }
        ASSERT_TRUE(pool.waitForIdle(5s));

        // Behind the results in the strand.
        int seen = -1;
        ASSERT_TRUE(handle.run([&]() { seen = received; }));
        ASSERT_EQ(seen, 4) << "round " << round;
        ASSERT_EQ(offOwner.load(), 0);
    }
}

TEST_F(SqlConnectionPoolTest, ResultsFollowAReceiverMovedAroundWaitForIdle)
{
    for (const bool moveWhileRunning : {true, false}) {
        SCOPED_TRACE(moveWhileRunning ? "moved while the jobs run" : "moved with the results posted");
        SqlConnectionPool pool(factory(), {1, 0});
        PooledDatabaseHandle handle;
        auto* node = handle.get();
        Gate gate;
        std::vector<int> received;  // only touched in the strand
        std::atomic<int> offOwner{0};
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(pool.submit(
                node,
                [i, opened = gate.opened](SqlDatabase&) {
                    opened.wait();
                    return i;
                },
                [&, node](SqlPoolResult<int> result) {
                    offOwner += TaskPool::isWorkerThread() && node->ownerExecutor()->isCurrent() ? 0 : 1;
                    received.push_back(result.value());
                }));
        }

        if (moveWhileRunning) {
            ASSERT_TRUE(node->moveToTaskPool());
        }
        gate.open.set_value();
        ASSERT_TRUE(pool.waitForIdle(5s));
        if (! moveWhileRunning) {
            ASSERT_TRUE(node->moveToTaskPool());  // main has not run its loop: nothing delivered yet
        }

        std::vector<int> seen;
        ASSERT_TRUE(handle.run([&]() { seen = received; }));
        EXPECT_EQ(seen, (std::vector<int>{0, 1, 2, 3, 4}));
        EXPECT_EQ(offOwner.load(), 0);
    }
}

TEST_F(SqlConnectionPoolTest, WaitForIdleFromAJobThrows)
{
    SqlConnectionPool pool(factory(), {2, 0});
    const auto result = run(pool, [&pool](SqlDatabase&) { return pool.waitForIdle(1ms); });
    ASSERT_FALSE(result.isOk());
    EXPECT_NE(result.error().find("waitForIdle"), std::string::npos) << result.error();
}

TEST(SqlConnectionPoolWithoutApplication, ConstructionThrows)
{
    ASSERT_EQ(Application::instance(), nullptr);
    EXPECT_THROW(SqlConnectionPool pool(nullptr), std::runtime_error);
}
