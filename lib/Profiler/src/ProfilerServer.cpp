#include "Profiler/ProfilerServer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "Counters.h"
#include "DashboardAssets.h"
#include "Marks.h"
#include "Names.h"
#include "Profiler/Macros.h"
#include "Profiler/Serialization.h"
#include "SNFNetwork/HostAddress.h"
#include "SNFWebSocket/WebSocket.h"
#include "TraceRecorder.h"

namespace snf::profiler {

namespace {

void serveDashboard(snf::HttpServer& http)
{
    const detail::DashboardAsset* assets = detail::dashboardAssets();
    for (size_t i = 0; i < detail::dashboardAssetCount(); ++i) {
        const detail::DashboardAsset& asset = assets[i];
        auto handler = [&asset](const snf::HttpRequest&) {
            snf::HttpResponse response;
            response.header("Content-Type", asset.contentType);
            // File names are the same in every version of the dashboard.
            response.header("Cache-Control", "no-cache");
            response.body.assign(reinterpret_cast<const char*>(asset.data), asset.size);
            return response;
        };
        http.get(asset.path, handler);
        if (std::string(asset.path) == "/index.html") http.get("/", handler);
    }
}

// Changes with the dashboard, so that a page left open knows that it is out of date.
std::string dashboardVersion()
{
    size_t version = 0;
    const detail::DashboardAsset* assets = detail::dashboardAssets();
    for (size_t i = 0; i < detail::dashboardAssetCount(); ++i) {
        const std::string_view content(reinterpret_cast<const char*>(assets[i].data), assets[i].size);
        version = version * 31 + std::hash<std::string_view>{}(content);
    }
    return std::to_string(version);
}

// The handlers run in the thread that collects the measurements: read little at a time.
constexpr std::size_t kMaxRecordingPiece = std::size_t{1024} * 1024;

// GET /recordings                          {"started":ms,"now":ms,"files":[{"name":"..","size":N},..]}, oldest
//                                          first. The times are those of this computer, since the epoch.
// GET /recordings/file?name=..&offset=N    up to 1 MB of that file, empty at the end
void serveRecordings(snf::HttpServer& http)
{
    http.get("/recordings", [](const snf::HttpRequest&) {
        const auto now =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch());
        std::string json = R"({"started":)" + std::to_string(detail::recordingStarted()) + R"(,"now":)" +
                           std::to_string(now.count()) + R"(,"files":[)";
        bool first = true;
        for (const detail::RecordingFile& file : detail::listRecording(detail::recordOptions())) {
            if (! first) json += ',';
            first = false;
            json += R"({"name":)";
            detail::appendJsonText(json, file.name);
            json += R"(,"size":)" + std::to_string(file.size) + '}';
        }
        snf::HttpResponse response;
        response.json(json + "]}");
        response.header("Cache-Control", "no-store");
        return response;
    });
    http.get("/recordings/file", [](const snf::HttpRequest& request) {
        const uint64_t offset = std::strtoull(request.getQueryParam("offset").c_str(), nullptr, 10);
        snf::HttpResponse response;
        if (! detail::readRecording(
                detail::recordOptions(), request.getQueryParam("name"), offset, kMaxRecordingPiece, response.body))
            return snf::HttpResponse::notFound();
        response.header("Content-Type", "application/octet-stream");
        response.header("Cache-Control", "no-store");
        return response;
    });
}

}  // namespace

ProfilerServer::ProfilerServer(ProfilerNode* profilerNode, SysMonitor* sysMonitor, snf::Node* parent, uint16_t port)
    : snf::Node(parent), m_profilerNode(profilerNode), m_session(detail::now_ns())
{
    m_wsServer = new snf::WebSocketServer(this);
    m_wsServer->newConnection.connect([this]() { onNewConnection(); });

    m_httpServer = new snf::HttpServer(this);
    serveDashboard(*m_httpServer);
    serveRecordings(*m_httpServer);
    m_httpServer->upgrade("/ws", [this](snf::TcpSocket* socket, std::string alreadyRead) {
        m_wsServer->handleUpgrade(socket, std::move(alreadyRead));
    });
    if (! m_httpServer->listen(snf::HostAddress::AnyIPv4, port) && port != 0) {
        // Requested port is in use (common in parallel test runs); fall back to
        // an OS-assigned ephemeral port so callers can still use server->port().
        std::fprintf(stderr, "[SNFProfiler] cannot listen on port %u, using a free one\n", static_cast<unsigned>(port));
        (void) m_httpServer->listen(snf::HostAddress::AnyIPv4,
                                    0);  // Port 0 only fails without any free port; the error is emitted.
    }

    // The port may not be the requested one, so say where the dashboard is.
    if (this->port() != 0)
        std::fprintf(stderr, "[SNFProfiler] dashboard: http://localhost:%u\n", static_cast<unsigned>(this->port()));
    else
        std::fprintf(stderr, "[SNFProfiler] no dashboard: this system does not let it listen on any port\n");

    // Connect to profilerNode's broadcastMessage (Queued: it may live in another thread)
    profilerNode->broadcastMessage.connect(
        snf::NodePtr<ProfilerServer>(this),
        [](ProfilerServer& self, std::string msg) { self.broadcast(msg); },
        snf::ConnectionType::Queued);

    // Connect to sysMonitor's sampleReady (Queued: it may live in another thread)
    sysMonitor->sampleReady.connect(
        snf::NodePtr<ProfilerServer>(this),
        [](ProfilerServer& self, SysSample s) { self.onSysSample(s); },
        snf::ConnectionType::Queued);
}

ProfilerServer::~ProfilerServer()
{
    // The sockets are children and close after this body: they must not call back.
    for (Client& client : m_clients) client.disconnected.disconnect();
    m_clients.clear();
    updateConsumer();
}

// The profiler node only serializes while somebody is connected.
void ProfilerServer::updateConsumer()
{
    const bool wanted = ! m_clients.empty();
    if (wanted == m_consuming) return;
    m_consuming = wanted;
    if (wanted)
        m_profilerNode->addConsumer();
    else
        m_profilerNode->removeConsumer();
}

uint16_t ProfilerServer::port() const { return m_httpServer->serverPort(); }

size_t ProfilerServer::clientCount() const {
    return static_cast<size_t>(std::count_if(m_clients.begin(), m_clients.end(),
                                             [](const Client& c) { return c.socket->isOpen(); }));
}

void ProfilerServer::setMaxPendingBytes(size_t bytes) {
    m_maxPendingBytes = bytes;
}

void ProfilerServer::onNewConnection()
{
    static const std::string kDashboard = dashboardVersion();
    while (m_wsServer->hasPendingConnections()) {
        snf::WebSocket* client = m_wsServer->nextPendingConnection();
        client->setParent(this); // server owns client

        // A client that cannot take the hello is dropped through its own disconnected signal.
        (void) client->sendTextMessage(R"({"type":"hello","version":3,"session":)" + std::to_string(m_session) +
                                       R"(,"recording":)" + (detail::recordOptions().path.empty() ? "false" : "true") +
                                       R"(,"dashboard":")" + kDashboard +
                                       R"(","capabilities":["trace","memory","sys","marks","threads","counters"]})");

        auto conn = client->disconnected.connect([this, client]() {
            onClientDisconnected(client);
        });
        m_clients.push_back({client, conn});
        updateConsumer();

        // What happened before it connected. After updateConsumer(), so that
        // nothing falls between this and the first broadcast.
        (void) client->sendTextMessage(detail::serializeThreadNames());
        (void) client->sendTextMessage(detail::serializeMarks(detail::recentMarks(), 0));
        (void) client->sendTextMessage(m_profilerNode->memoryHistory());
        (void) client->sendTextMessage(detail::serializeCounters(detail::counterHistory()));
        for (const std::string& events : m_profilerNode->eventHistory()) (void) client->sendTextMessage(events);
    }
}

void ProfilerServer::broadcast(const std::string& msg)
{
    for (Client& c : m_clients) {
        if (!c.socket->isOpen())
            continue;  // closing; removed once disconnected fires
        if (c.socket->bytesToWrite() > m_maxPendingBytes) {
            std::fprintf(stderr,
                "[SNFProfiler] closing dashboard client %s:%u: %zu bytes not sent (reads too slowly)\n",
                c.socket->peerAddress().toString().c_str(),
                static_cast<unsigned>(c.socket->peerPort()),
                c.socket->bytesToWrite());
            c.socket->close();
            continue;
        }
        (void) c.socket->sendTextMessage(msg);  // Broadcast: a failing client is dropped by its disconnected signal.
    }
}

void ProfilerServer::onClientDisconnected(snf::WebSocket* client) {
    auto it = std::find_if(m_clients.begin(), m_clients.end(),
                           [client](const Client& c) { return c.socket == client; });
    if (it != m_clients.end()) {
        it->disconnected.disconnect();
        m_clients.erase(it);
        updateConsumer();
    }
    client->deleteLater();
}

void ProfilerServer::onSysSample(const SysSample& s)
{
    if (! m_clients.empty()) broadcast(detail::serializeSysSample(s));
}

} // namespace snf::profiler
