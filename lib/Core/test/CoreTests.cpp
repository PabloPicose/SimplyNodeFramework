
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/Node.h"
#include "SNFCore/NodePtr.h"
#include "SNFCore/ThreadPool.h"
#include "SNFCore/Timer.h"

using namespace snf;

class TestNode final : public snf::Node
{
public:
    explicit TestNode(Node* parent = nullptr) : Node(parent) {}

protected:
    void update() override {}
};

class DestructionCountingNode final : public snf::Node
{
public:
    explicit DestructionCountingNode(std::atomic<int>* destroyedCount, Node* parent = nullptr)
        : Node(parent), m_destroyedCount(destroyedCount)
    {
    }

    ~DestructionCountingNode() override
    {
        if (m_destroyedCount) {
            m_destroyedCount->fetch_add(1, std::memory_order_relaxed);
        }
    }

protected:
    void update() override {}

private:
    std::atomic<int>* m_destroyedCount = nullptr;
};

class CoreFixtureNoApp : public ::testing::Test
{
};

TEST_F(CoreFixtureNoApp, invalidAppInstance) { EXPECT_EQ(Application::instance(), nullptr); }

TEST_F(CoreFixtureNoApp, avoidWithoutApplicationInstance)
{
    try {
        TestNode node;
        node.deleteLater();
        FAIL() << "Expected std::runtime_error";
    } catch (const std::runtime_error& err) {
        EXPECT_TRUE(true);
    } catch (...) {
        FAIL() << "Expected std::runtime_error";
    }
}

class CoreFixture : public ::testing::Test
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

// createApplicationInstance is covered by SetUp in CoreFixture.

TEST_F(CoreFixture, createNodeRoot)
{
    EXPECT_NE(Application::instance(), nullptr);
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    {
        TestNode node;
        EXPECT_EQ(node.parent(), nullptr);
        EXPECT_EQ(node.childrenCount(), 0);
        EXPECT_TRUE(node.isRoot());

        // App instance has one root node
        EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
    }
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
}

TEST_F(CoreFixture, applicationRunUsesRegisteredRunLoopDriver)
{
    int owner = 0;
    bool called = false;

    Application::instance()->setRunLoopDriver(&owner, [&]() {
        called = true;
        return 7;
    });

    EXPECT_EQ(Application::instance()->run(), 7);
    EXPECT_TRUE(called);

    Application::instance()->clearRunLoopDriver(&owner);
}

TEST_F(CoreFixture, applicationAllowsOnlyOneRunLoopDriver)
{
    int firstOwner = 0;
    int secondOwner = 0;

    Application::instance()->setRunLoopDriver(&firstOwner, []() { return 0; });

    EXPECT_THROW(Application::instance()->setRunLoopDriver(&secondOwner, []() { return 0; }), std::runtime_error);

    Application::instance()->clearRunLoopDriver(&firstOwner);
}

TEST_F(CoreFixture, addChildConstructor)
{
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    TestNode parent;
    TestNode child(&parent);
    EXPECT_EQ(parent.childrenCount(), 1);
    EXPECT_EQ(child.parent(), &parent);
    EXPECT_FALSE(child.isRoot());
    // the childs of child should be 0
    EXPECT_EQ(child.childrenCount(), 0);
    // app instance has one root node
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
}

TEST_F(CoreFixture, setParent)
{
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    TestNode parent;
    TestNode child;
    // The child at this moment should be root
    EXPECT_TRUE(child.isRoot());
    // The app at this moment should have 2 root nodes
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 2);
    // At this moment isChild should return false
    EXPECT_FALSE(parent.isChild(&child));
    // Change the parent
    child.setParent(&parent);
    // At this moment isChild should return true
    EXPECT_TRUE(parent.isChild(&child));
    // The child at this moment should not be root
    EXPECT_FALSE(child.isRoot());
    // The app at this moment should have 1 root node
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
    // The parent should have 1 child
    EXPECT_EQ(parent.childrenCount(), 1);
    // The child should have the parent as parent
    EXPECT_EQ(child.parent(), &parent);
    // The child should not be root
    EXPECT_FALSE(child.isRoot());
}

// Is child
TEST_F(CoreFixture, isChild)
{
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    TestNode parent;
    TestNode child;
    EXPECT_FALSE(parent.isChild(&child));
    parent.addChild(&child);
    EXPECT_TRUE(parent.isChild(&child));
}

// Get child test
TEST_F(CoreFixture, getChild)
{
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    TestNode parent;
    TestNode child;
    EXPECT_FALSE(parent.getChild(0));
    parent.addChild(&child);
    // The child at this moment should not be root
    EXPECT_FALSE(child.isRoot());
    // The app at this moment should have 1 root node
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
    // The parent should have 1 child
    EXPECT_EQ(parent.childrenCount(), 1);
    // The child should have the parent as parent
    EXPECT_EQ(child.parent(), &parent);
    // The child should be the same memory address
    EXPECT_EQ(parent.getChild(0), &child);
}

TEST_F(CoreFixture, childDeleteLaterQueuesUnderParent)
{
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);

    TestNode* parent = new TestNode();
    TestNode* child = new TestNode(parent);

    EXPECT_EQ(parent->parent(), nullptr);
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
    EXPECT_EQ(parent->childrenCount(), 1);
    EXPECT_EQ(child->parent(), parent);
    EXPECT_FALSE(child->isRoot());
    EXPECT_EQ(Application::instance()->getAliveNodesCount(), 2);
    EXPECT_EQ(Application::instance()->getAliveNodesToDeleteCount(), 0);

    child->deleteLater();

    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);
    EXPECT_EQ(parent->childrenToDeleteCount(), 1);
    EXPECT_TRUE(parent->getChild(0));

    {
        NodePtr nodePtr(child);
        EXPECT_TRUE(nodePtr);
        EXPECT_TRUE(nodePtr.isAlive());
        EXPECT_TRUE(nodePtr.isMarkedToDelete());
    }

    // Cleanup root parent.
    parent->run();
    parent->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, parentRunDeletesQueuedChild)
{
    TestNode* parent = new TestNode();
    TestNode* child = new TestNode(parent);

    child->deleteLater();
    parent->run();

    EXPECT_EQ(parent->childrenToDeleteCount(), 0);
    EXPECT_EQ(parent->childrenCount(), 0);
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
    {
        NodePtr nodePtr(child);
        EXPECT_FALSE(nodePtr);
    }

    parent->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, applicationRunDeletesRootMarkedDeleteLater)
{
    TestNode* parent = new TestNode();

    EXPECT_FALSE(parent->parent());
    EXPECT_TRUE(parent->isRoot());

    parent->deleteLater();
    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 1);
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);

    {
        NodePtr nodePtr(parent);
        EXPECT_TRUE(nodePtr);
        EXPECT_TRUE(nodePtr.isAlive());
        EXPECT_TRUE(nodePtr.isMarkedToDelete());
    }

    Application::instance()->loopOnce();

    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    {
        NodePtr nodePtr(parent);
        EXPECT_FALSE(nodePtr);
    }
}

TEST_F(CoreFixture, stackChildDeleteLaterDoesNotQueueParentDelete)
{
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);

    TestNode* parent = new TestNode();
    {
        TestNode child(parent);
        EXPECT_EQ(parent->childrenCount(), 1);
        child.deleteLater();
        EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);
    }

    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);
    parent->run();
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);
    EXPECT_EQ(parent->childrenCount(), 0);

    parent->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, nodePtrStateTransitionsForRootNode)
{
    TestNode* parent = new TestNode();

    {
        NodePtr nodePtr(parent);
        EXPECT_TRUE(nodePtr);
        EXPECT_EQ(nodePtr.get(), parent);
        EXPECT_TRUE(nodePtr.isAlive());
        EXPECT_FALSE(nodePtr.isMarkedToDelete());
    }

    parent->deleteLater();

    {
        NodePtr nodePtr(parent);
        EXPECT_TRUE(nodePtr);
        EXPECT_EQ(nodePtr.get(), parent);
        EXPECT_TRUE(nodePtr.isAlive());
        EXPECT_TRUE(nodePtr.isMarkedToDelete());
    }

    Application::instance()->loopOnce();

    {
        NodePtr nodePtr(parent);
        EXPECT_FALSE(nodePtr);
        EXPECT_FALSE(nodePtr.isAlive());
        EXPECT_TRUE(nodePtr.isMarkedToDelete());
    }

    EXPECT_EQ(Application::instance()->getRootNodesCount(), 0);
    EXPECT_EQ(Application::instance()->getRootNodesToDeleteCount(), 0);
    EXPECT_EQ(Application::instance()->getAliveNodesCount(), 0);
}

TEST_F(CoreFixture, nodeCreatesEventLoopForCreationThread)
{
    // Application constructor creates the main-thread EventLoop eagerly plus
    // the Application-owned ThreadPool worker loops.
    const std::size_t initialLoopCount = Application::instance()->getEventLoopCount();
    EXPECT_GE(initialLoopCount, std::size_t{1});

    std::thread::id createdThreadId;
    std::thread::id ownerThreadId;
    bool hasThreadEventLoop = false;

    std::thread worker([&]() {
        createdThreadId = std::this_thread::get_id();
        TestNode node;
        ownerThreadId = node.ownerThreadId();
        hasThreadEventLoop = (Application::instance()->getEventLoopByThreadId(createdThreadId) != nullptr);
    });
    worker.join();

    EXPECT_EQ(ownerThreadId, createdThreadId);
    EXPECT_TRUE(hasThreadEventLoop);
    EXPECT_EQ(Application::instance()->getEventLoopCount(), initialLoopCount + 1);
}

TEST_F(CoreFixture, deleteLaterFromOtherThreadDeletesOnOwnerEventLoopRun)
{
    TestNode* node = new TestNode();
    ASSERT_NE(node, nullptr);

    const std::thread::id ownerThreadId = node->ownerThreadId();
    EventLoop* ownerLoop = Application::instance()->getEventLoopByThreadId(ownerThreadId);

    ASSERT_NE(ownerLoop, nullptr);
    ASSERT_EQ(ownerThreadId, std::this_thread::get_id());

    std::thread worker([&]() { node->deleteLater(); });
    worker.join();

    {
        NodePtr<TestNode> nodePtr(node);
        EXPECT_TRUE(nodePtr);
        EXPECT_TRUE(nodePtr.isMarkedToDelete());
    }

    ownerLoop->runPendingWork();

    {
        NodePtr<TestNode> nodePtr(node);
        EXPECT_FALSE(nodePtr);
    }
}

TEST_F(CoreFixture, eventLoopIsReusedWithinSameThread)
{
    const std::size_t initialLoopCount = Application::instance()->getEventLoopCount();
    EXPECT_GE(initialLoopCount, std::size_t{1});

    TestNode first;
    const std::thread::id firstOwner = first.ownerThreadId();
    EventLoop* firstLoop = first.ownerEventLoop();
    EXPECT_EQ(Application::instance()->getEventLoopCount(), initialLoopCount);

    TestNode second;
    const std::thread::id secondOwner = second.ownerThreadId();
    EventLoop* secondLoop = second.ownerEventLoop();
    EXPECT_EQ(firstOwner, secondOwner);
    EXPECT_EQ(firstLoop, secondLoop);
    EXPECT_EQ(Application::instance()->getEventLoopCount(), initialLoopCount);
}

TEST_F(CoreFixture, deleteLaterIsIdempotent)
{
    TestNode* node = new TestNode();
    ASSERT_NE(node, nullptr);

    node->deleteLater();
    node->deleteLater();

    {
        NodePtr<TestNode> nodePtr(node);
        EXPECT_TRUE(nodePtr);
        EXPECT_TRUE(nodePtr.isMarkedToDelete());
    }

    Application::instance()->loopOnce();

    {
        NodePtr<TestNode> nodePtr(node);
        EXPECT_FALSE(nodePtr);
    }
}

TEST_F(CoreFixture, deleteLaterFromManyThreadsDestroysNodeOnlyOnce)
{
    class CountingDeleteNode final : public Node
    {
    public:
        explicit CountingDeleteNode(std::atomic<int>* destructionCount)
            : Node(), m_destructionCount(destructionCount)
        {
        }

        ~CountingDeleteNode() override
        {
            if (m_destructionCount) {
                m_destructionCount->fetch_add(1, std::memory_order_relaxed);
            }
        }

    protected:
        void update() override {}

    private:
        std::atomic<int>* m_destructionCount = nullptr;
    };

    std::atomic<int> destructionCount{0};
    auto* node = new CountingDeleteNode(&destructionCount);
    NodePtr<CountingDeleteNode> nodePtr(node);

    constexpr int kThreads = 8;
    constexpr int kCallsPerThread = 200;

    std::vector<std::thread> callers;
    callers.reserve(kThreads);

    for (int i = 0; i < kThreads; ++i) {
        callers.emplace_back([&]() {
            for (int j = 0; j < kCallsPerThread; ++j) {
                node->deleteLater();
            }
        });
    }

    for (auto& caller : callers) {
        caller.join();
    }

    // All deleteLater posts are now queued on the owner loop. Running one
    // pass must destroy the node exactly once.
    Application::instance()->loopOnce();

    EXPECT_EQ(destructionCount.load(std::memory_order_relaxed), 1);
    EXPECT_FALSE(nodePtr);
}

TEST_F(CoreFixture, eventLoopStopWakesBlockedRun)
{
    using namespace std::chrono_literals;

    std::thread::id loopThreadId;
    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady = false;
    bool runReturned = false;
    std::chrono::steady_clock::duration runDuration{};

    std::thread loopThread([&]() {
        Application::instance()->getOrCreateCurrentThreadEventLoop();
        loopThreadId = std::this_thread::get_id();
        EventLoop* loop = Application::instance()->getEventLoopByThreadId(loopThreadId);
        ASSERT_NE(loop, nullptr);

        // Keep this loop blocked waiting for timer deadline until stop() is called.
        Timer timer;
        timer.setSingleShot(true);
        timer.start(2s);

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        const auto startedAt = std::chrono::steady_clock::now();
        loop->run();
        runDuration = std::chrono::steady_clock::now() - startedAt;
        runReturned = true;
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]() { return workerReady; });
    }

    EventLoop* loop = Application::instance()->getEventLoopByThreadId(loopThreadId);
    ASSERT_NE(loop, nullptr);
    loop->stop();

    loopThread.join();
    EXPECT_TRUE(runReturned);
    EXPECT_LT(runDuration, 1s);
}

TEST_F(CoreFixture, eventLoopRunSleepsWhenInitiallyIdleAndProcessesPostedWork)
{
    using namespace std::chrono_literals;

    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady = false;
    bool postedTaskRan = false;
    bool runReturned = false;
    std::thread::id loopThreadId;

    std::thread loopThread([&]() {
        EventLoop* loop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(loop, nullptr);
        loopThreadId = std::this_thread::get_id();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        loop->run();

        {
            std::lock_guard<std::mutex> lock(mutex);
            runReturned = true;
        }
        cv.notify_one();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]() { return workerReady; });
    }

    std::this_thread::sleep_for(50ms);
    {
        std::lock_guard<std::mutex> lock(mutex);
        EXPECT_FALSE(runReturned);
    }

    EventLoop* loop = Application::instance()->getEventLoopByThreadId(loopThreadId);
    ASSERT_NE(loop, nullptr);
    loop->post([&]() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            postedTaskRan = true;
        }
        cv.notify_one();
        loop->stop();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]() { return postedTaskRan; });
    }

    loopThread.join();
    EXPECT_TRUE(runReturned);
}

TEST_F(CoreFixture, childInheritsParentAffinity)
{
    TestNode* parent = new TestNode();
    ASSERT_NE(parent, nullptr);
    const std::thread::id parentOwner = parent->ownerThreadId();
    EventLoop* parentLoop = parent->ownerEventLoop();
    ASSERT_NE(parentLoop, nullptr);

    TestNode* child = new TestNode(parent);
    ASSERT_NE(child, nullptr);

    EXPECT_EQ(child->ownerThreadId(), parentOwner);
    EXPECT_EQ(child->ownerEventLoop(), parentLoop);

    parent->deleteLater();
    Application::instance()->loopOnce();

    {
        NodePtr<TestNode> parentPtr(parent);
        EXPECT_FALSE(parentPtr);
    }
    {
        NodePtr<TestNode> childPtr(child);
        EXPECT_FALSE(childPtr);
    }
}

TEST_F(CoreFixture, moveToThreadPoolUpdatesNodeThreadIdToWorker)
{
    ThreadPool* pool = Application::instance()->threadPool();
    ASSERT_NE(pool, nullptr);

    const std::vector<std::thread::id> workerIds = pool->workerThreadIds();
    ASSERT_FALSE(workerIds.empty());

    TestNode* node = new TestNode();
    ASSERT_NE(node, nullptr);

    const std::thread::id mainThreadId = std::this_thread::get_id();
    ASSERT_EQ(node->threadId(), mainThreadId);

    ASSERT_TRUE(node->moveToThreadPool());

    const std::thread::id movedThreadId = node->threadId();
    EXPECT_NE(movedThreadId, mainThreadId);
    EXPECT_TRUE(std::find(workerIds.begin(), workerIds.end(), movedThreadId) != workerIds.end());

    EventLoop* movedLoop = node->ownerEventLoop();
    ASSERT_NE(movedLoop, nullptr);
    EXPECT_EQ(movedLoop->ownerThreadId(), movedThreadId);

    auto executedPromise = std::make_shared<std::promise<std::thread::id>>();
    std::future<std::thread::id> executedFuture = executedPromise->get_future();

    movedLoop->post([executedPromise]() {
        executedPromise->set_value(std::this_thread::get_id());
    });

    ASSERT_EQ(executedFuture.wait_for(std::chrono::milliseconds(1000)), std::future_status::ready);
    EXPECT_EQ(executedFuture.get(), movedThreadId);

    auto deletedPromise = std::make_shared<std::promise<void>>();
    std::future<void> deletedFuture = deletedPromise->get_future();

    movedLoop->post([node, deletedPromise]() {
        delete node;
        deletedPromise->set_value();
    });

    ASSERT_EQ(deletedFuture.wait_for(std::chrono::milliseconds(1000)), std::future_status::ready);
}

TEST_F(CoreFixture, moveToThreadPoolPrefersLessLoadedWorker)
{
    ThreadPool pool(2);

    const std::vector<std::thread::id> workerIds = pool.workerThreadIds();
    ASSERT_GE(workerIds.size(), 2u);

    TestNode* busyNode = new TestNode();
    ASSERT_TRUE(busyNode->moveToThread(workerIds[0]));

    TestNode* candidate = new TestNode();
    ASSERT_TRUE(candidate->moveToThreadPool(&pool));

    EXPECT_EQ(candidate->threadId(), workerIds[1]);

    auto busyDeletedPromise = std::make_shared<std::promise<void>>();
    std::future<void> busyDeletedFuture = busyDeletedPromise->get_future();
    EventLoop* busyLoop = busyNode->ownerEventLoop();
    ASSERT_NE(busyLoop, nullptr);
    busyLoop->post([busyNode, busyDeletedPromise]() {
        delete busyNode;
        busyDeletedPromise->set_value();
    });

    auto candidateDeletedPromise = std::make_shared<std::promise<void>>();
    std::future<void> candidateDeletedFuture = candidateDeletedPromise->get_future();
    EventLoop* candidateLoop = candidate->ownerEventLoop();
    ASSERT_NE(candidateLoop, nullptr);
    candidateLoop->post([candidate, candidateDeletedPromise]() {
        delete candidate;
        candidateDeletedPromise->set_value();
    });

    ASSERT_EQ(busyDeletedFuture.wait_for(std::chrono::milliseconds(1000)), std::future_status::ready);
    ASSERT_EQ(candidateDeletedFuture.wait_for(std::chrono::milliseconds(1000)), std::future_status::ready);
}

TEST_F(CoreFixture, deleteLaterOnChildAlsoDeletesGrandchild)
{
    TestNode* parent = new TestNode();
    TestNode* child = new TestNode(parent);
    TestNode* grandchild = new TestNode(child);

    EXPECT_EQ(Application::instance()->getAliveNodesCount(), 3);
    EXPECT_EQ(parent->childrenCount(), 1);
    EXPECT_EQ(child->childrenCount(), 1);

    // deleteLater on child: grandchild must be destroyed together with child
    child->deleteLater();

    // Before parent->run() nothing has been deleted yet
    {
        NodePtr<TestNode> childPtr(child);
        EXPECT_TRUE(childPtr);
        EXPECT_TRUE(childPtr.isMarkedToDelete());
    }
    {
        NodePtr<TestNode> grandchildPtr(grandchild);
        EXPECT_TRUE(grandchildPtr);
    }
    EXPECT_EQ(Application::instance()->getAliveNodesCount(), 3);

    // parent->run() drains childrenToDelete, which cascades into grandchild
    parent->run();

    {
        NodePtr<TestNode> childPtr(child);
        EXPECT_FALSE(childPtr);
    }
    {
        NodePtr<TestNode> grandchildPtr(grandchild);
        EXPECT_FALSE(grandchildPtr);
    }
    // Only parent remains alive
    EXPECT_EQ(Application::instance()->getAliveNodesCount(), 1);
    EXPECT_EQ(parent->childrenCount(), 0);

    // Clean up parent
    parent->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, eventLoopHasPendingWorkWithTask)
{
    EventLoop* loop = Application::instance()->getOrCreateCurrentThreadEventLoop();
    ASSERT_NE(loop, nullptr);

    EXPECT_FALSE(loop->hasPendingWork());

    loop->post([]() {});

    EXPECT_TRUE(loop->hasPendingWork());

    loop->runPendingWork();

    EXPECT_FALSE(loop->hasPendingWork());
}

TEST_F(CoreFixture, eventLoopHasPendingWorkWithDelete)
{
    TestNode* node = new TestNode();
    EventLoop* loop = node->ownerEventLoop();
    ASSERT_NE(loop, nullptr);

    EXPECT_FALSE(loop->hasPendingWork());

    node->deleteLater();

    EXPECT_TRUE(loop->hasPendingWork());

    loop->runPendingWork();

    EXPECT_FALSE(loop->hasPendingWork());
}

TEST_F(CoreFixture, eventLoopHasPendingWorkWithTimer)
{
    using namespace std::chrono_literals;

    Timer timer;
    EventLoop* loop = timer.ownerEventLoop();
    ASSERT_NE(loop, nullptr);

    EXPECT_FALSE(loop->hasPendingWork());

    timer.setSingleShot(true);
    timer.start(100ms);

    EXPECT_TRUE(loop->hasPendingWork());

    timer.stop();

    EXPECT_FALSE(loop->hasPendingWork());
}

TEST_F(CoreFixture, allEventLoopsIdleWhenNoWork) { EXPECT_TRUE(Application::instance()->allEventLoopsIdle()); }

TEST_F(CoreFixture, allEventLoopsIdleReturnsFalseWhenWorkerHasWork)
{
    std::mutex mutex;
    std::condition_variable cv;
    bool posted = false;
    bool allowRun = false;

    std::thread worker([&]() {
        EventLoop* loop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        {
            std::lock_guard<std::mutex> lock(mutex);
            loop->post([loop]() { loop->stop(); });
            posted = true;
        }
        cv.notify_one();

        {
            std::unique_lock<std::mutex> lock(mutex);
            cv.wait(lock, [&]() { return allowRun; });
        }

        loop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]() { return posted; });
    }

    EXPECT_FALSE(Application::instance()->allEventLoopsIdle());

    {
        std::lock_guard<std::mutex> lock(mutex);
        allowRun = true;
    }
    cv.notify_one();

    worker.join();

    EXPECT_TRUE(Application::instance()->allEventLoopsIdle());
}

TEST_F(CoreFixture, quitStopsAllEventLoops)
{
    using namespace std::chrono_literals;

    std::thread::id workerThreadId;
    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady = false;
    bool runReturned = false;
    std::chrono::steady_clock::duration runDuration{};

    std::thread worker([&]() {
        workerThreadId = std::this_thread::get_id();
        EventLoop* loop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(loop, nullptr);

        // Keep the loop blocked on a future deadline so quit() must wake it.
        Timer timer;
        timer.setSingleShot(true);
        timer.start(std::chrono::seconds(2));

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        const auto startedAt = std::chrono::steady_clock::now();
        loop->run();
        runDuration = std::chrono::steady_clock::now() - startedAt;
        runReturned = true;
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]() { return workerReady; });
    }

    // Wait until the worker has registered its EventLoop
    while (Application::instance()->getEventLoopByThreadId(workerThreadId) == nullptr) {
        std::this_thread::yield();
    }

    Application::instance()->quit();
    worker.join();

    EXPECT_TRUE(runReturned);
    EXPECT_LT(runDuration, std::chrono::seconds(1));
}

TEST_F(CoreFixture, quitStopsMultipleWorkerEventLoopsWithPendingTimers)
{
    using namespace std::chrono_literals;

    constexpr std::size_t kWorkerCount = 4;

    std::mutex mutex;
    std::condition_variable cv;
    std::size_t readyCount = 0;

    std::vector<std::thread> workers;
    workers.reserve(kWorkerCount);

    std::vector<std::thread::id> workerThreadIds(kWorkerCount);
    std::vector<std::atomic_bool> runReturned(kWorkerCount);
    std::vector<std::chrono::steady_clock::duration> runDurations(kWorkerCount);

    for (std::size_t i = 0; i < kWorkerCount; ++i) {
        runReturned[i].store(false, std::memory_order_relaxed);
    }

    for (std::size_t i = 0; i < kWorkerCount; ++i) {
        workers.emplace_back([&, i]() {
            workerThreadIds[i] = std::this_thread::get_id();

            EventLoop* loop = Application::instance()->getOrCreateCurrentThreadEventLoop();
            ASSERT_NE(loop, nullptr);

            // Keep the loop waiting on a future deadline so quit() must wake it.
            Timer timer;
            timer.setSingleShot(true);
            timer.start(5s);

            {
                std::lock_guard<std::mutex> lock(mutex);
                ++readyCount;
            }
            cv.notify_one();

            const auto startedAt = std::chrono::steady_clock::now();
            loop->run();
            runDurations[i] = std::chrono::steady_clock::now() - startedAt;
            runReturned[i].store(true, std::memory_order_release);
        });
    }

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&]() { return readyCount == kWorkerCount; });
    }

    // Ensure all worker loops are registered before quit().
    for (const std::thread::id workerThreadId : workerThreadIds) {
        while (Application::instance()->getEventLoopByThreadId(workerThreadId) == nullptr) {
            std::this_thread::yield();
        }
    }

    EXPECT_FALSE(Application::instance()->allEventLoopsIdle());

    Application::instance()->quit();

    for (std::thread& worker : workers) {
        worker.join();
    }

    for (std::size_t i = 0; i < kWorkerCount; ++i) {
        EXPECT_TRUE(runReturned[i].load(std::memory_order_acquire));
        EXPECT_LT(runDurations[i], 1s);
    }
}

TEST_F(CoreFixture, quitKeepsTheWorkersOfAPoolThatAsksForIt)
{
    ThreadPool kept(1, ThreadPool::OnQuit::KeepWorkersRunning);
    EventLoop* loop = Application::instance()->getEventLoopByThreadId(kept.workerThreadIds().front());

    Application::instance()->quit();

    // Two rounds: a stopped loop would still drain the tasks that were queued when it left run().
    for (int round = 0; round < 2; ++round) {
        auto ran = std::make_shared<std::promise<void>>();
        loop->post([ran]() { ran->set_value(); });
        ASSERT_EQ(ran->get_future().wait_for(std::chrono::seconds(5)), std::future_status::ready);
    }
}

// A new thread may get the id, and so the loop, of a worker of a pool that is gone.
TEST_F(CoreFixture, quitStopsAThreadThatFollowsAKeptWorker)
{
    {
        ThreadPool kept(1, ThreadPool::OnQuit::KeepWorkersRunning);
    }

    std::promise<EventLoop*> ready;
    std::thread thread([&ready]() {
        EventLoop* loop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ready.set_value(loop);
        loop->run();
    });
    ready.get_future().get();

    Application::instance()->quit();
    thread.join();
}

// ---- Generation ID tests ----

TEST_F(CoreFixture, nodeHasNonZeroGeneration)
{
    TestNode* node = new TestNode();
    EXPECT_GT(node->generation(), 0u);

    node->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, differentNodesHaveDistinctGenerations)
{
    TestNode* a = new TestNode();
    TestNode* b = new TestNode();

    EXPECT_NE(a->generation(), b->generation());

    a->deleteLater();
    b->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, nodePtrCapturesGenerationAtCreation)
{
    TestNode* node = new TestNode();
    const std::uint64_t capturedGen = node->generation();

    NodePtr<TestNode> ptr(node);

    EXPECT_TRUE(ptr);
    EXPECT_EQ(capturedGen, node->generation());

    node->deleteLater();
    Application::instance()->loopOnce();

    // After deletion the ptr must be dead even though we still hold the raw pointer.
    EXPECT_FALSE(ptr);
    EXPECT_FALSE(ptr.isAlive());
}

// ABA protection: a NodePtr created for node A must remain dead after A is deleted,
// even if a brand-new node happens to be allocated at the exact same address.
// We verify the mechanism by asserting the new node has a strictly greater generation,
// which is the invariant that prevents the address-reuse false-positive.
TEST_F(CoreFixture, nodePtrDeadAfterABAAddressReuse)
{
    TestNode* nodeA = new TestNode();
    const std::uint64_t genA = nodeA->generation();
    NodePtr<TestNode> ptrA(nodeA);

    EXPECT_TRUE(ptrA);

    nodeA->deleteLater();
    Application::instance()->loopOnce();

    EXPECT_FALSE(ptrA);

    // Allocate a new node — generation must be strictly greater than genA,
    // so a NodePtr to genA will correctly return false even at the same address.
    TestNode* nodeB = new TestNode();
    EXPECT_GT(nodeB->generation(), genA);

    // ptrA still dead — generation mismatch protects against ABA.
    EXPECT_FALSE(ptrA);

    nodeB->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, nodePtrIsAliveReflectsMarkedToDeleteState)
{
    TestNode* node = new TestNode();
    NodePtr<TestNode> ptr(node);

    // Before deleteLater: alive, not marked.
    EXPECT_TRUE(ptr.isAlive());
    EXPECT_FALSE(ptr.isMarkedToDelete());
    EXPECT_TRUE(ptr);

    node->deleteLater();

    // After deleteLater but before run: still alive (memory valid), but marked.
    EXPECT_TRUE(ptr.isAlive());
    EXPECT_TRUE(ptr.isMarkedToDelete());
    EXPECT_TRUE(ptr);

    Application::instance()->loopOnce();

    // After run: dead.
    EXPECT_FALSE(ptr.isAlive());
    EXPECT_TRUE(ptr.isMarkedToDelete());
    EXPECT_FALSE(ptr);
}

// ─────────────────────────────────────────────────────────────────────────────
// moveToThread tests
// ─────────────────────────────────────────────────────────────────────────────

TEST_F(CoreFixture, moveToThreadSameThreadIsNoOp)
{
    // Moving to the same thread must succeed and leave affinity unchanged.
    TestNode* node = new TestNode();
    const std::thread::id originalThread = node->ownerThreadId();
    EventLoop* originalLoop              = node->ownerEventLoop();

    EXPECT_TRUE(node->moveToThread(originalThread));
    EXPECT_EQ(node->ownerThreadId(), originalThread);
    EXPECT_EQ(node->ownerEventLoop(), originalLoop);

    node->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, nodeThreadIdTracksCurrentAffinity)
{
    TestNode node;
    EXPECT_EQ(node.threadId(), std::this_thread::get_id());
    EXPECT_EQ(node.threadId(), node.ownerThreadId());
}

TEST_F(CoreFixture, moveToThreadToUnknownThreadReturnsFalse)
{
    // A thread that never called getOrCreateCurrentThreadEventLoop has no loop.
    std::thread::id unknownId;
    {
        std::thread t([&]() { unknownId = std::this_thread::get_id(); });
        t.join();
    }

    TestNode* node = new TestNode();
    const auto unknownTarget = node->moveToThread(unknownId);
    ASSERT_TRUE(unknownTarget.isErr());
    EXPECT_EQ(unknownTarget.error(), MoveError::NoTargetLoop);

    node->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, moveToThreadChangesOwnerThreadId)
{
    using namespace std::chrono_literals;

    // Synchronisation primitives.
    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady = false;
    bool migrationDone = false;
    std::thread::id workerThreadId;

    // Step 1: spin up a worker that creates an EventLoop and waits.
    std::thread worker([&]() {
        EventLoop* workerLoop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(workerLoop, nullptr);
        workerThreadId = std::this_thread::get_id();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        // Keep the loop alive until the test posts a stop.
        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(3s);

        workerLoop->run();
    });

    // Wait until worker loop is up.
    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    // Step 2: create a root node on the main thread.
    TestNode* node = new TestNode();
    const std::thread::id mainThread = node->ownerThreadId();
    EXPECT_EQ(mainThread, std::this_thread::get_id());

    // Step 3: move the node to the worker thread.
    EXPECT_TRUE(node->moveToThread(workerThreadId));

    // Give the posted migration task a chance to run.
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerThreadId);
    ASSERT_NE(workerLoop, nullptr);

    // Drain the worker's task queue by posting a sentinel that stops the loop
    // and signals the main thread.
    workerLoop->post([&]() {
        std::lock_guard<std::mutex> lock(mutex);
        migrationDone = true;
        cv.notify_one();
        workerLoop->stop();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return migrationDone; });
    }

    worker.join();

    // After migration the node must report the worker thread.
    EXPECT_EQ(node->ownerThreadId(), workerThreadId);
    EXPECT_EQ(node->ownerEventLoop(), workerLoop);

    // Cleanup: delete the node (it now lives on the worker thread loop, but
    // the worker exited, so we just delete synchronously).
    delete node;
}

TEST_F(CoreFixture, moveToThreadSubtreeMigratesAllDescendants)
{
    using namespace std::chrono_literals;

    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady   = false;
    bool migrationDone = false;
    std::thread::id workerThreadId;

    std::thread worker([&]() {
        EventLoop* workerLoop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(workerLoop, nullptr);
        workerThreadId = std::this_thread::get_id();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(3s);

        workerLoop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    // Build a small subtree: root → child → grandchild.
    TestNode* root       = new TestNode();
    TestNode* child      = new TestNode(root);
    TestNode* grandchild = new TestNode(child);

    EXPECT_TRUE(root->moveToThread(workerThreadId));

    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerThreadId);
    ASSERT_NE(workerLoop, nullptr);

    workerLoop->post([&]() {
        std::lock_guard<std::mutex> lock(mutex);
        migrationDone = true;
        cv.notify_one();
        workerLoop->stop();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return migrationDone; });
    }

    worker.join();

    // All three nodes must share the worker thread's affinity.
    EXPECT_EQ(root->ownerThreadId(), workerThreadId);
    EXPECT_EQ(child->ownerThreadId(), workerThreadId);
    EXPECT_EQ(grandchild->ownerThreadId(), workerThreadId);
    EXPECT_EQ(root->ownerEventLoop(), workerLoop);
    EXPECT_EQ(child->ownerEventLoop(), workerLoop);
    EXPECT_EQ(grandchild->ownerEventLoop(), workerLoop);

    delete root;
}

TEST_F(CoreFixture, moveToThreadRootNodeAppearsInTargetLoopRootList)
{
    using namespace std::chrono_literals;

    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady   = false;
    bool migrationDone = false;
    std::thread::id workerThreadId;

    std::thread worker([&]() {
        EventLoop* workerLoop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(workerLoop, nullptr);
        workerThreadId = std::this_thread::get_id();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(3s);

        workerLoop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    TestNode* node = new TestNode();
    EXPECT_TRUE(node->isRoot());

    EventLoop* mainLoop   = node->ownerEventLoop();
    std::size_t rootsBefore = mainLoop->getRootNodesCount();

    EXPECT_TRUE(node->moveToThread(workerThreadId));

    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerThreadId);
    ASSERT_NE(workerLoop, nullptr);

    workerLoop->post([&]() {
        std::lock_guard<std::mutex> lock(mutex);
        migrationDone = true;
        cv.notify_one();
        workerLoop->stop();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return migrationDone; });
    }

    worker.join();

    // The root node must be in the worker loop's root list and removed from main.
    EXPECT_EQ(mainLoop->getRootNodesCount(), rootsBefore - 1);
    EXPECT_GE(workerLoop->getRootNodesCount(), std::size_t{1});

    delete node;
}

TEST_F(CoreFixture, moveToThreadRejectsNodeWhoseParentIsOnDifferentThread)
{
    using namespace std::chrono_literals;

    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady = false;
    std::thread::id workerThreadId;

    std::thread worker([&]() {
        Application::instance()->getOrCreateCurrentThreadEventLoop();
        workerThreadId = std::this_thread::get_id();
        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }
    worker.join();

    // Create a parent/child pair on main thread.
    TestNode* parent = new TestNode();
    TestNode* child  = new TestNode(parent);

    // Trying to migrate only the child while the parent stays on main must fail.
    const auto split = child->moveToThread(workerThreadId);
    ASSERT_TRUE(split.isErr());
    EXPECT_EQ(split.error(), MoveError::ParentOwnedElsewhere);

    parent->deleteLater();
    Application::instance()->loopOnce();
}

TEST_F(CoreFixture, moveToThreadFromOtherThreadIsAsynchronous)
{
    using namespace std::chrono_literals;

    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady   = false;
    bool migrationDone = false;
    std::thread::id workerThreadId;

    std::thread worker([&]() {
        EventLoop* workerLoop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(workerLoop, nullptr);
        workerThreadId = std::this_thread::get_id();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(3s);

        workerLoop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    // Create a node on the main thread.
    TestNode* node = new TestNode();
    EventLoop* mainLoop   = node->ownerEventLoop();
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerThreadId);
    ASSERT_NE(workerLoop, nullptr);

    // Call moveToThread from a third thread (not the node owner) targeting workerLoop.
    std::thread caller([&]() {
        // This posts to the main loop.
        EXPECT_TRUE(node->moveToThread(workerThreadId));
    });
    caller.join();

    // The migration is now enqueued on the main loop. Run the main loop to apply it.
    mainLoop->runPendingWork();

    // Check the node is now on the worker thread.
    EXPECT_EQ(node->ownerThreadId(), workerThreadId);
    EXPECT_EQ(node->ownerEventLoop(), workerLoop);

    // Stop worker and clean up.
    workerLoop->post([workerLoop]() { workerLoop->stop(); });
    worker.join();

    delete node;
}

TEST_F(CoreFixture, queuedConnectionStillDeliversOnNewThreadAfterMigration)
{
    using namespace std::chrono_literals;

    std::mutex mutex;
    std::condition_variable cv;
    bool workerReady   = false;
    bool receiverReady = false;
    bool received      = false;
    std::thread::id workerThreadId;
    std::thread::id callbackThreadId;

    // Worker thread hosts the receiver after migration.
    std::thread worker([&]() {
        EventLoop* workerLoop = Application::instance()->getOrCreateCurrentThreadEventLoop();
        ASSERT_NE(workerLoop, nullptr);
        workerThreadId = std::this_thread::get_id();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(3s);

        workerLoop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    // Create a simple receiver node on the main thread.
    struct Receiver final : Node {
        std::thread::id* cbThread;
        bool* receivedFlag;
        std::condition_variable* cv;
        std::mutex* mx;
        bool* readyFlag;
        explicit Receiver(std::thread::id* t, bool* r, std::condition_variable* c, std::mutex* m, bool* ready)
            : Node(), cbThread(t), receivedFlag(r), cv(c), mx(m), readyFlag(ready) {}
        void onValue() {
            *cbThread     = std::this_thread::get_id();
            *receivedFlag = true;
            if (EventLoop* loop = ownerEventLoop()) {
                loop->post([loop]() { loop->stop(); });
            }
        }
        void update() override {}
    };

    Signal<> sig;
    Receiver* receiver = new Receiver(
        &callbackThreadId, &received, &cv, &mutex, &receiverReady);

    // Connect with Queued delivery.
    sig.connect(NodePtr<Receiver>(receiver), &Receiver::onValue, ConnectionType::Queued);

    // Migrate receiver to worker thread (synchronous — we're on owner thread).
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerThreadId);
    ASSERT_NE(workerLoop, nullptr);
    EXPECT_TRUE(receiver->moveToThread(workerThreadId));

    // Emit the signal; the queued delivery must land on the worker thread.
    sig.emit();

    worker.join();

    EXPECT_TRUE(received);
    EXPECT_EQ(callbackThreadId, workerThreadId);

    delete receiver;
}

TEST_F(CoreFixture, moveToThreadPoolMovesToWorkerAndProcessesPostedWork)
{
    using namespace std::chrono_literals;

    ThreadPool* pool = Application::instance()->threadPool();
    ASSERT_NE(pool, nullptr);

    const std::vector<std::thread::id> workerThreadIds = pool->workerThreadIds();
    ASSERT_FALSE(workerThreadIds.empty());

    TestNode* node = new TestNode();
    EXPECT_EQ(node->threadId(), std::this_thread::get_id());

    ASSERT_TRUE(node->moveToThreadPool());
    EXPECT_NE(node->threadId(), std::this_thread::get_id());
    EXPECT_TRUE(std::find(workerThreadIds.begin(), workerThreadIds.end(), node->threadId()) != workerThreadIds.end());

    EventLoop* workerLoop = node->ownerEventLoop();
    ASSERT_NE(workerLoop, nullptr);

    std::mutex mutex;
    std::condition_variable cv;
    bool taskProcessed = false;
    bool deleted = false;
    std::thread::id taskThreadId;

    workerLoop->post([&]() {
        std::lock_guard<std::mutex> lock(mutex);
        taskThreadId = std::this_thread::get_id();
        taskProcessed = true;
        cv.notify_one();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        EXPECT_TRUE(cv.wait_for(lock, 1s, [&]() { return taskProcessed; }));
    }

    EXPECT_EQ(taskThreadId, node->threadId());

    workerLoop->post([&]() {
        delete node;
        std::lock_guard<std::mutex> lock(mutex);
        deleted = true;
        cv.notify_one();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        EXPECT_TRUE(cv.wait_for(lock, 1s, [&]() { return deleted; }));
    }
}

TEST_F(CoreFixture, applicationDestructionDeletesNodesMovedToThreadPool)
{
    std::atomic<int> destroyedCount{0};

    auto* root = new DestructionCountingNode(&destroyedCount);
    auto* child = new DestructionCountingNode(&destroyedCount, root);

    ASSERT_TRUE(root->moveToThreadPool());
    EXPECT_EQ(child->threadId(), root->threadId());
    EXPECT_NE(root->threadId(), std::this_thread::get_id());

    delete app;
    app = nullptr;

    EXPECT_EQ(destroyedCount.load(std::memory_order_relaxed), 2);
    EXPECT_EQ(Application::instance(), nullptr);
}

// ---------------------------------------------------------------------------
// Stress tests — lock-free control block and sharded registry
// ---------------------------------------------------------------------------

// Verifies that many concurrent NodePtr liveness checks (previously serialised
// on a single global mutex) are correct under load while the main thread
// concurrently marks and destroys nodes.
TEST_F(CoreFixture, stressTestConcurrentNodePtrChecksWhileDeleting)
{
    constexpr int kNodes         = 300;
    constexpr int kReaderThreads = 8;

    std::vector<TestNode*>          rawNodes;
    std::vector<NodePtr<TestNode>>  ptrs;
    rawNodes.reserve(kNodes);
    ptrs.reserve(kNodes);

    for (int i = 0; i < kNodes; ++i) {
        auto* n = new TestNode();
        rawNodes.push_back(n);
        ptrs.emplace_back(n);
    }

    // Reader threads spin-check liveness of every NodePtr concurrently.
    // With the old design each check took m_aliveNodesMutex (global exclusive
    // lock). With the control block the checks are lock-free atomic loads.
    std::atomic<bool>    stopReaders{false};
    std::atomic<int64_t> totalChecks{0};
    std::vector<std::thread> readers;

    for (int t = 0; t < kReaderThreads; ++t) {
        readers.emplace_back([&]() {
            int64_t localChecks = 0;
            while (! stopReaders.load(std::memory_order_relaxed)) {
                for (const auto& ptr : ptrs) {
                    (void)static_cast<bool>(ptr);  // isAlive — lock-free atomic
                    (void)ptr.isMarkedToDelete();  // lock-free atomic
                    ++localChecks;
                }
            }
            totalChecks.fetch_add(localChecks, std::memory_order_relaxed);
        });
    }

    // Give readers a moment to spin up before we start deleting.
    std::this_thread::yield();

    // Delete all nodes while the reader threads are running.
    for (auto* n : rawNodes) {
        n->deleteLater();
    }
    // loopOnce() runs the destructor of every node, setting alive=false on
    // each control block — observable immediately by the reader threads.
    app->loopOnce();

    stopReaders.store(true, std::memory_order_release);
    for (auto& th : readers) {
        th.join();
    }

    // Every NodePtr must now report dead without accessing freed memory.
    for (const auto& ptr : ptrs) {
        EXPECT_FALSE(static_cast<bool>(ptr));
        EXPECT_TRUE(ptr.isMarkedToDelete());
    }

    // Sanity: at least one full pass across all nodes happened.
    EXPECT_GT(totalChecks.load(), static_cast<int64_t>(kNodes));
    EXPECT_EQ(Application::instance()->getAliveNodesCount(), 0);
}

// Verifies that Queued signal slots are delivered correctly to many nodes
// living on a separate EventLoop under substantial concurrent post load.
// The test posts kReceiverCount * kEmitCount tasks to the worker's EventLoop
// and verifies every single one is executed without loss or duplication.
TEST_F(CoreFixture, stressTestQueuedSignalDeliveryUnderLoad)
{
    using namespace std::chrono_literals;

    constexpr int kReceiverCount = 100;
    constexpr int kEmitCount     = 200;
    const int     kExpectedTotal = kReceiverCount * kEmitCount;

    class CountingReceiver final : public Node
    {
    public:
        explicit CountingReceiver(std::atomic<int>& counter, Node* parent = nullptr)
            : Node(parent), m_counter(counter)
        {
        }

        void onValue(int) { m_counter.fetch_add(1, std::memory_order_relaxed); }

    protected:
        void update() override {}

    private:
        std::atomic<int>& m_counter;
    };

    std::atomic<int> totalReceived{0};

    std::mutex              mutex;
    std::condition_variable cv;
    bool                    workerReady = false;
    std::thread::id         workerThreadId;

    Signal<int> signal;

    std::thread worker([&]() {
        EventLoop* loop = app->getOrCreateCurrentThreadEventLoop();
        workerThreadId  = std::this_thread::get_id();

        // Create all receivers on the worker thread so their ownerEventLoop
        // is this loop. Queued signals will be posted here.
        for (int i = 0; i < kReceiverCount; ++i) {
            auto* r = new CountingReceiver(totalReceived);
            signal.connect(
                NodePtr<CountingReceiver>(r), &CountingReceiver::onValue, ConnectionType::Queued);
        }

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        // Safety net: stop after 10 s even if something goes wrong.
        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(10s);

        loop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    // Emit kEmitCount times from the main thread; every Queued slot posts a
    // task to the worker's queue. All posts come from this thread and are
    // therefore ordered with respect to each other.
    for (int i = 0; i < kEmitCount; ++i) {
        signal.emit(i);
    }

    // Post a stop task AFTER all emission tasks. The worker's FIFO queue
    // guarantees the stop runs only after all kExpectedTotal tasks finish.
    EventLoop* workerLoop = app->getEventLoopByThreadId(workerThreadId);
    ASSERT_NE(workerLoop, nullptr);
    workerLoop->post([workerLoop] { workerLoop->stop(); });

    worker.join();

    EXPECT_EQ(totalReceived.load(), kExpectedTotal);
}

// Verifies that emitting a Queued signal from multiple threads concurrently:
//   1. Delivers every invocation (count matches total emits across all threads).
//   2. Each invocation runs on the receiver's owner thread, not the emitter's.
TEST_F(CoreFixture, queuedSignalFromManyThreadsDeliversOnReceiverThread)
{
    using namespace std::chrono_literals;

    constexpr int kEmitterCount = 8;
    constexpr int kEmitsPerThread = 50;
    const int     kExpectedTotal  = kEmitterCount * kEmitsPerThread;

    struct TrackingReceiver final : Node
    {
        std::atomic<int>  count{0};
        std::atomic<bool> wrongThread{false};

        TrackingReceiver() : Node() {}

        void onValue(int)
        {
            if (std::this_thread::get_id() != threadId()) {
                wrongThread.store(true, std::memory_order_relaxed);
            }
            count.fetch_add(1, std::memory_order_relaxed);
        }

        void update() override {}
    };

    std::mutex              mutex;
    std::condition_variable cv;
    bool                    workerReady  = false;
    std::thread::id         workerThreadId;
    EventLoop*              workerLoop   = nullptr;

    // Receiver lives on a dedicated worker thread.
    TrackingReceiver* receiver = nullptr;

    std::thread worker([&]() {
        workerLoop     = app->getOrCreateCurrentThreadEventLoop();
        workerThreadId = std::this_thread::get_id();
        receiver       = new TrackingReceiver();

        {
            std::lock_guard<std::mutex> lock(mutex);
            workerReady = true;
        }
        cv.notify_one();

        Timer keepAlive;
        keepAlive.setSingleShot(true);
        keepAlive.start(10s);

        workerLoop->run();
    });

    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return workerReady; });
    }

    Signal<int> signal;
    signal.connect(NodePtr<TrackingReceiver>(receiver), &TrackingReceiver::onValue, ConnectionType::Queued);

    // Launch kEmitterCount threads, each emitting kEmitsPerThread times.
    std::vector<std::thread> emitters;
    emitters.reserve(kEmitterCount);
    for (int i = 0; i < kEmitterCount; ++i) {
        emitters.emplace_back([&signal, i]() {
            for (int j = 0; j < kEmitsPerThread; ++j) {
                signal.emit(i * kEmitsPerThread + j);
            }
        });
    }
    for (auto& t : emitters) {
        t.join();
    }

    // All emits have been posted. Stop the worker after the queue drains.
    workerLoop->post([workerLoop] { workerLoop->stop(); });
    worker.join();

    EXPECT_EQ(receiver->count.load(), kExpectedTotal);
    EXPECT_FALSE(receiver->wrongThread.load());

    delete receiver;
}

TEST_F(CoreFixture, applicationDestructionDeletesRootAndMovedToThreadPoolNodes)
{
    using namespace std::chrono_literals;

    std::vector<NodePtr<TestNode>> nodePtrs;

    // Create some root nodes
    TestNode* root1 = new TestNode();
    TestNode* root2 = new TestNode();

    // Create a child node under root1
    TestNode* child = new TestNode(root1);

    // Move root2 to thread pool
    ASSERT_TRUE(root2->moveToThreadPool());

    // Store NodePtrs to verify deletion later
    nodePtrs.push_back(NodePtr<TestNode>(root1));
    nodePtrs.push_back(NodePtr<TestNode>(root2));
    nodePtrs.push_back(NodePtr<TestNode>(child));

    // Verify all nodes are alive before destruction
    EXPECT_TRUE(nodePtrs[0].isAlive());
    EXPECT_TRUE(nodePtrs[1].isAlive());
    EXPECT_TRUE(nodePtrs[2].isAlive());

    // Verify thread ownership
    EXPECT_EQ(root1->threadId(), std::this_thread::get_id());
    EXPECT_NE(root2->threadId(), std::this_thread::get_id());
    EXPECT_EQ(child->threadId(), root1->threadId());

    // Verify node count: root2 moved to thread pool, so only root1 is in main thread
    EXPECT_EQ(Application::instance()->getRootNodesCount(), 1);

    // Delete the Application, which should delete all nodes
    // (both main-thread roots and thread-pool nodes)
    delete app;
    app = nullptr;


    // Verify all nodes have been deleted
    EXPECT_FALSE(nodePtrs[0].isAlive());
    EXPECT_FALSE(nodePtrs[1].isAlive());
    EXPECT_FALSE(nodePtrs[2].isAlive());

    EXPECT_EQ(Application::instance(), nullptr);
}

// ─────────────────────────────────────────────────────────────────────────────
// moveToThread: hooks, bookkeeping and edge cases
// ─────────────────────────────────────────────────────────────────────────────

namespace {

struct HookEvent {
    enum Kind { AboutToMove, Moved } kind;
    const Node* node;
    EventLoop* ownerAtCall;  // ownerEventLoop() when the hook runs
    EventLoop* argument;     // newLoop / oldLoop passed to the hook
};

class HookRecordingNode final : public snf::Node
{
public:
    explicit HookRecordingNode(std::vector<HookEvent>* events, Node* parent = nullptr)
        : Node(parent), m_events(events)
    {
    }

protected:
    void update() override {}

    void onAboutToMoveToThread(EventLoop* newLoop) override
    {
        m_events->push_back({HookEvent::AboutToMove, this, ownerEventLoop(), newLoop});
    }

    void onMovedToThread(EventLoop* oldLoop) override
    {
        m_events->push_back({HookEvent::Moved, this, ownerEventLoop(), oldLoop});
    }

private:
    std::vector<HookEvent>* m_events;
};

class DestructionThreadNode final : public snf::Node
{
public:
    struct Record {
        std::mutex mutex;
        std::condition_variable cv;
        int destroyed = 0;
        std::thread::id destroyedOn;
        std::thread::id ownerAtDestruction;
    };

    explicit DestructionThreadNode(std::shared_ptr<Record> record, Node* parent = nullptr)
        : Node(parent), m_record(std::move(record))
    {
    }

    ~DestructionThreadNode() override
    {
        std::lock_guard<std::mutex> lock(m_record->mutex);
        ++m_record->destroyed;
        m_record->destroyedOn = std::this_thread::get_id();
        m_record->ownerAtDestruction = ownerThreadId();
        m_record->cv.notify_all();
    }

protected:
    void update() override {}

private:
    std::shared_ptr<Record> m_record;
};

// Runs @p fn on @p loop's thread and waits until it has finished. Because the
// task queue is FIFO, this also guarantees that previously posted tasks ran.
template <typename Fn>
bool runOnLoopAndWait(EventLoop* loop, Fn fn, std::chrono::milliseconds timeout = std::chrono::milliseconds(1000))
{
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> future = done->get_future();
    loop->post([fn, done]() mutable {
        fn();
        done->set_value();
    });
    return future.wait_for(timeout) == std::future_status::ready;
}

}  // namespace

TEST_F(CoreFixture, moveToThreadInvokesHooksInOrderForWholeSubtree)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    std::vector<HookEvent> events;
    auto* root = new HookRecordingNode(&events);
    auto* child = new HookRecordingNode(&events, root);
    EventLoop* mainLoop = root->ownerEventLoop();

    ASSERT_TRUE(root->moveToThread(workerId));  // synchronous: called on owner thread

    // onAboutToMoveToThread() for the whole subtree has run here, on the old
    // owner, before anything was handed over; onMovedToThread() runs on the
    // new owner thread (FIFO: done once a later task there has run).
    ASSERT_TRUE(runOnLoopAndWait(workerLoop, []() {}));
    ASSERT_EQ(events.size(), 4u);

    EXPECT_EQ(events[0].kind, HookEvent::AboutToMove);
    EXPECT_EQ(events[0].node, root);
    EXPECT_EQ(events[0].ownerAtCall, mainLoop);
    EXPECT_EQ(events[0].argument, workerLoop);

    EXPECT_EQ(events[1].kind, HookEvent::AboutToMove);
    EXPECT_EQ(events[1].node, child);
    EXPECT_EQ(events[1].ownerAtCall, mainLoop);
    EXPECT_EQ(events[1].argument, workerLoop);

    EXPECT_EQ(events[2].kind, HookEvent::Moved);
    EXPECT_EQ(events[2].node, root);
    EXPECT_EQ(events[2].ownerAtCall, workerLoop);
    EXPECT_EQ(events[2].argument, mainLoop);

    EXPECT_EQ(events[3].kind, HookEvent::Moved);
    EXPECT_EQ(events[3].node, child);
    EXPECT_EQ(events[3].ownerAtCall, workerLoop);
    EXPECT_EQ(events[3].argument, mainLoop);

    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [root]() { delete root; }));
}

TEST_F(CoreFixture, moveToThreadSameThreadDoesNotInvokeHooks)
{
    std::vector<HookEvent> events;
    auto* root = new HookRecordingNode(&events);
    new HookRecordingNode(&events, root);

    EXPECT_TRUE(root->moveToThread(std::this_thread::get_id()));
    EXPECT_TRUE(events.empty());

    delete root;
}

TEST_F(CoreFixture, moveToThreadUpdatesNodeAndRootBookkeepingExactly)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* root = new TestNode();
    auto* child = new TestNode(root);
    new TestNode(child);
    EventLoop* mainLoop = root->ownerEventLoop();

    const std::size_t mainNodesBefore = mainLoop->registeredNodesCount();
    const std::size_t mainRootsBefore = mainLoop->getRootNodesCount();
    const std::size_t workerNodesBefore = workerLoop->registeredNodesCount();
    const std::size_t workerRootsBefore = workerLoop->getRootNodesCount();

    ASSERT_TRUE(root->moveToThread(workerId));

    // All three nodes change loop, but only the root is a root on the target.
    EXPECT_EQ(mainLoop->registeredNodesCount(), mainNodesBefore - 3);
    EXPECT_EQ(workerLoop->registeredNodesCount(), workerNodesBefore + 3);
    EXPECT_EQ(mainLoop->getRootNodesCount(), mainRootsBefore - 1);
    EXPECT_EQ(workerLoop->getRootNodesCount(), workerRootsBefore + 1);
    EXPECT_TRUE(root->isRoot());
    EXPECT_FALSE(child->isRoot());

    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [root]() { delete root; }));
    EXPECT_EQ(workerLoop->registeredNodesCount(), workerNodesBefore);
    EXPECT_EQ(workerLoop->getRootNodesCount(), workerRootsBefore);
}

TEST_F(CoreFixture, asyncMoveToThreadIsIgnoredIfNodeIsDeletedBeforeItApplies)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    std::vector<HookEvent> events;
    auto* node = new HookRecordingNode(&events);
    EventLoop* mainLoop = node->ownerEventLoop();
    const std::size_t workerNodesBefore = workerLoop->registeredNodesCount();

    // Called from a non-owner thread: the migration is posted to mainLoop.
    std::thread caller([&]() { EXPECT_TRUE(node->moveToThread(workerId)); });
    caller.join();

    delete node;
    mainLoop->runPendingWork();

    EXPECT_TRUE(events.empty());
    EXPECT_EQ(workerLoop->registeredNodesCount(), workerNodesBefore);
}

TEST_F(CoreFixture, moveToThreadPoolReturnsFalseAfterPoolShutdown)
{
    ThreadPool pool(1);
    pool.shutdown();

    auto* node = new TestNode();
    const std::thread::id before = node->ownerThreadId();

    const auto refused = node->moveToThreadPool(&pool);
    ASSERT_TRUE(refused.isErr());
    EXPECT_EQ(refused.error(), MoveError::NoWorker);
    EXPECT_EQ(node->ownerThreadId(), before);

    delete node;
}

TEST_F(CoreFixture, chainedMigrationsKeepAffinityAndBookkeepingConsistent)
{
    ThreadPool pool(2);
    const std::vector<std::thread::id> workerIds = pool.workerThreadIds();
    ASSERT_EQ(workerIds.size(), 2u);
    EventLoop* loopA = Application::instance()->getEventLoopByThreadId(workerIds[0]);
    EventLoop* loopB = Application::instance()->getEventLoopByThreadId(workerIds[1]);
    ASSERT_NE(loopA, nullptr);
    ASSERT_NE(loopB, nullptr);

    std::vector<HookEvent> events;  // only touched by the current owner thread
    auto* root = new HookRecordingNode(&events);
    auto* child = new HookRecordingNode(&events, root);
    EventLoop* mainLoop = root->ownerEventLoop();
    const std::thread::id mainId = std::this_thread::get_id();
    const std::size_t mainNodesBefore = mainLoop->registeredNodesCount();
    const std::size_t mainRootsBefore = mainLoop->getRootNodesCount();

    // main -> A (synchronous)
    ASSERT_TRUE(root->moveToThread(workerIds[0]));
    EXPECT_EQ(child->ownerEventLoop(), loopA);

    // A -> B (asynchronous: posted to A, the current owner)
    ASSERT_TRUE(root->moveToThread(workerIds[1]));
    ASSERT_TRUE(runOnLoopAndWait(loopA, []() {}));
    EXPECT_EQ(root->ownerEventLoop(), loopB);
    EXPECT_EQ(child->ownerEventLoop(), loopB);
    EXPECT_EQ(loopA->registeredNodesCount(), 0u);
    EXPECT_EQ(loopA->getRootNodesCount(), 0u);

    // B -> main (asynchronous: posted to B)
    ASSERT_TRUE(root->moveToThread(mainId));
    ASSERT_TRUE(runOnLoopAndWait(loopB, []() {}));
    mainLoop->runPendingWork();  // the end of the move runs on the new owner
    EXPECT_EQ(root->ownerThreadId(), mainId);
    EXPECT_EQ(child->ownerThreadId(), mainId);
    EXPECT_EQ(loopB->registeredNodesCount(), 0u);
    EXPECT_EQ(loopB->getRootNodesCount(), 0u);
    EXPECT_EQ(mainLoop->registeredNodesCount(), mainNodesBefore);
    EXPECT_EQ(mainLoop->getRootNodesCount(), mainRootsBefore);

    // Three migrations x two nodes x two hooks.
    EXPECT_EQ(events.size(), 12u);

    delete root;
}

TEST_F(CoreFixture, asyncMoveToThreadDoesNotSplitNodeFromParentAddedBeforeItApplies)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);

    auto* node = new TestNode();
    EventLoop* mainLoop = node->ownerEventLoop();

    // Request accepted from another thread while node is still a root.
    std::thread caller([&]() { EXPECT_TRUE(node->moveToThread(workerId)); });
    caller.join();

    // Before the posted migration runs, the node gets a parent on main.
    auto* parent = new TestNode();
    node->setParent(parent);

    mainLoop->runPendingWork();

    // Parent and child must still share the same thread.
    EXPECT_EQ(node->ownerThreadId(), parent->ownerThreadId());
    EXPECT_EQ(node->ownerEventLoop(), parent->ownerEventLoop());

    if (node->ownerEventLoop() == parent->ownerEventLoop()) {
        delete parent;
    }
}

TEST_F(CoreFixture, nodeMigratedAfterForeignDeleteLaterIsDestroyedOnItsOwnerThread)
{
    using namespace std::chrono_literals;

    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);

    auto record = std::make_shared<DestructionThreadNode::Record>();
    auto* node = new DestructionThreadNode(record);
    EventLoop* mainLoop = node->ownerEventLoop();

    // deleteLater() from a foreign thread posts the delete to the current
    // owner (main).
    std::thread caller([&]() { node->deleteLater(); });
    caller.join();

    // The node is migrated (or the migration is refused) before main
    // processes that posted delete.
    (void) node->moveToThread(workerId);  // either outcome is fine here
    mainLoop->runPendingWork();

    std::unique_lock<std::mutex> lock(record->mutex);
    ASSERT_TRUE(record->cv.wait_for(lock, 1s, [&]() { return record->destroyed > 0; }));
    EXPECT_EQ(record->destroyed, 1);
    // Never destroyed from a thread other than its owner.
    EXPECT_EQ(record->destroyedOn, record->ownerAtDestruction);
}

TEST_F(CoreFixture, deleteLaterFromForeignThreadDoesNotTouchNodeAfterOwnerDeletesIt)
{
    using namespace std::chrono_literals;

    // deleteLater() called from a non-owner thread hands the delete to the
    // owner loop. The owner may destroy the node immediately, so the caller
    // must not touch the node (or its registry entry) after handing it over.
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);

    constexpr int kIterations = 300;
    for (int i = 0; i < kIterations; ++i) {
        auto record = std::make_shared<DestructionThreadNode::Record>();
        auto* node = new DestructionThreadNode(record);
        ASSERT_TRUE(node->moveToThread(workerId));

        ASSERT_NO_THROW(node->deleteLater()) << "iteration " << i;

        std::unique_lock<std::mutex> lock(record->mutex);
        ASSERT_TRUE(record->cv.wait_for(lock, 1s, [&]() { return record->destroyed > 0; })) << "iteration " << i;
        ASSERT_EQ(record->destroyed, 1);
    }
}

// ---- Destruction contract: only on the owner thread (Debug warning) ----

namespace {
constexpr const char* kForeignDestroyWarning = "destroyed from a thread other than its owner";
}

TEST_F(CoreFixture, destroyingNodeOffOwnerThreadWhileOwnerLoopRunsWarnsInDebug)
{
#ifdef NDEBUG
    GTEST_SKIP() << "The warning is only emitted in Debug builds";
#endif
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* node = new TestNode();
    ASSERT_TRUE(node->moveToThread(workerId));

    // Park the worker inside a task: its loop is running, but it is not
    // touching the node while we destroy it, so the test itself is race-free.
    std::promise<void> parked;
    std::promise<void> release;
    std::shared_future<void> releaseFuture = release.get_future().share();
    workerLoop->post([&parked, releaseFuture]() {
        parked.set_value();
        releaseFuture.wait();
    });
    parked.get_future().wait();

    testing::internal::CaptureStderr();
    delete node;
    const std::string output = testing::internal::GetCapturedStderr();
    release.set_value();

    EXPECT_NE(output.find(kForeignDestroyWarning), std::string::npos) << output;
}

TEST_F(CoreFixture, destroyingNodeOnOwnerThreadDoesNotWarn)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* node = new TestNode();
    ASSERT_TRUE(node->moveToThread(workerId));

    testing::internal::CaptureStderr();
    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [node]() { delete node; }));
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_EQ(output.find(kForeignDestroyWarning), std::string::npos) << output;
}

TEST_F(CoreFixture, destroyingNodeAfterOwnerLoopStoppedDoesNotWarn)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);

    auto* node = new TestNode();
    ASSERT_TRUE(node->moveToThread(workerId));
    pool.shutdown();  // the owner loop is no longer running

    testing::internal::CaptureStderr();
    delete node;
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_EQ(output.find(kForeignDestroyWarning), std::string::npos) << output;
}

// ---- Affinity read from foreign threads while the node migrates ----

namespace {

// Records, for every slot call and every migration hook, whether it ran on
// the node's owner thread. Every field is only touched under the mutex.
class AffinityProbeNode final : public snf::Node
{
public:
    struct Record {
        std::mutex mutex;
        std::condition_variable cv;
        int slotCalls = 0;
        int slotCallsOffOwner = 0;
        std::thread::id slotThread;
        int hooksOffOwner = 0;
    };

    explicit AffinityProbeNode(std::shared_ptr<Record> record, Node* parent = nullptr)
        : Node(parent), m_record(std::move(record))
    {
    }

    void onSignal()
    {
        const bool onOwner = ownerEventLoop()->isInThisThread();
        std::lock_guard<std::mutex> lock(m_record->mutex);
        ++m_record->slotCalls;
        if (! onOwner) {
            ++m_record->slotCallsOffOwner;
        }
        m_record->slotThread = std::this_thread::get_id();
        m_record->cv.notify_all();
    }

protected:
    void update() override {}

    void onAboutToMoveToThread(EventLoop* /*newLoop*/) override
    {
        const bool onOwner = ownerEventLoop()->isInThisThread();
        std::lock_guard<std::mutex> lock(m_record->mutex);
        if (! onOwner) {
            ++m_record->hooksOffOwner;
        }
    }

private:
    std::shared_ptr<Record> m_record;
};

}  // namespace

TEST_F(CoreFixture, queuedEmitFromAnotherThreadWhileReceiverMigratesIsRaceFree)
{
    // The emitter reads the receiver's owner loop while the receiver keeps
    // migrating between main and a worker. The data race this guards against
    // is only reported when the suite runs under ThreadSanitizer.
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* node = new TestNode();
    EventLoop* mainLoop = node->ownerEventLoop();
    const std::thread::id mainId = std::this_thread::get_id();

    std::atomic<int> delivered{0};
    Signal<> sig;
    sig.connect(
        NodePtr<TestNode>(node), [&delivered](TestNode&) { delivered.fetch_add(1); }, ConnectionType::Queued);

    std::atomic<bool> stop{false};
    std::thread emitter([&]() {
        while (! stop.load()) {
            sig.emit();
        }
    });

    for (int i = 0; i < 200; ++i) {
        ASSERT_TRUE(node->moveToThread(workerId));  // synchronous: main is the owner
        ASSERT_TRUE(node->moveToThread(mainId));    // asynchronous: posted to the worker
        ASSERT_TRUE(runOnLoopAndWait(workerLoop, []() {}));
        mainLoop->runPendingWork();
    }

    stop.store(true);
    emitter.join();

    // Drain deliveries still queued on either loop (they may forward once).
    for (int i = 0; i < 2; ++i) {
        ASSERT_TRUE(runOnLoopAndWait(workerLoop, []() {}));
        mainLoop->runPendingWork();
    }

    EXPECT_GT(delivered.load(), 0);
    delete node;
}

TEST_F(CoreFixture, queuedSlotRunsOnNewOwnerWhenReceiverMigratesBeforeDelivery)
{
    using namespace std::chrono_literals;

    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto record = std::make_shared<AffinityProbeNode::Record>();
    auto* node = new AffinityProbeNode(record);
    EventLoop* mainLoop = node->ownerEventLoop();

    Signal<> sig;
    sig.connect(NodePtr<AffinityProbeNode>(node), &AffinityProbeNode::onSignal, ConnectionType::Queued);

    // The delivery is queued on main, the current owner...
    sig.emit();
    // ...but the receiver moves to the worker before main processes it.
    ASSERT_TRUE(node->moveToThread(workerId));
    mainLoop->runPendingWork();

    {
        std::unique_lock<std::mutex> lock(record->mutex);
        ASSERT_TRUE(record->cv.wait_for(lock, 1s, [&]() { return record->slotCalls > 0; }));
        EXPECT_EQ(record->slotCalls, 1);
        EXPECT_EQ(record->slotCallsOffOwner, 0);
        EXPECT_EQ(record->slotThread, workerId);
    }

    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [node]() { delete node; }));
}

TEST_F(CoreFixture, asyncMoveToThreadRunsOnNewOwnerWhenNodeMigratesBeforeItApplies)
{
    ThreadPool pool(2);
    const std::vector<std::thread::id> workerIds = pool.workerThreadIds();
    ASSERT_EQ(workerIds.size(), 2u);
    EventLoop* loopA = Application::instance()->getEventLoopByThreadId(workerIds[0]);
    EventLoop* loopB = Application::instance()->getEventLoopByThreadId(workerIds[1]);
    ASSERT_NE(loopA, nullptr);
    ASSERT_NE(loopB, nullptr);

    auto record = std::make_shared<AffinityProbeNode::Record>();
    auto* node = new AffinityProbeNode(record);
    EventLoop* mainLoop = node->ownerEventLoop();

    // Request main -> B from another thread: posted to main, the owner.
    std::thread caller([&]() { EXPECT_TRUE(node->moveToThread(workerIds[1])); });
    caller.join();

    // Before main processes it, the node moves to A.
    ASSERT_TRUE(node->moveToThread(workerIds[0]));
    mainLoop->runPendingWork();
    ASSERT_TRUE(runOnLoopAndWait(loopA, []() {}));

    // The pending request is honoured, but applied on A (the owner by then).
    EXPECT_EQ(node->ownerEventLoop(), loopB);
    {
        std::lock_guard<std::mutex> lock(record->mutex);
        EXPECT_EQ(record->hooksOffOwner, 0);
    }

    ASSERT_TRUE(runOnLoopAndWait(loopB, [node]() { delete node; }));
}

// ---- Phase 0: moveToThreadPool placement and shut-down pools ----

TEST_F(CoreFixture, moveToThreadPoolPrefersWorkerWithFewerNodesOverOneWithAnIdleTimer)
{
    using namespace std::chrono_literals;

    ThreadPool pool(2);
    const std::vector<std::thread::id> workerIds = pool.workerThreadIds();
    ASSERT_EQ(workerIds.size(), 2u);
    EventLoop* loopA = Application::instance()->getEventLoopByThreadId(workerIds[0]);
    EventLoop* loopB = Application::instance()->getEventLoopByThreadId(workerIds[1]);
    ASSERT_NE(loopA, nullptr);
    ASSERT_NE(loopB, nullptr);

    // A: one node, an armed timer (keeps hasPendingWork true while idle).
    auto* timer = new Timer();
    timer->start(10s);
    ASSERT_TRUE(timer->moveToThread(workerIds[0]));

    // B: five plain nodes.
    std::vector<TestNode*> plain;
    for (int i = 0; i < 5; ++i) {
        plain.push_back(new TestNode());
        ASSERT_TRUE(plain.back()->moveToThread(workerIds[1]));
    }

    auto* candidate = new TestNode();
    ASSERT_TRUE(candidate->moveToThreadPool(&pool));
    EXPECT_EQ(candidate->ownerThreadId(), workerIds[0]);

    EventLoop* candidateLoop = candidate->ownerEventLoop();
    ASSERT_TRUE(runOnLoopAndWait(candidateLoop, [candidate]() { delete candidate; }));
    ASSERT_TRUE(runOnLoopAndWait(loopA, [timer]() { delete timer; }));
    ASSERT_TRUE(runOnLoopAndWait(loopB, [plain]() {
        for (TestNode* node : plain) {
            delete node;
        }
    }));
}

TEST_F(CoreFixture, moveToThreadPoolSpreadsConsecutiveNodesEvenlyAcrossWorkers)
{
    ThreadPool pool(4);
    const std::vector<std::thread::id> workerIds = pool.workerThreadIds();
    ASSERT_EQ(workerIds.size(), 4u);

    std::vector<TestNode*> nodes;
    for (int i = 0; i < 40; ++i) {
        nodes.push_back(new TestNode());
        ASSERT_TRUE(nodes.back()->moveToThreadPool(&pool));  // synchronous: main is the owner
    }

    for (const std::thread::id& workerId : workerIds) {
        const auto count = std::count_if(nodes.begin(), nodes.end(), [&](const TestNode* node) {
            return node->ownerThreadId() == workerId;
        });
        EXPECT_EQ(count, 10);
    }

    for (TestNode* node : nodes) {
        ASSERT_TRUE(runOnLoopAndWait(node->ownerEventLoop(), [node]() { delete node; }));
    }
}

TEST_F(CoreFixture, moveToThreadPoolKeepsNodeThatAlreadyLivesOnThePool)
{
    ThreadPool pool(2);
    const std::vector<std::thread::id> workerIds = pool.workerThreadIds();
    ASSERT_EQ(workerIds.size(), 2u);
    EventLoop* loopB = Application::instance()->getEventLoopByThreadId(workerIds[1]);
    ASSERT_NE(loopB, nullptr);

    // B hosts the node; A is empty and therefore looks less loaded.
    auto* node = new TestNode();
    ASSERT_TRUE(node->moveToThread(workerIds[1]));

    EXPECT_TRUE(node->moveToThreadPool(&pool));
    ASSERT_TRUE(runOnLoopAndWait(loopB, []() {}));  // let any posted migration apply
    EXPECT_EQ(node->ownerEventLoop(), loopB);

    ASSERT_TRUE(runOnLoopAndWait(node->ownerEventLoop(), [node]() { delete node; }));
}

TEST_F(CoreFixture, moveToThreadPoolRejectsChildWhoseParentStaysOnAnotherThread)
{
    ThreadPool pool(1);

    auto* parent = new TestNode();
    auto* child = new TestNode(parent);
    const std::thread::id mainId = std::this_thread::get_id();

    const auto split = child->moveToThreadPool(&pool);
    ASSERT_TRUE(split.isErr());
    EXPECT_EQ(split.error(), MoveError::ParentOwnedElsewhere);
    EXPECT_EQ(child->ownerThreadId(), mainId);
    EXPECT_EQ(parent->ownerThreadId(), mainId);

    delete parent;
}

TEST_F(CoreFixture, moveToThreadRejectsWorkerOfAShutDownPool)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    pool.shutdown();

    // The worker's loop stays registered with the Application, but it will
    // never run again: a node moved there would be stranded.
    auto* node = new TestNode();
    const std::thread::id before = node->ownerThreadId();

    const auto stranded = node->moveToThread(workerId);
    ASSERT_TRUE(stranded.isErr());
    EXPECT_EQ(stranded.error(), MoveError::TargetRetired);
    EXPECT_EQ(node->ownerThreadId(), before);

    delete node;
}

TEST_F(CoreFixture, asyncMoveToThreadIsDroppedIfTargetPoolShutsDownBeforeItApplies)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);

    auto* node = new TestNode();
    EventLoop* mainLoop = node->ownerEventLoop();

    // Accepted from another thread while the worker is still alive...
    std::thread caller([&]() { EXPECT_TRUE(node->moveToThread(workerId)); });
    caller.join();

    // ...but the pool shuts down before main applies it.
    pool.shutdown();
    mainLoop->runPendingWork();

    EXPECT_EQ(node->ownerEventLoop(), mainLoop);

    delete node;
}

// ---- Phase 2: Executor abstraction and the debug affinity checker ----

TEST_F(CoreFixture, eventLoopIsTheExecutorOfItsNodes)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* node = new TestNode();
    EventLoop* mainLoop = node->ownerEventLoop();
    Executor* mainExecutor = mainLoop;

    EXPECT_EQ(node->ownerExecutor(), mainExecutor);
    EXPECT_EQ(mainExecutor->eventLoop(), mainLoop);
    EXPECT_TRUE(mainExecutor->isCurrent());
    EXPECT_FALSE(mainExecutor->isRetired());

    ASSERT_TRUE(node->moveToThread(workerId));
    EXPECT_EQ(node->ownerExecutor(), static_cast<Executor*>(workerLoop));
    EXPECT_FALSE(node->ownerExecutor()->isCurrent());  // main is not the worker
    EXPECT_TRUE(node->ownerExecutor()->isActive());    // the worker loop is running

    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [node]() { delete node; }));
}

TEST_F(CoreFixture, executorPostAndCurrentAreConsistentOnTheOwnerThread)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    Executor* executor = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(executor, nullptr);

    auto result = std::make_shared<std::promise<std::pair<std::thread::id, bool>>>();
    auto future = result->get_future();
    executor->post([executor, result]() { result->set_value({std::this_thread::get_id(), executor->isCurrent()}); });

    ASSERT_EQ(future.wait_for(std::chrono::seconds(1)), std::future_status::ready);
    const auto [ranOn, wasCurrent] = future.get();
    EXPECT_EQ(ranOn, workerId);
    EXPECT_TRUE(wasCurrent);
    EXPECT_FALSE(executor->isCurrent());
}

TEST_F(CoreFixture, executorOfAShutDownPoolIsRetiredAndInactive)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    Executor* executor = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(executor, nullptr);
    EXPECT_TRUE(executor->isActive());

    pool.shutdown();

    EXPECT_TRUE(executor->isRetired());
    EXPECT_FALSE(executor->isActive());
}

TEST_F(CoreFixture, nodePtrReportsTheLastOwnerExecutorAfterTheNodeIsDestroyed)
{
    auto* node = new TestNode();
    Executor* owner = node->ownerExecutor();
    NodePtr<TestNode> ptr(node);

    delete node;

    EXPECT_FALSE(ptr);
    EXPECT_EQ(ptr.ownerExecutor(), owner);
    EXPECT_EQ(ptr.ownerEventLoop(), owner->eventLoop());
    EXPECT_EQ(NodePtr<TestNode>(nullptr).ownerExecutor(), nullptr);
}

TEST_F(CoreFixture, deleteLaterThroughTheExecutorDestroysOnTheOwnerThread)
{
    using namespace std::chrono_literals;

    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);

    auto record = std::make_shared<DestructionThreadNode::Record>();
    auto* node = new DestructionThreadNode(record);
    ASSERT_TRUE(node->moveToThread(workerId));

    node->deleteLater();  // from main: forwarded to the worker's executor

    std::unique_lock<std::mutex> lock(record->mutex);
    ASSERT_TRUE(record->cv.wait_for(lock, 1s, [&]() { return record->destroyed > 0; }));
    EXPECT_EQ(record->destroyedOn, workerId);
}

namespace {
constexpr const char* kForeignAffinityWarning = "from a thread other than its owner";

// Moves @p node to @p workerLoop's thread and parks that loop inside a task,
// so the loop counts as running while the test touches the node from main.
// The returned promise releases the worker.
std::shared_ptr<std::promise<void>> parkWorker(EventLoop* workerLoop)
{
    auto parked = std::make_shared<std::promise<void>>();
    auto release = std::make_shared<std::promise<void>>();
    std::shared_future<void> released = release->get_future().share();
    workerLoop->post([parked, released]() {
        parked->set_value();
        released.wait();
    });
    parked->get_future().wait();
    return release;
}
}  // namespace

TEST_F(CoreFixture, creatingAChildOfANodeOwnedByAnotherRunningThreadWarnsInDebug)
{
#ifdef NDEBUG
    GTEST_SKIP() << "The warning is only emitted in Debug builds";
#endif
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* parent = new TestNode();
    ASSERT_TRUE(parent->moveToThread(workerId));
    auto release = parkWorker(workerLoop);

    testing::internal::CaptureStderr();
    new TestNode(parent);  // mutates parent's children from main
    const std::string output = testing::internal::GetCapturedStderr();
    release->set_value();

    EXPECT_NE(output.find(kForeignAffinityWarning), std::string::npos) << output;
    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [parent]() { delete parent; }));
}

TEST_F(CoreFixture, setParentFromAnotherThreadWhileOwnerRunsWarnsInDebug)
{
#ifdef NDEBUG
    GTEST_SKIP() << "The warning is only emitted in Debug builds";
#endif
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* parent = new TestNode();
    auto* child = new TestNode(parent);
    ASSERT_TRUE(parent->moveToThread(workerId));
    auto release = parkWorker(workerLoop);

    testing::internal::CaptureStderr();
    child->setParent(nullptr);  // detaches from main: races with the worker
    const std::string output = testing::internal::GetCapturedStderr();
    release->set_value();

    EXPECT_NE(output.find(kForeignAffinityWarning), std::string::npos) << output;
    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [parent, child]() {
        delete child;
        delete parent;
    }));
}

TEST_F(CoreFixture, treeChangesOnTheOwnerThreadDoNotWarn)
{
    ThreadPool pool(1);
    const std::thread::id workerId = pool.workerThreadIds().at(0);
    EventLoop* workerLoop = Application::instance()->getEventLoopByThreadId(workerId);
    ASSERT_NE(workerLoop, nullptr);

    auto* parent = new TestNode();
    ASSERT_TRUE(parent->moveToThread(workerId));

    testing::internal::CaptureStderr();
    ASSERT_TRUE(runOnLoopAndWait(workerLoop, [parent]() {
        auto* child = new TestNode(parent);
        child->setParent(nullptr);
        child->setParent(parent);
        delete parent;
    }));
    // Main-thread nodes touched while main's loop is not running: no warning.
    auto* local = new TestNode();
    auto* localChild = new TestNode(local);
    localChild->setParent(nullptr);
    delete localChild;
    delete local;
    const std::string output = testing::internal::GetCapturedStderr();

    EXPECT_EQ(output.find(kForeignAffinityWarning), std::string::npos) << output;
}

TEST_F(CoreFixture, foreignDeleteLaterIsDroppedIfTheOwnerDestroysTheNodeFirst)
{
    std::atomic<int> destroyed{0};
    auto* node = new DestructionCountingNode(&destroyed);
    EventLoop* mainLoop = node->ownerEventLoop();

    // Requested from another thread: the delete is posted to main...
    std::thread caller([&]() { node->deleteLater(); });
    caller.join();

    // ...but main destroys the node itself before processing it.
    delete node;
    mainLoop->runPendingWork();
    Application::instance()->loopOnce();

    EXPECT_EQ(destroyed.load(), 1);
}

TEST_F(CoreFixture, asyncMoveOfAChildToItsParentsThreadIsANoOp)
{
    std::vector<HookEvent> events;
    auto* parent = new HookRecordingNode(&events);
    auto* child = new HookRecordingNode(&events, parent);
    EventLoop* mainLoop = parent->ownerEventLoop();
    const std::thread::id mainId = std::this_thread::get_id();

    // Accepted (the parent already lives on the target) and posted to main.
    std::thread caller([&]() { EXPECT_TRUE(child->moveToThread(mainId)); });
    caller.join();
    mainLoop->runPendingWork();

    EXPECT_EQ(child->ownerEventLoop(), mainLoop);
    EXPECT_EQ(child->parent(), parent);
    EXPECT_TRUE(events.empty());  // no hooks: nothing actually moved

    delete parent;
}

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    int ret = RUN_ALL_TESTS();
    return ret;
}
