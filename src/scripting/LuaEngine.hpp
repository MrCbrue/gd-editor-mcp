#pragma once

#include <cstdint>
#include <matjson.hpp>
#include <optional>
#include <string>
#include <vector>

namespace editor_mcp {

/// Abstract backend connecting the pure Lua 5.4 engine to Geometry Dash (or a test mock).
class ILuaEditorBackend {
public:
    virtual ~ILuaEditorBackend() = default;

    virtual std::vector<uint64_t> commitBatchRaw(
        std::vector<std::string> const& rawObjects,
        std::string& errorOut
    ) = 0;

    virtual matjson::Value queryObjects(matjson::Value const& filter) = 0;
    virtual bool modifyObject(uint64_t handle, matjson::Value const& patch, std::string& errorOut) = 0;
    virtual size_t deleteObjects(std::vector<uint64_t> const& handles, std::string& errorOut) = 0;

    virtual std::vector<int> allocateIds(
        std::string const& idType,
        int count,
        std::string const& namePrefix,
        std::string& errorOut
    ) = 0;

    virtual bool setColorChannel(int channelId, matjson::Value const& spec, std::string& errorOut) = 0;
    virtual bool setLevelSettings(matjson::Value const& spec, std::string& errorOut) = 0;

    virtual double timeToX(double seconds) = 0;
    virtual double xToTime(double x) = 0;
    virtual matjson::Value getEditorState() = 0;
    virtual bool setCamera(double x, double y, std::optional<double> zoom) = 0;
    virtual bool selectHandles(std::vector<uint64_t> const& handles) = 0;

    virtual std::vector<std::string> listPrefabs() = 0;
    virtual std::vector<std::string> buildPrefabStampRaw(
        std::string const& prefabName,
        matjson::Value const& opts,
        std::string& errorOut
    ) = 0;
};

struct LuaExecutionOptions {
    int maxInstructions = 5000000;
    int maxObjects = 15000;
    bool dryRun = false;
    matjson::Value params = matjson::makeObject({});
};

struct LuaExecutionResult {
    bool ok = false;
    std::string error;
    std::string stdoutText;
    matjson::Value returnValue;
    size_t objectsPlaced = 0;
    size_t objectsModified = 0;
    size_t objectsDeleted = 0;
    std::vector<uint64_t> createdHandles;
    std::vector<std::string> dryRunObjects;
    double durationMs = 0.0;
    uint64_t instructionsExecuted = 0;
};

class LuaEngine {
public:
    static LuaExecutionResult execute(
        std::string const& code,
        ILuaEditorBackend& backend,
        LuaExecutionOptions const& options = {}
    );
};

} // namespace editor_mcp
