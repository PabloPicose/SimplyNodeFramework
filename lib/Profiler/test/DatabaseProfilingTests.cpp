// What the databases show in the timeline by themselves.

#include <gtest/gtest.h>

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "Names.h"
#include "Profiler/Macros.h"
#include "Profiler/TraceBuffer.h"
#include "SNFCore/Application.h"
#include "SNFCore/TempFile.h"
#include "SNFDatabase/SqlConnectionPool.h"
#include "SNFDatabase/SqlQuery.h"
#include "SNFDatabase/SqliteDatabase.h"

using namespace snf;
using namespace snf::profiler;
using namespace std::chrono_literals;

namespace {

std::string outline(const std::vector<TraceEvent>& events, uint32_t tid)
{
    std::string text;
    for (const TraceEvent& e : events) {
        if (e.phase != EventPhase::BEGIN || e.thread_id != tid) continue;
        text += (text.empty() ? "" : ",") + std::to_string(e.depth) + ' ' + e.name;
    }
    return text;
}

std::vector<TraceEvent> drainAll()
{
    std::vector<TraceEvent> events;
    TraceBuffer::drainAll(events);
    return events;
}

TEST(DatabaseProfiling, QueriesShowWithoutTheirText)
{
    Application app(0, nullptr);
    SqliteDatabase database(":memory:");
    ASSERT_TRUE(database.open());
    ASSERT_TRUE(database.execute("CREATE TABLE secret_table (id INTEGER)"));
    ASSERT_TRUE(database.execute("INSERT INTO secret_table VALUES (1), (2), (3)"));
    drainAll();

    SqlQuery query(database);
    ASSERT_TRUE(query.exec("SELECT id FROM secret_table ORDER BY id"));
    int rows = 0;
    while (query.next()) ++rows;
    EXPECT_EQ(rows, 3);
    EXPECT_FALSE(query.exec("SELECT nothing FROM nowhere"));

    const auto events = drainAll();
    // One bar for the first row, none for the others.
    EXPECT_EQ(outline(events, snf::profiler::detail::tid()), "0 query,0 first row,0 query");
    for (const TraceEvent& e : events) {
        if (e.phase == EventPhase::BEGIN) EXPECT_STREQ(e.category, "sql");
        EXPECT_EQ(std::strstr(e.name, "secret"), nullptr);
    }
}

TEST(DatabaseProfiling, JobsOfAConnectionPoolShowTheirTimeInTheQueue)
{
    Application app(0, nullptr);
    TempFile file;
    ASSERT_TRUE(file.open());
    file.close();
    SqlConnectionPool::Options options;
    options.maxConnections = 1;
    SqlConnectionPool pool([&]() { return std::make_unique<SqliteDatabase>(file.filePath()); }, options);
    drainAll();

    uint32_t tid = 0;
    (void) pool.submit([&tid](SqlDatabase&) {
        tid = snf::profiler::detail::tid();
        std::this_thread::sleep_for(30ms);
    });
    (void) pool.submit([](SqlDatabase& database) {
        TRACE_EVENT("mine", "create");
        (void) database.execute("CREATE TABLE t (id INTEGER)");
    });
    ASSERT_TRUE(pool.waitForIdle(5s));

    const auto events = drainAll();
    const std::string seen = outline(events, tid);
    EXPECT_NE(seen.find("1 job,2 create,3 query"), std::string::npos) << seen;
    std::vector<uint64_t> waits;
    for (const TraceEvent& e : events)
        if (e.phase == EventPhase::QUEUED && std::string(e.name) == "job") waits.push_back(e.queued_ns);
    ASSERT_EQ(waits.size(), 2u);
    EXPECT_GE(waits[1], 25'000'000u);
    EXPECT_NE(snf::profiler::detail::serializeThreadNames().find("\"sql-1\""), std::string::npos);
}

}  // namespace
