#include <gtest/gtest.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <thread>

#include "SNFCore/EventLoop.h"

namespace {

std::chrono::nanoseconds processCpuTime()
{
    timespec ts{};
    ::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec);
}

}  // namespace

// A watched fd stays readable (level-triggered) until its callback reads it.
// Nothing in the process may busy-wait on it in the meantime.
TEST(EventLoopTests, ReadyFdDoesNotBusyWaitWhileCallbackRuns)
{
    constexpr auto kBlocked = std::chrono::milliseconds(300);

    const int fd = ::eventfd(1, EFD_NONBLOCK | EFD_CLOEXEC);
    ASSERT_GE(fd, 0);

    snf::EventLoop loop;
    std::chrono::nanoseconds cpuUsed{0};

    loop.registerIO(fd, EPOLLIN, [&](std::uint32_t) {
        const auto before = processCpuTime();
        std::this_thread::sleep_for(kBlocked);
        cpuUsed = processCpuTime() - before;

        loop.unregisterIO(fd);
        loop.stop();
    });
    loop.run();
    ::close(fd);

    EXPECT_LT(cpuUsed, kBlocked / 4);
}

TEST(EventLoopTests, RunPendingWorkDeliversReadyIO)
{
    const int fd = ::eventfd(1, EFD_NONBLOCK | EFD_CLOEXEC);
    ASSERT_GE(fd, 0);

    snf::EventLoop loop;
    int calls = 0;

    loop.registerIO(fd, EPOLLIN, [&](std::uint32_t) {
        ++calls;
        loop.unregisterIO(fd);
    });

    // Retry: readiness may be collected asynchronously.
    for (int i = 0; i < 100 && calls == 0; ++i) {
        loop.runPendingWork();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ::close(fd);

    EXPECT_EQ(calls, 1);
}

TEST(EventLoopTests, StopBeforeRunIsNotLost)
{
    snf::EventLoop loop;
    loop.stop();
    loop.run();  // Must return instead of blocking.

    // The request is consumed: the next run() works normally.
    bool ran = false;
    loop.post([&]() {
        loop.post([&]() {
            ran = true;
            loop.stop();
        });
    });
    loop.run();
    EXPECT_TRUE(ran);
}

// epoll refuses regular files.
TEST(EventLoopTests, FailedRegisterIOLeavesNoWatch)
{
    std::FILE* file = std::tmpfile();
    ASSERT_NE(file, nullptr);
    const int fd = ::fileno(file);
    snf::EventLoop loop;

    EXPECT_THROW(loop.registerIO(fd, EPOLLIN, [](std::uint32_t) {}), std::runtime_error);
    EXPECT_FALSE(loop.hasIOWatch(fd));

    std::fclose(file);
}
