#include <SNFCore/Application.h>
#include <SNFCore/EventLoop.h>
#include <SNFHttpServer/HttpServer.h>
#include <SNFSsl/SslServer.h>
#include <SNFWebSocket/WebSocket.h>
#include <SNFWebSocket/WebSocketServer.h>
#include <gtest/gtest.h>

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

std::unique_ptr<SslServer> tlsServer()
{
    SslConfiguration configuration;
    configuration.localCertificateChain = {pki().leaf.asSsl()};
    configuration.privateKey = SslKey::fromPem(pki().leaf.keyPem());
    auto server = std::make_unique<SslServer>();
    server->setSslConfiguration(configuration);
    return server;
}

SslConfiguration trustingTestCa()
{
    SslConfiguration configuration;
    configuration.useSystemCaCertificates = false;
    configuration.caCertificates = {pki().ca.asSsl()};
    return configuration;
}

class SslProtocolFixture : public ::testing::Test
{
protected:
    void SetUp() override { app = std::make_unique<Application>(0, nullptr); }
    void TearDown() override { app.reset(); }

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

    std::unique_ptr<Application> app;
};

}  // namespace

TEST_F(SslProtocolFixture, httpServerAnswersOverTls)
{
    HttpServer server(tlsServer());
    const std::string body(4 * 1024 * 1024, 'x');
    server.get("/big", [&body](const HttpRequest&) {
        HttpResponse response;
        response.text(body);
        return response;
    });
    ASSERT_TRUE(server.listen(HostAddress("127.0.0.1"), 0));

    SslSocket client;
    client.setSslConfiguration(trustingTestCa());
    std::string response;
    bool closed = false;
    client.readyRead.connect([&]() { response += client.readAll().toString(); });
    client.disconnected.connect([&]() { closed = true; });
    client.connectToHostEncrypted("127.0.0.1", server.serverPort(), "localhost");
    // Sent with the handshake, so it can reach the server before readyRead is connected.
    client.write(std::string("GET /big HTTP/1.1\r\nHost: localhost\r\n\r\n"));

    ASSERT_TRUE(pumpUntil([&]() { return closed; }));
    ASSERT_GE(response.size(), body.size());
    EXPECT_EQ(response.compare(response.size() - body.size(), body.size(), body), 0);
}

TEST_F(SslProtocolFixture, webSocketExchangesMessagesOverTls)
{
    WebSocketServer server(tlsServer());
    std::unique_ptr<WebSocket> peer;
    server.newConnection.connect([&]() {
        peer.reset(server.nextPendingConnection());
        peer->textMessageReceived.connect([&](const std::string& text) { EXPECT_TRUE(peer->sendTextMessage(text)); });
    });
    ASSERT_TRUE(server.listen(HostAddress("127.0.0.1"), 0));

    WebSocket client;
    client.setSslConfiguration(trustingTestCa());
    std::string received;
    std::string error;
    client.connected.connect([&]() { EXPECT_TRUE(client.sendTextMessage("hello")); });
    client.textMessageReceived.connect([&](const std::string& text) { received = text; });
    client.errorOccurred.connect([&](const std::string& message) { error = message; });
    client.connectToHostEncrypted(HostAddress("127.0.0.1"), server.serverPort(), "/", "localhost");

    ASSERT_TRUE(pumpUntil([&]() { return received == "hello"; })) << error;
    client.close();
    ASSERT_TRUE(pumpUntil([&]() { return client.state() == WebSocketState::Closed; })) << error;
}

TEST_F(SslProtocolFixture, webSocketRejectsUnknownCaUnlessIgnored)
{
    WebSocketServer server(tlsServer());
    ASSERT_TRUE(server.listen(HostAddress("127.0.0.1"), 0));

    WebSocket client;
    std::vector<SslError> reported;
    std::string error;
    bool ignore = false;
    client.sslErrors.connect([&](const std::vector<SslError>& errors) {
        reported = errors;
        if (ignore) {
            client.ignoreSslErrors();
        }
    });
    client.errorOccurred.connect([&](const std::string& message) { error = message; });
    client.connectToHostEncrypted(HostAddress("127.0.0.1"), server.serverPort(), "/", "localhost");

    ASSERT_TRUE(pumpUntil([&]() { return ! error.empty(); }));
    EXPECT_FALSE(reported.empty());
    EXPECT_EQ(client.state(), WebSocketState::Error);
    EXPECT_FALSE(server.hasPendingConnections());

    ignore = true;
    client.connectToHostEncrypted(HostAddress("127.0.0.1"), server.serverPort(), "/", "localhost");
    ASSERT_TRUE(pumpUntil([&]() { return client.isOpen(); })) << error;
}
