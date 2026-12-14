// What a node may expect from its owners while it moves from one to another.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <string>
#include <thread>

#include "SNFCore/Application.h"
#include "SNFCore/Connection.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class Probe final : public PooledNode
{
public:
    explicit Probe(std::atomic<bool>* destroyed = nullptr) : m_destroyed(destroyed) {}
    ~Probe() override
    {
        if (m_destroyed) {
            m_destroyed->store(true);
        }
    }

    std::string log;  // only touched inside the owner

private:
    std::atomic<bool>* m_destroyed;
};

class HandoffFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }
    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    // Turns the main loop until @p predicate holds.
    bool pumpUntil(const std::function<bool()>& predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (std::chrono::steady_clock::now() < deadline) {
            app->loopOnce();
            if (predicate()) {
                return true;
            }
            std::this_thread::sleep_for(1ms);
        }
        return false;
    }

    // Runs, inside the node's owner, a slot that moves it with @p move and goes
    // on working for a while. Returns whether another slot of the node ran
    // before that first one had finished.
    bool overlapsAfter(Probe* node, const std::function<bool(Probe&)>& move)
    {
        std::atomic<bool> nextRan{false};
        std::atomic<bool> overlapped{false};
        std::atomic<bool> done{false};
        Signal<> go;
        Signal<> next;
        next.connect(NodePtr<Probe>(node), [&](Probe&) { nextRan = true; });
        go.connect(
            NodePtr<Probe>(node),
            [&](Probe& self) {
                EXPECT_TRUE(move(self));
                next.emit();
                const auto deadline = std::chrono::steady_clock::now() + 100ms;
                while (! nextRan && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(1ms);
                }
                overlapped = nextRan.load();
                done = true;
            },
            ConnectionType::Queued);
        go.emit();
        EXPECT_TRUE(pumpUntil([&]() { return done && nextRan; }));
        return overlapped;
    }

    // Queues A and B, moves the node and then emits C.
    std::string orderAcross(const std::function<bool(Probe&)>& move)
    {
        auto* node = new Probe();
        std::atomic<bool> done{false};
        Signal<char> value;
        value.connect(
            NodePtr<Probe>(node),
            [&](Probe& self, char letter) {
                self.log += letter;
                done = self.log.size() == 3;
            },
            ConnectionType::Queued);
        value.emit('A');
        value.emit('B');
        EXPECT_TRUE(move(*node));
        value.emit('C');
        EXPECT_TRUE(pumpUntil([&]() { return done.load(); }));
        return node->log;
    }

    Application* app = nullptr;
};

TEST_F(HandoffFixture, noOverlapMovingFromMainToThePool)
{
    EXPECT_FALSE(overlapsAfter(new Probe(), [](Probe& self) { return self.moveToTaskPool(); }));
}

TEST_F(HandoffFixture, noOverlapMovingFromThePoolToMain)
{
    const std::thread::id main = std::this_thread::get_id();
    auto* node = new Probe();
    ASSERT_TRUE(node->moveToTaskPool());

    EXPECT_FALSE(overlapsAfter(node, [main](Probe& self) { return self.moveToThread(main); }));
}

TEST_F(HandoffFixture, noOverlapMovingToAnotherThread)
{
    ThreadPool pool(1);
    const std::thread::id worker = pool.workerThreadIds().at(0);

    EXPECT_FALSE(overlapsAfter(new Probe(), [worker](Probe& self) { return self.moveToThread(worker); }));
}

TEST_F(HandoffFixture, deleteLaterWaitsForTheSlotThatIsMovingTheNode)
{
    std::atomic<bool> destroyed{false};
    std::atomic<bool> destroyedUnderTheSlot{false};
    auto* node = new Probe(&destroyed);
    Signal<> go;
    go.connect(
        NodePtr<Probe>(node),
        [&](Probe& self) {
            ASSERT_TRUE(self.moveToTaskPool());
            std::thread([&self]() { self.deleteLater(); }).join();
            const auto deadline = std::chrono::steady_clock::now() + 100ms;
            while (! destroyed && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(1ms);
            }
            destroyedUnderTheSlot = destroyed.load();
        },
        ConnectionType::Queued);
    go.emit();

    ASSERT_TRUE(pumpUntil([&]() { return destroyed.load(); }));
    EXPECT_FALSE(destroyedUnderTheSlot.load());
}

TEST_F(HandoffFixture, queuedOrderSurvivesMovingToThePool)
{
    EXPECT_EQ(orderAcross([](Probe& node) { return node.moveToTaskPool(); }), "ABC");
}

TEST_F(HandoffFixture, queuedOrderSurvivesMovingToAnotherThread)
{
    ThreadPool pool(1);
    const std::thread::id worker = pool.workerThreadIds().at(0);

    EXPECT_EQ(orderAcross([worker](Probe& node) { return node.moveToThread(worker); }), "ABC");
}

}  // namespace
