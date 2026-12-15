#include <gtest/gtest.h>

#include "SNFCore/Application.h"
#include "SNFCore/TempFile.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqliteDatabase.h"
#include "SNFDatabase/SqlTableModel.h"

#include "PooledDatabaseWorker.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <future>

using namespace snf;

namespace {

class SqliteDatabaseTest : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    Application* app = nullptr;
};

class TemporarySqliteDatabase
{
public:
    bool open()
    {
        if (! file.open()) {
            return false;
        }

        file.close();
        database.setDatabaseName(file.filePath());
        return database.open().isOk();
    }

    TempFile file;
    SqliteDatabase database;
};

}  // namespace

TEST_F(SqliteDatabaseTest, OpenCreatesConnectionToTemporaryDatabase)
{
    TemporarySqliteDatabase fixture;

    ASSERT_TRUE(fixture.open()) << fixture.database.errorString();

    EXPECT_TRUE(fixture.database.isOpen());
    EXPECT_FALSE(fixture.database.databaseName().empty());
}

TEST_F(SqliteDatabaseTest, ExecuteCreatesTableAndInsertsRows)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open()) << fixture.database.errorString();

    ASSERT_TRUE(fixture.database.execute("CREATE TABLE notes (id INTEGER PRIMARY KEY, text TEXT)"))
        << fixture.database.errorString();
    ASSERT_TRUE(fixture.database.execute("INSERT INTO notes (text) VALUES ('first')"))
        << fixture.database.errorString();

    SqlQuery query(fixture.database);
    ASSERT_TRUE(query.exec("SELECT id, text FROM notes")) << query.errorString();
    ASSERT_TRUE(query.next()) << query.errorString();

    EXPECT_EQ(query.value(0), "1");
    EXPECT_EQ(query.value(1), "first");
    EXPECT_FALSE(query.next());
}

TEST_F(SqliteDatabaseTest, QueryIteratesResultRowsAndReportsColumns)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open()) << fixture.database.errorString();
    ASSERT_TRUE(fixture.database.execute("CREATE TABLE items (name TEXT, quantity INTEGER)"))
        << fixture.database.errorString();
    ASSERT_TRUE(fixture.database.execute("INSERT INTO items (name, quantity) VALUES ('apples', 4)"))
        << fixture.database.errorString();
    ASSERT_TRUE(fixture.database.execute("INSERT INTO items (name, quantity) VALUES ('oranges', 7)"))
        << fixture.database.errorString();

    SqlQuery query(fixture.database);
    ASSERT_TRUE(query.exec("SELECT name, quantity FROM items ORDER BY quantity")) << query.errorString();

    EXPECT_EQ(query.columnCount(), 2);
    EXPECT_EQ(query.columnName(0), "name");
    EXPECT_EQ(query.columnName(1), "quantity");

    ASSERT_TRUE(query.next()) << query.errorString();
    EXPECT_EQ(query.value(0), "apples");
    EXPECT_EQ(query.value(1), "4");
    EXPECT_FALSE(query.isNull(0));

    ASSERT_TRUE(query.next()) << query.errorString();
    EXPECT_EQ(query.value(0), "oranges");
    EXPECT_EQ(query.value(1), "7");

    EXPECT_FALSE(query.next());
}

TEST_F(SqliteDatabaseTest, QueryReportsNullValues)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open()) << fixture.database.errorString();
    ASSERT_TRUE(fixture.database.execute("CREATE TABLE values_table (value TEXT)")) << fixture.database.errorString();
    ASSERT_TRUE(fixture.database.execute("INSERT INTO values_table (value) VALUES (NULL)"))
        << fixture.database.errorString();

    SqlQuery query(fixture.database);
    ASSERT_TRUE(query.exec("SELECT value FROM values_table")) << query.errorString();
    ASSERT_TRUE(query.next()) << query.errorString();

    EXPECT_TRUE(query.isNull(0));
    EXPECT_EQ(query.value(0), "");
}

TEST_F(SqliteDatabaseTest, InvalidSqlReportsQueryError)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open()) << fixture.database.errorString();

    SqlQuery query(fixture.database);

    EXPECT_FALSE(query.exec("SELCT broken"));
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_FALSE(query.errorString().empty());
    EXPECT_EQ(fixture.database.lastError(), SqlDatabase::DatabaseError::QueryFailed);
}

TEST_F(SqliteDatabaseTest, ClosedDatabaseRejectsQuery)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open()) << fixture.database.errorString();
    fixture.database.close();

    SqlQuery query(fixture.database);

    EXPECT_FALSE(query.exec("CREATE TABLE rejected (id INTEGER)"));
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    EXPECT_FALSE(query.errorString().empty());
}

namespace {

class SqlitePreparedTest : public SqliteDatabaseTest
{
public:
    void SetUp() override
    {
        SqliteDatabaseTest::SetUp();
        fixture = std::make_unique<TemporarySqliteDatabase>();
        ASSERT_TRUE(fixture->open()) << fixture->database.errorString();
        ASSERT_TRUE(db().execute(
            "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, flag INTEGER, big INTEGER, real_value REAL)"))
            << db().errorString();
    }

    void TearDown() override
    {
        fixture.reset();
        SqliteDatabaseTest::TearDown();
    }

    SqliteDatabase& db() { return fixture->database; }

    std::unique_ptr<TemporarySqliteDatabase> fixture;
};

}  // namespace

TEST_F(SqlitePreparedTest, TextIsStoredUnchanged)
{
    const std::string text = std::string("'quotes' \"double\" back\\slash ? ; -- ñ 漢字 🙂") + '\0' + "tail";

    SqlQuery insert(db());
    ASSERT_TRUE(insert.prepare("INSERT INTO items (name) VALUES (?)")) << insert.errorString();
    ASSERT_TRUE(insert.bindValue(0, text)) << insert.errorString();
    ASSERT_TRUE(insert.exec()) << insert.errorString();

    SqlQuery select(db());
    ASSERT_TRUE(select.exec("SELECT name FROM items")) << select.errorString();
    ASSERT_TRUE(select.next()) << select.errorString();
    EXPECT_EQ(select.value(0), text);
    EXPECT_EQ(select.typedValue(0), Variant(text));
}

TEST_F(SqlitePreparedTest, NullVariantIsStoredAsNull)
{
    SqlQuery insert(db());
    ASSERT_TRUE(insert.prepare("INSERT INTO items (name) VALUES (?)")) << insert.errorString();
    ASSERT_TRUE(insert.bindValue(0, Variant{})) << insert.errorString();
    ASSERT_TRUE(insert.exec()) << insert.errorString();

    SqlQuery select(db());
    ASSERT_TRUE(select.exec("SELECT name FROM items WHERE name IS NULL")) << select.errorString();
    ASSERT_TRUE(select.next()) << select.errorString();
    EXPECT_TRUE(select.isNull(0));
}

TEST_F(SqlitePreparedTest, BoolInt64AndDoubleKeepTheirValues)
{
    const std::int64_t minimum = std::numeric_limits<std::int64_t>::min();
    const std::int64_t maximum = std::numeric_limits<std::int64_t>::max();
    const double real = 0.1 + 0.2;

    SqlQuery insert(db());
    ASSERT_TRUE(insert.prepare("INSERT INTO items (flag, big, real_value) VALUES (?, ?, ?)")) << insert.errorString();
    for (const auto& [flag, big] : {std::pair<bool, std::int64_t>{true, minimum}, {false, maximum}}) {
        ASSERT_TRUE(insert.bindValue(0, flag));
        ASSERT_TRUE(insert.bindValue(1, big));
        ASSERT_TRUE(insert.bindValue(2, real));
        ASSERT_TRUE(insert.exec()) << insert.errorString();
    }

    SqlQuery select(db());
    ASSERT_TRUE(select.exec("SELECT flag, big, real_value FROM items ORDER BY id")) << select.errorString();
    ASSERT_TRUE(select.next());
    EXPECT_TRUE(select.typedValue(0).toBool());
    EXPECT_EQ(select.typedValue(1), Variant(minimum));
    EXPECT_EQ(select.typedValue(2), Variant(real));
    ASSERT_TRUE(select.next());
    EXPECT_FALSE(select.typedValue(0).toBool(true));
    EXPECT_EQ(select.typedValue(1), Variant(maximum));
}

TEST_F(SqlitePreparedTest, StatementRunsSeveralTimes)
{
    SqlQuery insert(db());
    ASSERT_TRUE(insert.prepare("INSERT INTO items (name, big) VALUES (?, ?)")) << insert.errorString();
    ASSERT_TRUE(insert.bindValue(0, "same"));
    for (int i = 0; i < 3; ++i) {
        // Parameter 0 keeps its value between executions.
        ASSERT_TRUE(insert.bindValue(1, i));
        ASSERT_TRUE(insert.exec()) << insert.errorString();
    }

    SqlQuery select(db());
    ASSERT_TRUE(select.exec("SELECT COUNT(*), SUM(big) FROM items WHERE name = 'same'"));
    ASSERT_TRUE(select.next());
    EXPECT_EQ(select.value(0), "3");
    EXPECT_EQ(select.value(1), "3");
}

TEST_F(SqlitePreparedTest, MissingOrOutOfRangeParameterFails)
{
    SqlQuery query(db());
    ASSERT_TRUE(query.prepare("INSERT INTO items (name, big) VALUES (?, ?)")) << query.errorString();

    for (const int index : {-1, 2}) {
        EXPECT_FALSE(query.bindValue(index, 1)) << index;
        EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
        EXPECT_FALSE(query.errorString().empty());
        EXPECT_EQ(db().lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    }

    ASSERT_TRUE(query.bindValue(0, "only one"));
    EXPECT_FALSE(query.exec());
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    EXPECT_FALSE(query.errorString().empty());

    ASSERT_TRUE(query.bindValue(1, 2));
    EXPECT_TRUE(query.exec()) << query.errorString();
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::NoError);
}

TEST_F(SqlitePreparedTest, PreparedSelectReturnsRows)
{
    ASSERT_TRUE(db().execute("INSERT INTO items (name, big) VALUES ('a', 1), ('b', 2), ('c', 3)"));

    SqlQuery query(db());
    ASSERT_TRUE(query.prepare("SELECT name FROM items WHERE big >= ? ORDER BY big")) << query.errorString();
    EXPECT_EQ(query.columnCount(), 0);
    EXPECT_FALSE(query.next());

    ASSERT_TRUE(query.bindValue(0, 2));
    ASSERT_TRUE(query.exec()) << query.errorString();
    EXPECT_EQ(query.columnName(0), "name");
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "b");
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "c");
    EXPECT_FALSE(query.next());
    EXPECT_FALSE(query.next());
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::NoError);

    // Run again, leaving the result half read, then once more.
    ASSERT_TRUE(query.exec()) << query.errorString();
    ASSERT_TRUE(query.next());
    query.finish();
    EXPECT_TRUE(query.isNull(0));
    ASSERT_TRUE(query.exec()) << query.errorString();
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "b");
}

TEST_F(SqlitePreparedTest, PrepareAndExecErrors)
{
    SqlQuery query(db());
    EXPECT_FALSE(query.exec());
    EXPECT_FALSE(query.bindValue(0, 1));

    for (const char* sql : {"SELCT ?", "   "}) {
        EXPECT_FALSE(query.prepare(sql)) << sql;
        EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
        EXPECT_FALSE(query.exec());
    }

    ASSERT_TRUE(query.prepare("INSERT INTO items (id) VALUES (?)")) << query.errorString();
    EXPECT_FALSE(query.bindValue(0, ModelColor{}));
    ASSERT_TRUE(query.bindValue(0, 1));
    ASSERT_TRUE(query.exec()) << query.errorString();
    EXPECT_FALSE(query.exec());  // Duplicate primary key.
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::QueryFailed);
    ASSERT_TRUE(query.bindValue(0, 2));
    EXPECT_TRUE(query.exec()) << query.errorString();
}

TEST_F(SqlitePreparedTest, PlainExecReplacesPreparedStatement)
{
    SqlQuery query(db());
    ASSERT_TRUE(query.prepare("SELECT ?"));
    ASSERT_TRUE(query.exec("SELECT 7")) << query.errorString();
    ASSERT_TRUE(query.next());
    EXPECT_EQ(query.value(0), "7");
    EXPECT_FALSE(query.exec());
}

TEST_F(SqlitePreparedTest, StatementIsInvalidAfterClosingTheDatabase)
{
    SqlQuery query(db());
    ASSERT_TRUE(query.prepare("SELECT 1"));
    db().close();
    EXPECT_FALSE(query.exec());
    ASSERT_TRUE(db().open()) << db().errorString();
    EXPECT_FALSE(query.exec());
    EXPECT_EQ(query.lastError(), SqlDatabase::DatabaseError::InvalidOperation);
    ASSERT_TRUE(query.prepare("SELECT 1"));
    EXPECT_TRUE(query.exec()) << query.errorString();
}

using snf::test::PooledDatabaseHandle;

TEST_F(SqliteDatabaseTest, OpenDatabaseMovesWithItsPooledParent)
{
    TempFile file;
    ASSERT_TRUE(file.open());
    file.close();

    PooledDatabaseHandle worker;
    auto* database = new SqliteDatabase(file.filePath(), worker.get());
    ASSERT_TRUE(database->open()) << database->errorString();
    ASSERT_TRUE(database->execute("CREATE TABLE items (value INTEGER)")) << database->errorString();
    ASSERT_TRUE(worker.get()->moveToTaskPool());

    // The prepared statement lives across slot calls, on whichever worker is free.
    auto insert = std::make_unique<SqlQuery>(*database);
    bool ok = false;
    ASSERT_TRUE(worker.run([&]() {
        ok = TaskPool::isWorkerThread() && insert->prepare("INSERT INTO items VALUES (?)");
    }));
    ASSERT_TRUE(ok) << database->errorString();

    int failures = 0;
    std::vector<std::future<void>> jobs;
    for (int i = 0; i < 100; ++i) {
        jobs.push_back(worker.post([&, i]() {
            if (! insert->bindValue(0, i) || ! insert->exec()) {
                ++failures;  // Jobs of one node never overlap.
            }
        }));
    }
    for (auto& job : jobs) {
        ASSERT_EQ(job.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    }

    std::string total;
    ASSERT_TRUE(worker.run([&]() {
        insert.reset();
        SqlQuery query(*database);
        if (query.exec("SELECT COUNT(*) || '/' || SUM(value) FROM items") && query.next()) {
            total = query.value(0);
        }
    }));
    EXPECT_EQ(failures, 0);
    EXPECT_EQ(total, "100/4950");
}

TEST_F(SqliteDatabaseTest, PooledNodesCanOwnDatabasesCreatedInsideTheirSlots)
{
    constexpr int kNodes = 8;
    std::vector<std::unique_ptr<TempFile>> files;
    std::vector<std::unique_ptr<PooledDatabaseHandle>> workers;
    std::vector<std::string> results(kNodes);
    std::vector<std::future<void>> jobs;

    for (int n = 0; n < kNodes; ++n) {
        files.push_back(std::make_unique<TempFile>());
        ASSERT_TRUE(files.back()->open());
        files.back()->close();
        workers.push_back(std::make_unique<PooledDatabaseHandle>());
        ASSERT_TRUE(workers.back()->get()->moveToTaskPool());

        jobs.push_back(workers.back()->post([path = files.back()->filePath(),
                                             node = workers.back()->get(),
                                             &result = results[static_cast<std::size_t>(n)],
                                             n]() {
            // Owned by the node: destroyed with it, inside the strand.
            auto* database = new SqliteDatabase(path, node);
            if (! database->open() || ! database->execute("CREATE TABLE items (value INTEGER)")) {
                result = database->errorString();
                return;
            }
            SqlQuery query(*database);
            EXPECT_TRUE(query.prepare("INSERT INTO items VALUES (?)"));
            query.bindValue(0, n);
            EXPECT_TRUE(query.exec());
            EXPECT_TRUE(query.exec("SELECT value FROM items"));
            result = query.next() ? query.value(0) : query.errorString();
        }));
    }

    for (int n = 0; n < kNodes; ++n) {
        const auto index = static_cast<std::size_t>(n);
        ASSERT_EQ(jobs[index].wait_for(std::chrono::seconds(10)), std::future_status::ready);
        EXPECT_EQ(results[index], std::to_string(n));
    }
}

TEST_F(SqliteDatabaseTest, SqlTableModelWorksInsideAPooledNode)
{
    TemporarySqliteDatabase source;
    ASSERT_TRUE(source.open());
    ASSERT_TRUE(source.database.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT)"));
    ASSERT_TRUE(source.database.execute("INSERT INTO items VALUES (1, 'a'), (2, 'b')"));

    PooledDatabaseHandle worker;
    ASSERT_TRUE(worker.get()->moveToTaskPool());

    int rows = -1;
    ASSERT_TRUE(worker.run([&]() {
        auto* database = new SqliteDatabase(source.file.filePath(), worker.get());
        if (! database->open()) {
            return;
        }
        SqlTableModel model(*database);
        model.setTable("items");
        model.setPrimaryKeyColumn("id");
        if (model.select()) {
            rows = model.rowCount();
        }
    }));
    EXPECT_EQ(rows, 2);
}

TEST_F(SqliteDatabaseTest, DatabaseCanBeUsedOnAThreadPoolWorker)
{
    TempFile file;
    ASSERT_TRUE(file.open());
    file.close();
    const std::vector<std::thread::id> workerIds = app->threadPool()->workerThreadIds();
    ASSERT_FALSE(workerIds.empty());

    auto* database = new SqliteDatabase(file.filePath());
    ASSERT_TRUE(database->open()) << database->errorString();
    ASSERT_TRUE(database->moveToThread(workerIds.front()));

    auto done = std::make_shared<std::promise<bool>>();
    std::future<bool> result = done->get_future();
    database->ownerEventLoop()->post([database, done]() {
        const bool ok = database->execute("CREATE TABLE items (value INTEGER)").isOk();
        delete database;
        done->set_value(ok);
    });
    ASSERT_EQ(result.wait_for(std::chrono::seconds(10)), std::future_status::ready);
    EXPECT_TRUE(result.get());
}

TEST_F(SqliteDatabaseTest, ExecuteReturnsOkOnSuccess)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open());

    const auto result = fixture.database.execute("CREATE TABLE notes (id INTEGER PRIMARY KEY)");

    EXPECT_TRUE(result.isOk());
    EXPECT_EQ(fixture.database.nativeError(), 0);
}

TEST_F(SqliteDatabaseTest, ExecuteReturnsTheEngineErrorOfInvalidSql)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open());

    const auto result = fixture.database.execute("SELCT broken");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_EQ(result.error().nativeCode, 1);  // SQLITE_ERROR
    EXPECT_FALSE(result.error().message.empty());
    EXPECT_EQ(fixture.database.errorString(), result.error().message);
    EXPECT_EQ(fixture.database.nativeError(), 1);
}

TEST_F(SqliteDatabaseTest, ConstraintViolationHasItsOwnNativeCode)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open());
    ASSERT_TRUE(fixture.database.execute("CREATE TABLE users (email TEXT UNIQUE)").isOk());
    ASSERT_TRUE(fixture.database.execute("INSERT INTO users VALUES ('a@b')").isOk());

    const auto result = fixture.database.execute("INSERT INTO users VALUES ('a@b')");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().nativeCode, 2067);  // SQLITE_CONSTRAINT_UNIQUE
}

TEST_F(SqliteDatabaseTest, ExecuteOnAClosedDatabaseIsAnInvalidOperation)
{
    SqliteDatabase database;

    const auto result = database.execute("SELECT 1");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::InvalidOperation);
    EXPECT_EQ(result.error().nativeCode, 0);
}

TEST_F(SqliteDatabaseTest, OpenReturnsWhyItFailed)
{
    SqliteDatabase database;
    database.setDatabaseName("/nonexistent-snf-directory/db.sqlite");

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
    EXPECT_EQ(result.error().nativeCode, 14);  // SQLITE_CANTOPEN
    EXPECT_FALSE(database.isOpen());
}

TEST_F(SqliteDatabaseTest, OpenWithoutADatabaseNameFails)
{
    SqliteDatabase database;

    const auto result = database.open();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, SqlDatabase::DatabaseError::OpenFailed);
}

TEST_F(SqliteDatabaseTest, QueryExecAndPrepareReturnResults)
{
    TemporarySqliteDatabase fixture;
    ASSERT_TRUE(fixture.open());
    ASSERT_TRUE(fixture.database.execute("CREATE TABLE items (name TEXT)").isOk());
    SqlQuery query(fixture.database);

    EXPECT_EQ(query.exec().error().code, SqlDatabase::DatabaseError::InvalidOperation);  // Nothing prepared.

    const auto prepared = query.prepare("INSERT INTO items (name) VALUES (?)");
    ASSERT_TRUE(prepared.isOk());
    ASSERT_TRUE(query.bindValue(0, Variant(std::string("pear"))));
    EXPECT_TRUE(query.exec().isOk());

    const auto badPrepare = query.prepare("INSERT INTO missing (x) VALUES (?)");
    ASSERT_TRUE(badPrepare.isErr());
    EXPECT_EQ(badPrepare.error().code, SqlDatabase::DatabaseError::QueryFailed);
    EXPECT_EQ(badPrepare.error().nativeCode, 1);

    const auto bad = query.exec("SELCT broken");
    ASSERT_TRUE(bad.isErr());
    EXPECT_EQ(bad.error().nativeCode, 1);
    EXPECT_EQ(query.nativeError(), 1);
}
