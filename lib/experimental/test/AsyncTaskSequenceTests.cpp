#include <gtest/gtest.h>

#include "SNFExperimental/AsyncTaskSequence.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

class LambdaAsyncTask final : public snf::AsyncTask
{
public:
    using Body = std::function<void(const snf::AsyncTaskContext&, snf::AsyncTaskContext&)>;

    explicit LambdaAsyncTask(Body body)
        : m_body(std::move(body))
    {
    }

protected:
    void run(const snf::AsyncTaskContext& input, snf::AsyncTaskContext& output) override
    {
        if (m_body) {
            m_body(input, output);
        }
    }

private:
    Body m_body;
};

}  // namespace

TEST(AsyncTaskSequenceTests, fanInTwentyTasksIntoOneExitOnBoundedThreadPool)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> completedLeaves{0};
    std::atomic<int> finalRuns{0};
    std::atomic<int> finishedSignals{0};
    std::mutex threadsMutex;
    std::set<std::thread::id> workerThreads;
    std::vector<snf::AsyncTaskSequence::TaskId> leaves;

    for (int i = 0; i < 20; ++i) {
        const auto id = sequence.addTask(std::make_shared<LambdaAsyncTask>(
            [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
                {
                    std::lock_guard<std::mutex> lock(threadsMutex);
                    workerThreads.insert(std::this_thread::get_id());
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                ++completedLeaves;
            }));
        ASSERT_NE(id, snf::AsyncTaskSequence::invalidTaskId);
        leaves.push_back(id);
    }

    const auto exitId = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [&](const snf::AsyncTaskContext& input, snf::AsyncTaskContext& output) {
            {
                std::lock_guard<std::mutex> lock(threadsMutex);
                workerThreads.insert(std::this_thread::get_id());
            }
            EXPECT_EQ(input.dependencyTaskIds().size(), 20U);
            EXPECT_EQ(completedLeaves.load(), 20);
            output.set("final", true);
            ++finalRuns;
        }));
    ASSERT_NE(exitId, snf::AsyncTaskSequence::invalidTaskId);

    for (const auto leaf : leaves) {
        ASSERT_TRUE(sequence.addDependency(leaf, exitId));
    }

    sequence.finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence.hasValidGraph());
    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();
    pool.waitForDone();

    EXPECT_TRUE(sequence.isFinished());
    EXPECT_EQ(sequence.finishedTaskCount(), 21U);
    EXPECT_EQ(completedLeaves.load(), 20);
    EXPECT_EQ(finalRuns.load(), 1);
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence.output(exitId).valueOr<bool>("final", false), true);
    EXPECT_LE(workerThreads.size(), 2U);
}

TEST(AsyncTaskSequenceTests, fanOutOneTaskIntoManyTerminalTasks)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> terminalRuns{0};
    std::atomic<int> finishedSignals{0};

    const auto root = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext& output) {
            output.set("base", 7);
        }));
    ASSERT_NE(root, snf::AsyncTaskSequence::invalidTaskId);

    std::vector<snf::AsyncTaskSequence::TaskId> terminals;
    for (int i = 0; i < 20; ++i) {
        const auto id = sequence.addTask(std::make_shared<LambdaAsyncTask>(
            [&](const snf::AsyncTaskContext& input, snf::AsyncTaskContext& output) {
                EXPECT_EQ(input.valueOr<int>("base", 0), 7);
                output.set("result", input.valueOr<int>("base", 0) + 1);
                ++terminalRuns;
            }));
        ASSERT_NE(id, snf::AsyncTaskSequence::invalidTaskId);
        ASSERT_TRUE(sequence.addDependency(root, id));
        terminals.push_back(id);
    }

    sequence.finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence.hasValidGraph());
    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();
    pool.waitForDone();

    EXPECT_TRUE(sequence.isFinished());
    EXPECT_EQ(sequence.finishedTaskCount(), 21U);
    EXPECT_EQ(terminalRuns.load(), 20);
    EXPECT_EQ(finishedSignals.load(), 1);
    for (const auto id : terminals) {
        EXPECT_EQ(sequence.output(id).valueOr<int>("result", 0), 8);
    }
}

TEST(AsyncTaskSequenceTests, outputContextCanPassDataThroughDependencies)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;

    const auto producer = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext& output) {
            output.set("number", 41);
        }));
    const auto consumer = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [producer](const snf::AsyncTaskContext& input, snf::AsyncTaskContext& output) {
            const snf::AsyncTaskContext* producerOutput = input.dependencyOutput(producer);
            ASSERT_NE(producerOutput, nullptr);
            EXPECT_EQ(producerOutput->valueOr<int>("number", 0), 41);
            output.set("answer", input.valueOr<int>("number", 0) + 1);
        }));

    ASSERT_TRUE(sequence.addDependency(producer, consumer));
    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();
    pool.waitForDone();

    EXPECT_EQ(sequence.output(consumer).valueOr<int>("answer", 0), 42);
}

TEST(AsyncTaskSequenceTests, startAndAddDependencyReportWhyTheyFail)
{
    using Error = snf::SequenceError;
    const auto noop = [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {};
    snf::ThreadPool pool(1);

    snf::AsyncTaskSequence empty;
    const auto emptyStart = empty.start(&pool);
    ASSERT_TRUE(emptyStart.isErr());
    EXPECT_EQ(emptyStart.error(), Error::InvalidGraph);

    snf::AsyncTaskSequence sequence;
    const auto a = sequence.addTask(std::make_shared<LambdaAsyncTask>(noop));
    const auto b = sequence.addTask(std::make_shared<LambdaAsyncTask>(noop));

    const auto self = sequence.addDependency(a, a);
    ASSERT_TRUE(self.isErr());
    EXPECT_EQ(self.error(), Error::SelfDependency);

    const auto unknown = sequence.addDependency(a, 99);
    ASSERT_TRUE(unknown.isErr());
    EXPECT_EQ(unknown.error(), Error::UnknownTask);

    ASSERT_TRUE(sequence.addDependency(a, b));
    ASSERT_TRUE(sequence.addDependency(b, a));  // Accepted: a cycle is only found by start().
    const auto cyclic = sequence.start(&pool);
    ASSERT_TRUE(cyclic.isErr());
    EXPECT_EQ(cyclic.error(), Error::InvalidGraph);

    snf::AsyncTaskSequence valid;
    valid.addTask(std::make_shared<LambdaAsyncTask>(noop));
    const auto nullPool = valid.start(nullptr);
    ASSERT_TRUE(nullPool.isErr());
    EXPECT_EQ(nullPool.error(), Error::NullPool);
}

TEST(AsyncTaskSequenceTests, aRunningSequenceRejectsStartAndNewDependencies)
{
    std::atomic<bool> release{false};
    snf::AsyncTaskSequence sequence;
    const auto first = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }));
    const auto second = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {}));

    snf::ThreadPool pool(1);
    ASSERT_TRUE(sequence.start(&pool));
    struct Release {
        std::atomic<bool>& flag;
        ~Release() { flag = true; }
    } releaseOnExit{release};

    const auto again = sequence.start(&pool);
    ASSERT_TRUE(again.isErr());
    EXPECT_EQ(again.error(), snf::SequenceError::AlreadyRunning);
    const auto late = sequence.addDependency(first, second);
    ASSERT_TRUE(late.isErr());
    EXPECT_EQ(late.error(), snf::SequenceError::AlreadyRunning);

    release = true;
    sequence.wait();
}

TEST(AsyncTaskSequenceTests, multipleTerminalTasksAreValidButCyclesAreRejected)
{
    snf::AsyncTaskSequence multipleTerminals;
    const auto root = multipleTerminals.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {}));
    const auto first = multipleTerminals.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {}));
    const auto second = multipleTerminals.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {}));

    ASSERT_TRUE(multipleTerminals.addDependency(root, first));
    ASSERT_TRUE(multipleTerminals.addDependency(root, second));
    EXPECT_TRUE(multipleTerminals.hasValidGraph());

    snf::AsyncTaskSequence cycle;
    const auto a = cycle.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {}));
    const auto b = cycle.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {}));
    ASSERT_TRUE(cycle.addDependency(a, b));
    ASSERT_TRUE(cycle.addDependency(b, a));
    EXPECT_FALSE(cycle.hasValidGraph());
}

// ---- Failure model: a failed task is exposed by the sequence and cancels its dependents. ----

namespace {

using TaskId = snf::AsyncTaskSequence::TaskId;

const auto okBody = [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {};

std::shared_ptr<LambdaAsyncTask> countingTask(std::atomic<int>& runs)
{
    return std::make_shared<LambdaAsyncTask>(
        [&runs](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) { ++runs; });
}

std::shared_ptr<LambdaAsyncTask> throwingTask(std::atomic<int>& runs)
{
    return std::make_shared<LambdaAsyncTask>(
        [&runs](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
            ++runs;
            throw std::runtime_error("boom");
        });
}

// Origin of a dependency failure, or invalidTaskId when @p error is something else.
TaskId dependencyOrigin(const std::exception_ptr& error)
{
    try {
        std::rethrow_exception(error);
    } catch (const snf::DependencyFailedError& e) {
        return e.origin;
    } catch (...) {
    }
    return snf::AsyncTaskSequence::invalidTaskId;
}

}  // namespace

TEST(AsyncTaskSequenceFailureTests, aThrowingTaskFailsAndKeepsItsException)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    std::atomic<int> finishedSignals{0};
    const auto a = sequence.addTask(throwingTask(runs));
    sequence.finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_TRUE(sequence.isFinished());
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence.failedTaskCount(), 1U);
    ASSERT_TRUE(sequence.taskError(a));
    try {
        std::rethrow_exception(sequence.taskError(a));
        FAIL() << "taskError must hold the original exception";
    } catch (const std::runtime_error& e) {
        EXPECT_STREQ(e.what(), "boom");
    }
}

TEST(AsyncTaskSequenceFailureTests, aFailedTaskCancelsTheWholeChainBehindIt)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> failingRuns{0};
    std::atomic<int> otherRuns{0};
    std::atomic<int> finishedSignals{0};
    const auto a = sequence.addTask(throwingTask(failingRuns));
    const auto b = sequence.addTask(countingTask(otherRuns));
    const auto c = sequence.addTask(countingTask(otherRuns));
    ASSERT_TRUE(sequence.addDependency(a, b));
    ASSERT_TRUE(sequence.addDependency(b, c));
    sequence.finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(failingRuns.load(), 1);
    EXPECT_EQ(otherRuns.load(), 0);
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence.failedTaskCount(), 3U);
    ASSERT_TRUE(sequence.taskError(b));
    ASSERT_TRUE(sequence.taskError(c));
    EXPECT_EQ(dependencyOrigin(sequence.taskError(b)), a);
    EXPECT_EQ(dependencyOrigin(sequence.taskError(c)), a);
}

TEST(AsyncTaskSequenceFailureTests, inADiamondOnlyTheBranchBehindTheFailureIsCancelled)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    std::atomic<int> failingRuns{0};
    const auto a = sequence.addTask(countingTask(runs));
    const auto b = sequence.addTask(throwingTask(failingRuns));
    const auto c = sequence.addTask(countingTask(runs));
    const auto d = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(a, b));
    ASSERT_TRUE(sequence.addDependency(a, c));
    ASSERT_TRUE(sequence.addDependency(b, d));
    ASSERT_TRUE(sequence.addDependency(c, d));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(runs.load(), 2);  // a and c ran; d did not.
    EXPECT_FALSE(sequence.taskError(a));
    EXPECT_FALSE(sequence.taskError(c));
    ASSERT_TRUE(sequence.taskError(d));
    EXPECT_EQ(dependencyOrigin(sequence.taskError(d)), b);
    EXPECT_EQ(sequence.failedTaskCount(), 2U);
}

TEST(AsyncTaskSequenceFailureTests, aFailureDoesNotStopAnIndependentBranch)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> failingRuns{0};
    std::atomic<int> healthyRuns{0};
    const auto bad = sequence.addTask(throwingTask(failingRuns));
    const auto good = sequence.addTask(countingTask(healthyRuns));
    const auto afterGood = sequence.addTask(countingTask(healthyRuns));
    ASSERT_TRUE(sequence.addDependency(good, afterGood));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(healthyRuns.load(), 2);
    EXPECT_TRUE(sequence.taskError(bad));
    EXPECT_FALSE(sequence.taskError(good));
    EXPECT_FALSE(sequence.taskError(afterGood));
    EXPECT_EQ(sequence.finishedTaskCount(), 2U);
    EXPECT_EQ(sequence.failedTaskCount(), 1U);
}

TEST(AsyncTaskSequenceFailureTests, aPoolThatRefusesTheTaskFailsItWithThePoolError)
{
    snf::ThreadPool pool(1);
    pool.shutdown();
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    std::atomic<int> finishedSignals{0};
    const auto a = sequence.addTask(countingTask(runs));
    const auto b = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(a, b));
    sequence.finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(runs.load(), 0);
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence.finishedTaskCount(), 0U);
    ASSERT_TRUE(sequence.taskError(a));
    try {
        std::rethrow_exception(sequence.taskError(a));
        FAIL() << "taskError must hold the PoolError";
    } catch (const snf::PoolError& e) {
        EXPECT_EQ(e, snf::PoolError::Stopped);
    }
    EXPECT_EQ(dependencyOrigin(sequence.taskError(b)), a);
    EXPECT_EQ(sequence.output(a).dependencyTaskIds().size(), 0U);
}

TEST(AsyncTaskSequenceFailureTests, aSequenceWithoutFailuresKeepsTheOldBehaviour)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    const auto a = sequence.addTask(std::make_shared<LambdaAsyncTask>(okBody));
    const auto b = sequence.addTask(std::make_shared<LambdaAsyncTask>(okBody));
    ASSERT_TRUE(sequence.addDependency(a, b));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(sequence.finishedTaskCount(), 2U);
    EXPECT_EQ(sequence.failedTaskCount(), 0U);
    EXPECT_FALSE(sequence.taskError(a));
    EXPECT_FALSE(sequence.taskError(b));
}

TEST(AsyncTaskSequenceFailureTests, eachTaskEmitsEitherTaskFinishedOrTaskFailedOnce)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    const auto a = sequence.addTask(countingTask(runs));
    const auto b = sequence.addTask(throwingTask(runs));
    const auto c = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(b, c));

    std::mutex mutex;
    std::vector<TaskId> finishedIds;
    std::vector<TaskId> failedIds;
    sequence.taskFinished.connect([&](TaskId id) {
        std::lock_guard<std::mutex> lock(mutex);
        finishedIds.push_back(id);
    });
    sequence.taskFailed.connect([&](TaskId id) {
        std::lock_guard<std::mutex> lock(mutex);
        failedIds.push_back(id);
    });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(finishedIds, std::vector<TaskId>{a});
    std::sort(failedIds.begin(), failedIds.end());
    EXPECT_EQ(failedIds, (std::vector<TaskId>{b, c}));
}

TEST(AsyncTaskSequenceFailureTests, finishedAndFailedCountsAddUpToTheTotal)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    const auto a = sequence.addTask(countingTask(runs));
    const auto b = sequence.addTask(throwingTask(runs));
    const auto c = sequence.addTask(countingTask(runs));
    const auto d = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(a, c));
    ASSERT_TRUE(sequence.addDependency(b, d));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(sequence.finishedTaskCount() + sequence.failedTaskCount(), sequence.taskCount());
}

TEST(AsyncTaskSequenceFailureTests, startingAgainClearsTheFailureState)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<bool> shouldThrow{true};
    const auto a = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
            if (shouldThrow.load()) {
                throw std::runtime_error("first run fails");
            }
        }));
    std::atomic<int> runs{0};
    const auto b = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(a, b));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();
    ASSERT_EQ(sequence.failedTaskCount(), 2U);

    shouldThrow = false;
    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(sequence.failedTaskCount(), 0U);
    EXPECT_EQ(sequence.finishedTaskCount(), 2U);
    EXPECT_FALSE(sequence.taskError(a));
    EXPECT_FALSE(sequence.taskError(b));
    EXPECT_EQ(runs.load(), 1);
}

// ---- Edge cases and stress. ----

namespace {

class NoopRunnable final : public snf::Runnable
{
protected:
    void run() override {}
};

// Spins until @p flag is true, with a deadline so a bug cannot hang the suite.
bool waitUntil(const std::atomic<bool>& flag, std::chrono::milliseconds limit = std::chrono::seconds(5))
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!flag.load()) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

}  // namespace

TEST(AsyncTaskSequenceEdgeTests, waitReturnsOnlyAfterFinishedHandlersRan)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<bool> handlerDone{false};
    sequence.addTask(std::make_shared<LambdaAsyncTask>(okBody));
    sequence.finished.connect([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        handlerDone = true;
    });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_TRUE(handlerDone.load());
    pool.waitForDone();
}

TEST(AsyncTaskSequenceEdgeTests, waitReturnsOnlyAfterTaskSignalsRanForTheLastTask)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> handlersDone{0};
    std::atomic<int> runs{0};
    sequence.addTask(throwingTask(runs));
    sequence.taskFailed.connect([&](TaskId) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        ++handlersDone;
    });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_EQ(handlersDone.load(), 1);
    pool.waitForDone();
}

TEST(AsyncTaskSequenceEdgeTests, destroyingTheSequenceRightAfterWaitIsSafe)
{
    snf::ThreadPool pool(4);
    std::atomic<int> handlers{0};
    for (int i = 0; i < 300; ++i) {
        auto sequence = std::make_unique<snf::AsyncTaskSequence>();
        const auto a = sequence->addTask(std::make_shared<LambdaAsyncTask>(okBody));
        const auto b = sequence->addTask(std::make_shared<LambdaAsyncTask>(okBody));
        ASSERT_TRUE(sequence->addDependency(a, b));
        sequence->finished.connect([&]() { ++handlers; });
        sequence->taskFinished.connect([&](TaskId) { ++handlers; });
        ASSERT_TRUE(sequence->start(&pool));
        sequence->wait();
        sequence.reset();  // Must not race with a signal still being emitted.
    }
    pool.waitForDone();
    EXPECT_EQ(handlers.load(), 300 * 3);
}

TEST(AsyncTaskSequenceEdgeTests, aCancelledTaskWaitsForItsSlowSiblingBeforeFinishing)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<bool> releaseSlow{false};
    std::atomic<int> failingRuns{0};
    std::atomic<int> dependentRuns{0};
    std::atomic<int> finishedSignals{0};
    std::atomic<bool> slowDone{false};

    const auto bad = sequence.addTask(throwingTask(failingRuns));
    const auto slow = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
            while (!releaseSlow.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            slowDone = true;
        }));
    const auto join = sequence.addTask(countingTask(dependentRuns));
    ASSERT_TRUE(sequence.addDependency(bad, join));
    ASSERT_TRUE(sequence.addDependency(slow, join));
    sequence.finished.connect([&]() {
        EXPECT_TRUE(slowDone.load()) << "finished() fired while a task was still running";
        ++finishedSignals;
    });

    ASSERT_TRUE(sequence.start(&pool));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_TRUE(sequence.isRunning());
    EXPECT_EQ(finishedSignals.load(), 0);

    releaseSlow = true;
    sequence.wait();
    pool.waitForDone();

    EXPECT_EQ(dependentRuns.load(), 0);  // The slow task finishing must not schedule the cancelled join.
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence.finishedTaskCount(), 1U);
    EXPECT_EQ(sequence.failedTaskCount(), 2U);
    EXPECT_EQ(dependencyOrigin(sequence.taskError(join)), bad);
}

TEST(AsyncTaskSequenceEdgeTests, twoFailuresCancelTheSharedDependentOnlyOnce)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    std::atomic<int> failedSignals{0};
    const auto b = sequence.addTask(throwingTask(runs));
    const auto c = sequence.addTask(throwingTask(runs));
    const auto d = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(b, d));
    ASSERT_TRUE(sequence.addDependency(c, d));
    sequence.taskFailed.connect([&](TaskId) { ++failedSignals; });

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();
    pool.waitForDone();

    EXPECT_EQ(sequence.failedTaskCount(), 3U);
    EXPECT_EQ(failedSignals.load(), 3);
    const TaskId origin = dependencyOrigin(sequence.taskError(d));
    EXPECT_TRUE(origin == b || origin == c);
    EXPECT_EQ(runs.load(), 2);
}

TEST(AsyncTaskSequenceEdgeTests, aTaskThatThrowsAfterWritingOutputLeavesNoOutput)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    const auto a = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext& output) {
            output.set("partial", 1);
            throw std::runtime_error("late failure");
        }));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_FALSE(sequence.output(a).contains("partial"));
}

TEST(AsyncTaskSequenceEdgeTests, anExceptionThatIsNotAStdExceptionIsKept)
{
    snf::ThreadPool pool(1);
    snf::AsyncTaskSequence sequence;
    const auto a = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) { throw 42; }));

    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    ASSERT_TRUE(sequence.taskError(a));
    try {
        std::rethrow_exception(sequence.taskError(a));
        FAIL() << "expected the int";
    } catch (int value) {
        EXPECT_EQ(value, 42);
    }
}

TEST(AsyncTaskSequenceEdgeTests, stateAfterAFailedRunIsFinishedAndNotRunning)
{
    snf::ThreadPool pool(1);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    sequence.addTask(throwingTask(runs));

    EXPECT_EQ(sequence.failedTaskCount(), 0U);
    EXPECT_FALSE(sequence.isFinished());
    ASSERT_TRUE(sequence.start(&pool));
    sequence.wait();

    EXPECT_FALSE(sequence.isRunning());
    EXPECT_TRUE(sequence.isFinished());
}

TEST(AsyncTaskSequenceEdgeTests, queriesWithUnknownIdsAreHarmless)
{
    snf::AsyncTaskSequence sequence;
    EXPECT_FALSE(sequence.taskError(0));
    EXPECT_FALSE(sequence.taskError(snf::AsyncTaskSequence::invalidTaskId));
    EXPECT_EQ(sequence.output(7).dependencyTaskIds().size(), 0U);
    EXPECT_EQ(sequence.addTask(nullptr), snf::AsyncTaskSequence::invalidTaskId);
    EXPECT_EQ(sequence.taskCount(), 0U);
}

TEST(AsyncTaskSequenceEdgeTests, addTaskIsRefusedWhileRunning)
{
    snf::ThreadPool pool(1);
    snf::AsyncTaskSequence sequence;
    std::atomic<bool> release{false};
    sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }));
    ASSERT_TRUE(sequence.start(&pool));
    struct Release {
        std::atomic<bool>& flag;
        ~Release() { flag = true; }
    } releaseOnExit{release};

    EXPECT_EQ(sequence.addTask(std::make_shared<LambdaAsyncTask>(okBody)),
              snf::AsyncTaskSequence::invalidTaskId);
    EXPECT_EQ(sequence.taskCount(), 1U);
    release = true;
    sequence.wait();
}

TEST(AsyncTaskSequenceEdgeTests, aPoolShuttingDownMidRunFailsTheTasksItRefuses)
{
    snf::ThreadPool pool(1);
    snf::AsyncTaskSequence sequence;
    std::atomic<bool> release{false};
    std::atomic<bool> started{false};
    std::atomic<int> runs{0};
    const auto a = sequence.addTask(std::make_shared<LambdaAsyncTask>(
        [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
            started = true;
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }));
    const auto b = sequence.addTask(countingTask(runs));
    ASSERT_TRUE(sequence.addDependency(a, b));

    ASSERT_TRUE(sequence.start(&pool));
    ASSERT_TRUE(waitUntil(started));

    std::thread shutdownThread([&]() { pool.shutdown(); });
    // shutdown() refuses new work before it joins; wait until that is visible.
    std::atomic<bool> refusing{false};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pool.start(std::make_shared<NoopRunnable>()).isErr()) {
            refusing = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_TRUE(refusing.load());
    release = true;
    shutdownThread.join();
    sequence.wait();

    EXPECT_EQ(runs.load(), 0);
    EXPECT_EQ(sequence.finishedTaskCount(), 1U);
    // b itself was refused by the pool, so it holds the PoolError, not a dependency error.
    ASSERT_TRUE(sequence.taskError(b));
    try {
        std::rethrow_exception(sequence.taskError(b));
        FAIL() << "expected a PoolError";
    } catch (const snf::PoolError& e) {
        EXPECT_EQ(e, snf::PoolError::Stopped);
    }
}

TEST(AsyncTaskSequenceEdgeTests, aFinishedHandlerCanStartTheSequenceAgain)
{
    snf::ThreadPool pool(2);
    snf::AsyncTaskSequence sequence;
    std::atomic<int> runs{0};
    sequence.addTask(countingTask(runs));
    std::atomic<int> rounds{0};
    sequence.finished.connect([&]() {
        if (++rounds < 3) {
            EXPECT_TRUE(sequence.start(&pool));
        }
    });

    ASSERT_TRUE(sequence.start(&pool));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (rounds.load() < 3 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    sequence.wait();
    pool.waitForDone();

    EXPECT_EQ(rounds.load(), 3);
    EXPECT_EQ(runs.load(), 3);
    EXPECT_EQ(sequence.finishedTaskCount(), 1U);
}

TEST(AsyncTaskSequenceEdgeTests, randomGraphsWithFailuresKeepTheirInvariants)
{
    snf::ThreadPool pool(4);
    for (int round = 0; round < 40; ++round) {
        snf::AsyncTaskSequence sequence;
        constexpr int taskTotal = 60;
        std::vector<std::atomic<int>> ran(taskTotal);
        std::vector<std::vector<int>> deps(taskTotal);
        std::vector<char> shouldFail(taskTotal, 0);
        std::vector<TaskId> ids;

        std::uint32_t seed = 12345u + static_cast<std::uint32_t>(round) * 7919u;
        const auto next = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };

        for (int i = 0; i < taskTotal; ++i) {
            shouldFail[i] = next() % 7 == 0;
            ran[i] = 0;
            ids.push_back(sequence.addTask(std::make_shared<LambdaAsyncTask>(
                [&ran, &shouldFail, i](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
                    ++ran[i];
                    if (shouldFail[i]) {
                        throw std::runtime_error("random failure");
                    }
                })));
        }
        for (int i = 1; i < taskTotal; ++i) {
            const int edges = static_cast<int>(next() % 3);
            for (int e = 0; e < edges; ++e) {
                const int from = static_cast<int>(next() % static_cast<unsigned>(i));
                if (sequence.addDependency(ids[from], ids[i])) {
                    deps[i].push_back(from);
                }
            }
        }

        std::atomic<int> finishedSignals{0};
        std::atomic<int> taskSignals{0};
        sequence.finished.connect([&]() { ++finishedSignals; });
        sequence.taskFinished.connect([&](TaskId) { ++taskSignals; });
        sequence.taskFailed.connect([&](TaskId) { ++taskSignals; });

        ASSERT_TRUE(sequence.start(&pool));
        sequence.wait();

        EXPECT_EQ(finishedSignals.load(), 1);
        EXPECT_EQ(taskSignals.load(), taskTotal);
        EXPECT_EQ(sequence.finishedTaskCount() + sequence.failedTaskCount(),
                  static_cast<std::size_t>(taskTotal));

        // Expected outcome, computed in topological order (ids are already ordered).
        std::vector<char> failed(taskTotal, 0);
        for (int i = 0; i < taskTotal; ++i) {
            bool cancelled = false;
            for (const int d : deps[i]) {
                cancelled = cancelled || failed[d];
            }
            failed[i] = cancelled || shouldFail[i];
            EXPECT_EQ(ran[i].load(), cancelled ? 0 : 1) << "round " << round << " task " << i;
            EXPECT_EQ(static_cast<bool>(sequence.taskError(ids[i])), static_cast<bool>(failed[i]))
                << "round " << round << " task " << i;
        }
        pool.waitForDone();
    }
}

// ---- Handlers that throw, and one AsyncTask shared by many nodes. ----

namespace {

// Runs @p sequence.wait() on a helper thread so a hang fails the test instead of the suite.
// On a timeout the sequence is leaked on purpose: destroying it would hang as well.
bool waitsWithin(std::unique_ptr<snf::AsyncTaskSequence>& sequence, std::chrono::milliseconds limit)
{
    auto* raw = sequence.get();
    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    std::thread([raw, done]() {
        raw->wait();
        done->set_value();
    }).detach();
    if (future.wait_for(limit) == std::future_status::ready) {
        return true;
    }
    (void)sequence.release();
    return false;
}

}  // namespace

TEST(AsyncTaskSequenceHandlerTests, aThrowingTaskFinishedHandlerDoesNotStallTheSequence)
{
    snf::ThreadPool pool(2);
    auto sequence = std::make_unique<snf::AsyncTaskSequence>();
    std::atomic<int> runs{0};
    std::atomic<int> finishedSignals{0};
    const auto a = sequence->addTask(countingTask(runs));
    const auto b = sequence->addTask(countingTask(runs));
    ASSERT_TRUE(sequence->addDependency(a, b));
    sequence->taskFinished.connect([](TaskId) { throw std::runtime_error("handler bug"); });
    sequence->finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence->start(&pool));

    ASSERT_TRUE(waitsWithin(sequence, std::chrono::seconds(5))) << "wait() hung after a handler threw";
    EXPECT_EQ(runs.load(), 2);  // b still ran after a's handler threw.
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence->finishedTaskCount(), 2U);
}

TEST(AsyncTaskSequenceHandlerTests, aThrowingTaskFailedHandlerStillCancelsAndFinishes)
{
    snf::ThreadPool pool(2);
    auto sequence = std::make_unique<snf::AsyncTaskSequence>();
    std::atomic<int> runs{0};
    std::atomic<int> failedSeen{0};
    std::atomic<int> finishedSignals{0};
    const auto a = sequence->addTask(throwingTask(runs));
    const auto b = sequence->addTask(countingTask(runs));
    ASSERT_TRUE(sequence->addDependency(a, b));
    sequence->taskFailed.connect([&](TaskId) {
        ++failedSeen;
        throw std::runtime_error("handler bug");
    });
    sequence->finished.connect([&]() { ++finishedSignals; });

    ASSERT_TRUE(sequence->start(&pool));

    ASSERT_TRUE(waitsWithin(sequence, std::chrono::seconds(5))) << "wait() hung after a handler threw";
    EXPECT_EQ(failedSeen.load(), 2);  // Both a and the cancelled b were announced.
    EXPECT_EQ(finishedSignals.load(), 1);
    EXPECT_EQ(sequence->failedTaskCount(), 2U);
}

TEST(AsyncTaskSequenceHandlerTests, aThrowingFinishedHandlerDoesNotStallWait)
{
    snf::ThreadPool pool(2);
    auto sequence = std::make_unique<snf::AsyncTaskSequence>();
    std::atomic<int> runs{0};
    sequence->addTask(countingTask(runs));
    sequence->finished.connect([]() { throw std::runtime_error("handler bug"); });

    ASSERT_TRUE(sequence->start(&pool));

    ASSERT_TRUE(waitsWithin(sequence, std::chrono::seconds(5))) << "wait() hung after a handler threw";
    EXPECT_TRUE(sequence->isFinished());
}

TEST(AsyncTaskSequenceHandlerTests, theSameTaskObjectInManyNodesKeepsEachRunsOwnError)
{
    snf::ThreadPool pool(4);
    for (int round = 0; round < 30; ++round) {
        std::atomic<int> calls{0};
        std::atomic<int> throws{0};
        auto shared = std::make_shared<LambdaAsyncTask>(
            [&](const snf::AsyncTaskContext&, snf::AsyncTaskContext&) {
                if (calls++ % 2 == 1) {
                    ++throws;
                    throw std::runtime_error("odd call");
                }
            });

        snf::AsyncTaskSequence sequence;
        constexpr int nodes = 40;
        for (int i = 0; i < nodes; ++i) {
            ASSERT_NE(sequence.addTask(shared), snf::AsyncTaskSequence::invalidTaskId);
        }

        ASSERT_TRUE(sequence.start(&pool));
        sequence.wait();

        EXPECT_EQ(calls.load(), nodes);
        EXPECT_EQ(sequence.failedTaskCount(), static_cast<std::size_t>(throws.load()))
            << "round " << round << ": a run's exception was lost or attributed to another node";
        EXPECT_EQ(sequence.finishedTaskCount() + sequence.failedTaskCount(), static_cast<std::size_t>(nodes));
    }
}

TEST(AsyncTaskSequenceHandlerTests, aThrowingAsyncTaskFinishedHandlerDoesNotStallTheSequence)
{
    snf::ThreadPool pool(2);
    auto sequence = std::make_unique<snf::AsyncTaskSequence>();
    std::atomic<int> runs{0};
    auto first = countingTask(runs);
    first->finished.connect([]() { throw std::runtime_error("handler bug"); });
    const auto a = sequence->addTask(first);
    const auto b = sequence->addTask(countingTask(runs));
    ASSERT_TRUE(sequence->addDependency(a, b));

    ASSERT_TRUE(sequence->start(&pool));

    ASSERT_TRUE(waitsWithin(sequence, std::chrono::seconds(5))) << "wait() hung after a handler threw";
    EXPECT_EQ(runs.load(), 2);
    EXPECT_EQ(sequence->finishedTaskCount(), 2U);
}
