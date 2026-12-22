#include <SNFCore/Application.h>
#include <SNFCore/EventLoop.h>
#include <SNFCore/Executor.h>
#include <SNFCore/PooledNode.h>
#include <SNFCore/TaskPool.h>
#include <SNFCore/ThreadPool.h>
#include <SNFSsl/SslSocket.h>
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "TestPki.h"

using namespace snf;
using namespace snf::test;
using namespace std::chrono_literals;

namespace {

// ── Blocking OpenSSL server for a single connection ─────────────────────────

class TlsServer
{
public:
    enum class Mode {
        Echo,          ///< Echo until the client closes.
        SendAndClose,  ///< Send "bye", close_notify and close at once.
        StartTls,      ///< Exchange a plaintext line first, then echo.
        ClientAuth,    ///< Require a client certificate signed by the test CA, then echo.
    };

    explicit TlsServer(const Identity& identity, Mode mode = Mode::Echo) : m_mode(mode)
    {
        std::signal(SIGPIPE, SIG_IGN);
        m_listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ::bind(m_listenFd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        ::listen(m_listenFd, 1);
        socklen_t length = sizeof(address);
        ::getsockname(m_listenFd, reinterpret_cast<sockaddr*>(&address), &length);
        m_port = ntohs(address.sin_port);

        m_context = SSL_CTX_new(TLS_server_method());
        SSL_CTX_use_certificate(m_context, identity.certificate.get());
        SSL_CTX_use_PrivateKey(m_context, identity.key.get());
        SSL_CTX_set_alpn_select_cb(m_context, &selectAlpn, nullptr);
        if (mode == Mode::ClientAuth) {
            X509_STORE_add_cert(SSL_CTX_get_cert_store(m_context), pki().ca.certificate.get());
            SSL_CTX_set_verify(m_context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
        }

        m_thread = std::thread([this]() { run(); });
    }

    ~TlsServer()
    {
        join();
        ::close(m_listenFd);
        SSL_CTX_free(m_context);
    }

    void join()
    {
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    std::uint16_t port() const { return m_port; }
    bool finished() const { return m_finished; }

    // Valid once finished().
    const std::string& received() const { return m_received; }
    const std::string& serverName() const { return m_serverName; }
    bool gotCloseNotify() const { return m_gotCloseNotify; }

private:
    static int selectAlpn(SSL*,
                          const unsigned char** out,
                          unsigned char* outLength,
                          const unsigned char* in,
                          unsigned int inLength,
                          void*)
    {
        if (inLength == 0) {
            return SSL_TLSEXT_ERR_NOACK;
        }
        *out = in + 1;
        *outLength = in[0];
        return SSL_TLSEXT_ERR_OK;
    }

    void run()
    {
        pollfd waiting{m_listenFd, POLLIN, 0};
        if (::poll(&waiting, 1, 5000) == 1) {
            const int fd = ::accept(m_listenFd, nullptr, nullptr);
            timeval timeout{5, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            serve(fd);
            ::close(fd);
        }
        m_finished = true;
    }

    void serve(int fd)
    {
        if (m_mode == Mode::StartTls) {
            char line[64] = {};
            if (::recv(fd, line, sizeof(line), 0) <= 0 || ::send(fd, "GO", 2, 0) != 2) {
                return;
            }
        }

        SSL* ssl = SSL_new(m_context);
        SSL_set_fd(ssl, fd);
        if (SSL_accept(ssl) == 1) {
            if (const char* name = SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name)) {
                m_serverName = name;
            }

            if (m_mode == Mode::SendAndClose) {
                SSL_write(ssl, "bye", 3);
                SSL_shutdown(ssl);
            } else {
                char buffer[4096];
                int count = 0;
                while ((count = SSL_read(ssl, buffer, sizeof(buffer))) > 0) {
                    m_received.append(buffer, static_cast<std::size_t>(count));
                    SSL_write(ssl, buffer, count);
                }
                m_gotCloseNotify = SSL_get_error(ssl, count) == SSL_ERROR_ZERO_RETURN;
            }
        }
        SSL_free(ssl);
    }

    Mode m_mode;
    int m_listenFd = -1;
    std::uint16_t m_port = 0;
    SSL_CTX* m_context = nullptr;
    std::thread m_thread;
    std::atomic<bool> m_finished{false};
    std::string m_received;
    std::string m_serverName;
    bool m_gotCloseNotify = false;
};

// ── Fixture ─────────────────────────────────────────────────────────────────

class SslSocketFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        app = std::make_unique<Application>(0, nullptr);
        socket = std::make_unique<SslSocket>();

        SslConfiguration configuration;
        configuration.useSystemCaCertificates = false;
        configuration.caCertificates = {pki().ca.asSsl()};
        socket->setSslConfiguration(configuration);

        socket->encrypted.connect([this]() { ++encryptedCount; });
        socket->disconnected.connect([this]() { disconnected = true; });
        socket->readyRead.connect([this]() { received += socket->readAll().toString(); });
        socket->errorOccurred.connect([this](const std::string& message) { errorMessage = message; });
        socket->bytesWritten.connect([this](std::size_t count) { written += count; });
        socket->sslErrors.connect([this](const std::vector<SslError>& errors) { reported = errors; });
    }

    void TearDown() override
    {
        socket.reset();
        app.reset();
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

    bool hasError(SslErrorCode code) const
    {
        for (const SslError& error : reported) {
            if (error.code() == code) {
                return true;
            }
        }
        return false;
    }

    void expectRejected(TlsServer& server, const std::string& host, SslErrorCode code)
    {
        socket->connectToHostEncrypted("127.0.0.1", server.port(), host);
        socket->write(std::string("secret"));

        ASSERT_TRUE(pumpUntil([&]() { return disconnected && server.finished() && ! errorMessage.empty(); }));
        EXPECT_TRUE(hasError(code)) << errorMessage;
        EXPECT_EQ(encryptedCount, 0);
        EXPECT_FALSE(socket->isEncrypted());
        server.join();
        EXPECT_EQ(server.received(), "");
    }

    std::unique_ptr<Application> app;
    std::unique_ptr<SslSocket> socket;
    int encryptedCount = 0;
    bool disconnected = false;
    std::string received;
    std::string errorMessage;
    std::size_t written = 0;
    std::vector<SslError> reported;
};

}  // namespace

TEST(SslCertificateTests, parsesPemAndDer)
{
    const auto parsed = SslCertificate::fromPem(pki().leaf.certificatePem() + pki().ca.certificatePem());
    ASSERT_EQ(parsed.size(), 2u);

    const SslCertificate& leaf = parsed[0];
    EXPECT_EQ(leaf.subject(), "CN=localhost");
    EXPECT_EQ(leaf.issuer(), "CN=SNF Test CA");
    EXPECT_EQ(leaf.subjectAlternativeNames(), (std::vector<std::string>{"DNS:localhost", "IP:127.0.0.1"}));
    EXPECT_LT(leaf.effectiveDate(), std::chrono::system_clock::now());
    EXPECT_GT(leaf.expiryDate(), std::chrono::system_clock::now());
    EXPECT_EQ(leaf.sha256Fingerprint().size(), 32u);
    EXPECT_EQ(SslCertificate::fromDer(leaf.toDer()), leaf);
    EXPECT_EQ(SslCertificate::fromPem(leaf.toPem()).at(0), leaf);
    EXPECT_NE(leaf, parsed[1]);
}

TEST(SslCertificateTests, invalidInputGivesNull)
{
    EXPECT_TRUE(SslCertificate::fromPem("not a certificate").empty());
    EXPECT_TRUE(SslCertificate::fromDer({1, 2, 3}).isNull());
    EXPECT_TRUE(SslCertificate::fromFile("/nonexistent").empty());
    EXPECT_EQ(SslCertificate().subject(), "");
    EXPECT_TRUE(SslCertificate().toDer().empty());
}

TEST(SslKeyTests, loadsEncryptedKeyOnlyWithThePassphrase)
{
    const std::string pem = pki().leaf.keyPem("s3cret");

    const SslKey key = SslKey::fromPem(pem, "s3cret");
    ASSERT_FALSE(key.isNull());
    EXPECT_EQ(key.algorithm(), SslKeyAlgorithm::Rsa);
    EXPECT_EQ(key.bits(), 2048);

    EXPECT_TRUE(SslKey::fromPem(pem, "wrong").isNull());
    EXPECT_TRUE(SslKey::fromPem(pem).isNull());
}

TEST_F(SslSocketFixture, encryptsTrafficAndCountsPlaintextBytes)
{
    TlsServer server(pki().leaf);
    SslConfiguration configuration = socket->sslConfiguration();
    configuration.alpnProtocols = {"snf/1"};
    socket->setSslConfiguration(configuration);

    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    EXPECT_EQ(socket->write(std::string("early ")), 6u);

    ASSERT_TRUE(pumpUntil([&]() { return encryptedCount == 1; })) << errorMessage;
    EXPECT_TRUE(socket->isEncrypted());
    EXPECT_EQ(socket->sessionProtocol().substr(0, 4), "TLSv");
    EXPECT_FALSE(socket->sessionCipher().empty());
    EXPECT_EQ(socket->negotiatedProtocol(), "snf/1");
    EXPECT_EQ(socket->peerCertificate(), pki().leaf.asSsl());

    socket->write(std::string("late"));
    ASSERT_TRUE(pumpUntil([&]() { return received.size() == 10 && written == 10; })) << received << " " << written;
    EXPECT_EQ(received, "early late");
    EXPECT_TRUE(reported.empty());

    socket->close();
    ASSERT_TRUE(pumpUntil([&]() { return server.finished(); }));
    server.join();
    EXPECT_TRUE(server.gotCloseNotify());
    EXPECT_EQ(server.serverName(), "localhost");
}

TEST_F(SslSocketFixture, encryptedFollowsTheSocket)
{
    ThreadPool pool(1);
    const std::thread::id worker = pool.workerThreadIds().at(0);
    std::atomic<bool> ran{false};
    std::atomic<std::thread::id> ranOn{};
    TlsServer server(pki().leaf);
    socket->encrypted.connect([&]() {
        ranOn = std::this_thread::get_id();
        ran = true;
    });

    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    // Encrypted in the I/O phase of a turn: the signal waits for the next one.
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (! socket->isEncrypted() && std::chrono::steady_clock::now() < deadline) {
        app->loopOnce();
    }
    ASSERT_TRUE(socket->isEncrypted()) << errorMessage;
    ASSERT_FALSE(ran.load());

    ASSERT_TRUE(socket->moveToThread(worker));
    ASSERT_TRUE(pumpUntil([&]() { return ran.load(); }));
    EXPECT_EQ(ranOn.load(), worker);

    const NodePtr<SslSocket> alive(socket.get());
    socket.release()->deleteLater();
    ASSERT_TRUE(pumpUntil([&]() { return ! alive; }));
}

TEST_F(SslSocketFixture, errorOccurredFollowsTheSocket)
{
    ThreadPool pool(1);
    const std::thread::id worker = pool.workerThreadIds().at(0);
    std::atomic<bool> ran{false};
    std::atomic<std::thread::id> ranOn{};
    socket->errorOccurred.connect([&](const std::string&) {
        ranOn = std::this_thread::get_id();
        ran = true;
    });

    socket->startClientEncryption("localhost");  // not connected: queues `errorOccurred`
    ASSERT_TRUE(socket->moveToThread(worker));
    ASSERT_TRUE(pumpUntil([&]() { return ran.load(); }));
    EXPECT_EQ(ranOn.load(), worker);

    const NodePtr<SslSocket> alive(socket.get());
    socket.release()->deleteLater();
    ASSERT_TRUE(pumpUntil([&]() { return ! alive; }));
}

TEST_F(SslSocketFixture, encryptedConnectionSurvivesMoving)
{
    class Holder final : public PooledNode
    {
    };
    // Larger than the socket buffers, so that it also needs write readiness in the new owner.
    const std::string payload(1024 * 1024, 'x');

    for (const bool toTaskPool : {true, false}) {
        for (const bool duringHandshake : {true, false}) {
            SCOPED_TRACE(std::string(toTaskPool ? "TaskPool" : "Thread") + (duringHandshake ? ", handshaking" : ""));
            TaskPool tasks(2);
            ThreadPool threads(1);
            TlsServer server(pki().leaf);
            std::atomic<bool> encrypted{false};
            std::atomic<int> offOwner{0};
            std::mutex mutex;
            std::string echoed;
            std::string failure;

            auto* holder = new Holder();
            auto* moved = new SslSocket(holder);
            moved->setSslConfiguration(socket->sslConfiguration());
            moved->encrypted.connect([&encrypted]() { encrypted = true; });
            moved->errorOccurred.connect([&](const std::string& message) {
                std::lock_guard<std::mutex> lock(mutex);
                failure = message;
            });
            moved->readyRead.connect([&, moved]() {
                offOwner += moved->ownerExecutor()->isCurrent() ? 0 : 1;
                std::lock_guard<std::mutex> lock(mutex);
                echoed += moved->readAll().toString();
            });

            moved->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
            if (! duringHandshake) {
                ASSERT_TRUE(pumpUntil([&]() { return encrypted.load(); }));
            }
            if (toTaskPool) {
                ASSERT_TRUE(holder->moveToTaskPool(&tasks));
            } else {
                ASSERT_TRUE(holder->moveToThread(threads.workerThreadIds().at(0)));
            }
            moved->ownerExecutor()->post([moved, &payload]() { moved->write(payload); });

            const bool complete = pumpUntil([&]() {
                std::lock_guard<std::mutex> lock(mutex);
                return echoed.size() >= payload.size();
            });
            {
                std::lock_guard<std::mutex> lock(mutex);
                EXPECT_TRUE(complete) << echoed.size() << " " << failure;
                EXPECT_TRUE(echoed == payload);
            }
            EXPECT_TRUE(encrypted.load());
            EXPECT_EQ(offOwner.load(), 0);

            std::atomic<bool> destroyed{false};
            holder->ownerExecutor()->post([holder, &destroyed]() {
                delete holder;
                destroyed = true;
            });
            EXPECT_TRUE(pumpUntil([&]() { return destroyed.load(); }));
        }
    }
}

TEST_F(SslSocketFixture, transfersLargePayloads)
{
    TlsServer server(pki().leaf);
    std::string payload(256 * 1024, 'x');
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>('a' + i % 26);
    }

    socket->connectToHostEncrypted("127.0.0.1", server.port());
    socket->write(payload);

    ASSERT_TRUE(pumpUntil([&]() { return received.size() == payload.size() && written == payload.size(); }))
        << received.size() << " " << written << " " << errorMessage;
    EXPECT_EQ(received, payload);
    socket->close();
}

TEST_F(SslSocketFixture, rejectsUnknownAuthority)
{
    TlsServer server(pki().leaf);
    SslConfiguration configuration;
    configuration.useSystemCaCertificates = false;
    socket->setSslConfiguration(configuration);

    expectRejected(server, "localhost", SslErrorCode::UnknownIssuer);
}

TEST_F(SslSocketFixture, rejectsExpiredCertificate)
{
    TlsServer server(pki().expired);
    expectRejected(server, "localhost", SslErrorCode::CertificateExpired);
}

TEST_F(SslSocketFixture, rejectsWrongHostName)
{
    TlsServer server(pki().leaf);
    socket->connectToHostEncrypted("127.0.0.1", server.port(), "other.example");

    ASSERT_TRUE(pumpUntil([&]() { return disconnected && server.finished(); }));
    EXPECT_TRUE(hasError(SslErrorCode::HostNameMismatch));
    EXPECT_EQ(encryptedCount, 0);
}

TEST_F(SslSocketFixture, ignoreFromSlotAcceptsTheConnection)
{
    TlsServer server(pki().expired);
    socket->sslErrors.connect([this](const std::vector<SslError>&) { socket->ignoreSslErrors(); });

    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    ASSERT_TRUE(pumpUntil([&]() { return encryptedCount == 1; })) << errorMessage;
    EXPECT_TRUE(hasError(SslErrorCode::CertificateExpired));
    socket->close();
}

TEST_F(SslSocketFixture, expectedErrorsAreAcceptedWithoutSignal)
{
    TlsServer server(pki().expired);
    socket->ignoreSslErrors({SslError(SslErrorCode::CertificateExpired, pki().expired.asSsl())});

    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    ASSERT_TRUE(pumpUntil([&]() { return encryptedCount == 1; })) << errorMessage;
    EXPECT_TRUE(reported.empty());
    EXPECT_EQ(socket->handshakeErrors().size(), 1u);
    socket->close();
}

TEST_F(SslSocketFixture, closingFromErrorSlotIsSafe)
{
    TlsServer server(pki().expired);
    socket->sslErrors.connect([this](const std::vector<SslError>&) { socket->close(); });

    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    ASSERT_TRUE(pumpUntil([&]() { return disconnected && server.finished(); }));
    EXPECT_EQ(encryptedCount, 0);
}

TEST_F(SslSocketFixture, deliversDataBeforeCloseNotifyDisconnects)
{
    TlsServer server(pki().leaf, TlsServer::Mode::SendAndClose);
    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");

    ASSERT_TRUE(pumpUntil([&]() { return disconnected; })) << errorMessage;
    EXPECT_EQ(received, "bye");
}

TEST_F(SslSocketFixture, startsEncryptionOnAnOpenConnection)
{
    TlsServer server(pki().leaf, TlsServer::Mode::StartTls);
    socket->connectToHost("127.0.0.1", server.port());
    socket->write(std::string("STARTTLS"));
    ASSERT_TRUE(pumpUntil([&]() { return received == "GO"; })) << errorMessage;

    received.clear();
    socket->startClientEncryption("localhost");
    socket->write(std::string("hidden"));
    ASSERT_TRUE(pumpUntil([&]() { return received == "hidden"; })) << errorMessage;
    EXPECT_EQ(encryptedCount, 1);
    socket->close();
}

TEST_F(SslSocketFixture, refusesToVerifyWithoutAPeerName)
{
    socket->connectToHostEncrypted("", 1);
    ASSERT_TRUE(pumpUntil([&]() { return ! errorMessage.empty(); }));
    EXPECT_EQ(socket->state(), TcpSocketState::Disconnected);
}

TEST_F(SslSocketFixture, canBeReusedAfterAFailedConnection)
{
    {
        TlsServer server(pki().expired);
        socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
        ASSERT_TRUE(pumpUntil([&]() { return disconnected && server.finished(); }));
    }

    TlsServer server(pki().leaf);
    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    socket->write(std::string("again"));
    ASSERT_TRUE(pumpUntil([&]() { return received == "again"; })) << errorMessage;
    socket->close();
}

TEST(SslKeyTests, loadsCertificateAndKeyFromFiles)
{
    const std::string certificatePath = ::testing::TempDir() + "snfssl_certificate.pem";
    const std::string keyPath = ::testing::TempDir() + "snfssl_key.pem";
    std::ofstream(certificatePath) << pki().leaf.certificatePem();
    std::ofstream(keyPath) << pki().leaf.keyPem("s3cret");

    EXPECT_EQ(SslCertificate::fromFile(certificatePath).at(0), pki().leaf.asSsl());
    EXPECT_FALSE(SslKey::fromFile(keyPath, "s3cret").isNull());

    std::remove(certificatePath.c_str());
    std::remove(keyPath.c_str());
}

TEST_F(SslSocketFixture, presentsTheClientCertificate)
{
    TlsServer server(pki().leaf, TlsServer::Mode::ClientAuth);
    const Identity client = makeIdentity("client", &pki().ca, "");
    SslConfiguration configuration = socket->sslConfiguration();
    configuration.localCertificateChain = {client.asSsl()};
    configuration.privateKey = SslKey::fromPem(client.keyPem());
    socket->setSslConfiguration(configuration);

    socket->connectToHostEncrypted("127.0.0.1", server.port(), "localhost");
    socket->write(std::string("mutual"));
    ASSERT_TRUE(pumpUntil([&]() { return received == "mutual"; })) << errorMessage;
    socket->close();
}

TEST_F(SslSocketFixture, refusesAKeyThatDoesNotMatchTheCertificate)
{
    SslConfiguration configuration = socket->sslConfiguration();
    configuration.localCertificateChain = {pki().leaf.asSsl()};
    configuration.privateKey = SslKey::fromPem(pki().ca.keyPem());
    socket->setSslConfiguration(configuration);

    socket->connectToHostEncrypted("127.0.0.1", 1, "localhost");
    ASSERT_TRUE(pumpUntil([&]() { return ! errorMessage.empty(); }));
    EXPECT_EQ(socket->state(), TcpSocketState::Disconnected);
}
