// What a node may expect from its owners while it moves from one to another.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <stdexcept>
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

    std::string log;                    // only touched inside the owner
    std::atomic<int> hooksOffOwner{0};  // onMovedToThread() calls made outside the current owner
    std::atomic<int> hooks{0};

protected:
    void onMovedToThread(EventLoop* /*oldLoop*/) override
    {
        ++hooks;
        const Executor* owner = NodePtr<Probe>(this).ownerExecutor();
        if (! owner || ! owner->isCurrent()) {
            ++hooksOffOwner;
        }
    }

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

    EXPECT_FALSE(overlapsAfter(node, [main](Probe& self) { return self.moveToThread(main).isOk(); }));
}

TEST_F(HandoffFixture, noOverlapMovingToAnotherThread)
{
    ThreadPool pool(1);
    const std::thread::id worker = pool.workerThreadIds().at(0);

    EXPECT_FALSE(overlapsAfter(new Probe(), [worker](Probe& self) { return self.moveToThread(worker).isOk(); }));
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

    EXPECT_EQ(orderAcross([worker](Probe& node) { return node.moveToThread(worker).isOk(); }), "ABC");
}

// The slot runs on the caller, outside any task of the node's owner.
TEST_F(HandoffFixture, noOverlapWhenTheMovingSlotIsCalledOutsideAnyTask)
{
    for (const ConnectionType type : {ConnectionType::Auto, ConnectionType::Direct}) {
        auto* node = new Probe();
        std::atomic<bool> nextRan{false};
        std::atomic<bool> overlapped{false};
        Signal<> go;
        Signal<> next;
        next.connect(NodePtr<Probe>(node), [&](Probe&) { nextRan = true; });
        go.connect(
            NodePtr<Probe>(node),
            [&](Probe& self) {
                EXPECT_TRUE(self.moveToTaskPool());
                next.emit();
                const auto deadline = std::chrono::steady_clock::now() + 100ms;
                while (! nextRan && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(1ms);
                }
                overlapped = nextRan.load();
            },
            type);

        go.emit();  // straight from here: no event loop is dispatching

        EXPECT_TRUE(pumpUntil([&]() { return nextRan.load(); }));
        EXPECT_FALSE(overlapped.load()) << (type == ConnectionType::Auto ? "Auto" : "Direct");
    }
}

// Another node of the owner re-parents a node whose last slot is still running there.
TEST_F(HandoffFixture, noOverlapWhenSetParentMovesANodeStillInTransit)
{
    ThreadPool threads(1);
    const std::thread::id worker = threads.workerThreadIds().at(0);
    auto* parent = new Probe();
    ASSERT_TRUE(parent->moveToTaskPool());
    auto* helper = new Probe();
    ASSERT_TRUE(helper->moveToThread(worker));
    auto* node = new Probe();

    std::atomic<bool> nextRan{false};
    std::atomic<bool> overlapped{false};
    std::atomic<bool> done{false};
    Signal<> go;
    Signal<> next;
    Signal<> act;
    next.connect(NodePtr<Probe>(node), [&](Probe&) { nextRan = true; });
    act.connect(NodePtr<Probe>(helper), [&](Probe&) {
        node->setParent(parent);  // the helper is in the node's current owner
        next.emit();
    });
    go.connect(
        NodePtr<Probe>(node),
        [&](Probe& self) {
            EXPECT_TRUE(self.moveToThread(worker));
            act.emit();
            const auto deadline = std::chrono::steady_clock::now() + 200ms;
            while (! nextRan && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(1ms);
            }
            overlapped = nextRan.load();
            done = true;
        },
        ConnectionType::Queued);
    go.emit();

    EXPECT_TRUE(pumpUntil([&]() { return done && nextRan; }));
    EXPECT_FALSE(overlapped.load());
}

// The node moves on before the hook of its first move has run.
TEST_F(HandoffFixture, onMovedToThreadNeverRunsOutsideTheCurrentOwner)
{
    ThreadPool threads(1);
    const std::thread::id worker = threads.workerThreadIds().at(0);
    const std::thread::id main = std::this_thread::get_id();
    auto* helper = new Probe();
    ASSERT_TRUE(helper->moveToThread(worker));
    auto* node = new Probe();

    std::atomic<bool> release{false};
    std::atomic<bool> moved{false};
    Signal<> act;
    act.connect(
        NodePtr<Probe>(helper),
        [&](Probe&) {
            while (! release) {
                std::this_thread::sleep_for(1ms);
            }
            EXPECT_TRUE(node->moveToThread(main));  // the node is owned by the worker now
            moved = true;
        },
        ConnectionType::Queued);
    act.emit();
    ASSERT_TRUE(node->moveToThread(worker));  // its arrival waits behind the helper's slot
    release = true;

    ASSERT_TRUE(pumpUntil([&]() { return moved.load() && node->hooks.load() >= 1; }));
    std::this_thread::sleep_for(50ms);  // the stale arrival on the worker has run by now
    app->loopOnce();
    EXPECT_EQ(node->hooksOffOwner.load(), 0);
}

// The slot that moves the node ends with an exception: the node must still arrive.
TEST_F(HandoffFixture, aNodeMovedByASlotThatThrowsStillArrives)
{
    const std::thread::id main = std::this_thread::get_id();
    auto* node = new Probe();
    ASSERT_TRUE(node->moveToTaskPool());
    std::atomic<bool> nextRan{false};
    Signal<> go;
    Signal<> next;
    next.connect(NodePtr<Probe>(node), [&](Probe&) { nextRan = true; });
    go.connect(
        NodePtr<Probe>(node),
        [&](Probe& self) {
            EXPECT_TRUE(self.moveToThread(main));
            throw std::runtime_error("boom");
        },
        ConnectionType::Queued);
    go.emit();
    std::this_thread::sleep_for(50ms);
    next.emit();

    EXPECT_TRUE(pumpUntil([&]() { return nextRan.load(); }));
}

// ── Limits: what does not go through the owner is not serialised ────────────

// Runs @p bypass on this thread while a slot of the pooled @p node is running.
// Returns whether it ran before that slot had finished.
bool runsAlongsideASlot(Probe* node, const std::function<void()>& bypass, const std::atomic<bool>& bypassed)
{
    std::atomic<bool> inside{false};
    std::atomic<bool> alongside{false};
    std::atomic<bool> done{false};
    Signal<> work;
    work.connect(NodePtr<Probe>(node), [&](Probe&) {
        inside = true;
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (! bypassed && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(1ms);
        }
        alongside = bypassed.load();
        done = true;
    });
    work.emit();
    while (! inside) {
        std::this_thread::sleep_for(1ms);
    }
    bypass();
    while (! done) {
        std::this_thread::sleep_for(1ms);
    }
    return alongside;
}

// By design: `Direct` asks for the emitter's thread, so the receiver must be thread-safe.
TEST_F(HandoffFixture, aDirectConnectionRunsAlongsideTheNodesSlots)
{
    auto* node = new Probe();
    ASSERT_TRUE(node->moveToTaskPool());
    std::atomic<bool> ran{false};
    Signal<> direct;
    direct.connect(NodePtr<Probe>(node), [&](Probe&) { ran = true; }, ConnectionType::Direct);

    EXPECT_TRUE(runsAlongsideASlot(node, [&]() { direct.emit(); }, ran));
}

// By design: the framework does not see plain C++ calls.
TEST_F(HandoffFixture, aMethodCallRunsAlongsideTheNodesSlots)
{
    auto* node = new Probe();
    ASSERT_TRUE(node->moveToTaskPool());
    std::atomic<bool> ran{false};

    EXPECT_TRUE(runsAlongsideASlot(node, [&]() { ran = true; }, ran));
}

}  // namespace
