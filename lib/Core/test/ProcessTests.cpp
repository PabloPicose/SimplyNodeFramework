#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <thread>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/File.h"
#include "SNFCore/IODevice.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/Process.h"
#include "SNFCore/TempFile.h"
#include "SNFCore/Timer.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class ProcessFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

protected:
    bool runWithTimeout(std::chrono::milliseconds timeout)
    {
        bool timedOut = false;

        Timer timeoutTimer;
        timeoutTimer.setSingleShot(true);
        timeoutTimer.timeout.connect([&]() {
            timedOut = true;
            if (EventLoop* loop = app->getOrCreateCurrentThreadEventLoop()) {
                loop->stop();
            }
        });
        timeoutTimer.start(timeout);

        app->run();
        return !timedOut;
    }

    Application* app = nullptr;
};

}  // namespace

TEST_F(ProcessFixture, capturesStandardOutput)
{
    Process process;

    std::string output;
    int exitCode = -1;
    ProcessExitStatus exitStatus = ProcessExitStatus::CrashExit;

    process.readyReadStandardOutput.connect([&]() {
        output += process.readAllStandardOutput().toString();
    });

    process.finished.connect([&](int code, ProcessExitStatus status) {
        exitCode = code;
        exitStatus = status;
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf hello"}));
    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_EQ(output, "hello");
    EXPECT_EQ(exitCode, 0);
    EXPECT_EQ(exitStatus, ProcessExitStatus::NormalExit);
}

TEST_F(ProcessFixture, capturesStandardError)
{
    Process process;

    std::string stdoutData;
    std::string stderrData;

    process.readyReadStandardOutput.connect([&]() {
        stdoutData += process.readAllStandardOutput().toString();
    });

    process.readyReadStandardError.connect([&]() {
        stderrData += process.readAllStandardError().toString();
    });

    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf errout 1>&2"}));
    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_TRUE(stdoutData.empty());
    EXPECT_EQ(stderrData, "errout");
}

TEST_F(ProcessFixture, mergesChannelsIntoStdout)
{
    Process process;
    process.setMergedChannels(true);

    std::string merged;
    int stderrSignalCount = 0;

    process.readyReadStandardOutput.connect([&]() {
        merged += process.readAllStandardOutput().toString();
    });

    process.readyReadStandardError.connect([&]() { ++stderrSignalCount; });

    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf out; printf err 1>&2"}));
    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_EQ(merged, "outerr");
    EXPECT_EQ(stderrSignalCount, 0);
    EXPECT_TRUE(process.readAllStandardError().empty());
}

TEST_F(ProcessFixture, writesToStandardInputNonBlocking)
{
    Process process;

    std::string output;
    std::size_t bytesWrittenTotal = 0;

    process.started.connect([&]() {
        bytesWrittenTotal += process.write("ping\n");
        process.closeWriteChannel();
    });

    process.readyReadStandardOutput.connect([&]() {
            output += process.readAllStandardOutput().toString();
    });

    process.bytesWritten.connect([&](std::size_t) {});

    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/cat"));
    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_GE(bytesWrittenTotal, 5U);
    EXPECT_EQ(output, "ping\n");
}

TEST_F(ProcessFixture, terminateStopsLongRunningProcess)
{
    Process process;

    int exitCode = 0;
    ProcessExitStatus exitStatus = ProcessExitStatus::NormalExit;

    process.started.connect([&]() {
        Timer::singleShot(100ms, [&]() { process.terminate(); }, &process);
    });

    process.finished.connect([&](int code, ProcessExitStatus status) {
        exitCode = code;
        exitStatus = status;
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 10"}));
    ASSERT_TRUE(runWithTimeout(3s));

    EXPECT_NE(exitCode, 0);
    EXPECT_EQ(exitStatus, ProcessExitStatus::CrashExit);
}

TEST_F(ProcessFixture, startFromForeignThreadPostsToOwnerLoop)
{
    Process process;

    std::thread::id callbackThread;
    std::string output;

    process.readyReadStandardOutput.connect([&]() {
        output += process.readAllStandardOutput().toString();
    });

    process.finished.connect([&](int, ProcessExitStatus) {
        callbackThread = std::this_thread::get_id();
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    std::thread worker([&]() {
        EXPECT_TRUE(process.start("/bin/sh", {"-c", "printf cross"}));
    });
    worker.join();

    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_EQ(output, "cross");
    EXPECT_EQ(callbackThread, process.ownerThreadId());
}

TEST_F(ProcessFixture, waitForFinishedReturnsTrueOnNaturalExit)
{
    Process process;

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 0.05"}));
    EXPECT_TRUE(process.waitForFinished(2000));
    EXPECT_EQ(process.state(), ProcessState::NotRunning);
}

TEST_F(ProcessFixture, waitForFinishedReportsATimeout)
{
    Process process;

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 1"}));
    const auto timedOut = process.waitForFinished(20);
    ASSERT_TRUE(timedOut.isErr());
    EXPECT_EQ(timedOut.error().code, ProcessError::Timeout);

    process.kill();
    EXPECT_TRUE(process.waitForFinished(2000));
}

TEST_F(ProcessFixture, waitForFinishedFromForeignThreadReportsATimeout)
{
    Process process;
    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 1"}));

    ProcessError code = ProcessError::EmptyProgram;
    std::thread worker([&]() {
        const auto result = process.waitForFinished(50);
        if (result.isErr()) {
            code = result.error().code;
        }
    });
    worker.join();  // The owner loop does not run: the request is never picked up.

    EXPECT_EQ(code, ProcessError::Timeout);
    process.kill();
    EXPECT_TRUE(process.waitForFinished(2000));
}

TEST_F(ProcessFixture, aTimedOutForeignWaitDoesNotBlockTheOwnerLaterOn)
{
    Process process;
    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 2"}));

    std::thread worker([&]() { EXPECT_TRUE(process.waitForFinished(300).isErr()); });
    worker.join();  // Timed out: the request is still queued on the owner loop.

    Timer::singleShot(
        50ms,
        [&]() {
            if (EventLoop* loop = process.ownerEventLoop()) {
                loop->stop();
            }
        },
        &process);

    const auto before = std::chrono::steady_clock::now();
    app->run();
    const auto elapsed = std::chrono::steady_clock::now() - before;

    EXPECT_LT(elapsed, 200ms);  // the stale request must not wait 300 ms more
    process.kill();
    EXPECT_TRUE(process.waitForFinished(2000));
}

TEST_F(ProcessFixture, waitForFinishedCanBeCalledFromForeignThread)
{
    Process process;

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 0.05"}));

    bool result = false;
    std::thread worker([&]() { result = process.waitForFinished(2000).isOk(); });

    // The owner loop must run to process the marshaled wait request.
    Timer::singleShot(300ms, [&]() {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    }, &process);

    app->run();
    worker.join();

    EXPECT_TRUE(result);
    EXPECT_EQ(process.state(), ProcessState::NotRunning);
}

TEST_F(ProcessFixture, doesNotPassOpenFilesToTheChild)
{
    TempFile temp;
    ASSERT_TRUE(temp.open());
    File file(temp.filePath());
    ASSERT_TRUE(file.open(File::OpenMode::ReadOnly));
    temp.close();

    Process process;
    std::string output;
    process.readyReadStandardOutput.connect([&]() { output += process.readAllStandardOutput().toString(); });
    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "ls -l /proc/$$/fd"}));
    ASSERT_TRUE(runWithTimeout(5s));

    EXPECT_FALSE(output.empty());
    EXPECT_EQ(output.find(temp.filePath()), std::string::npos) << output;
}

TEST_F(ProcessFixture, writingToAChildThatClosedItsInputDoesNotKillTheParent)
{
    Process process;
    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    // `exec` keeps a single process, so terminate() ends the sleep too.
    ASSERT_TRUE(process.start("/bin/sh", {"-c", "exec 0<&-; exec sleep 5"}));

    // Written before the loop runs, so that it cannot have noticed that the pipe has no reader.
    std::this_thread::sleep_for(300ms);
    process.write(std::string("too late"));

    process.terminate();
    EXPECT_TRUE(runWithTimeout(4s));
}

namespace {

/** Restarts @p process from the first output it delivers, and collects the output of the second run. */
void restartOnFirstOutput(Process& process, int& runs, std::string& secondOutput)
{
    process.readyReadStandardOutput.connect([&]() {
        const std::string output = process.readAllStandardOutput().toString();
        if (runs == 1) {
            runs = 2;
            EXPECT_TRUE(process.waitForFinished(1000));
            EXPECT_TRUE(process.start("/bin/sh", {"-c", "sleep 0.2; echo second"}));
        } else {
            secondOutput += output;
        }
    });
    process.finished.connect([&](int, ProcessExitStatus) {
        if (runs == 2 && ! secondOutput.empty()) {
            if (EventLoop* loop = process.ownerEventLoop()) {
                loop->stop();
            }
        }
    });
}

}  // namespace

TEST_F(ProcessFixture, canBeRestartedFromItsOutputSlot)
{
    Process process;
    int runs = 1;
    std::string secondOutput;
    restartOnFirstOutput(process, runs, secondOutput);

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "echo first"}));
    std::this_thread::sleep_for(100ms);  // output and hang-up in the same wakeup
    EXPECT_TRUE(runWithTimeout(3s));
    EXPECT_EQ(secondOutput, "second\n");
}

TEST_F(ProcessFixture, canBeRestartedWhileItsExitIsBeingDelivered)
{
    Process process;
    int runs = 1;
    std::string secondOutput;
    restartOnFirstOutput(process, runs, secondOutput);

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "echo first"}));
    EXPECT_TRUE(process.waitForFinished(2000));  // delivers the output itself
    EXPECT_TRUE(runWithTimeout(3s));
    EXPECT_EQ(secondOutput, "second\n");
}

// Writing the next chunk from bytesWritten must not nest one write inside another.
TEST_F(ProcessFixture, aProducerCanWriteFromBytesWritten)
{
    constexpr int kChunks = 100000;
    const std::string chunk(16, 'x');
    int left = kChunks;
    std::string output;

    Process process;
    process.bytesWritten.connect([&](std::size_t) {
        if (left > 0) {
            --left;
            process.write(chunk);
        } else {
            process.closeWriteChannel();
        }
    });
    process.readyReadStandardOutput.connect([&]() { output += process.readAllStandardOutput().toString(); });
    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "wc -c"}));
    --left;
    process.write(chunk);

    EXPECT_TRUE(runWithTimeout(20s));
    EXPECT_EQ(std::stoul(output.empty() ? "0" : output), kChunks * chunk.size());
}

TEST_F(ProcessFixture, canBeDeletedFromItsOutputSlot)
{
    for (const bool fromExit : {false, true}) {
        auto* process = new Process();
        NodePtr<Process> watch(process);
        process->readyReadStandardOutput.connect([&]() {
            delete process;
            if (EventLoop* loop = app->getOrCreateCurrentThreadEventLoop()) {
                loop->stop();
            }
        });

        ASSERT_TRUE(process->start("/bin/sh", {"-c", "echo x"}));
        if (fromExit) {
            EXPECT_TRUE(process->waitForFinished(2000));
        } else {
            std::this_thread::sleep_for(100ms);
            EXPECT_TRUE(runWithTimeout(3s));
        }
        EXPECT_FALSE(watch) << "fromExit=" << fromExit;
    }
}

TEST_F(ProcessFixture, StartReportsAProgramThatDoesNotExist)
{
    Process process;
    std::string reported;
    bool started = false;
    process.errorOccurred.connect([&](const std::string& message) { reported = message; });
    process.started.connect([&]() { started = true; });

    const auto result = process.start("/nonexistent/snf-program");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, ProcessError::ExecFailed);
    EXPECT_NE(result.error().message.find("/nonexistent/snf-program"), std::string::npos);
    EXPECT_EQ(reported, result.error().message);
    EXPECT_EQ(process.state(), ProcessState::NotRunning);
    EXPECT_EQ(process.processId(), -1);
    EXPECT_FALSE(started);
}

TEST_F(ProcessFixture, StartReportsAnEmptyProgram)
{
    Process process;

    const auto result = process.start("");

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, ProcessError::EmptyProgram);
    EXPECT_EQ(process.state(), ProcessState::NotRunning);
}

TEST_F(ProcessFixture, StartReportsAProcessThatIsAlreadyRunning)
{
    Process process;
    ASSERT_TRUE(process.start("/bin/sh", {"-c", "sleep 5"}).isOk());

    const auto result = process.start("/bin/sh", {"-c", "true"});

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, ProcessError::AlreadyRunning);
    EXPECT_EQ(process.state(), ProcessState::Running);

    process.kill();
    EXPECT_TRUE(process.waitForFinished(2000));
}

TEST_F(ProcessFixture, ProcessCanStartAgainAfterAFailedStart)
{
    Process process;
    ASSERT_TRUE(process.start("/nonexistent/snf-program").isErr());

    EXPECT_TRUE(process.start("/bin/sh", {"-c", "true"}).isOk());
    EXPECT_TRUE(process.waitForFinished(2000));
}

TEST_F(ProcessFixture, OutputIsStillReadableThroughTheDeviceAfterFinished)
{
    Process process;
    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf out; printf err 1>&2"}).isOk());
    ASSERT_TRUE(runWithTimeout(2s));

    // Nothing read the data while the process ran: closing the pipes at exit must keep it.
    IODevice* output = process.standardOutput();
    IODevice* error = process.standardError();
    EXPECT_EQ(output->bytesAvailable(), 3u);
    EXPECT_EQ(output->readAll().toString(), "out");
    EXPECT_EQ(error->readAll().toString(), "err");
    EXPECT_FALSE(output->isOpen());
}

TEST_F(ProcessFixture, ReadAllStandardOutputIsTheDeviceBuffer)
{
    Process process;
    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf hello"}).isOk());
    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_EQ(process.readAllStandardOutput().toString(), "hello");
    EXPECT_TRUE(process.standardOutput()->readAll().empty());
}

TEST_F(ProcessFixture, StandardInputIsAWritableDevice)
{
    Process process;
    process.finished.connect([&](int, ProcessExitStatus) {
        if (EventLoop* loop = process.ownerEventLoop()) {
            loop->stop();
        }
    });

    ASSERT_TRUE(process.start("/bin/cat").isOk());
    IODevice* input = process.standardInput();
    EXPECT_TRUE(input->isOpen());
    EXPECT_EQ(input->write(ByteArray(std::string("ping"))), 4u);
    process.closeWriteChannel();
    ASSERT_TRUE(runWithTimeout(2s));

    EXPECT_EQ(process.standardOutput()->readAll().toString(), "ping");
}

TEST_F(ProcessFixture, OutputOfThePreviousRunIsDroppedOnStart)
{
    Process process;
    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf first"}).isOk());
    ASSERT_TRUE(process.waitForFinished(2000));

    ASSERT_TRUE(process.start("/bin/sh", {"-c", "printf second"}).isOk());
    ASSERT_TRUE(process.waitForFinished(2000));

    EXPECT_EQ(process.readAllStandardOutput().toString(), "second");
}
