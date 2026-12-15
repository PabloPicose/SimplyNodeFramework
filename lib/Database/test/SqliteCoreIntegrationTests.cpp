// SNFCore facilities used together with SNFDatabase. Tests of databases owned
// by PooledNodes are in SqliteDatabaseTests.cpp.
#include <gtest/gtest.h>

#include "PooledDatabaseWorker.h"
#include "SNFCore/Application.h"
#include "SNFCore/Logging.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/RotatingFileLogSink.h"
#include "SNFCore/Runnable.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/TempFile.h"
#include "SNFCore/ThreadPool.h"
#include "SNFCore/Timer.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqliteDatabase.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace snf;
using namespace std::chrono_literals;
using snf::test::PooledDatabaseHandle;

namespace {

class SqliteCoreTest : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = std::make_unique<Application>(0, nullptr);
        // Created after the Application: TempFile is a Node.
        file = std::make_unique<TempFile>();
        ASSERT_TRUE(file->open());
        file->close();
        path = file->filePath();
    }

    void TearDown() override
    {
        file.reset();
        app.reset();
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

    std::unique_ptr<Application> app;
    std::unique_ptr<TempFile> file;
    std::string path;
};

std::string scalar(SqlDatabase& database, const std::string& sql)
{
    SqlQuery query(database);
    return query.exec(sql) && query.next() ? query.value(0) : query.errorString();
}

class QueryRunnable final : public Runnable
{
public:
    explicit QueryRunnable(std::string path)
        : m_path(std::move(path))
    {
    }

    std::string result;

protected:
    void run() override
    {
        SqliteDatabase database(m_path);
        result = database.open() ? scalar(database, "SELECT 40 + 2") : database.errorString();
    }

private:
    std::string m_path;
};

class Receiver final : public Node
{
public:
    void onRows(std::vector<Variant> values)
    {
        rows = std::move(values);
        thread = std::this_thread::get_id();
    }

    std::vector<Variant> rows;
    std::thread::id thread;

protected:
    void update() override {}
};

}  // namespace

TEST_F(SqliteCoreTest, DatabaseCanBeLocalToARunnable)
{
    auto runnable = std::make_shared<QueryRunnable>(path);
    ASSERT_TRUE(app->threadPool()->start(runnable));
    app->threadPool()->waitForDone();

    EXPECT_FALSE(runnable->hasException());
    EXPECT_EQ(runnable->result, "42");
}

// Contract of Core: a TaskPool task has no event loop, so it cannot own Nodes. Use a PooledNode.
TEST_F(SqliteCoreTest, DatabaseCannotBeCreatedInAPlainTaskPoolTask)
{
    auto threw = std::make_shared<std::promise<bool>>();
    std::future<bool> result = threw->get_future();
    ASSERT_TRUE(app->taskPool()->start([threw]() {
        try {
            SqliteDatabase database;
            threw->set_value(false);
        } catch (const std::logic_error&) {
            threw->set_value(true);
        }
    }));

    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
    EXPECT_TRUE(result.get());
}

TEST_F(SqliteCoreTest, QueryResultsReachTheMainThreadThroughASignal)
{
    Signal<std::vector<Variant>> rowsReady;
    auto* receiver = new Receiver();
    rowsReady.connect(NodePtr<Receiver>(receiver), &Receiver::onRows);

    PooledDatabaseHandle worker;
    ASSERT_TRUE(worker.get()->moveToTaskPool());
    ASSERT_TRUE(worker.run([&]() {
        auto* database = new SqliteDatabase(path, worker.get());
        std::vector<Variant> values;
        SqlQuery query(*database);
        if (database->open() && query.exec("SELECT 1 UNION ALL SELECT 2")) {
            while (query.next()) {
                values.push_back(query.typedValue(0));
            }
        }
        rowsReady.emit(values);
    }));

    ASSERT_TRUE(loopUntil([&]() { return ! receiver->rows.empty(); }));
    EXPECT_EQ(receiver->rows, (std::vector<Variant>{Variant(1), Variant(2)}));
    EXPECT_EQ(receiver->thread, std::this_thread::get_id());
}

TEST_F(SqliteCoreTest, TimerOfAPooledNodeCanDrivePeriodicQueries)
{
    PooledDatabaseHandle worker;
    ASSERT_TRUE(worker.get()->moveToTaskPool());

    auto done = std::make_shared<std::promise<std::string>>();
    std::future<std::string> count = done->get_future();
    ASSERT_TRUE(worker.run([&]() {
        auto* database = new SqliteDatabase(path, worker.get());
        EXPECT_TRUE(database->open());
        EXPECT_TRUE(database->execute("CREATE TABLE ticks (value INTEGER)"));

        auto* timer = new Timer(worker.get());
        timer->setInterval(5ms);
        auto ticks = std::make_shared<int>(0);
        timer->timeout.connect([database, timer, ticks, done]() {
            EXPECT_TRUE(database->execute("INSERT INTO ticks VALUES (1)"));
            if (++*ticks == 3) {
                timer->stop();
                done->set_value(scalar(*database, "SELECT COUNT(*) FROM ticks"));
            }
        });
        timer->start();
    }));

    ASSERT_EQ(count.wait_for(5s), std::future_status::ready);
    EXPECT_EQ(count.get(), "3");
}

TEST_F(SqliteCoreTest, DeleteLaterDestroysTheDatabaseWithItsParent)
{
    auto* parent = new Receiver();
    auto* database = new SqliteDatabase(path, parent);
    ASSERT_TRUE(database->open());
    const NodePtr<SqliteDatabase> guard(database);

    parent->deleteLater();

    EXPECT_TRUE(loopUntil([&]() { return ! guard; }));
}

TEST_F(SqliteCoreTest, ApplicationShutdownDestroysDatabasesOwnedByPools)
{
    auto destroyed = std::make_shared<std::promise<void>>();
    std::future<void> pooledDestroyed = destroyed->get_future();
    auto* pooled = new snf::test::PooledDatabaseWorker(destroyed);
    ASSERT_TRUE((new SqliteDatabase(path, pooled))->open());
    ASSERT_TRUE(pooled->moveToTaskPool());

    auto* onThread = new SqliteDatabase(path);
    ASSERT_TRUE(onThread->open());
    const NodePtr<SqliteDatabase> guard(onThread);
    ASSERT_TRUE(onThread->moveToThreadPool());

    file->setAutoRemove(false);
    file.reset();
    app.reset();
    std::filesystem::remove(path);

    EXPECT_EQ(pooledDestroyed.wait_for(0s), std::future_status::ready);
    EXPECT_FALSE(guard);
}

TEST_F(SqliteCoreTest, DatabaseErrorsFromAPooledNodeCanBeLoggedToAFile)
{
    std::string directory = (std::filesystem::temp_directory_path() / "snf-db-log-XXXXXX").string();
    ASSERT_NE(::mkdtemp(directory.data()), nullptr);

    RotatingFileLogSink::Options options;
    options.directory = directory;
    options.baseName = "db";
    options.formatter = [](const LogMessage& message) { return message.text; };
    auto sink = std::make_shared<RotatingFileLogSink>(options);
    app->logger().clearSinks();
    app->logger().addSink(sink);

    {
        PooledDatabaseHandle worker;
        ASSERT_TRUE(worker.get()->moveToTaskPool());
        ASSERT_TRUE(worker.run([&]() {
            auto* database = new SqliteDatabase(path, worker.get());
            EXPECT_TRUE(database->open());
            if (! database->execute("SELECT * FROM missing")) {
                sError() << database->errorString();
            }
        }));
    }
    ASSERT_TRUE(app->logger().flush(5s));

    std::string line;
    std::getline(std::ifstream(sink->activeFilePath()) >> std::ws, line);
    EXPECT_NE(line.find("missing"), std::string::npos) << line;
    std::filesystem::remove_all(directory);
}
