#pragma once

#include "HttpCodec.hpp"

#include <arc/future/Future.hpp>
#include <arc/net/TcpStream.hpp>
#include <arc/task/CancellationToken.hpp>
#include <arc/task/Task.hpp>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace editor_mcp {

class McpServer {
public:
    static McpServer& get();

    void start(int port);
    void stop();
    void restart(int port);

    bool isRunning() const;
    int getPort() const;
    std::string getEndpointUrl() const;
    std::string getMcpConfigJson() const;

    void setAuthToken(std::string token);
    void setReadOnly(bool readOnly);
    bool isReadOnly() const;

private:
    McpServer() = default;

    arc::Future<> runAcceptLoop(int port, std::shared_ptr<arc::CancellationToken> cancel);
    arc::Future<> handleClient(arc::TcpStream stream, std::shared_ptr<arc::CancellationToken> cancel);
    arc::Future<std::string> routeRequest(HttpRequest const& req);

    arc::Future<std::string> handleMcpRpc(HttpRequest const& req);
    arc::Future<matjson::Value> dispatchJsonRpcSingle(matjson::Value const& msg, std::string& sessionIdOut);
    arc::Future<std::string> handleDirectCall(HttpRequest const& req);
    arc::Future<std::string> handleHealth();

    bool checkAuth(HttpRequest const& req) const;
    std::string generateSessionId();

    mutable std::mutex m_configMutex;
    std::string m_authToken;
    std::atomic<bool> m_readOnly{false};
    std::atomic<bool> m_running{false};
    std::atomic<int> m_port{49220};
    std::atomic<uint64_t> m_sessionCounter{1};

    std::shared_ptr<arc::CancellationToken> m_cancelToken;
    std::optional<arc::TaskHandle<void>> m_serverTask;
};

} // namespace editor_mcp
