#include <SNFCore/Application.h>
#include <SNFCore/Timer.h>
#include <gtest/gtest.h>
#include <pthread.h>

#include <chrono>
#include <csignal>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

using Handler = void (*)(int);

Handler handlerOf(int number)
{
    struct sigaction action = {};
    ::sigaction(number, nullptr, &action);
    return action.sa_handler;
}

// Quits the loop if no signal does.
void quitAfter(snf::Timer& timer, snf::Application& app, std::chrono::milliseconds timeout)
{
    timer.setSingleShot(true);
    timer.timeout.connect([&app]() { app.quit(); });
    timer.start(timeout);
}

}  // namespace

TEST(UnixSignalTest, ASignalReceivedBeforeRunIsEmittedInTheMainThread)
{
    snf::Application app(0, nullptr);
    ASSERT_TRUE(app.watchUnixSignals({SIGHUP, SIGUSR1}));
    std::vector<int> received;
    std::thread::id emittedOn;
    app.unixSignal.connect([&](int number) {
        received.push_back(number);
        emittedOn = std::this_thread::get_id();
        if (received.size() == 2) {
            app.quit();
        }
    });
    std::raise(SIGHUP);
    std::raise(SIGUSR1);

    snf::Timer guard;
    quitAfter(guard, app, 5s);
    app.run();

    EXPECT_EQ(received, (std::vector<int>{SIGHUP, SIGUSR1}));
    EXPECT_EQ(emittedOn, std::this_thread::get_id());
}

TEST(UnixSignalTest, ASignalHandledOnAnotherThreadStopsARunningLoop)
{
    snf::Application app(0, nullptr);
    ASSERT_TRUE(app.watchUnixSignals({SIGUSR1}));
    int received = 0;
    app.unixSignal.connect([&](int) {
        ++received;
        app.quit();
    });
    std::thread sender([]() {
        std::this_thread::sleep_for(50ms);
        ::pthread_kill(::pthread_self(), SIGUSR1);
    });

    snf::Timer guard;
    quitAfter(guard, app, 5s);
    app.run();
    sender.join();

    EXPECT_EQ(received, 1);
}

TEST(UnixSignalTest, DestroyingTheApplicationRestoresThePreviousHandlers)
{
    const Handler before = handlerOf(SIGUSR1);
    const Handler unwatched = handlerOf(SIGUSR2);
    {
        snf::Application app(0, nullptr);
        ASSERT_TRUE(app.watchUnixSignals({SIGUSR1}));
        ASSERT_TRUE(app.watchUnixSignals({SIGUSR1}));
        EXPECT_NE(handlerOf(SIGUSR1), before);
        EXPECT_EQ(handlerOf(SIGUSR2), unwatched);
    }
    EXPECT_EQ(handlerOf(SIGUSR1), before);
}

TEST(UnixSignalTest, ReportsSignalsThatCannotBeWatched)
{
    snf::Application app(0, nullptr);
    EXPECT_FALSE(app.watchUnixSignals({SIGKILL, SIGUSR1}));
    EXPECT_NE(handlerOf(SIGUSR1), SIG_DFL);
}
