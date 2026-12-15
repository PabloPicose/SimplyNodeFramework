#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/Process.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class ReparentFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }
    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    Application* app = nullptr;
    // Member: nodes left alive are destroyed by TearDown(), after the test body.
    std::atomic<int> destroyed{0};
};

class TreeNode : public Node
{
public:
    explicit TreeNode(Node* parent = nullptr, std::atomic<int>* destroyed = nullptr)
        : Node(parent), m_destroyed(destroyed)
    {
    }
    ~TreeNode() override
    {
        if (m_destroyed) {
            m_destroyed->fetch_add(1);
        }
    }

    std::function<void(TreeNode&)> onUpdate;
    std::function<void(TreeNode&)> onAboutToMove;
    std::function<void(TreeNode&)> onMoved;

protected:
    void update() override
    {
        if (onUpdate) {
            onUpdate(*this);
        }
    }
    void onAboutToMoveToThread(EventLoop* /*newLoop*/) override
    {
        if (onAboutToMove) {
            onAboutToMove(*this);
        }
    }
    void onMovedToThread(EventLoop* /*oldLoop*/) override
    {
        if (onMoved) {
            onMoved(*this);
        }
    }

private:
    std::atomic<int>* m_destroyed;
};

class PooledTreeNode final : public PooledNode
{
};

// Runs @p task inside @p executor and waits for it.
void runIn(Executor* executor, const std::function<void()>& task)
{
    std::promise<void> done;
    executor->post([&]() {
        task();
        done.set_value();
    });
    ASSERT_EQ(done.get_future().wait_for(2s), std::future_status::ready);
}

// Polls, inside @p executor, until @p predicate holds. The main loop runs too.
bool waitInside(Executor* executor, const std::function<bool()>& predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline) {
        Application::instance()->loopOnce();
        bool result = false;
        if (executor->isCurrent()) {
            result = predicate();
        } else {
            runIn(executor, [&]() { result = predicate(); });
        }
        if (result) {
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

}  // namespace

// ═════════════════════════════════════════════════════════════════════════════
// Same owner
// ═════════════════════════════════════════════════════════════════════════════

TEST_F(ReparentFixture, addChildTakesTheChildFromItsPreviousParent)
{
    auto* first = new TreeNode();
    auto* second = new TreeNode();
    auto* child = new TreeNode(first, &destroyed);

    second->addChild(child);

    ASSERT_EQ(first->childrenCount(), 0u);  // else: deleted twice below
    EXPECT_EQ(child->parent(), second);
    delete first;
    EXPECT_EQ(destroyed.load(), 0);
    delete second;
    EXPECT_EQ(destroyed.load(), 1);
}

TEST_F(ReparentFixture, addChildTwiceKeepsOneEntry)
{
    auto* parent = new TreeNode();
    auto* child = new TreeNode(nullptr, &destroyed);

    parent->addChild(child);
    parent->addChild(child);

    ASSERT_EQ(parent->childrenCount(), 1u);  // else: deleted twice below
    delete parent;
    EXPECT_EQ(destroyed.load(), 1);
}

TEST_F(ReparentFixture, aNodeCannotHangFromItselfOrItsDescendants)
{
    auto* parent = new TreeNode();
    auto* child = new TreeNode(parent);
    auto* grandChild = new TreeNode(child);

    EXPECT_THROW(parent->setParent(parent), std::logic_error);
    EXPECT_THROW(parent->setParent(grandChild), std::logic_error);
    EXPECT_THROW(grandChild->addChild(parent), std::logic_error);

    EXPECT_TRUE(parent->isRoot());
    delete parent;
}

TEST_F(ReparentFixture, addingSiblingsDuringUpdateDoesNotBreakTheTick)
{
    auto* parent = new TreeNode();
    auto* child = new TreeNode(parent);
    new TreeNode(parent);  // the tick goes on to it after the list has grown
    child->onUpdate = [parent](TreeNode& self) {
        self.onUpdate = nullptr;
        for (int i = 0; i < 100; ++i) {
            new TreeNode(parent);  // grows the list being ticked
        }
    };

    app->loopOnce();

    EXPECT_EQ(parent->childrenCount(), 102u);
}

TEST_F(ReparentFixture, aMarkedChildGivenAnotherParentIsStillDeleted)
{
    auto* first = new TreeNode();
    auto* second = new TreeNode();
    auto* child = new TreeNode(first, &destroyed);

    child->deleteLater();
    child->setParent(second);
    app->loopOnce();

    EXPECT_EQ(destroyed.load(), 1);
    EXPECT_EQ(second->childrenCount(), 0u);
}

// ═════════════════════════════════════════════════════════════════════════════
// Parent on another owner: the child migrates to it
// ═════════════════════════════════════════════════════════════════════════════

TEST_F(ReparentFixture, setParentOnAWorkerNodeMovesTheChildThere)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));
    Executor* worker = parent->ownerExecutor();
    auto* child = new TreeNode(nullptr, &destroyed);

    child->setParent(parent);

    ASSERT_TRUE(waitInside(worker, [&]() { return child->parent() == parent; }));
    EXPECT_EQ(child->ownerExecutor(), worker);
    runIn(worker, [&]() { delete parent; });
    EXPECT_EQ(destroyed.load(), 1);
}

TEST_F(ReparentFixture, addChildOfAWorkerNodeMovesTheChildThere)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));
    Executor* worker = parent->ownerExecutor();
    auto* oldParent = new TreeNode();
    auto* child = new TreeNode(oldParent);

    parent->addChild(child);

    EXPECT_EQ(oldParent->childrenCount(), 0u);
    ASSERT_TRUE(waitInside(worker, [&]() { return child->parent() == parent; }));
    EXPECT_EQ(child->ownerExecutor(), worker);
}

TEST_F(ReparentFixture, setParentOnAPooledNodeMovesTheChildIntoItsStrand)
{
    TaskPool pool(2);
    auto* parent = new PooledTreeNode();
    ASSERT_TRUE(parent->moveToTaskPool(&pool));
    Executor* strand = parent->ownerExecutor();
    auto* child = new TreeNode(nullptr, &destroyed);

    child->setParent(parent);

    ASSERT_TRUE(waitInside(strand, [&]() { return child->parent() == parent; }));
    EXPECT_EQ(child->ownerExecutor(), strand);
    parent->deleteLater();
    pool.waitForDone();
    EXPECT_EQ(destroyed.load(), 1);
}

TEST_F(ReparentFixture, aPooledSlotCanHandItsChildToAMainThreadNode)
{
    TaskPool pool(1);
    auto* mainParent = new TreeNode();
    auto* pooled = new PooledTreeNode();
    auto* child = new TreeNode(pooled);
    ASSERT_TRUE(pooled->moveToTaskPool(&pool));

    runIn(pooled->ownerExecutor(), [&]() { child->setParent(mainParent); });

    ASSERT_TRUE(waitInside(mainParent->ownerExecutor(), [&]() { return child->parent() == mainParent; }));
    EXPECT_EQ(child->ownerExecutor(), mainParent->ownerExecutor());
    pooled->deleteLater();
    pool.waitForDone();
}

TEST_F(ReparentFixture, setParentFromAThreadThatDoesNotOwnTheChildThrows)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    auto* child = new TreeNode();
    ASSERT_TRUE(child->moveToThread(pool.workerThreadIds().at(0)));

    EXPECT_THROW(child->setParent(parent), std::logic_error);
    EXPECT_THROW(parent->addChild(child), std::logic_error);

    EXPECT_EQ(parent->childrenCount(), 0u);
    child->deleteLater();
}

TEST_F(ReparentFixture, aProcessCannotHangFromAPooledNode)
{
    TaskPool pool(1);
    auto* parent = new PooledTreeNode();
    ASSERT_TRUE(parent->moveToTaskPool(&pool));
    auto* process = new Process();
    EventLoop* mainLoop = process->ownerEventLoop();

    EXPECT_THROW(process->setParent(parent), std::logic_error);

    EXPECT_TRUE(process->isRoot());
    EXPECT_EQ(process->ownerEventLoop(), mainLoop);
    delete process;
}

TEST_F(ReparentFixture, childIsDeletedIfItsNewParentDiesBeforeItArrives)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));
    Executor* worker = parent->ownerExecutor();
    runIn(worker, []() {});

    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    worker->post([parent, released]() {
        released.wait();
        delete parent;
    });
    auto* child = new TreeNode(nullptr, &destroyed);
    child->setParent(parent);
    release.set_value();

    EXPECT_TRUE(waitInside(worker, [&]() { return destroyed.load() == 1; }));
}

TEST_F(ReparentFixture, childFollowsItsNewParentIfThatMovesFirst)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));
    Executor* worker = parent->ownerExecutor();
    runIn(worker, []() {});
    const std::thread::id mainId = std::this_thread::get_id();
    Executor* mainLoop = app->getEventLoopByThreadId(mainId);

    std::promise<void> release;
    std::shared_future<void> released = release.get_future().share();
    worker->post([parent, released, mainId]() {
        released.wait();
        EXPECT_TRUE(parent->moveToThread(mainId));
    });
    auto* child = new TreeNode();
    child->setParent(parent);
    release.set_value();

    ASSERT_TRUE(waitInside(mainLoop, [&]() { return child->parent() == parent; }));
    EXPECT_EQ(child->ownerExecutor(), mainLoop);
}

TEST_F(ReparentFixture, aLaterSetParentReplacesThePendingOne)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));
    Executor* worker = parent->ownerExecutor();
    auto* child = new TreeNode();
    std::atomic<bool> detached{false};
    child->onMoved = [&detached](TreeNode& self) {
        self.setParent(nullptr);
        detached.store(true);
    };

    child->setParent(parent);
    ASSERT_TRUE(waitInside(worker, [&]() { return detached.load(); }));
    runIn(worker, []() {});  // the pending adoption has run by now

    runIn(worker, [&]() {
        EXPECT_TRUE(child->isRoot());
        EXPECT_EQ(parent->childrenCount(), 0u);
    });
}

TEST_F(ReparentFixture, aMarkedChildMovedToAWorkerParentIsDeletedThere)
{
    ThreadPool pool(1);
    auto* parent = new TreeNode();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));
    Executor* worker = parent->ownerExecutor();
    auto* oldParent = new TreeNode();
    auto* child = new TreeNode(oldParent, &destroyed);

    child->deleteLater();
    child->setParent(parent);

    ASSERT_TRUE(waitInside(worker, [&]() { return destroyed.load() == 1; }));
    runIn(worker, [&]() { EXPECT_EQ(parent->childrenCount(), 0u); });
}

TEST_F(ReparentFixture, childGoingIntoAPoolThatShutsDownMeanwhileIsDestroyed)
{
    TaskPool pool(1);
    auto* parent = new PooledTreeNode();
    ASSERT_TRUE(parent->moveToTaskPool(&pool));
    pool.waitForDone();
    std::promise<void> moving;
    std::promise<void> shutdownDone;
    std::shared_future<void> done = shutdownDone.get_future().share();

    std::thread mover([&]() {
        auto* child = new TreeNode(nullptr, &destroyed);
        child->onAboutToMove = [&moving, done](TreeNode&) {
            moving.set_value();
            done.wait_for(200ms);
        };
        child->setParent(parent);
    });
    const bool started = moving.get_future().wait_for(2s) == std::future_status::ready;
    pool.shutdown();
    shutdownDone.set_value();
    mover.join();

    ASSERT_TRUE(started);
    EXPECT_EQ(destroyed.load(), 1);
}
