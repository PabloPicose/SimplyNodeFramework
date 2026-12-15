#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <SNFCore/Application.h>
#include <SNFCore/EventLoop.h>
#include <SNFCore/Timer.h>
#include <SNFNetwork/NetworkError.h>
#include <SNFNetwork/UdpSocket.h>

using namespace snf;
using namespace std::chrono_literals;

namespace {

// ─── helpers ────────────────────────────────────────────────────────────────

void armShutdown(Timer& timer, std::chrono::milliseconds timeout)
{
    timer.setSingleShot(true);
    timer.timeout.connect([&timer]() {
        if (EventLoop* loop = timer.ownerEventLoop()) {
            loop->post([loop]() { loop->stop(); });
        }
    });
    timer.start(timeout);
}

// ─── fixture for UDP socket tests ───────────────────────────────────────────

class UdpSocketFixture : public ::testing::Test
{
public:
    void SetUp() override { app = new Application(0, nullptr); }

    void TearDown() override
    {
        if (app) {
            delete app;
            app = nullptr;
        }
    }

    Application* app = nullptr;
};

}  // namespace

// ============================================================================
// UdpSocket — basic state and binding tests
// ============================================================================

TEST_F(UdpSocketFixture, stateIsUnboundInitially)
{
    UdpSocket socket;
    EXPECT_EQ(socket.state(), UdpSocketState::Unbound);
    EXPECT_EQ(socket.boundPort(), 0);
}

TEST_F(UdpSocketFixture, bindToLocalhostSucceeds)
{
    UdpSocket socket;

    bool hasError = false;
    socket.errorOccurred.connect([&](const std::string&) { hasError = true; });

    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));

    EXPECT_EQ(socket.state(), UdpSocketState::Bound);
    EXPECT_GT(socket.boundPort(), 0);
    EXPECT_FALSE(hasError);
}

TEST_F(UdpSocketFixture, bindToAnyIPv4Succeeds)
{
    UdpSocket socket;

    bool hasError = false;
    socket.errorOccurred.connect([&](const std::string&) { hasError = true; });

    ASSERT_TRUE(socket.bind(HostAddress::AnyIPv4, 0));

    EXPECT_EQ(socket.state(), UdpSocketState::Bound);
    EXPECT_GT(socket.boundPort(), 0);
    EXPECT_FALSE(hasError);
}

TEST_F(UdpSocketFixture, bindSpecificPortSucceeds)
{
    UdpSocket socket;

    bool hasError = false;
    socket.errorOccurred.connect([&](const std::string&) { hasError = true; });

    // Try to bind to an ephemeral port, then verify
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));
    const std::uint16_t assignedPort = socket.boundPort();

    EXPECT_GT(assignedPort, 0);
    EXPECT_EQ(socket.state(), UdpSocketState::Bound);
    EXPECT_FALSE(hasError);
}

// SO_REUSEADDR is off by default: on Linux it lets two UDP sockets bind the same address and port, and unicast
// datagrams then go only to the last one.
TEST_F(UdpSocketFixture, reuseAddressIsOffByDefault)
{
    UdpSocket socket;
    EXPECT_FALSE(socket.reuseAddress());
}

TEST_F(UdpSocketFixture, bindToPortInUseFails)
{
    UdpSocket first;
    ASSERT_TRUE(first.bind(HostAddress::LocalHost, 0));
    const std::uint16_t port = first.boundPort();
    ASSERT_GT(port, 0);

    UdpSocket second;
    std::string errorText;
    second.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    const auto result = second.bind(HostAddress::LocalHost, port);

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, NetworkError::Code::AddressInUse);
    EXPECT_EQ(result.error().message, errorText);
    EXPECT_EQ(second.state(), UdpSocketState::Error);
    EXPECT_FALSE(errorText.empty());
    EXPECT_EQ(first.state(), UdpSocketState::Bound);
    EXPECT_EQ(first.boundPort(), port);
}

TEST_F(UdpSocketFixture, portInUseStillReceivesAfterFailedBind)
{
    UdpSocket receiver;
    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    const std::uint16_t port = receiver.boundPort();

    UdpSocket intruder;
    EXPECT_FALSE(intruder.bind(HostAddress::LocalHost, port));

    UdpSocket sender;
    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));

    std::string receivedPayload;
    receiver.readyRead.connect([&]() {
        while (receiver.hasPendingDatagram()) {
            receivedPayload += receiver.pendingDatagram().data().toString();
            if (EventLoop* loop = receiver.ownerEventLoop()) {
                loop->post([loop]() { loop->stop(); });
            }
        }
    });

    sender.sendDatagram(std::string("still-mine"), HostAddress::LocalHost, port);

    Timer shutdown;
    armShutdown(shutdown, 2s);
    app->run();

    EXPECT_EQ(receivedPayload, "still-mine");
}

TEST_F(UdpSocketFixture, reuseAddressLetsTwoSocketsSharePort)
{
    UdpSocket first;
    first.setReuseAddress(true);
    EXPECT_TRUE(first.reuseAddress());
    ASSERT_TRUE(first.bind(HostAddress::LocalHost, 0));
    const std::uint16_t port = first.boundPort();

    UdpSocket second;
    second.setReuseAddress(true);
    EXPECT_TRUE(second.bind(HostAddress::LocalHost, port));
    EXPECT_EQ(second.state(), UdpSocketState::Bound);
    EXPECT_EQ(second.boundPort(), port);
}

TEST_F(UdpSocketFixture, reuseAddressOnlyOnOneSideDoesNotSharePort)
{
    UdpSocket first;
    first.setReuseAddress(true);
    ASSERT_TRUE(first.bind(HostAddress::LocalHost, 0));
    const std::uint16_t port = first.boundPort();

    UdpSocket second;
    EXPECT_FALSE(second.bind(HostAddress::LocalHost, port));
}

TEST_F(UdpSocketFixture, sendEmptyDatagramReturnsZero)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));

    EXPECT_EQ(socket.sendDatagram(std::string(), HostAddress::LocalHost, 1234), 0u);
    EXPECT_EQ(socket.sendDatagram(std::vector<std::uint8_t>{}, HostAddress::LocalHost, 1234), 0u);
}

TEST_F(UdpSocketFixture, noPendingDatagramInitially)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));

    EXPECT_FALSE(socket.hasPendingDatagram());

    NetworkDatagram empty = socket.pendingDatagram();
    EXPECT_TRUE(empty.data().empty());
    EXPECT_EQ(empty.senderPort(), 0);
}

TEST_F(UdpSocketFixture, isBlockingToggle)
{
    UdpSocket socket;

    EXPECT_FALSE(socket.isBlocking());

    socket.setBlocking(true);
    EXPECT_TRUE(socket.isBlocking());

    socket.setBlocking(false);
    EXPECT_FALSE(socket.isBlocking());
}

// ============================================================================
// UdpSocket — loopback send/receive
// ============================================================================

TEST_F(UdpSocketFixture, sendAndReceiveLoopback)
{
    UdpSocket sender;
    UdpSocket receiver;

    // Setup receiver first to get its port
    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    const std::uint16_t receiverPort = receiver.boundPort();
    ASSERT_GT(receiverPort, 0);

    // Setup sender
    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));

    // Track events
    bool receiverGotData = false;
    bool senderWroteData = false;
    std::string receivedPayload;
    std::string senderAddress;
    std::uint16_t senderPort = 0;

    const std::string testPayload = "hello-udp-world";

    receiver.readyRead.connect([&]() {
        if (receiver.hasPendingDatagram()) {
            NetworkDatagram dgram = receiver.pendingDatagram();
            receivedPayload += dgram.data().toString();
            senderAddress = dgram.senderHost();
            senderPort = dgram.senderPort();
            receiverGotData = true;

            if (EventLoop* loop = receiver.ownerEventLoop()) {
                loop->post([loop]() { loop->stop(); });
            }
        }
    });

    sender.bytesWritten.connect([&](std::size_t written) {
        if (written > 0) {
            senderWroteData = true;
        }
    });

    // Send datagram
    sender.sendDatagram(testPayload, HostAddress::LocalHost, receiverPort);

    Timer shutdown;
    armShutdown(shutdown, 2s);

    app->run();

    EXPECT_TRUE(senderWroteData);
    EXPECT_TRUE(receiverGotData);
    EXPECT_EQ(receivedPayload, testPayload);
    EXPECT_EQ(senderAddress, "127.0.0.1");
    EXPECT_EQ(senderPort, sender.boundPort());
}

TEST_F(UdpSocketFixture, sendAndReceiveWithVectorData)
{
    UdpSocket sender;
    UdpSocket receiver;

    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    const std::uint16_t receiverPort = receiver.boundPort();

    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));

    bool receiverGotData = false;
    ByteArray receivedData;

    const std::vector<std::uint8_t> testPayload = {0x01, 0x02, 0x03, 0x04, 0x05};

    receiver.readyRead.connect([&]() {
        if (receiver.hasPendingDatagram()) {
            NetworkDatagram dgram = receiver.pendingDatagram();
            receivedData = dgram.data();  // copy ByteArray
            receiverGotData = true;

            if (EventLoop* loop = receiver.ownerEventLoop()) {
                loop->post([loop]() { loop->stop(); });
            }
        }
    });

    sender.sendDatagram(testPayload, HostAddress::LocalHost, receiverPort);

    Timer shutdown;
    armShutdown(shutdown, 2s);

    app->run();

    EXPECT_TRUE(receiverGotData);
    EXPECT_EQ(receivedData.bytes(), ByteArray(testPayload).bytes());
}

TEST_F(UdpSocketFixture, sendMultipleDatagramsReceiveAll)
{
    UdpSocket sender;
    UdpSocket receiver;

    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    const std::uint16_t receiverPort = receiver.boundPort();

    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));

    std::vector<std::string> receivedPayloads;
    int datagrams_received = 0;

    receiver.readyRead.connect([&]() {
        while (receiver.hasPendingDatagram()) {
            NetworkDatagram dgram = receiver.pendingDatagram();
            std::string payload = dgram.data().toString();
            receivedPayloads.push_back(payload);
            datagrams_received++;
        }

        if (datagrams_received >= 3) {
            if (EventLoop* loop = receiver.ownerEventLoop()) {
                loop->post([loop]() { loop->stop(); });
            }
        }
    });

    // Send three datagrams
    sender.sendDatagram("packet1", HostAddress::LocalHost, receiverPort);
    sender.sendDatagram("packet2", HostAddress::LocalHost, receiverPort);
    sender.sendDatagram("packet3", HostAddress::LocalHost, receiverPort);

    Timer shutdown;
    armShutdown(shutdown, 2s);

    app->run();

    EXPECT_EQ(datagrams_received, 3);
    EXPECT_EQ(receivedPayloads.size(), 3u);
    EXPECT_EQ(receivedPayloads[0], "packet1");
    EXPECT_EQ(receivedPayloads[1], "packet2");
    EXPECT_EQ(receivedPayloads[2], "packet3");
}

// ============================================================================
// UdpSocket — multicast group support
// ============================================================================

TEST_F(UdpSocketFixture, joinMulticastGroupReportsAnUnresolvableGroup)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::AnyIPv4, 0));

    std::string errorText;
    socket.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    EXPECT_FALSE(socket.joinMulticastGroup(HostAddress("no-such-host.invalid"), HostAddress::AnyIPv4));

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    EXPECT_NE(errorText.find("multicast group"), std::string::npos);
    EXPECT_EQ(socket.state(), UdpSocketState::Bound);
}

TEST_F(UdpSocketFixture, joinMulticastGroupBeforeBindEmitsAnError)
{
    UdpSocket socket;
    std::string errorText;
    socket.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    EXPECT_FALSE(socket.joinMulticastGroup(HostAddress("224.0.0.1"), HostAddress::AnyIPv4));

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    EXPECT_NE(errorText.find("not bound"), std::string::npos);
}

TEST_F(UdpSocketFixture, leaveMulticastGroupThatWasNotJoinedEmitsTheSystemError)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::AnyIPv4, 0));
    std::string errorText;
    socket.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    EXPECT_FALSE(socket.leaveMulticastGroup(HostAddress("224.0.0.1"), HostAddress::AnyIPv4));

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    EXPECT_NE(errorText.find("IP_DROP_MEMBERSHIP"), std::string::npos);
    EXPECT_EQ(socket.state(), UdpSocketState::Bound);
}

TEST_F(UdpSocketFixture, sendDatagramTooLargeReportsTheSendError)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));

    std::string errorText;
    socket.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    const std::vector<std::uint8_t> huge(70000, 0);
    EXPECT_EQ(socket.sendDatagram(huge, HostAddress::LocalHost, socket.boundPort()), 0u);

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    EXPECT_NE(errorText.find("sendto() failed on all candidates"), std::string::npos);
    EXPECT_NE(errorText.find("Message too long"), std::string::npos);
}

TEST_F(UdpSocketFixture, joinMulticastGroupIPv4)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::AnyIPv4, 0));

    // Join a well-known multicast group
    const bool joined = socket.joinMulticastGroup(HostAddress("224.0.0.1"), HostAddress::AnyIPv4);

    EXPECT_TRUE(joined);
}

TEST_F(UdpSocketFixture, leaveMulticastGroupIPv4)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::AnyIPv4, 0));

    const bool joined = socket.joinMulticastGroup(HostAddress("224.0.0.1"), HostAddress::AnyIPv4);
    ASSERT_TRUE(joined);

    const bool left = socket.leaveMulticastGroup(HostAddress("224.0.0.1"), HostAddress::AnyIPv4);
    EXPECT_TRUE(left);
}

TEST_F(UdpSocketFixture, joinMulticastWithoutBindFails)
{
    UdpSocket socket;
    // Don't bind yet

    const bool joined = socket.joinMulticastGroup(HostAddress("224.0.0.1"), HostAddress::AnyIPv4);

    EXPECT_FALSE(joined);
}

// ============================================================================
// UdpSocket — error handling
// ============================================================================

TEST_F(UdpSocketFixture, sendToUnboundSocketFails)
{
    UdpSocket socket;
    // Don't bind

    std::size_t sent = socket.sendDatagram("test", HostAddress::LocalHost, 1234);

    EXPECT_EQ(sent, 0u);
}

TEST_F(UdpSocketFixture, networkDatagramProperties)
{
    const std::vector<std::uint8_t> dataVec = {0x01, 0x02, 0x03};
    const ByteArray data(dataVec);
    const std::string host = "192.168.1.1";
    const std::uint16_t port = 5678;

    NetworkDatagram dgram(data, host, port);

    EXPECT_EQ(dgram.data().bytes(), ByteArray(dataVec).bytes());
    EXPECT_EQ(dgram.senderHost(), host);
    EXPECT_EQ(dgram.senderPort(), port);
}

TEST_F(UdpSocketFixture, emptyNetworkDatagram)
{
    NetworkDatagram dgram;

    EXPECT_TRUE(dgram.data().empty());
    EXPECT_TRUE(dgram.senderHost().empty());
    EXPECT_EQ(dgram.senderPort(), 0);
}

// ============================================================================
// UdpSocket — cross-thread safety
// ============================================================================

TEST_F(UdpSocketFixture, setBlockingFromDifferentThread)
{
    UdpSocket socket;
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));

    bool success = true;
    std::thread t([&socket, &success]() {
        try {
            socket.setBlocking(true);
            socket.setBlocking(false);
        } catch (...) {
            success = false;
        }
    });

    t.join();
    EXPECT_TRUE(success);
}

TEST_F(UdpSocketFixture, bindFromDifferentThreadExecutesInOwnerLoop)
{
    UdpSocket socket;

    std::atomic<bool> workerDone{false};
    std::atomic<bool> bindOk{false};

    std::thread worker([&]() {
        bindOk = socket.bind(HostAddress::LocalHost, 0).isOk();
        workerDone = true;
        if (EventLoop* loop = socket.ownerEventLoop()) {
            loop->post([loop]() { loop->stop(); });
        }
    });

    Timer shutdown;
    armShutdown(shutdown, 2s);
    app->run();

    worker.join();

    EXPECT_TRUE(workerDone.load());
    EXPECT_TRUE(bindOk.load());
    EXPECT_EQ(socket.state(), UdpSocketState::Bound);
    EXPECT_GT(socket.boundPort(), 0);
}

TEST_F(UdpSocketFixture, bindFromDifferentThreadThatTimesOutIsNotAppliedLater)
{
    // The owner loop is not running, so a cross-thread bind() cannot complete
    // and returns false after its timeout. The request must then be dropped:
    // it must not run later, when the owner loop finally processes its queue.
    UdpSocket socket;

    bool bindOk = true;
    NetworkError::Code code = NetworkError::Code::NotConnected;
    std::thread worker([&]() {
        const auto result = socket.bind(HostAddress::LocalHost, 0);
        bindOk = result.isOk();
        if (result.isErr()) {
            code = result.error().code;
        }
    });
    worker.join();

    EXPECT_FALSE(bindOk);
    EXPECT_EQ(code, NetworkError::Code::Unknown);

    app->loopOnce();

    EXPECT_EQ(socket.state(), UdpSocketState::Unbound);
}

TEST_F(UdpSocketFixture, setBlockingFromDifferentThreadAppliesChange)
{
    UdpSocket socket(false);
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));

    std::atomic<bool> workerDone{false};

    std::thread worker([&]() {
        socket.setBlocking(true);
        workerDone = true;
        if (EventLoop* loop = socket.ownerEventLoop()) {
            loop->post([loop]() { loop->stop(); });
        }
    });

    Timer shutdown;
    armShutdown(shutdown, 2s);
    app->run();

    worker.join();

    EXPECT_TRUE(workerDone.load());
    EXPECT_TRUE(socket.isBlocking());
}

TEST_F(UdpSocketFixture, sendDatagramFromDifferentThreadDeliversData)
{
    UdpSocket sender;
    UdpSocket receiver;

    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));

    const std::uint16_t receiverPort = receiver.boundPort();
    const std::string payload = "cross-thread-send";
    std::string received;
    std::atomic<bool> workerQueued{false};

    receiver.readyRead.connect([&]() {
        while (receiver.hasPendingDatagram()) {
            NetworkDatagram dgram = receiver.pendingDatagram();
            received += dgram.data().toString();
        }

        if (received.size() >= payload.size()) {
            if (EventLoop* loop = receiver.ownerEventLoop()) {
                loop->post([loop]() { loop->stop(); });
            }
        }
    });

    std::thread worker([&]() {
        const std::size_t accepted = sender.sendDatagram(payload, HostAddress::LocalHost, receiverPort);
        workerQueued = (accepted == payload.size());
    });

    Timer shutdown;
    armShutdown(shutdown, 2s);
    app->run();

    worker.join();

    EXPECT_TRUE(workerQueued.load());
    EXPECT_EQ(received, payload);
}

// ============================================================================
// UdpSocket — blocking mode behavior
// ============================================================================

TEST_F(UdpSocketFixture, blockingModeToggle)
{
    UdpSocket socket(false);  // non-blocking
    EXPECT_FALSE(socket.isBlocking());

    socket.setBlocking(true);
    EXPECT_TRUE(socket.isBlocking());

    socket.setBlocking(false);
    EXPECT_FALSE(socket.isBlocking());
}

TEST_F(UdpSocketFixture, constructorWithBlockingTrue)
{
    UdpSocket socket(true);  // blocking
    EXPECT_TRUE(socket.isBlocking());
}

TEST_F(UdpSocketFixture, bindInvalidHostEmitsErrorAndSetsErrorState)
{
    UdpSocket socket;

    std::string errorText;
    socket.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    const auto result = socket.bind(HostAddress("%%%invalid-host%%%"), 12345);

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, NetworkError::Code::ResolveFailed);
    EXPECT_NE(result.error().sysError, 0);
    EXPECT_EQ(socket.state(), UdpSocketState::Error);
    EXPECT_FALSE(errorText.empty());
}

TEST_F(UdpSocketFixture, bindToUnavailableLocalAddressFails)
{
    UdpSocket socket;

    std::string errorText;
    socket.errorOccurred.connect([&](const std::string& error) { errorText = error; });

    // TEST-NET-3 address: expected to be non-local on development machines.
    const auto result = socket.bind(HostAddress("203.0.113.123"), 34567);

    Timer shutdown;
    armShutdown(shutdown, 50ms);
    app->run();

    ASSERT_TRUE(result.isErr());
    EXPECT_EQ(result.error().code, NetworkError::Code::AddressNotAvailable);
    EXPECT_EQ(socket.state(), UdpSocketState::Error);
    EXPECT_FALSE(errorText.empty());
}

// ============================================================================
// UdpSocket — destination address of a datagram
// ============================================================================

TEST(NetworkDatagramTest, destinationIsEmptyWhenNotGiven)
{
    const NetworkDatagram datagram(ByteArray(), "127.0.0.1", 1);
    EXPECT_TRUE(datagram.destinationHost().empty());
}

namespace {

// Sends one datagram to each destination and returns the destinations the receiver reports.
std::vector<std::string> receivedDestinations(const HostAddress& bindAddress,
                                              const std::vector<HostAddress>& destinations)
{
    UdpSocket receiver;
    UdpSocket sender;
    if (!receiver.bind(bindAddress, 0) || !sender.bind(bindAddress, 0)) {
        return {};
    }

    std::vector<std::string> seen;
    Timer timer;
    receiver.readyRead.connect([&]() {
        while (receiver.hasPendingDatagram()) {
            seen.push_back(receiver.pendingDatagram().destinationHost());
        }
        if (seen.size() == destinations.size()) {
            Application::instance()->quit();
        }
    });
    for (const HostAddress& destination : destinations) {
        sender.sendDatagram(std::string("x"), destination, receiver.boundPort());
    }
    armShutdown(timer, 2000ms);
    Application::instance()->run();
    return seen;
}

}  // namespace

TEST_F(UdpSocketFixture, datagramCarriesTheAddressItArrivedAt)
{
    const auto seen = receivedDestinations(HostAddress::AnyIPv4,
                                           {HostAddress("127.0.0.1"), HostAddress("127.0.0.2")});
    EXPECT_EQ(seen, (std::vector<std::string>{"127.0.0.1", "127.0.0.2"}));
}

TEST_F(UdpSocketFixture, datagramCarriesTheIPv6AddressItArrivedAt)
{
    UdpSocket probe;
    if (!probe.bind(HostAddress::LocalHostIPv6, 0)) {
        GTEST_SKIP() << "no IPv6";
    }
    const auto seen = receivedDestinations(HostAddress::AnyIPv6, {HostAddress::LocalHostIPv6});
    EXPECT_EQ(seen, std::vector<std::string>{"::1"});
}

// ============================================================================
// UdpSocket — close()
// ============================================================================

TEST_F(UdpSocketFixture, closeReleasesThePortAndAllowsBindingAgain)
{
    UdpSocket socket;
    socket.close();  // Unbound.
    ASSERT_TRUE(socket.bind(HostAddress::LocalHost, 0));
    const std::uint16_t port = socket.boundPort();

    socket.close();
    socket.close();

    EXPECT_EQ(socket.state(), UdpSocketState::Unbound);
    EXPECT_EQ(socket.boundPort(), 0);
    UdpSocket other;
    EXPECT_TRUE(other.bind(HostAddress::LocalHost, port));
    other.close();
    EXPECT_TRUE(socket.bind(HostAddress::LocalHost, port));
}

TEST_F(UdpSocketFixture, closeInsideReadyReadDiscardsPendingDatagrams)
{
    UdpSocket receiver;
    UdpSocket sender;
    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));
    const std::uint16_t port = receiver.boundPort();

    int reads = 0;
    receiver.readyRead.connect([&]() {
        ++reads;
        receiver.close();
    });
    for (int i = 0; i < 5; ++i) {
        sender.sendDatagram(std::string("x"), HostAddress::LocalHost, port);
    }

    Timer timer;
    armShutdown(timer, 200ms);
    app->run();

    EXPECT_EQ(reads, 1);
    EXPECT_FALSE(receiver.hasPendingDatagram());
    EXPECT_EQ(receiver.state(), UdpSocketState::Unbound);
}

TEST_F(UdpSocketFixture, receivingOnABlockingSocketDoesNotBlockTheLoop)
{
    UdpSocket sender;
    UdpSocket receiver(true);
    ASSERT_TRUE(receiver.bind(HostAddress::LocalHost, 0));
    ASSERT_TRUE(sender.bind(HostAddress::LocalHost, 0));

    std::string received;
    receiver.readyRead.connect([&]() {
        received += receiver.pendingDatagram().data().toString();
        if (EventLoop* loop = receiver.ownerEventLoop()) {
            loop->post([loop]() { loop->stop(); });
        }
    });
    sender.sendDatagram("hi", HostAddress::LocalHost, receiver.boundPort());

    Timer shutdown;
    armShutdown(shutdown, 2s);
    app->run();

    EXPECT_EQ(received, "hi");
}
