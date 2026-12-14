// Signals that a node posts to its own owner must run on the owner it has when
// they run, not on the one it had when they were queued.
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

#include "SNFCore/Application.h"
#include "SNFCore/EventLoop.h"
#include "SNFCore/Executor.h"
#include "SNFCore/ThreadPool.h"
#include "SNFNetwork/TcpServer.h"
#include "SNFNetwork/TcpSocket.h"
#include "SNFNetwork/UdpSocket.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

class PostedSignalTest : public ::testing::Test
{
public:
    void SetUp() override
    {
        app = new Application(0, nullptr);
        pool = std::make_unique<ThreadPool>(1);  // needs the Application
        worker = pool->workerThreadIds().at(0);
    }
    void TearDown() override
    {
        pool.reset();
        delete app;
        app = nullptr;
    }

    // Turns the main loop, then gives the worker time, until @p predicate holds.
    template <typename Predicate>
    bool waitUntil(Predicate predicate)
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

    Application* app = nullptr;
    std::unique_ptr<ThreadPool> pool;
    std::thread::id worker;
    std::atomic<bool> ran{false};
    std::atomic<bool> ranOnWorker{false};

    void note()
    {
        ranOnWorker.store(std::this_thread::get_id() == worker);
        ran.store(true);
    }
};

}  // namespace

TEST_F(PostedSignalTest, newConnectionFollowsTheServer)
{
    auto* server = new TcpServer();
    server->newConnection.connect([this]() { note(); });
    ASSERT_TRUE(server->listen(HostAddress::LocalHost, 0));
    auto* client = new TcpSocket(false);
    client->connectToHost("127.0.0.1", server->serverPort());
    // Accepted in the I/O phase of a turn: the signal waits for the next one.
    ASSERT_TRUE(waitUntil([&]() { return server->hasPendingConnections(); }));
    ASSERT_FALSE(ran.load());

    ASSERT_TRUE(server->moveToThread(worker));

    ASSERT_TRUE(waitUntil([&]() { return ran.load(); }));
    EXPECT_TRUE(ranOnWorker.load());
    server->deleteLater();
}

TEST_F(PostedSignalTest, disconnectedFollowsTheSocket)
{
    int fds[2] = {-1, -1};
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    auto* socket = new TcpSocket(fds[0], false);
    socket->disconnected.connect([this]() { note(); });
    app->loopOnce();

    socket->close();  // queues `disconnected`
    ASSERT_TRUE(socket->moveToThread(worker));

    ASSERT_TRUE(waitUntil([&]() { return ran.load(); }));
    EXPECT_TRUE(ranOnWorker.load());
    socket->deleteLater();
    ::close(fds[1]);
}

TEST_F(PostedSignalTest, udpErrorFollowsTheSocket)
{
    auto* socket = new UdpSocket();
    socket->errorOccurred.connect([this](const std::string&) { note(); });

    EXPECT_FALSE(socket->bind(HostAddress("no such host.invalid"), 0));  // queues `errorOccurred`
    ASSERT_TRUE(socket->moveToThread(worker));

    ASSERT_TRUE(waitUntil([&]() { return ran.load(); }));
    EXPECT_TRUE(ranOnWorker.load());
    socket->deleteLater();
}
