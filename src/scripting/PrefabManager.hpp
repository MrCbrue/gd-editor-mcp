#pragma once

#include <asp/fs/Path.hpp>
#include <matjson.hpp>
#include <optional>
#include <string>
#include <vector>

namespace editor_mcp {

struct PrefabData {
    std::string name;
    std::string description;
    double anchorX = 0.0;
    double anchorY = 0.0;
    std::vector<std::string> objects;
    std::vector<int> usedGroups;
    std::vector<int> usedColors;
};

class PrefabManager {
public:
    static PrefabManager& get();

    static std::string sanitizeName(std::string_view raw);

    // Prefab CRUD (stored in Mod::get()->getConfigDir() / "prefabs")
    asp::fs::Path getPrefabsDir() const;
    bool savePrefab(PrefabData const& prefab, std::string& errorOut);
    std::optional<PrefabData> loadPrefab(std::string const& name, std::string& errorOut) const;
    std::vector<matjson::Value> listPrefabs() const;
    bool deletePrefab(std::string const& name, std::string& errorOut);

    // Saved Lua Script CRUD (stored in Mod::get()->getConfigDir() / "scripts")
    asp::fs::Path getScriptsDir() const;
    bool saveScript(std::string const& name, std::string const& code, std::string& errorOut);
    std::optional<std::string> loadScript(std::string const& name, std::string& errorOut) const;
    std::vector<matjson::Value> listScripts() const;
    bool deleteScript(std::string const& name, std::string& errorOut);

    /// Copies bundled showcase scripts into the user's scripts directory if empty/missing.
    void ensureDefaultScriptsInstalled();

private:
    PrefabManager() = default;
};

} // namespace editor_mcp
