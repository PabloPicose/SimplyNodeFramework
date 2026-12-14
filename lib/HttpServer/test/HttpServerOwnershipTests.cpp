#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/PooledNode.h"
#include "SNFCore/TaskPool.h"
#include "SNFCore/ThreadPool.h"
#include "SNFHttpServer/HttpResponse.h"
#include "SNFHttpServer/HttpServer.h"
#include "SNFNetwork/TcpSocket.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class HttpServerOwnershipTest : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }
    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    // Turns the main loop until @p predicate holds.
    bool waitUntil(const std::function<bool()>& predicate)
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

    // A few more turns, so that HttpServer takes the accepted socket.
    void settle()
    {
        for (int i = 0; i < 20; ++i) {
            app->loopOnce();
            std::this_thread::sleep_for(1ms);
        }
    }

    Application* app = nullptr;
};

class Holder final : public PooledNode
{
};

class PlainRoot final : public Node
{
};

}  // namespace

TEST_F(HttpServerOwnershipTest, deletingTheServerDestroysItsOpenConnections)
{
    auto* client = new TcpSocket(false);
    const std::size_t before = app->getAliveNodesCount();
    auto* server = new HttpServer();
    ASSERT_TRUE(server->listen(HostAddress::LocalHost, 0));
    const std::size_t idle = app->getAliveNodesCount();
    client->connectToHost("127.0.0.1", server->serverPort());
    ASSERT_TRUE(waitUntil([&]() { return app->getAliveNodesCount() > idle; }));
    settle();

    delete server;

    EXPECT_EQ(app->getAliveNodesCount(), before);
}

// The handler of an open connection follows the server into the pool.
TEST_F(HttpServerOwnershipTest, openConnectionsMoveWithTheServer)
{
    TaskPool pool(1);
    auto* holder = new Holder();
    auto* server = new HttpServer(holder);
    std::atomic<bool> handled{false};
    std::atomic<bool> handledInThePool{false};
    server->get("/", [&](const HttpRequest&) {
        handledInThePool.store(TaskPool::isWorkerThread());
        handled.store(true);
        return HttpResponse(200);
    });
    ASSERT_TRUE(server->listen(HostAddress::LocalHost, 0));
    const std::size_t idle = app->getAliveNodesCount();
    auto* client = new TcpSocket(false);
    client->connectToHost("127.0.0.1", server->serverPort());
    ASSERT_TRUE(waitUntil(
        [&]() { return client->state() == TcpSocketState::Connected && app->getAliveNodesCount() > idle + 2; }));
    settle();

    ASSERT_TRUE(holder->moveToTaskPool(&pool));
    pool.waitForDone();
    client->write(std::string("GET / HTTP/1.1\r\nHost: x\r\n\r\n"));

    ASSERT_TRUE(waitUntil([&]() { return handled.load(); }));
    EXPECT_TRUE(handledInThePool.load());
    holder->deleteLater();
    pool.waitForDone();
}

TEST_F(HttpServerOwnershipTest, aServerBuiltWithAParentOnAnotherThreadIsItsChildAtOnce)
{
    ThreadPool pool(1);
    auto* parent = new PlainRoot();
    ASSERT_TRUE(parent->moveToThread(pool.workerThreadIds().at(0)));

    // Stopped, so that the worker does not touch the parent while it gets a child.
    EventLoop* loop = parent->ownerEventLoop();
    std::promise<void> moved;
    loop->post([&moved]() { moved.set_value(); });
    moved.get_future().wait();
    loop->stop();
    while (loop->isRunning()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    auto* server = new HttpServer(parent);

    EXPECT_EQ(server->parent(), parent);
    EXPECT_EQ(server->ownerExecutor(), parent->ownerExecutor());
}
