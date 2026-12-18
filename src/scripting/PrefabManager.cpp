#include "PrefabManager.hpp"

#include <Geode/Geode.hpp>
#include <asp/fs/fs.hpp>
#include <fmt/format.h>

using namespace geode::prelude;

namespace editor_mcp {

PrefabManager& PrefabManager::get() {
    static PrefabManager instance;
    return instance;
}

std::string PrefabManager::sanitizeName(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        } else if (c == ' ' || c == '.') {
            if (!out.empty() && out.back() != '_') out.push_back('_');
        }
    }
    if (out.size() > 80) out.resize(80);
    return out;
}

asp::fs::Path PrefabManager::getPrefabsDir() const {
    auto dir = Mod::get()->getConfigDir() / "prefabs";
    (void) geode::utils::file::createDirectoryAll(dir);
    return dir;
}

asp::fs::Path PrefabManager::getScriptsDir() const {
    auto dir = Mod::get()->getConfigDir() / "scripts";
    (void) geode::utils::file::createDirectoryAll(dir);
    return dir;
}

bool PrefabManager::savePrefab(PrefabData const& prefab, std::string& errorOut) {
    std::string safe = sanitizeName(prefab.name);
    if (safe.empty()) {
        errorOut = "Invalid prefab name";
        return false;
    }

    std::vector<matjson::Value> objs, grps, cols;
    objs.reserve(prefab.objects.size());
    for (auto const& o : prefab.objects) objs.push_back(o);
    for (int g : prefab.usedGroups) grps.push_back(g);
    for (int c : prefab.usedColors) cols.push_back(c);

    matjson::Value json = matjson::makeObject({
        {"name", safe},
        {"description", prefab.description},
        {"anchor_x", prefab.anchorX},
        {"anchor_y", prefab.anchorY},
        {"object_count", prefab.objects.size()},
        {"used_groups", std::move(grps)},
        {"used_colors", std::move(cols)},
        {"objects", std::move(objs)},
    });

    auto path = getPrefabsDir() / (safe + ".json");
    auto res = geode::utils::file::writeStringSafe(path, json.dump(2));
    if (!res) {
        errorOut = fmt::format("Failed to save prefab '{}': {}", safe, res.unwrapErr());
        return false;
    }
    return true;
}

std::optional<PrefabData> PrefabManager::loadPrefab(std::string const& name, std::string& errorOut) const {
    std::string safe = sanitizeName(name);
    if (safe.empty()) {
        errorOut = "Invalid prefab name";
        return std::nullopt;
    }

    auto path = getPrefabsDir() / (safe + ".json");
    auto res = geode::utils::file::readJson(path);
    if (!res) {
        errorOut = fmt::format("Prefab '{}' not found: {}", safe, res.unwrapErr());
        return std::nullopt;
    }

    auto const& j = res.unwrap();
    PrefabData p;
    p.name = j["name"].asString().unwrapOr(safe);
    p.description = j["description"].asString().unwrapOr("");
    p.anchorX = j["anchor_x"].asDouble().unwrapOr(0.0);
    p.anchorY = j["anchor_y"].asDouble().unwrapOr(0.0);

    if (j.contains("objects") && j["objects"].isArray()) {
        for (auto const& v : j["objects"].asArray().unwrap()) {
            if (auto s = v.asString()) p.objects.push_back(s.unwrap());
        }
    }
    if (j.contains("used_groups") && j["used_groups"].isArray()) {
        for (auto const& v : j["used_groups"].asArray().unwrap()) {
            if (auto i = v.asInt()) p.usedGroups.push_back(static_cast<int>(i.unwrap()));
        }
    }
    if (j.contains("used_colors") && j["used_colors"].isArray()) {
        for (auto const& v : j["used_colors"].asArray().unwrap()) {
            if (auto i = v.asInt()) p.usedColors.push_back(static_cast<int>(i.unwrap()));
        }
    }
    return p;
}

std::vector<matjson::Value> PrefabManager::listPrefabs() const {
    std::vector<matjson::Value> out;
    auto entriesRes = geode::utils::file::readDirectory(getPrefabsDir(), false);
    if (!entriesRes) return out;

    for (auto const& p : entriesRes.unwrap()) {
        auto ext = p.extension().value_or("");
        if (ext != "json" && ext != ".json") continue;
        auto jRes = geode::utils::file::readJson(p);
        if (!jRes) continue;
        auto const& j = jRes.unwrap();
        out.push_back(matjson::makeObject({
            {"name", j["name"].asString().unwrapOr(std::string(p.stem().value_or("")))},
            {"description", j["description"].asString().unwrapOr("")},
            {"object_count", j["object_count"].asInt().unwrapOr(0)},
            {"anchor_x", j["anchor_x"].asDouble().unwrapOr(0.0)},
            {"anchor_y", j["anchor_y"].asDouble().unwrapOr(0.0)},
        }));
    }
    return out;
}

bool PrefabManager::deletePrefab(std::string const& name, std::string& errorOut) {
    std::string safe = sanitizeName(name);
    if (safe.empty()) {
        errorOut = "Invalid prefab name";
        return false;
    }
    auto path = getPrefabsDir() / (safe + ".json");
    auto res = asp::fs::removeFile(path);
    if (!res) {
        errorOut = fmt::format("Failed to delete prefab '{}'", safe);
        return false;
    }
    return true;
}

bool PrefabManager::saveScript(std::string const& name, std::string const& code, std::string& errorOut) {
    std::string safe = sanitizeName(name);
    if (safe.empty()) {
        errorOut = "Invalid script name";
        return false;
    }
    auto path = getScriptsDir() / (safe + ".lua");
    auto res = geode::utils::file::writeStringSafe(path, code);
    if (!res) {
        errorOut = fmt::format("Failed to save script '{}': {}", safe, res.unwrapErr());
        return false;
    }
    return true;
}

std::optional<std::string> PrefabManager::loadScript(std::string const& name, std::string& errorOut) const {
    std::string safe = sanitizeName(name);
    if (safe.empty()) {
        errorOut = "Invalid script name";
        return std::nullopt;
    }
    auto path = getScriptsDir() / (safe + ".lua");
    auto res = geode::utils::file::readString(path);
    if (!res) {
        errorOut = fmt::format("Script '{}' not found: {}", safe, res.unwrapErr());
        return std::nullopt;
    }
    return res.unwrap();
}

std::vector<matjson::Value> PrefabManager::listScripts() const {
    std::vector<matjson::Value> out;
    auto entriesRes = geode::utils::file::readDirectory(getScriptsDir(), false);
    if (!entriesRes) return out;

    for (auto const& p : entriesRes.unwrap()) {
        auto ext = p.extension().value_or("");
        if (ext != "lua" && ext != ".lua") continue;
        auto contentRes = geode::utils::file::readString(p);
        size_t bytes = contentRes ? contentRes.unwrap().size() : 0;
        out.push_back(matjson::makeObject({
            {"name", std::string(p.stem().value_or(""))},
            {"bytes", bytes},
            {"path", p.string()},
        }));
    }
    return out;
}

bool PrefabManager::deleteScript(std::string const& name, std::string& errorOut) {
    std::string safe = sanitizeName(name);
    if (safe.empty()) {
        errorOut = "Invalid script name";
        return false;
    }
    auto path = getScriptsDir() / (safe + ".lua");
    auto res = asp::fs::removeFile(path);
    if (!res) {
        errorOut = fmt::format("Failed to delete script '{}'", safe);
        return false;
    }
    return true;
}

void PrefabManager::ensureDefaultScriptsInstalled() {
    auto existing = listScripts();
    if (!existing.empty()) return;

    std::string err;
    saveScript("demo_neon_arch", R"LUA(-- Procedural Neon Archway Generator
-- Configurable via PARAMS: start_x, base_y, radius, count
local cx = (PARAMS and PARAMS.start_x) or 450
local cy = (PARAMS and PARAMS.base_y) or 150
local radius = (PARAMS and PARAMS.radius) or 150
local count = (PARAMS and PARAMS.count) or 28

local glowCh = gd.alloc_color(1)
local coreCh = gd.alloc_color(1)
local archGrp = gd.alloc_group(1, "neon_arch")

gd.set_color(glowCh, {r = 40, g = 220, b = 255, opacity = 0.75, blending = true})
gd.set_color(coreCh, {r = 255, g = 255, b = 255, opacity = 1.0, blending = false})

local pts = geom.arc(cx, cy, radius, 180, 0, count)
for i, p in ipairs(pts) do
    gd.place({
        id = 211, x = p.x, y = p.y, rot = p.rot,
        scale_x = 0.65, scale_y = 0.35,
        color1 = coreCh, z_layer = "B1", z_order = 2,
        groups = {archGrp}, dont_fade = true, dont_enter = true
    })
    gd.place({
        id = 503, x = p.x, y = p.y, scale = 1.35,
        color1 = glowCh, z_layer = "B2", z_order = 1,
        groups = {archGrp}, no_glow = true, dont_fade = true, dont_enter = true
    })
end

print(string.format("Built neon arch at (%.0f, %.0f) in group %d", cx, cy, archGrp))
return {group = archGrp, glow_channel = glowCh, objects = #pts * 2}
)LUA", err);

    saveScript("demo_wave_corridor", R"LUA(-- Procedural Wave Corridor with Pulsing Walls
local startX = (PARAMS and PARAMS.start_x) or 360
local length = (PARAMS and PARAMS.length) or 1800
local step = 30
local count = math.floor(length / step)

local wallColor = gd.alloc_color(1)
local glowColor = gd.alloc_color(1)
local corridorGrp = gd.alloc_group(1, "wave_corridor")

gd.set_color(wallColor, {r = 22, g = 28, b = 52, opacity = 1.0, blending = false})
gd.set_color(glowColor, {r = 255, g = 60, b = 180, opacity = 0.8, blending = true})

-- Place Wave Portal at entry
gd.place({id = 660, x = startX - 60, y = 165, z_layer = "T1"})

local path = geom.wave(startX, startX + length, 180, 75, 2.5, count, 0)
local halfGap = 68

for i, p in ipairs(path) do
    local topY = p.y + halfGap
    local botY = p.y - halfGap
    -- Solid floor/ceiling slopes & blocks
    gd.place({id = 211, x = p.x, y = topY + 15, color1 = wallColor, groups = {corridorGrp}})
    gd.place({id = 211, x = p.x, y = botY - 15, color1 = wallColor, groups = {corridorGrp}})
    -- Neon edge accents
    gd.place({id = 507, x = p.x, y = topY, rot = 180, color1 = glowColor, z_order = 5, groups = {corridorGrp}})
    gd.place({id = 507, x = p.x, y = botY, rot = 0, color1 = glowColor, z_order = 5, groups = {corridorGrp}})
end

print("Generated wave corridor with " .. tostring(#path) .. " segments in group " .. tostring(corridorGrp))
return {group = corridorGrp, segments = #path}
)LUA", err);
}

} // namespace editor_mcp
