#include <SNFCore/Application.h>
#include <SNFCore/EventLoop.h>
#include <SNFCore/Executor.h>
#include <SNFCore/PooledNode.h>
#include <SNFCore/TaskPool.h>
#include <SNFCore/ThreadPool.h>
#include <SNFSsl/SslServer.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "TestPki.h"

using namespace snf;
using namespace snf::test;
using namespace std::chrono_literals;

namespace {

SslConfiguration serverConfiguration(const Identity& identity)
{
    SslConfiguration configuration;
    configuration.localCertificateChain = {identity.asSsl()};
    configuration.privateKey = SslKey::fromPem(identity.keyPem());
    return configuration;
}

SslConfiguration clientConfiguration()
{
    SslConfiguration configuration;
    configuration.useSystemCaCertificates = false;
    configuration.caCertificates = {pki().ca.asSsl()};
    return configuration;
}

class SslServerFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        app = std::make_unique<Application>(0, nullptr);
        server = std::make_unique<SslServer>();
        client = std::make_unique<SslSocket>();
        client->setSslConfiguration(clientConfiguration());

        client->encrypted.connect([this]() { ++encryptedCount; });
        client->disconnected.connect([this]() { clientDisconnected = true; });
        client->readyRead.connect([this]() { received += client->readAll().toString(); });
        client->errorOccurred.connect([this](const std::string& message) { clientError = message; });
        client->sslErrors.connect([this](const std::vector<SslError>& errors) { reported = errors; });
        server->errorOccurred.connect([this](const std::string& message) { serverError = message; });
        server->newConnection.connect([this]() { serve(); });
    }

    void TearDown() override
    {
        peer.reset();
        client.reset();
        server.reset();
        app.reset();
    }

    // Echoes what the peer sends.
    void serve()
    {
        peer.reset(static_cast<SslSocket*>(server->nextPendingConnection()));
        SslSocket* socket = peer.get();
        const auto echo = [this, socket]() {
            const std::string data = socket->readAll().toString();
            serverReceived += data;
            socket->write(data);
        };
        socket->readyRead.connect(echo);
        echo();
    }

    void listen(const SslConfiguration& configuration)
    {
        server->setSslConfiguration(configuration);
        ASSERT_TRUE(server->listen("127.0.0.1", 0));
    }

    void connect(const std::string& name = "localhost")
    {
        client->connectToHostEncrypted("127.0.0.1", server->serverPort(), name);
    }

    bool pumpUntil(const std::function<bool()>& predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < deadline) {
            app->getOrCreateCurrentThreadEventLoop()->runPendingWork();
            if (predicate()) {
                return true;
            }
            std::this_thread::sleep_for(1ms);
        }
        return false;
    }

    void expectClientRejects(SslErrorCode code)
    {
        ASSERT_TRUE(pumpUntil([&]() { return clientDisconnected && ! serverError.empty(); })) << clientError;
        ASSERT_FALSE(reported.empty());
        EXPECT_EQ(reported.front().code(), code);
        EXPECT_EQ(encryptedCount, 0);
        EXPECT_FALSE(peer);
    }

    std::unique_ptr<Application> app;
    std::unique_ptr<SslServer> server;
    std::unique_ptr<SslSocket> client;
    std::unique_ptr<SslSocket> peer;
    int encryptedCount = 0;
    bool clientDisconnected = false;
    std::string received;
    std::string serverReceived;
    std::string clientError;
    std::string serverError;
    std::vector<SslError> reported;
};

}  // namespace

TEST_F(SslServerFixture, deliversEncryptedSockets)
{
    SslConfiguration configuration = serverConfiguration(pki().leaf);
    configuration.alpnProtocols = {"snf/2", "snf/1"};
    listen(configuration);

    SslConfiguration offered = clientConfiguration();
    offered.alpnProtocols = {"snf/1", "snf/2"};
    client->setSslConfiguration(offered);
    connect();
    client->write(std::string("hello"));

    ASSERT_TRUE(pumpUntil([&]() { return received == "hello"; })) << clientError << serverError;
    ASSERT_TRUE(peer);
    EXPECT_TRUE(peer->isEncrypted());
    EXPECT_EQ(peer->negotiatedProtocol(), "snf/2");
    EXPECT_TRUE(peer->peerCertificate().isNull());
    EXPECT_EQ(serverError, "");

    client->close();
    ASSERT_TRUE(pumpUntil([&]() { return peer->state() == TcpSocketState::Disconnected; }));
}

TEST_F(SslServerFixture, clientRejectsExpiredCertificate)
{
    listen(serverConfiguration(pki().expired));
    connect();
    expectClientRejects(SslErrorCode::CertificateExpired);
}

TEST_F(SslServerFixture, clientRejectsWrongHostName)
{
    listen(serverConfiguration(pki().leaf));
    connect("other.example");
    expectClientRejects(SslErrorCode::HostNameMismatch);
}

TEST_F(SslServerFixture, clientRejectsUnknownAuthority)
{
    listen(serverConfiguration(pki().leaf));
    SslConfiguration untrusting;
    untrusting.useSystemCaCertificates = false;
    client->setSslConfiguration(untrusting);
    connect();
    expectClientRejects(SslErrorCode::UnknownIssuer);
}

TEST_F(SslServerFixture, failsWithoutACommonProtocol)
{
    SslConfiguration configuration = serverConfiguration(pki().leaf);
    configuration.alpnProtocols = {"snf/2"};
    listen(configuration);
    SslConfiguration offered = clientConfiguration();
    offered.alpnProtocols = {"other"};
    client->setSslConfiguration(offered);
    connect();

    ASSERT_TRUE(pumpUntil([&]() { return clientDisconnected && ! serverError.empty(); }));
    EXPECT_EQ(encryptedCount, 0);
    EXPECT_FALSE(peer);
}

TEST_F(SslServerFixture, reportsAMissingCertificate)
{
    listen(SslConfiguration());
    connect();

    ASSERT_TRUE(pumpUntil([&]() { return clientDisconnected && ! serverError.empty(); }));
    EXPECT_NE(serverError.find("needs a certificate"), std::string::npos) << serverError;
}

TEST_F(SslServerFixture, verifiesTheClientCertificate)
{
    SslConfiguration configuration = serverConfiguration(pki().leaf);
    configuration.peerVerifyMode = SslPeerVerifyMode::VerifyPeer;
    configuration.caCertificates = {pki().ca.asSsl()};
    listen(configuration);

    const Identity identity = makeIdentity("client", &pki().ca, "");
    SslConfiguration own = clientConfiguration();
    own.localCertificateChain = {identity.asSsl()};
    own.privateKey = SslKey::fromPem(identity.keyPem());
    client->setSslConfiguration(own);
    connect();

    ASSERT_TRUE(pumpUntil([&]() { return static_cast<bool>(peer); })) << clientError << serverError;
    EXPECT_EQ(peer->peerCertificate(), identity.asSsl());
    EXPECT_TRUE(peer->handshakeErrors().empty());
}

TEST_F(SslServerFixture, rejectsAClientWithoutCertificate)
{
    SslConfiguration configuration = serverConfiguration(pki().leaf);
    configuration.peerVerifyMode = SslPeerVerifyMode::VerifyPeer;
    configuration.caCertificates = {pki().ca.asSsl()};
    listen(configuration);
    connect();

    ASSERT_TRUE(pumpUntil([&]() { return clientDisconnected && ! serverError.empty(); }));
    EXPECT_FALSE(peer);
}

TEST_F(SslServerFixture, ignoresClientErrorsFromTheHandshakeSignal)
{
    SslConfiguration configuration = serverConfiguration(pki().leaf);
    configuration.peerVerifyMode = SslPeerVerifyMode::VerifyPeer;
    listen(configuration);

    std::vector<SslError> serverErrors;
    server->startedEncryptionHandshake.connect([&serverErrors](SslSocket* socket) {
        socket->sslErrors.connect([socket, &serverErrors](const std::vector<SslError>& errors) {
            serverErrors = errors;
            socket->ignoreSslErrors();
        });
    });
    connect();

    ASSERT_TRUE(pumpUntil([&]() { return static_cast<bool>(peer); })) << clientError << serverError;
    ASSERT_EQ(serverErrors.size(), 1u);
    EXPECT_EQ(serverErrors.front().code(), SslErrorCode::NoPeerCertificate);
}

TEST_F(SslServerFixture, dropsASlowHandshakeAndFreesItsSlot)
{
    listen(serverConfiguration(pki().leaf));
    server->setMaxPendingConnections(1);
    server->setHandshakeTimeout(200ms);

    TcpSocket silent;
    bool silentClosed = false;
    silent.disconnected.connect([&silentClosed]() { silentClosed = true; });
    silent.connectToHost("127.0.0.1", server->serverPort());

    ASSERT_TRUE(pumpUntil([&]() { return silentClosed && ! serverError.empty(); }));
    EXPECT_EQ(serverError, "TLS handshake timed out");

    connect();
    ASSERT_TRUE(pumpUntil([&]() { return static_cast<bool>(peer); })) << clientError << serverError;

    // The timer of a finished handshake must not fire.
    const auto until = std::chrono::steady_clock::now() + 300ms;
    pumpUntil([&]() { return std::chrono::steady_clock::now() > until; });
    EXPECT_TRUE(peer->isEncrypted());
}

TEST_F(SslServerFixture, connectionWaitsForTheSlotOfAFailedHandshake)
{
    listen(serverConfiguration(pki().leaf));
    server->setMaxPendingConnections(1);
    server->setHandshakeTimeout(200ms);
    bool started = false;
    server->startedEncryptionHandshake.connect([&started](SslSocket*) { started = true; });

    TcpSocket silent;
    silent.connectToHost("127.0.0.1", server->serverPort());
    ASSERT_TRUE(pumpUntil([&]() { return started; }));

    // The only slot is taken: this one is neither closed nor accepted until the first times out.
    connect();
    ASSERT_TRUE(pumpUntil([&]() { return static_cast<bool>(peer); })) << clientError << serverError;
    EXPECT_EQ(serverError, "TLS handshake timed out");
    EXPECT_FALSE(clientDisconnected);
}

TEST_F(SslServerFixture, rejectsPlaintextClients)
{
    listen(serverConfiguration(pki().leaf));
    TcpSocket plain;
    plain.connectToHost("127.0.0.1", server->serverPort());
    plain.write(std::string("GET / HTTP/1.1\r\n\r\n"));

    ASSERT_TRUE(pumpUntil([&]() { return ! serverError.empty(); }));
    EXPECT_FALSE(peer);
}

TEST_F(SslServerFixture, canBeDestroyedDuringAHandshake)
{
    listen(serverConfiguration(pki().leaf));
    bool started = false;
    server->startedEncryptionHandshake.connect([&started](SslSocket*) { started = true; });
    connect();

    ASSERT_TRUE(pumpUntil([&]() { return started; }));
    server.reset();
    ASSERT_TRUE(pumpUntil([&]() { return clientDisconnected; })) << clientError;
    EXPECT_EQ(encryptedCount, 0);
}

TEST_F(SslServerFixture, startsServerEncryptionOnAnOpenConnection)
{
    std::unique_ptr<SslSocket> upgraded;

    // A server that speaks plaintext first, then upgrades.
    class StartTlsServer : public TcpServer
    {
    public:
        SslSocket* socket = nullptr;

    protected:
        TcpSocket* createSocket(int acceptedFd) override { return socket = new SslSocket(acceptedFd); }
    } startTls;
    startTls.newConnection.connect([&]() {
        upgraded.reset(static_cast<SslSocket*>(startTls.nextPendingConnection()));
        SslSocket* socket = upgraded.get();
        socket->setSslConfiguration(serverConfiguration(pki().leaf));
        socket->readyRead.connect([socket]() {
            const std::string data = socket->readAll().toString();
            if (socket->isEncrypted()) {
                socket->write(data);
            } else if (data == "STARTTLS") {
                socket->write(std::string("GO"));
                socket->startServerEncryption();
            }
        });
    });
    ASSERT_TRUE(startTls.listen("127.0.0.1", 0));

    client->connectToHost("127.0.0.1", startTls.serverPort());
    client->write(std::string("STARTTLS"));
    ASSERT_TRUE(pumpUntil([&]() { return received == "GO"; })) << clientError;

    received.clear();
    client->startClientEncryption("localhost");
    client->write(std::string("hidden"));
    ASSERT_TRUE(pumpUntil([&]() { return received == "hidden"; })) << clientError;
    upgraded.reset();
}

TEST_F(SslServerFixture, handshakesInProgressMoveWithTheServer)
{
    constexpr int kClients = 8;
    class Holder final : public PooledNode
    {
    };

    for (const bool toTaskPool : {true, false}) {
        SCOPED_TRACE(toTaskPool ? "TaskPool" : "Thread");
        TaskPool tasks(2);
        ThreadPool threads(1);
        std::atomic<int> started{0};
        std::atomic<int> delivered{0};
        std::atomic<int> offOwner{0};

        auto* holder = new Holder();
        auto* moved = new SslServer(holder);
        moved->setSslConfiguration(serverConfiguration(pki().leaf));
        moved->setMaxPendingConnections(2);  // the other clients wait for a free slot, in the new owner
        moved->startedEncryptionHandshake.connect([&started](SslSocket*) { ++started; });
        moved->newConnection.connect([&, moved]() {
            offOwner += moved->ownerExecutor()->isCurrent() ? 0 : 1;
            while (auto* socket = static_cast<SslSocket*>(moved->nextPendingConnection())) {
                socket->setParent(moved);
                ++delivered;
                const auto echo = [socket]() { socket->write(socket->readAll()); };
                socket->readyRead.connect(echo);
                echo();
            }
        });
        ASSERT_TRUE(moved->listen("127.0.0.1", 0));

        int echoed = 0;
        std::vector<std::unique_ptr<SslSocket>> clients;
        for (int i = 0; i < kClients; ++i) {
            clients.push_back(std::make_unique<SslSocket>());
            SslSocket* socket = clients.back().get();
            socket->setSslConfiguration(clientConfiguration());
            socket->readyRead.connect([socket, &echoed]() {
                EXPECT_EQ(socket->readAll().toString(), "hello");
                ++echoed;
            });
            socket->connectToHostEncrypted("127.0.0.1", moved->serverPort(), "localhost");
            socket->write(std::string("hello"));
        }

        ASSERT_TRUE(pumpUntil([&]() { return started > 0; }));
        ASSERT_EQ(delivered.load(), 0);
        if (toTaskPool) {
            ASSERT_TRUE(holder->moveToTaskPool(&tasks));
        } else {
            ASSERT_TRUE(holder->moveToThread(threads.workerThreadIds().at(0)));
        }

        EXPECT_TRUE(pumpUntil([&]() { return echoed == kClients; })) << echoed;
        EXPECT_EQ(delivered.load(), kClients);
        EXPECT_EQ(offOwner.load(), 0);

        clients.clear();
        std::atomic<bool> destroyed{false};
        holder->ownerExecutor()->post([holder, &destroyed]() {
            delete holder;
            destroyed = true;
        });
        EXPECT_TRUE(pumpUntil([&]() { return destroyed.load(); }));
    }
}
