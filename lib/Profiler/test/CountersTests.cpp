#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <thread>
#include <vector>

#include "Counters.h"
#include "Profiler/Macros.h"
#include "Profiler/MemoryTracker.h"

using namespace snf::profiler::detail;

namespace {

class Counters : public ::testing::Test
{
protected:
    void SetUp() override { forgetCounters(); }
    void TearDown() override { forgetCounters(); }
};

TEST_F(Counters, OnePointHasTheLastValueAndTheExtremes)
{
    TRACE_COUNTER("orders", 2);
    TRACE_COUNTER("orders", 7u);
    TRACE_COUNTER("orders", -1.5);
    TRACE_COUNTER(std::string("other"), 4);
    const auto points = drainCounters();
    ASSERT_EQ(points.size(), 2u);
    EXPECT_EQ(points[0].name, "orders");
    EXPECT_EQ(points[0].point.value, -1.5);
    EXPECT_EQ(points[0].point.low, -1.5);
    EXPECT_EQ(points[0].point.high, 7);
    EXPECT_GT(points[0].point.timestamp_ns, 0u);
    EXPECT_EQ(points[1].point.low, 4);
    EXPECT_TRUE(drainCounters().empty()) << "nothing changed since";

    TRACE_COUNTER("orders", 3);
    const auto next = drainCounters();
    ASSERT_EQ(next.size(), 1u);
    EXPECT_EQ(next[0].point.low, 3) << "the extremes of the previous point are over";
    EXPECT_EQ(counterHistory().size(), 3u);
    EXPECT_EQ(lastCounters().size(), 2u);
}

TEST_F(Counters, IsValidJson)
{
    TRACE_COUNTER("a \"b\"", 1234567890.25);
    TRACE_COUNTER("nothing", std::nan(""));
    TRACE_COUNTER("nothing", INFINITY);
    auto points = drainCounters();
    ASSERT_EQ(points.size(), 1u);
    points[0].point.timestamp_ns = 5;
    points.push_back({"c", {6, 1, 0, 2.5}});
    EXPECT_EQ(serializeCounters(points),
              R"({"type":"counters","points":[{"name":"a \"b\"","ts":5,"v":1234567890.25},)"
              R"({"name":"c","ts":6,"v":1,"lo":0,"hi":2.5}]})");
}

TEST_F(Counters, NamesAreLimited)
{
    for (int i = 0; i < 100; ++i) TRACE_COUNTER("counter " + std::to_string(i), i);
    EXPECT_EQ(drainCounters().size(), 64u);
}

TEST_F(Counters, SeveralThreadsAtOnce)
{
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([]() {
            for (int i = 0; i <= 1000; ++i) TRACE_COUNTER("shared", i);
        });
    for (std::thread& thread : threads) thread.join();
    const auto points = drainCounters();
    ASSERT_EQ(points.size(), 1u);
    EXPECT_EQ(points[0].point.low, 0);
    EXPECT_EQ(points[0].point.high, 1000);
}

}  // namespace
