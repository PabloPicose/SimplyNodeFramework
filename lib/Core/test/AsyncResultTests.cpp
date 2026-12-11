#include <gtest/gtest.h>

#include "SNFCore/Application.h"
#include "SNFCore/AsyncResult.h"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

using namespace snf;

namespace {

class Context final : public Node
{
protected:
    void update() override {}
};

class AsyncResultTest : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = std::make_unique<Application>(0, nullptr);
        context = new Context();
    }

    void TearDown() override
    {
        delete context;
        app.reset();
    }

    void spin()
    {
        for (int i = 0; i < 10; ++i) {
            app->loopOnce();
        }
    }

    std::unique_ptr<Application> app;
    Context* context = nullptr;
};

}  // namespace

TEST_F(AsyncResultTest, NeverRunsInsideThenOrResolve)
{
    AsyncPromise<int> before;
    AsyncPromise<int> after;
    int sum = 0;

    before.resolve(1);
    before.result().then(context, [&](int value) { sum += value; });
    after.result().then(context, [&](int value) { sum += value; });
    after.resolve(2);
    after.resolve(100);  // Ignored.
    EXPECT_EQ(sum, 0);

    spin();
    EXPECT_EQ(sum, 3);
}

TEST_F(AsyncResultTest, ResolvedFromAnotherThreadRunsOnTheContextThread)
{
    AsyncPromise<int> promise;
    std::optional<std::thread::id> ranOn;
    promise.result().then(context, [&](int) { ranOn = std::this_thread::get_id(); });

    std::thread([promise]() { promise.resolve(1); }).join();
    spin();

    EXPECT_EQ(ranOn, std::this_thread::get_id());
}

TEST_F(AsyncResultTest, ChainsValuesVoidAndNestedResults)
{
    AsyncPromise<std::unique_ptr<int>> first;
    AsyncPromise<std::string> inner;
    std::string received;

    first.result()
        .then(context, [](std::unique_ptr<int> value) { return *value + 1; })
        .then(context,
              [&](int value) {
                  received = std::to_string(value);
                  return inner.result();
              })
        .then(context, [&](std::string value) { received += value; })
        .then(context, [&]() { received += "!"; });

    first.resolve(std::make_unique<int>(1));
    spin();
    EXPECT_EQ(received, "2");

    inner.resolve("x");
    spin();
    EXPECT_EQ(received, "2x!");
}

TEST_F(AsyncResultTest, ADestroyedContextStopsTheChain)
{
    AsyncPromise<void> promise;
    auto* shortLived = new Context();
    auto captured = std::make_shared<int>(0);
    const std::weak_ptr<int> watch = captured;
    bool ran = false;

    promise.result()
        .then(shortLived, [&ran, captured]() { ran = true; })
        .then(context, [&ran, captured]() { ran = true; });
    captured.reset();

    delete shortLived;
    promise.resolve();
    spin();

    EXPECT_FALSE(ran);
    EXPECT_TRUE(watch.expired());
}

TEST_F(AsyncResultTest, TakesOnlyOneContinuation)
{
    AsyncPromise<void> promise;
    promise.result().then(context, []() {});

    EXPECT_THROW(promise.result().then(context, []() {}), std::logic_error);
}
