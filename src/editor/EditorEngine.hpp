#pragma once

#include "../server/ToolRegistry.hpp"

#include <Geode/Geode.hpp>
#include <cstdint>
#include <matjson.hpp>
#include <string>
#include <vector>

namespace editor_mcp {

/// Core Geometry Dash Editor API implementation (always invoked on GD's main thread).
class EditorEngine {
public:
    static EditorEngine& get();

    /// Registers all Editor, Trigger, Color, Settings, Vision, Lua, and Prefab tools + live resources.
    void registerAllToolsAndResources();

    /// Fast lightweight status snapshot for /health and HUD.
    matjson::Value getQuickStatus();

    // Shared editor primitives also invoked directly by LuaEngine and PrefabManager:
    ToolResult placeRawObjectString(std::string const& batchStr, bool selectCreated = false);
    ToolResult placeObjects(matjson::Value const& args);
    ToolResult modifyObjects(matjson::Value const& args);
    ToolResult deleteObjects(matjson::Value const& args);
    ToolResult duplicateObjects(matjson::Value const& args);
    ToolResult transformObjects(matjson::Value const& args);

    ToolResult queryObjects(matjson::Value const& args);
    ToolResult getObjectDetails(matjson::Value const& args);
    ToolResult selectObjects(matjson::Value const& args);
    ToolResult searchObjectCatalog(matjson::Value const& args);

    ToolResult createTrigger(matjson::Value const& args);
    ToolResult createTriggerChain(matjson::Value const& args);
    ToolResult timePositionConvert(matjson::Value const& args);

    ToolResult allocateIds(matjson::Value const& args);
    ToolResult listUsedIds(matjson::Value const& args);
    ToolResult getColorChannels(matjson::Value const& args);
    ToolResult setColorChannel(matjson::Value const& args);
    ToolResult getLevelSettings(matjson::Value const& args);
    ToolResult setLevelSettings(matjson::Value const& args);
    ToolResult setEditorLayer(matjson::Value const& args);

    ToolResult getEditorState(matjson::Value const& args);
    ToolResult listLocalLevels(matjson::Value const& args);
    ToolResult createAndOpenLevel(matjson::Value const& args);
    ToolResult openLocalLevel(matjson::Value const& args);
    ToolResult saveLevel(matjson::Value const& args);
    ToolResult exportLevelString(matjson::Value const& args);
    ToolResult importLevelString(matjson::Value const& args);
    ToolResult undoAction(matjson::Value const& args);
    ToolResult redoAction(matjson::Value const& args);
    ToolResult playtestControl(matjson::Value const& args);

    ToolResult setEditorCamera(matjson::Value const& args);
    ToolResult captureViewport(matjson::Value const& args);
    ToolResult analyzeLevel(matjson::Value const& args);
    ToolResult inspectGridAscii(matjson::Value const& args);

    // Lua & Prefab tool bridges
    ToolResult runLuaScript(matjson::Value const& args);
    ToolResult saveScript(matjson::Value const& args);
    ToolResult listScripts(matjson::Value const& args);
    ToolResult getScript(matjson::Value const& args);
    ToolResult deleteScript(matjson::Value const& args);

    ToolResult savePrefab(matjson::Value const& args);
    ToolResult stampPrefab(matjson::Value const& args);
    ToolResult listPrefabs(matjson::Value const& args);
    ToolResult deletePrefab(matjson::Value const& args);

    // Helpers used by LuaEngine backend
    int getMaxBatchObjects() const;
    bool getAutoUndo() const;
    int getScriptInstructionBudget() const;

    static matjson::Value serializeGameObjectBrief(uint64_t handle, GameObject* obj);

private:
    EditorEngine() = default;

    LevelEditorLayer* requireEditor(std::string& errOut);
    void refreshEditorUi(LevelEditorLayer* editor);
    std::vector<uint64_t> resolveTargetHandles(LevelEditorLayer* editor, matjson::Value const& args);
};

} // namespace editor_mcp
