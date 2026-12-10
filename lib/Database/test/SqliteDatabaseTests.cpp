#include <gtest/gtest.h>

#include "SNFCore/Application.h"
#include "SNFCore/TempFile.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqliteDatabase.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>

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
        return database.open();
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
