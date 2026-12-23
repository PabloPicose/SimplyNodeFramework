// What happens when the system has no descriptors, memory or epoll watches left.

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/IOEvent.h"
#include "SNFCore/Process.h"
#include "SNFCore/ThreadPool.h"
#include "SyscallFailure.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class ResourceFailureFixture : public ::testing::Test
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

std::ptrdiff_t openDescriptors()
{
    return std::distance(std::filesystem::directory_iterator("/proc/self/fd"), std::filesystem::directory_iterator());
}

int readyEventFd() { return ::eventfd(1, EFD_NONBLOCK | EFD_CLOEXEC); }

}  // namespace

TEST_F(ResourceFailureFixture, watcherThatCannotStartStaysStoppedAndCanStartLater)
{
    IOEvent watcher;
    int readable = 0;
    watcher.readable.connect([&]() {
        ++readable;
        watcher.stop();
    });
    watcher.setDescriptor(readyEventFd());
    {
        const SyscallFailure failure(Syscall::EpollAdd, ENOSPC);
        EXPECT_THROW(watcher.start(), std::runtime_error);
        EXPECT_EQ(failure.attempts(), 1);
    }
    EXPECT_FALSE(watcher.isActive());

    watcher.start();
    app->loopOnce();
    EXPECT_EQ(readable, 1);
}

TEST_F(ResourceFailureFixture, replacingAWatchedDescriptorClosesTheOldOneWhenTheNewOneCannotBeWatched)
{
    IOEvent watcher;
    const int first = readyEventFd();
    watcher.setDescriptor(first);
    watcher.start();
    const int second = readyEventFd();
    {
        const SyscallFailure failure(Syscall::EpollAdd, ENOMEM);
        EXPECT_THROW(watcher.setDescriptor(second), std::runtime_error);
    }
    EXPECT_EQ(watcher.descriptor(), second);
    EXPECT_FALSE(watcher.isActive());
    EXPECT_EQ(::fcntl(first, F_GETFD), -1);
}

TEST_F(ResourceFailureFixture, watcherThatCannotBeWatchedInItsNewThreadEmitsError)
{
    ThreadPool pool(1);
    auto* watcher = new IOEvent();
    std::atomic<int> reported{0};
    watcher->error.connect([&reported](int errorCode) { reported = errorCode; });
    watcher->setDescriptor(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    watcher->start();

    const SyscallFailure failure(Syscall::EpollAdd, ENOSPC);
    ASSERT_TRUE(watcher->moveToThread(pool.workerThreadIds().at(0)).isOk());
    for (int i = 0; i < 2000 && reported == 0; ++i) {
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_EQ(reported, ENOSPC);
    EXPECT_FALSE(watcher->isActive());
    watcher->deleteLater();
}

// Pipes of start(): stdin, stdout, stderr and the one that reports a failed exec().
TEST_F(ResourceFailureFixture, processReportsEachPipeItCannotCreateAndCanStartLater)
{
    Process process;
    int errors = 0;
    process.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const std::ptrdiff_t before = openDescriptors();

    for (int skipped = 0; skipped < 4; ++skipped) {
        SCOPED_TRACE(skipped);
        const SyscallFailure failure(Syscall::Pipe, EMFILE, skipped);
        const auto result = process.start("/bin/true");
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().code, ProcessError::PipeFailed);
        EXPECT_NE(result.error().message.find("Too many open files"), std::string::npos) << result.error().message;
        EXPECT_EQ(errors, skipped + 1);
        EXPECT_EQ(process.state(), ProcessState::NotRunning);
        EXPECT_EQ(openDescriptors(), before);
    }

    ASSERT_TRUE(process.start("/bin/true").isOk());
    EXPECT_TRUE(process.waitForFinished(5000).isOk());
}

TEST_F(ResourceFailureFixture, processWhosePipesCannotBeWatchedDoesNotRun)
{
    const std::string path = "/tmp/snf_not_run_" + std::to_string(::getpid());
    std::filesystem::remove(path);

    Process process;
    int errors = 0;
    process.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const std::ptrdiff_t before = openDescriptors();

    for (int skipped = 0; skipped < 3; ++skipped) {
        SCOPED_TRACE(skipped);
        const SyscallFailure failure(Syscall::EpollAdd, ENOSPC, skipped);
        const auto result = process.start("/usr/bin/touch", {path});
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().code, ProcessError::PipeFailed);
        EXPECT_EQ(errors, skipped + 1);
        EXPECT_EQ(process.state(), ProcessState::NotRunning);
        EXPECT_EQ(openDescriptors(), before);
    }
    std::this_thread::sleep_for(100ms);
    EXPECT_FALSE(std::filesystem::exists(path));

    ASSERT_TRUE(process.start("/usr/bin/touch", {path}).isOk());
    EXPECT_TRUE(process.waitForFinished(5000).isOk());
    EXPECT_TRUE(std::filesystem::remove(path));
}

TEST_F(ResourceFailureFixture, unixSignalsCanBeWatchedAfterAFailure)
{
    const std::ptrdiff_t before = openDescriptors();
    {
        const SyscallFailure failure(Syscall::EpollAdd, ENOSPC);
        EXPECT_FALSE(app->watchUnixSignals({SIGUSR1}));
    }
    EXPECT_EQ(openDescriptors(), before);

    int received = 0;
    app->unixSignal.connect([&received](int number) { received = number; });
    ASSERT_TRUE(app->watchUnixSignals({SIGUSR1}));
    ::raise(SIGUSR1);
    app->loopOnce();
    EXPECT_EQ(received, SIGUSR1);
}
