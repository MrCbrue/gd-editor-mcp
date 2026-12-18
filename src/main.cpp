#include "core/ActivityLog.hpp"
#include "editor/EditorEngine.hpp"
#include "scripting/PrefabManager.hpp"
#include "server/McpServer.hpp"
#include "ui/McpControlPopup.hpp"

#include <Geode/Geode.hpp>
#include <Geode/loader/GameEvent.hpp>
#include <Geode/loader/SettingV3.hpp>

using namespace geode::prelude;

$on_mod(Loaded) {
    auto* mod = Mod::get();

    // Register all 42 MCP tools, 7 resources, and 3 prompts
    editor_mcp::EditorEngine::get().registerAllToolsAndResources();

    // Install starter procedural Lua scripts into config/scripts if empty
    editor_mcp::PrefabManager::get().ensureDefaultScriptsInstalled();

    // Apply initial settings
    auto& server = editor_mcp::McpServer::get();
    server.setAuthToken(mod->getSettingValue<std::string>("auth-token"));
    server.setReadOnly(mod->getSettingValue<bool>("read-only"));

    bool enabled = mod->getSettingValue<bool>("server-enabled");
    int port = static_cast<int>(mod->getSettingValue<int64_t>("server-port"));
    if (enabled) {
        server.start(port);
    }

    // Live-react to settings changes without restarting GD
    listenForSettingChanges<bool>("server-enabled", [](bool value) {
        auto& srv = editor_mcp::McpServer::get();
        if (value) {
            int p = static_cast<int>(Mod::get()->getSettingValue<int64_t>("server-port"));
            srv.start(p);
        } else {
            srv.stop();
        }
    });

    listenForSettingChanges<int64_t>("server-port", [](int64_t newPort) {
        if (Mod::get()->getSettingValue<bool>("server-enabled")) {
            editor_mcp::McpServer::get().restart(static_cast<int>(newPort));
        }
    });

    listenForSettingChanges<std::string>("auth-token", [](std::string token) {
        editor_mcp::McpServer::get().setAuthToken(std::move(token));
    });

    listenForSettingChanges<bool>("read-only", [](bool ro) {
        editor_mcp::McpServer::get().setReadOnly(ro);
    });

    // Global/Editor keybind (default Ctrl+Shift+M) to open the MCP Control Panel
    listenForKeybindSettingPresses("open-panel-keybind", [](Keybind const&, bool down, bool repeat, double) {
        if (!down || repeat) return;
        auto* scene = CCDirector::sharedDirector()->getRunningScene();
        if (!scene) return;
        if (auto* existing = scene->getChildByIDRecursive("mcp-control-popup"_spr)) {
            if (auto* popup = typeinfo_cast<editor_mcp::McpControlPopup*>(existing)) {
                popup->onClose(nullptr);
            }
            return;
        }
        if (auto* popup = editor_mcp::McpControlPopup::create()) {
            popup->show();
        }
    });

    log::info(
        "[EditorMCP] Loaded v1.0.0 ({} MCP tools ready on 127.0.0.1:{})",
        editor_mcp::ToolRegistry::get().toolCount(),
        port
    );
}

$on_game(Exiting) {
    editor_mcp::McpServer::get().stop();
}
