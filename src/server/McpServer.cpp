#include "McpServer.hpp"

#include "../core/ActivityLog.hpp"
#include "../core/MainThreadBridge.hpp"
#include "../editor/EditorEngine.hpp"
#include "ToolRegistry.hpp"

#include <Geode/Geode.hpp>
#include <arc/future/Select.hpp>
#include <arc/net/TcpListener.hpp>
#include <arc/time/Sleep.hpp>
#include <arc/time/Timeout.hpp>
#include <asp/time/Duration.hpp>
#include <fmt/format.h>

using namespace geode::prelude;

namespace editor_mcp {

namespace {

constexpr char const* kMcpProtocolVersion = "2025-03-26";
constexpr char const* kServerName = "geometry-dash-editor-mcp";
constexpr char const* kServerVersion = "1.0.0";

matjson::Value jsonRpcError(matjson::Value const& id, int code, std::string message) {
    return matjson::makeObject({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"error", matjson::makeObject({
            {"code", code},
            {"message", std::move(message)},
        })},
    });
}

matjson::Value jsonRpcResult(matjson::Value const& id, matjson::Value result) {
    return matjson::makeObject({
        {"jsonrpc", "2.0"},
        {"id", id},
        {"result", std::move(result)},
    });
}

} // namespace

McpServer& McpServer::get() {
    static McpServer instance;
    return instance;
}

void McpServer::start(int port) {
    stop();

    if (port < 1024 || port > 65535) {
        port = 49220;
    }

    m_port.store(port, std::memory_order_release);
    auto cancel = std::make_shared<arc::CancellationToken>();
    m_cancelToken = cancel;

    m_serverTask = geode::async::spawn([this, port, cancel]() -> arc::Future<> {
        co_await this->runAcceptLoop(port, cancel);
    });
}

void McpServer::stop() {
    if (m_cancelToken) {
        m_cancelToken->cancel();
        m_cancelToken.reset();
    }
    if (m_serverTask) {
        if (m_serverTask->isValid()) {
            m_serverTask->abort();
        }
        m_serverTask.reset();
    }
    m_running.store(false, std::memory_order_release);
    ActivityLog::get().setServerState(false, m_port.load(std::memory_order_acquire), "");
}

void McpServer::restart(int port) {
    stop();
    start(port);
}

bool McpServer::isRunning() const {
    return m_running.load(std::memory_order_acquire);
}

int McpServer::getPort() const {
    return m_port.load(std::memory_order_acquire);
}

std::string McpServer::getEndpointUrl() const {
    return fmt::format("http://127.0.0.1:{}/mcp", getPort());
}

std::string McpServer::getMcpConfigJson() const {
    std::string token;
    {
        std::lock_guard lock(m_configMutex);
        token = m_authToken;
    }

    matjson::Value serverObj = matjson::makeObject({
        {"type", "http"},
        {"url", getEndpointUrl()},
    });
    if (!token.empty()) {
        serverObj["headers"] = matjson::makeObject({
            {"Authorization", fmt::format("Bearer {}", token)},
        });
    }

    return matjson::makeObject({
        {"mcpServers", matjson::makeObject({
            {"gd-editor", std::move(serverObj)},
        })},
    }).dump(2);
}

void McpServer::setAuthToken(std::string token) {
    std::lock_guard lock(m_configMutex);
    m_authToken = std::move(token);
}

void McpServer::setReadOnly(bool readOnly) {
    m_readOnly.store(readOnly, std::memory_order_release);
}

bool McpServer::isReadOnly() const {
    return m_readOnly.load(std::memory_order_acquire);
}

bool McpServer::checkAuth(HttpRequest const& req) const {
    std::string expected;
    {
        std::lock_guard lock(m_configMutex);
        expected = m_authToken;
    }
    if (expected.empty()) {
        return true;
    }

    std::string authHeader = req.getHeader("authorization");
    if (authHeader.size() > 7 && HttpCodec::toLowerAscii(std::string_view(authHeader).substr(0, 7)) == "bearer ") {
        std::string provided(HttpCodec::trimAscii(std::string_view(authHeader).substr(7)));
        return provided == expected;
    }

    // Also allow X-API-Key header for REST convenience
    if (req.getHeader("x-api-key") == expected) {
        return true;
    }
    return false;
}

std::string McpServer::generateSessionId() {
    auto id = m_sessionCounter.fetch_add(1, std::memory_order_relaxed);
    return fmt::format("gd-mcp-{}", id);
}

arc::Future<> McpServer::runAcceptLoop(int port, std::shared_ptr<arc::CancellationToken> cancel) {
    std::string bindAddr = fmt::format("127.0.0.1:{}", port);
    std::optional<arc::TcpListener> listenerOpt;
    std::string lastBindErr;

    // Retry briefly on same-port restart while the previous listener closes
    for (int attempt = 0; attempt < 6 && !cancel->isCancelled(); ++attempt) {
        auto bindRes = co_await arc::TcpListener::bind(bindAddr);
        if (bindRes) {
            listenerOpt.emplace(std::move(bindRes).unwrap());
            break;
        }
        lastBindErr = bindRes.unwrapErr().message();
        if (attempt + 1 < 6) {
            co_await arc::sleep(asp::time::Duration::fromMillis(80));
        }
    }

    if (cancel->isCancelled()) {
        co_return;
    }

    if (!listenerOpt) {
        std::string errMsg = fmt::format("Failed to bind {}: {}", bindAddr, lastBindErr);
        log::error("[EditorMCP] {}", errMsg);
        m_running.store(false, std::memory_order_release);
        ActivityLog::get().setServerState(false, port, errMsg);
        co_return;
    }

    auto listener = std::move(*listenerOpt);
    m_running.store(true, std::memory_order_release);
    ActivityLog::get().setServerState(true, port, "");
    log::info("[EditorMCP] MCP Streamable HTTP server listening on http://{}/mcp", bindAddr);

    while (!cancel->isCancelled()) {
        bool cancelled = false;
        std::optional<arc::TcpStream> acceptedStream;

        co_await arc::select(
            arc::selectee(cancel->waitCancelled(), [&] {
                cancelled = true;
            }),
            arc::selectee(listener.accept(), [&](auto acceptRes) {
                if (acceptRes) {
                    auto [stream, _addr] = std::move(acceptRes).unwrap();
                    acceptedStream.emplace(std::move(stream));
                }
            })
        );

        if (cancelled || cancel->isCancelled()) {
            break;
        }

        if (acceptedStream) {
            auto stream = std::move(*acceptedStream);
            (void) stream.setNoDelay(true);
            geode::async::spawn([this, s = std::move(stream), cancel]() mutable -> arc::Future<> {
                co_await this->handleClient(std::move(s), cancel);
            });
        }
    }

    m_running.store(false, std::memory_order_release);
    ActivityLog::get().setServerState(false, port, "");
    log::info("[EditorMCP] MCP HTTP server stopped (port {})", port);
    co_return;
}

arc::Future<> McpServer::handleClient(
    arc::TcpStream stream,
    std::shared_ptr<arc::CancellationToken> cancel
) {
    std::string buffer;
    buffer.reserve(8192);
    char chunk[16384];

    HttpParseResult parsed;
    while (!cancel->isCancelled()) {
        parsed = HttpCodec::parseRequest(buffer, HttpCodec::kDefaultMaxBodyBytes);
        if (parsed.status != HttpParseStatus::Incomplete) {
            break;
        }

        bool clientCancelled = false;
        bool timedOut = false;
        size_t bytesRead = 0;
        bool recvError = false;

        co_await arc::select(
            arc::selectee(cancel->waitCancelled(), [&] {
                clientCancelled = true;
            }),
            arc::selectee(
                arc::timeout(asp::time::Duration::fromSecs(30), stream.receive(chunk, sizeof(chunk))),
                [&](auto recvTimed) {
                    if (!recvTimed) {
                        timedOut = true;
                        return;
                    }
                    auto recvRes = std::move(recvTimed).unwrap();
                    if (!recvRes) {
                        recvError = true;
                        return;
                    }
                    bytesRead = recvRes.unwrap();
                }
            )
        );

        if (clientCancelled || cancel->isCancelled()) {
            (void) co_await stream.shutdown(arc::ShutdownMode::Both);
            co_return;
        }
        if (timedOut) {
            std::string resp = HttpCodec::buildResponse(
                408, "Request Timeout", "application/json",
                R"({"error":"Request timed out waiting for HTTP body"})"
            );
            (void) co_await stream.sendAll(resp.data(), resp.size());
            (void) co_await stream.shutdown(arc::ShutdownMode::Both);
            co_return;
        }
        if (recvError || bytesRead == 0) {
            co_return;
        }
        buffer.append(chunk, bytesRead);
    }

    if (cancel->isCancelled()) {
        co_return;
    }

    std::string response;
    if (parsed.status == HttpParseStatus::BadRequest) {
        response = HttpCodec::buildResponse(
            400, "Bad Request", "application/json",
            matjson::makeObject({{"error", parsed.errorMessage}}).dump(matjson::NO_INDENTATION)
        );
    } else if (parsed.status == HttpParseStatus::PayloadTooLarge) {
        response = HttpCodec::buildResponse(
            413, "Payload Too Large", "application/json",
            matjson::makeObject({{"error", parsed.errorMessage}}).dump(matjson::NO_INDENTATION)
        );
    } else if (parsed.status == HttpParseStatus::Complete) {
        response = co_await routeRequest(parsed.request);
    }

    if (!response.empty()) {
        (void) co_await stream.sendAll(response.data(), response.size());
    }
    (void) co_await stream.shutdown(arc::ShutdownMode::Both);
    co_return;
}

arc::Future<std::string> McpServer::routeRequest(HttpRequest const& req) {
    if (req.method == "OPTIONS") {
        co_return HttpCodec::buildResponse(204, "No Content", "", "");
    }

    if (req.path == "/health" && req.method == "GET") {
        co_return co_await handleHealth();
    }

    // All other endpoints require auth if auth-token is configured
    if (!checkAuth(req)) {
        co_return HttpCodec::buildResponse(
            401, "Unauthorized", "application/json",
            R"({"error":"Missing or invalid Bearer token"})",
            {{"WWW-Authenticate", "Bearer"}}
        );
    }

    if (req.path == "/mcp" || req.path == "/") {
        if (req.method == "POST") {
            co_return co_await handleMcpRpc(req);
        }
        if (req.method == "DELETE") {
            // MCP session termination
            co_return HttpCodec::buildResponse(200, "OK", "application/json", R"({"ok":true})");
        }
        if (req.method == "GET") {
            // Discovery info on GET / or GET /mcp
            auto info = matjson::makeObject({
                {"name", kServerName},
                {"version", kServerVersion},
                {"protocolVersion", kMcpProtocolVersion},
                {"transport", "streamable-http"},
                {"endpoint", "/mcp"},
                {"restEndpoints", std::vector<matjson::Value>{
                    "/health", "/api/tools", "/api/call", "/api/events"
                }},
                {"toolCount", ToolRegistry::get().toolCount()},
            });
            co_return HttpCodec::buildResponse(
                200, "OK", "application/json", info.dump(matjson::NO_INDENTATION)
            );
        }
        co_return HttpCodec::buildResponse(
            405, "Method Not Allowed", "application/json",
            R"({"error":"Use POST /mcp for MCP JSON-RPC requests"})"
        );
    }

    if (req.path == "/api/tools" && req.method == "GET") {
        auto json = ToolRegistry::get().listToolsJson();
        co_return HttpCodec::buildResponse(
            200, "OK", "application/json", json.dump(matjson::NO_INDENTATION)
        );
    }

    if (req.path == "/api/call" && req.method == "POST") {
        co_return co_await handleDirectCall(req);
    }

    if (req.path == "/api/events" && req.method == "GET") {
        auto query = HttpCodec::parseQuery(req.query);
        size_t limit = 50;
        if (auto it = query.find("limit"); it != query.end()) {
            if (auto parsed = geode::utils::numFromString<size_t>(it->second)) {
                limit = std::clamp<size_t>(*parsed, 1, 250);
            }
        }
        auto stats = ActivityLog::get().getStats();
        auto payload = matjson::makeObject({
            {"running", stats.running},
            {"port", stats.port},
            {"read_only", isReadOnly()},
            {"requests_total", stats.requestsTotal},
            {"errors_total", stats.errorsTotal},
            {"objects_placed", stats.objectsPlaced},
            {"objects_deleted", stats.objectsDeleted},
            {"scripts_run", stats.scriptsRun},
            {"events", ActivityLog::get().getRecentJson(limit)},
        });
        co_return HttpCodec::buildResponse(
            200, "OK", "application/json", payload.dump(matjson::NO_INDENTATION)
        );
    }

    co_return HttpCodec::buildResponse(
        404, "Not Found", "application/json",
        matjson::makeObject({
            {"error", fmt::format("Unknown endpoint {} {}", req.method, req.path)},
        }).dump(matjson::NO_INDENTATION)
    );
}

arc::Future<std::string> McpServer::handleHealth() {
    auto editorSnapOpt = co_await runOnMainThread([]() {
        return EditorEngine::get().getQuickStatus();
    });

    auto stats = ActivityLog::get().getStats();
    matjson::Value payload = matjson::makeObject({
        {"ok", true},
        {"server", kServerName},
        {"version", kServerVersion},
        {"protocolVersion", kMcpProtocolVersion},
        {"port", stats.port},
        {"read_only", isReadOnly()},
        {"tool_count", ToolRegistry::get().toolCount()},
        {"requests_total", stats.requestsTotal},
        {"errors_total", stats.errorsTotal},
        {"objects_placed", stats.objectsPlaced},
        {"objects_deleted", stats.objectsDeleted},
        {"scripts_run", stats.scriptsRun},
        {"editor", editorSnapOpt.value_or(matjson::makeObject({{"in_editor", false}}))},
    });
    co_return HttpCodec::buildResponse(
        200, "OK", "application/json", payload.dump(matjson::NO_INDENTATION)
    );
}

arc::Future<std::string> McpServer::handleDirectCall(HttpRequest const& req) {
    auto parsedJson = matjson::parse(req.body);
    if (!parsedJson) {
        co_return HttpCodec::buildResponse(
            400, "Bad Request", "application/json",
            matjson::makeObject({{"error", "Invalid JSON body"}}).dump(matjson::NO_INDENTATION)
        );
    }

    auto const& body = parsedJson.unwrap();
    auto toolNameOpt = body["tool"].asString();
    if (!toolNameOpt) {
        co_return HttpCodec::buildResponse(
            400, "Bad Request", "application/json",
            R"({"error":"Missing required string field 'tool'"})"
        );
    }

    std::string toolName = toolNameOpt.unwrap();
    matjson::Value arguments = body.contains("arguments") ? body["arguments"] : matjson::makeObject({});
    bool ro = isReadOnly();

    auto resOpt = co_await runOnMainThread([toolName, arguments, ro]() {
        return ToolRegistry::get().callTool(toolName, arguments, ro);
    });

    if (!resOpt) {
        co_return HttpCodec::buildResponse(
            503, "Service Unavailable", "application/json",
            R"({"error":"Main thread dispatch cancelled"})"
        );
    }

    auto const& result = *resOpt;
    co_return HttpCodec::buildResponse(
        result.isError ? 400 : 200,
        result.isError ? "Bad Request" : "OK",
        "application/json",
        result.toMcpJson().dump(matjson::NO_INDENTATION)
    );
}

arc::Future<std::string> McpServer::handleMcpRpc(HttpRequest const& req) {
    auto parsedJson = matjson::parse(req.body);
    if (!parsedJson) {
        auto err = jsonRpcError(nullptr, -32700, "Parse error: invalid JSON");
        co_return HttpCodec::buildResponse(
            400, "Bad Request", "application/json", err.dump(matjson::NO_INDENTATION)
        );
    }

    auto const& root = parsedJson.unwrap();
    std::string sessionId = req.getHeader("mcp-session-id");

    // Support JSON-RPC 2.0 batch arrays
    if (root.isArray()) {
        auto const& arr = root.asArray().unwrap();
        if (arr.empty()) {
            auto err = jsonRpcError(nullptr, -32600, "Invalid Request: empty batch");
            co_return HttpCodec::buildResponse(
                400, "Bad Request", "application/json", err.dump(matjson::NO_INDENTATION)
            );
        }

        std::vector<matjson::Value> responses;
        for (auto const& item : arr) {
            matjson::Value resp = co_await dispatchJsonRpcSingle(item, sessionId);
            if (!resp.isNull()) {
                responses.push_back(std::move(resp));
            }
        }

        std::vector<std::pair<std::string, std::string>> headers;
        if (!sessionId.empty()) {
            headers.emplace_back("Mcp-Session-Id", sessionId);
        }

        if (responses.empty()) {
            co_return HttpCodec::buildResponse(202, "Accepted", "", "", headers);
        }

        matjson::Value batchResp = responses;
        co_return HttpCodec::buildResponse(
            200, "OK", "application/json", batchResp.dump(matjson::NO_INDENTATION), headers
        );
    }

    matjson::Value resp = co_await dispatchJsonRpcSingle(root, sessionId);

    std::vector<std::pair<std::string, std::string>> headers;
    if (!sessionId.empty()) {
        headers.emplace_back("Mcp-Session-Id", sessionId);
    }

    if (resp.isNull()) {
        // Notification (no id) -> 202 Accepted per MCP Streamable HTTP spec
        co_return HttpCodec::buildResponse(202, "Accepted", "", "", headers);
    }

    co_return HttpCodec::buildResponse(
        200, "OK", "application/json", resp.dump(matjson::NO_INDENTATION), headers
    );
}

arc::Future<matjson::Value> McpServer::dispatchJsonRpcSingle(
    matjson::Value const& msg,
    std::string& sessionIdOut
) {
    if (!msg.isObject()) {
        co_return jsonRpcError(nullptr, -32600, "Invalid Request: expected JSON object");
    }

    bool hasId = msg.contains("id") && !msg["id"].isNull();
    matjson::Value id = hasId ? msg["id"] : matjson::Value(nullptr);

    auto methodRes = msg["method"].asString();
    if (!methodRes) {
        if (!hasId) {
            co_return matjson::Value(nullptr);
        }
        co_return jsonRpcError(id, -32600, "Invalid Request: missing method");
    }

    std::string method = methodRes.unwrap();
    matjson::Value params = msg.contains("params") && msg["params"].isObject()
        ? msg["params"]
        : matjson::makeObject({});

    // Handle notifications (no response required)
    if (!hasId || method.starts_with("notifications/")) {
        co_return matjson::Value(nullptr);
    }

    if (method == "initialize") {
        if (sessionIdOut.empty()) {
            sessionIdOut = generateSessionId();
        }
        std::string clientProto = params["protocolVersion"].asString().unwrapOr(kMcpProtocolVersion);
        // Echo known MCP protocol versions cleanly or default to 2025-03-26
        std::string negotiated = (clientProto == "2024-11-05" || clientProto == "2025-03-26" || clientProto == "2025-06-18")
            ? clientProto
            : std::string(kMcpProtocolVersion);

        co_return jsonRpcResult(id, matjson::makeObject({
            {"protocolVersion", negotiated},
            {"capabilities", matjson::makeObject({
                {"tools", matjson::makeObject({{"listChanged", false}})},
                {"resources", matjson::makeObject({{"subscribe", false}, {"listChanged", false}})},
                {"prompts", matjson::makeObject({{"listChanged", false}})},
            })},
            {"serverInfo", matjson::makeObject({
                {"name", kServerName},
                {"version", kServerVersion},
            })},
            {"instructions",
                "Geometry Dash 2.2 Level Editor MCP Server. Use get_editor_state to inspect the active level, "
                "place_objects / modify_objects / delete_objects for batch editing, create_trigger & create_trigger_chain "
                "for 2.2 triggers, run_lua_script for procedural geometry/art/effects, and capture_viewport for visual inspection. "
                "Read gd://docs/object-ids, gd://docs/triggers, and gd://docs/lua-api for complete references."
            },
        }));
    }

    if (method == "ping") {
        co_return jsonRpcResult(id, matjson::makeObject({}));
    }

    if (method == "tools/list") {
        co_return jsonRpcResult(id, ToolRegistry::get().listToolsJson());
    }

    if (method == "tools/call") {
        auto nameRes = params["name"].asString();
        if (!nameRes) {
            co_return jsonRpcError(id, -32602, "Invalid params: missing tool 'name'");
        }
        std::string toolName = nameRes.unwrap();
        matjson::Value arguments = params.contains("arguments") && params["arguments"].isObject()
            ? params["arguments"]
            : matjson::makeObject({});

        if (!ToolRegistry::get().hasTool(toolName)) {
            co_return jsonRpcError(id, -32602, fmt::format("Unknown tool '{}'", toolName));
        }

        bool ro = isReadOnly();
        auto resOpt = co_await runOnMainThread([toolName, arguments, ro]() {
            return ToolRegistry::get().callTool(toolName, arguments, ro);
        });

        if (!resOpt) {
            co_return jsonRpcError(id, -32603, "Internal error: main-thread execution cancelled");
        }

        co_return jsonRpcResult(id, resOpt->toMcpJson());
    }

    if (method == "resources/list") {
        co_return jsonRpcResult(id, ToolRegistry::get().listResourcesJson());
    }

    if (method == "resources/read") {
        auto uriRes = params["uri"].asString();
        if (!uriRes) {
            co_return jsonRpcError(id, -32602, "Invalid params: missing resource 'uri'");
        }
        std::string uri = uriRes.unwrap();
        auto contentOpt = co_await runOnMainThread([uri]() {
            return ToolRegistry::get().readResource(uri);
        });

        if (!contentOpt || !contentOpt->has_value()) {
            co_return jsonRpcError(id, -32002, fmt::format("Resource not found: {}", uri));
        }

        co_return jsonRpcResult(id, matjson::makeObject({
            {"contents", std::vector<matjson::Value>{contentOpt->value()}},
        }));
    }

    if (method == "prompts/list") {
        co_return jsonRpcResult(id, ToolRegistry::get().listPromptsJson());
    }

    if (method == "prompts/get") {
        auto nameRes = params["name"].asString();
        if (!nameRes) {
            co_return jsonRpcError(id, -32602, "Invalid params: missing prompt 'name'");
        }
        std::string promptName = nameRes.unwrap();
        matjson::Value pArgs = params.contains("arguments") && params["arguments"].isObject()
            ? params["arguments"]
            : matjson::makeObject({});

        auto promptOpt = ToolRegistry::get().getPrompt(promptName, pArgs);
        if (!promptOpt) {
            co_return jsonRpcError(id, -32602, fmt::format("Unknown prompt '{}'", promptName));
        }

        co_return jsonRpcResult(id, *promptOpt);
    }

    co_return jsonRpcError(id, -32601, fmt::format("Method not found: {}", method));
}

} // namespace editor_mcp
