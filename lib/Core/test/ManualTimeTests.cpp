#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/Timer.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class ManualTimeFixture : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = new Application(0, nullptr);
        loop = app->getOrCreateCurrentThreadEventLoop();
    }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    Application* app = nullptr;
    EventLoop* loop = nullptr;
};

class PooledTimer final : public PooledNode
{
public:
    PooledTimer()
    {
        timer->setSingleShot(true);
        timer->timeout.connect([this]() { ++fired; });
    }

    Timer* timer = new Timer(this);
    std::atomic_int fired{0};
};

bool waitForFire(const std::atomic_int& fired)
{
    const auto limit = std::chrono::steady_clock::now() + 5s;
    while (fired == 0 && std::chrono::steady_clock::now() < limit) {
        std::this_thread::sleep_for(1ms);
    }
    return fired > 0;
}

constexpr auto oneHour = std::chrono::duration_cast<std::chrono::milliseconds>(1h);

}  // namespace

TEST_F(ManualTimeFixture, timerFiresOnlyWhenTheTimeIsAdvanced)
{
    loop->enableManualTime();
    Timer timer;
    timer.setSingleShot(true);
    int fired = 0;
    timer.timeout.connect([&]() { ++fired; });
    timer.start(std::chrono::duration_cast<Timer::Duration>(1h));
    const auto started = std::chrono::steady_clock::now();

    loop->advanceTime(std::chrono::duration_cast<std::chrono::milliseconds>(1h) - 1ms);
    EXPECT_EQ(fired, 0);
    loop->advanceTime(1ms);

    EXPECT_EQ(fired, 1);
    EXPECT_FALSE(timer.isActive());
    EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
}

TEST_F(ManualTimeFixture, timersFireInDeadlineOrder)
{
    loop->enableManualTime();
    std::vector<std::string> fired;
    Timer late;
    late.setSingleShot(true);
    late.timeout.connect([&]() { fired.push_back("late"); });
    late.start(250);
    Timer repeating;
    repeating.timeout.connect([&]() { fired.push_back("repeating"); });
    repeating.start(100);
    Timer early;
    early.setSingleShot(true);
    early.timeout.connect([&]() { fired.push_back("early"); });
    early.start(50);

    loop->advanceTime(300ms);

    const std::vector<std::string> expected{"early", "repeating", "repeating", "late", "repeating"};
    EXPECT_EQ(fired, expected);
}

TEST_F(ManualTimeFixture, timerStartedFromACallbackFiresInTheSameAdvance)
{
    loop->enableManualTime();
    int chained = 0;
    Timer first;
    first.setSingleShot(true);
    first.timeout.connect([&]() { Timer::singleShot(10ms, [&]() { ++chained; }); });
    first.start(10);

    loop->advanceTime(20ms);

    EXPECT_EQ(chained, 1);
}

TEST_F(ManualTimeFixture, zeroIntervalTimerDoesNotHoldTheTime)
{
    loop->enableManualTime();
    int fired = 0;
    Timer timer;
    timer.timeout.connect([&]() { ++fired; });
    timer.start(0);
    const auto before = loop->now();

    loop->advanceTime(5ms);

    EXPECT_GE(fired, 5);
    EXPECT_LE(fired, 7);
    EXPECT_EQ(loop->now() - before, 5ms);
}

TEST_F(ManualTimeFixture, runProcessesTasksAndDoesNotFireTimers)
{
    loop->enableManualTime();
    int fired = 0;
    Timer timer;
    timer.timeout.connect([&]() { ++fired; });
    timer.start(1);

    std::thread other([this]() {
        std::this_thread::sleep_for(30ms);
        loop->post([this]() { loop->stop(); });
    });
    app->run();
    other.join();

    EXPECT_EQ(fired, 0);
}

TEST_F(ManualTimeFixture, advanceDoesNothingInRealTime)
{
    int fired = 0;
    Timer timer;
    timer.setSingleShot(true);
    timer.timeout.connect([&]() { ++fired; });
    timer.start(std::chrono::duration_cast<Timer::Duration>(1h));

    loop->advanceTime(std::chrono::duration_cast<std::chrono::milliseconds>(2h));

    EXPECT_EQ(fired, 0);
}

TEST_F(ManualTimeFixture, zeroIntervalSingleShotsStartedAtTheLastInstantFire)
{
    loop->enableManualTime();
    int chained = 0;
    // Not a Timer::singleShot: its deleteLater() would give the advance another pass anyway.
    Timer first;
    first.setSingleShot(true);
    first.timeout.connect([&]() {
        Timer::singleShot(0ms, [&]() { Timer::singleShot(0ms, [&]() { ++chained; }); });
    });
    first.start(10);

    loop->advanceTime(10ms);

    EXPECT_EQ(chained, 1);
}

TEST_F(ManualTimeFixture, endlessZeroIntervalSingleShotsDoNotHangAnAdvance)
{
    loop->enableManualTime();
    int fired = 0;
    Timer timer;
    timer.setSingleShot(true);
    timer.timeout.connect([&]() {
        ++fired;
        timer.start(0);
    });
    timer.start(0);

    loop->advanceTime(0ms);

    EXPECT_GE(fired, 1000);
    EXPECT_LE(fired, 1001);
}

TEST_F(ManualTimeFixture, enablingTwiceKeepsTheTime)
{
    loop->enableManualTime();
    loop->advanceTime(oneHour);
    const auto before = loop->now();

    loop->enableManualTime();

    EXPECT_EQ(loop->now(), before);
}

TEST_F(ManualTimeFixture, timerOfAPooledNodeKeepsTheRealClock)
{
    loop->enableManualTime();
    TaskPool pool(1);
    auto* node = new PooledTimer;
    ASSERT_TRUE(node->moveToTaskPool(&pool));

    node->timer->start(5ms);

    EXPECT_TRUE(waitForFire(node->fired));
}

TEST_F(ManualTimeFixture, timerMovedToARealClockKeepsItsRemainingTime)
{
    loop->enableManualTime();
    loop->advanceTime(oneHour);
    TaskPool pool(1);
    auto* node = new PooledTimer;
    node->timer->start(20ms);

    ASSERT_TRUE(node->moveToTaskPool(&pool));

    EXPECT_TRUE(waitForFire(node->fired));
}

TEST_F(ManualTimeFixture, timerMovedToAManualClockKeepsItsRemainingTime)
{
    loop->enableManualTime();
    loop->advanceTime(2 * oneHour);
    TaskPool pool(1);
    auto* node = new PooledTimer;
    ASSERT_TRUE(node->moveToTaskPool(&pool));
    node->timer->start(std::chrono::duration_cast<Timer::Duration>(1h));

    ASSERT_TRUE(node->moveToThread(std::this_thread::get_id()));
    pool.waitForDone();
    loop->advanceTime(oneHour / 2);
    EXPECT_EQ(node->fired, 0);
    loop->advanceTime(oneHour / 2);

    EXPECT_EQ(node->fired, 1);
}
