// What the network classes do when the system has no descriptors, memory or epoll watches left.

#include <SNFCore/Application.h>
#include <SNFCore/EventLoop.h>
#include <SNFCore/PooledNode.h>
#include <SNFCore/TaskPool.h>
#include <SNFCore/ThreadPool.h>
#include <SNFNetwork/LocalServer.h>
#include <SNFNetwork/LocalSocket.h>
#include <SNFNetwork/TcpServer.h>
#include <SNFNetwork/TcpSocket.h>
#include <SNFNetwork/UdpSocket.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "SyscallFailure.h"

using namespace snf;
using namespace std::chrono_literals;

namespace {

// Whether the system runs out of descriptors or of epoll watches, the caller sees the same.
struct Shortage {
    Syscall call;
    int errorCode;
};

class ResourceFailureFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        delete app;
        app = nullptr;
    }

    template <typename Predicate>
    bool pumpUntil(Predicate predicate, std::chrono::milliseconds timeout = 5s)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (! predicate()) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            app->loopOnce();
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    void pumpFor(std::chrono::milliseconds duration)
    {
        pumpUntil([]() { return false; }, duration);
    }

    Application* app = nullptr;
};

class ShortageTest : public ResourceFailureFixture, public ::testing::WithParamInterface<Shortage>
{
};

std::ptrdiff_t openDescriptors()
{
    return std::distance(std::filesystem::directory_iterator("/proc/self/fd"), std::filesystem::directory_iterator());
}

std::string socketPath() { return "/tmp/snf_shortage_" + std::to_string(::getpid()) + ".sock"; }

class Holder final : public PooledNode
{
};

// A server whose accepted sockets cannot be watched: it must survive, not spin, report once and recover.
template <typename Server, typename Connect>
void expectServerSurvivesUnwatchableSockets(ResourceFailureFixture& test, Server& server, Connect connect)
{
    int errors = 0;
    int wakeups = 0;
    int nulls = 0;
    std::vector<std::unique_ptr<StreamDevice>> peers;
    server.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    server.readable.connect([&wakeups]() { ++wakeups; });
    server.newConnection.connect([&]() {
        std::unique_ptr<StreamDevice> peer(server.nextPendingConnection());
        nulls += peer ? 0 : 1;
        peers.push_back(std::move(peer));
    });

    auto clients = std::vector<std::unique_ptr<StreamDevice>>();
    for (int i = 0; i < 4; ++i) {
        clients.push_back(connect());
    }
    {
        const SyscallFailure failure(Syscall::EpollAdd, ENOSPC);
        test.pumpFor(1300ms);  // the first failure and one more attempt
        EXPECT_EQ(failure.attempts(), 2);
    }
    EXPECT_EQ(errors, 1);
    EXPECT_LE(wakeups, 2);
    EXPECT_TRUE(peers.empty());
    EXPECT_TRUE(server.isListening());

    // The attempts cost one connection each. The others waited in the kernel's queue.
    EXPECT_TRUE(test.pumpUntil([&]() { return peers.size() == 2; }));
    EXPECT_EQ(nulls, 0);
    EXPECT_EQ(errors, 1);
    int alive = 0;
    for (const auto& client : clients) {
        alive += client->isOpen() ? 1 : 0;
    }
    EXPECT_EQ(alive, 2);
}

}  // namespace

INSTANTIATE_TEST_SUITE_P(Resources,
                         ShortageTest,
                         ::testing::Values(Shortage{Syscall::Socket, EMFILE}, Shortage{Syscall::EpollAdd, ENOSPC}),
                         [](const auto& info) {
                             return std::string(info.param.call == Syscall::Socket ? "socket" : "epoll");
                         });

TEST_P(ShortageTest, tcpSocketReportsAndConnectsLater)
{
    TcpServer server;
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));
    TcpSocket client;
    int errors = 0;
    client.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const std::ptrdiff_t before = openDescriptors();
    {
        const SyscallFailure failure(GetParam().call, GetParam().errorCode);
        client.connectToHost(HostAddress::LocalHost, server.serverPort());
        pumpFor(50ms);
        EXPECT_GT(failure.attempts(), 0);
    }
    EXPECT_EQ(errors, 1);
    EXPECT_EQ(client.descriptor(), -1);
    EXPECT_FALSE(client.isOpen());
    EXPECT_LE(openDescriptors(), before + 1);  // the server may hold the connection of the attempt

    client.connectToHost(HostAddress::LocalHost, server.serverPort());
    EXPECT_TRUE(pumpUntil([&]() { return client.isOpen(); }));
}

TEST_P(ShortageTest, localSocketReportsAndConnectsLater)
{
    LocalServer server;
    ASSERT_TRUE(server.listen(socketPath()));
    LocalSocket client;
    int errors = 0;
    int connections = 0;
    client.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    client.connected.connect([&connections]() { ++connections; });
    {
        const SyscallFailure failure(GetParam().call, GetParam().errorCode);
        client.connectToPath(socketPath());
        EXPECT_EQ(failure.attempts(), 1);
    }
    pumpFor(50ms);
    EXPECT_EQ(errors, 1);
    EXPECT_EQ(connections, 0);
    EXPECT_EQ(client.descriptor(), -1);

    client.connectToPath(socketPath());
    EXPECT_TRUE(pumpUntil([&]() { return connections == 1; }));
}

TEST_P(ShortageTest, tcpServerReportsAndListensLater)
{
    TcpServer server;
    int errors = 0;
    server.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const std::ptrdiff_t before = openDescriptors();
    {
        const SyscallFailure failure(GetParam().call, GetParam().errorCode);
        const auto result = server.listen(HostAddress::LocalHost, 0);
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().sysError, GetParam().errorCode);
    }
    pumpFor(20ms);
    EXPECT_EQ(errors, 1);
    EXPECT_FALSE(server.isListening());
    EXPECT_EQ(openDescriptors(), before);
    EXPECT_TRUE(server.listen(HostAddress::LocalHost, 0));
}

TEST_P(ShortageTest, localServerReportsAndListensLater)
{
    LocalServer server;
    int errors = 0;
    server.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const std::ptrdiff_t before = openDescriptors();
    {
        const SyscallFailure failure(GetParam().call, GetParam().errorCode);
        const auto result = server.listen(socketPath());
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().sysError, GetParam().errorCode);
    }
    EXPECT_EQ(errors, 1);
    EXPECT_FALSE(server.isListening());
    EXPECT_EQ(openDescriptors(), before);
    EXPECT_FALSE(std::filesystem::exists(socketPath()));
    EXPECT_TRUE(server.listen(socketPath()));
}

TEST_P(ShortageTest, udpSocketReportsAndBindsLater)
{
    UdpSocket socket;
    int errors = 0;
    socket.errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const std::ptrdiff_t before = openDescriptors();
    {
        const SyscallFailure failure(GetParam().call, GetParam().errorCode);
        const auto result = socket.bind(HostAddress::LocalHost, 0);
        ASSERT_TRUE(result.isErr());
        EXPECT_EQ(result.error().sysError, GetParam().errorCode);
    }
    pumpFor(20ms);
    EXPECT_EQ(errors, 1);
    EXPECT_EQ(socket.state(), UdpSocketState::Error);
    EXPECT_EQ(socket.boundPort(), 0);
    EXPECT_EQ(openDescriptors(), before);
    EXPECT_TRUE(socket.bind(HostAddress::LocalHost, 0));
}

TEST_F(ResourceFailureFixture, tcpServerSurvivesAcceptedSocketsItCannotWatch)
{
    TcpServer server;
    ASSERT_TRUE(server.listen(HostAddress::LocalHost, 0));
    expectServerSurvivesUnwatchableSockets(*this, server, [&server]() {
        auto client = std::make_unique<TcpSocket>(true);
        client->connectToHost(HostAddress::LocalHost, server.serverPort());
        return client;
    });
}

TEST_F(ResourceFailureFixture, localServerSurvivesAcceptedSocketsItCannotWatch)
{
    LocalServer server;
    ASSERT_TRUE(server.listen(socketPath()));
    expectServerSurvivesUnwatchableSockets(*this, server, []() {
        auto client = std::make_unique<LocalSocket>(true);
        client->connectToPath(socketPath());
        return client;
    });
}

// A connection handed to another owner that cannot watch it must end, not stay mute for ever.
TEST_F(ResourceFailureFixture, socketThatCannotBeWatchedInItsNewOwnerDisconnects)
{
    for (const bool toTaskPool : {true, false}) {
        SCOPED_TRACE(toTaskPool ? "TaskPool" : "Thread");
        LocalServer server;
        ASSERT_TRUE(server.listen(socketPath()));
        TaskPool tasks(1);
        ThreadPool threads(1);
        std::unique_ptr<LocalSocket> peer;
        server.newConnection.connect([&]() { peer.reset(server.nextPendingConnection()); });
        auto* holder = new Holder();
        auto* client = new LocalSocket(holder);
        std::atomic<int> errors{0};
        std::atomic<int> disconnections{0};
        client->errorOccurred.connect([&errors](const std::string&) { ++errors; });
        client->disconnected.connect([&disconnections]() { ++disconnections; });
        client->connectToPath(socketPath());
        ASSERT_TRUE(pumpUntil([&]() { return peer && client->isOpen(); }));
        bool peerSawTheEnd = false;
        peer->disconnected.connect([&peerSawTheEnd]() { peerSawTheEnd = true; });
        {
            const SyscallFailure failure(Syscall::EpollAdd, ENOSPC, toTaskPool ? 1 : 0);  // not the pool's own wakeup
            if (toTaskPool) {
                ASSERT_TRUE(holder->moveToTaskPool(&tasks));
            } else {
                ASSERT_TRUE(holder->moveToThread(threads.workerThreadIds().at(0)).isOk());
            }
            EXPECT_TRUE(pumpUntil([&]() { return disconnections == 1; }, 2s));
        }
        EXPECT_EQ(errors, 1);
        EXPECT_TRUE(pumpUntil([&]() { return peerSawTheEnd; }, 2s));
        holder->deleteLater();
    }
}

TEST_F(ResourceFailureFixture, serversThatCannotBeWatchedInTheirNewOwnerStopListening)
{
    ThreadPool threads(1);
    const auto expectStops = [&](auto* server) {
        std::atomic<int> errors{0};
        server->errorOccurred.connect([&errors](const std::string&) { ++errors; });
        const SyscallFailure failure(Syscall::EpollAdd, ENOSPC);
        ASSERT_TRUE(server->moveToThread(threads.workerThreadIds().at(0)).isOk());
        EXPECT_TRUE(pumpUntil([&]() { return errors == 1 && ! server->isListening(); }, 2s));
        server->deleteLater();
        pumpFor(50ms);
    };
    auto* tcp = new TcpServer();
    ASSERT_TRUE(tcp->listen(HostAddress::LocalHost, 0));
    expectStops(tcp);
    auto* local = new LocalServer();
    ASSERT_TRUE(local->listen(socketPath()));
    expectStops(local);
}

TEST_F(ResourceFailureFixture, udpSocketThatCannotBeWatchedInItsNewOwnerReportsIt)
{
    ThreadPool threads(1);
    auto* socket = new UdpSocket();
    ASSERT_TRUE(socket->bind(HostAddress::LocalHost, 0));
    std::atomic<int> errors{0};
    socket->errorOccurred.connect([&errors](const std::string&) { ++errors; });
    const SyscallFailure failure(Syscall::EpollAdd, ENOSPC);
    ASSERT_TRUE(socket->moveToThread(threads.workerThreadIds().at(0)).isOk());
    EXPECT_TRUE(pumpUntil([&]() { return errors == 1; }, 2s));
    EXPECT_EQ(socket->state(), UdpSocketState::Error);
    EXPECT_EQ(socket->descriptor(), -1);
    socket->deleteLater();
}
