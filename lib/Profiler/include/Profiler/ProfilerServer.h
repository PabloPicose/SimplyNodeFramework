#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ProfilerNode.h"
#include "SNFCore/Connection.h"
#include "SNFCore/Node.h"
#include "SNFHttpServer/HttpServer.h"
#include "SNFWebSocket/WebSocketServer.h"
#include "SysMonitor.h"

namespace snf::profiler {

/**
 * @brief Serves the web dashboard and streams the profiler data to it.
 *
 * Everything is on one port: `http://<host>:<port>/` is the dashboard, embedded
 * in the library, and `ws://<host>:<port>/ws` is the data stream.
 *
 * The one started by the Application lives in the thread of the profiler: from any
 * other, only port() can be called.
 */
class ProfilerServer : public snf::Node {
public:
    /// Port used unless SNF_PROFILER_SET_PORT chooses another one.
    static constexpr uint16_t kDefaultPort = 8765;

    /// Creates a server bound to @p port and wired to the profiler sources,
    /// which must outlive it.
    explicit ProfilerServer(ProfilerNode* profilerNode,
                            SysMonitor* sysMonitor,
                            snf::Node* parent = nullptr,
                            uint16_t port = kDefaultPort);
    ~ProfilerServer() override;

    void update() override {}

    /// Returns the listening port.
    uint16_t port() const;

    /// Number of clients currently receiving the stream.
    size_t clientCount() const;

    /// A client with more than @p bytes queued and not yet sent is reading too
    /// slowly: it is closed instead of letting its queue grow without bound.
    void setMaxPendingBytes(size_t bytes);

private:
    void onNewConnection();
    void updateConsumer();
    void onClientDisconnected(snf::WebSocket* client);
    void broadcast(const std::string& msg);
    void onSysSample(const SysSample& s);

    struct Client {
        snf::WebSocket*  socket;
        snf::Connection  disconnected;
    };

    snf::HttpServer* m_httpServer = nullptr;
    snf::WebSocketServer* m_wsServer = nullptr;  ///< Never listens: fed by m_httpServer.
    ProfilerNode* m_profilerNode = nullptr;
    uint64_t m_session = 0;    ///< Tells a dashboard that reconnects whether this is the same run.
    bool m_consuming = false;  ///< Registered as a consumer of m_profilerNode.
    std::vector<Client>   m_clients;
    size_t                m_maxPendingBytes = 16u * 1024u * 1024u;
};

} // namespace snf::profiler
