#include "EditorEngine.hpp"

#include "../core/ActivityLog.hpp"
#include "../scripting/LuaEngine.hpp"
#include "../scripting/PrefabManager.hpp"
#include "GDObjectCodec.hpp"
#include "ObjectRegistry.hpp"
#include "PngEncoder.hpp"

#include <Geode/Geode.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fmt/format.h>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <unordered_map>
#include <unordered_set>

using namespace geode::prelude;

namespace editor_mcp {

namespace {

std::optional<double> optDouble(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto d = v.asDouble()) return d.unwrap();
    if (auto i = v.asInt()) return static_cast<double>(i.unwrap());
    return std::nullopt;
}

std::optional<int> optInt(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto i = v.asInt()) return static_cast<int>(i.unwrap());
    if (auto d = v.asDouble()) return static_cast<int>(std::llround(d.unwrap()));
    return std::nullopt;
}

std::optional<bool> optBool(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto b = v.asBool()) return b.unwrap();
    if (auto i = v.asInt()) return i.unwrap() != 0;
    return std::nullopt;
}

std::optional<std::string> optString(matjson::Value const& obj, std::string_view key) {
    if (!obj.isObject() || !obj.contains(key)) return std::nullopt;
    auto const& v = obj[key];
    if (auto s = v.asString()) return s.unwrap();
    return std::nullopt;
}

std::vector<uint64_t> extractHandleList(matjson::Value const& obj, std::string_view key) {
    std::vector<uint64_t> out;
    if (!obj.isObject() || !obj.contains(key) || !obj[key].isArray()) return out;
    for (auto const& item : obj[key].asArray().unwrap()) {
        if (auto u = item.asUInt()) {
            out.push_back(u.unwrap());
        } else if (auto i = item.asInt()) {
            if (i.unwrap() > 0) out.push_back(static_cast<uint64_t>(i.unwrap()));
        }
    }
    return out;
}

std::vector<int> getGroupsOfObject(GameObject* obj) {
    std::vector<int> out;
    if (!obj || !obj->m_groups || obj->m_groupCount <= 0) return out;
    int count = std::min<int>(obj->m_groupCount, 10);
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        int g = (*obj->m_groups)[static_cast<size_t>(i)];
        if (g > 0) out.push_back(g);
    }
    return out;
}

bool objectHasGroup(GameObject* obj, int groupId) {
    if (!obj || !obj->m_groups || obj->m_groupCount <= 0) return false;
    int count = std::min<int>(obj->m_groupCount, 10);
    for (int i = 0; i < count; ++i) {
        if ((*obj->m_groups)[static_cast<size_t>(i)] == groupId) return true;
    }
    return false;
}

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

int speedNameToEnumInt(std::string_view name) {
    if (auto n = GDObjectCodec::parseInt(name)) return std::clamp(*n, 0, 4);
    std::string low = toLowerAscii(name);
    if (low == "slow" || low == "0.5x") return static_cast<int>(Speed::Slow);
    if (low == "fast" || low == "2x") return static_cast<int>(Speed::Fast);
    if (low == "faster" || low == "3x") return static_cast<int>(Speed::Faster);
    if (low == "fastest" || low == "4x") return static_cast<int>(Speed::Fastest);
    return static_cast<int>(Speed::Normal);
}

std::string speedEnumToName(Speed s) {
    switch (s) {
        case Speed::Slow: return "slow";
        case Speed::Normal: return "normal";
        case Speed::Fast: return "fast";
        case Speed::Faster: return "faster";
        case Speed::Fastest: return "fastest";
        default: return "normal";
    }
}

int gamemodeNameToInt(std::string_view name) {
    if (auto n = GDObjectCodec::parseInt(name)) return std::clamp(*n, 0, 7);
    std::string low = toLowerAscii(name);
    if (low == "cube") return 0;
    if (low == "ship") return 1;
    if (low == "ball") return 2;
    if (low == "ufo") return 3;
    if (low == "wave") return 4;
    if (low == "robot") return 5;
    if (low == "spider") return 6;
    if (low == "swing") return 7;
    return 0;
}

std::string gamemodeIntToName(int mode) {
    switch (mode) {
        case 0: return "cube";
        case 1: return "ship";
        case 2: return "ball";
        case 3: return "ufo";
        case 4: return "wave";
        case 5: return "robot";
        case 6: return "spider";
        case 7: return "swing";
        default: return std::to_string(mode);
    }
}

struct CatalogEntry {
    int id;
    char const* name;
    char const* category;
};

static constexpr CatalogEntry kCuratedCatalog[] = {
    {1, "Basic Grid Block", "blocks"},
    {2, "Brick Block", "blocks"},
    {3, "Grid Block Top Line", "blocks"},
    {4, "Grid Block Corner", "blocks"},
    {5, "Grid Block Solid Fill", "blocks"},
    {6, "Grid Block 3-Sided", "blocks"},
    {7, "Grid Block 4-Sided", "blocks"},
    {211, "Solid White Colorable Block", "blocks"},
    {467, "Half Slab Grid Block", "blocks"},
    {468, "Outline Block Frame", "blocks"},
    {507, "Neon Glow Outline Line", "blocks"},
    {1751, "Bevel Solid Colorable Block", "blocks"},
    {289, "45-Degree Slope", "slopes"},
    {290, "45-Degree Grid Slope", "slopes"},
    {291, "22.5-Degree Shallow Slope", "slopes"},
    {292, "22.5-Degree Shallow Slope Top", "slopes"},
    {8, "Standard Spike", "hazards"},
    {39, "Half Spike", "hazards"},
    {103, "Small Spike", "hazards"},
    {144, "Flat Low Spike", "hazards"},
    {88, "Small Sawblade Gear", "hazards"},
    {89, "Medium Sawblade Gear", "hazards"},
    {98, "Large Sawblade Gear", "hazards"},
    {1705, "2.1 Small Sawblade", "hazards"},
    {1706, "2.1 Medium Sawblade", "hazards"},
    {1707, "2.1 Large Sawblade", "hazards"},
    {10, "Normal Gravity Portal", "portals"},
    {11, "Upside-Down Gravity Portal", "portals"},
    {12, "Cube Gamemode Portal", "portals"},
    {13, "Ship Gamemode Portal", "portals"},
    {47, "Ball Gamemode Portal", "portals"},
    {111, "UFO Gamemode Portal", "portals"},
    {660, "Wave Gamemode Portal", "portals"},
    {745, "Robot Gamemode Portal", "portals"},
    {1331, "Spider Gamemode Portal", "portals"},
    {1933, "Swing Gamemode Portal", "portals"},
    {99, "Normal Size Portal", "portals"},
    {101, "Mini Size Portal", "portals"},
    {286, "Dual Mode ON Portal", "portals"},
    {287, "Dual Mode OFF Portal", "portals"},
    {45, "Mirror ON Portal", "portals"},
    {46, "Mirror OFF Portal", "portals"},
    {200, "0.5x Slow Speed Portal", "portals"},
    {201, "1x Normal Speed Portal", "portals"},
    {202, "2x Fast Speed Portal", "portals"},
    {203, "3x Faster Speed Portal", "portals"},
    {1334, "4x Fastest Speed Portal", "portals"},
    {36, "Yellow Jump Orb", "orbs"},
    {141, "Pink Jump Orb", "orbs"},
    {1333, "Red Jump Orb", "orbs"},
    {84, "Blue Gravity Orb", "orbs"},
    {1022, "Green Jump+Gravity Orb", "orbs"},
    {1330, "Black Drop Orb", "orbs"},
    {1704, "Green Dash Orb", "orbs"},
    {1751, "Pink Gravity Dash Orb", "orbs"},
    {3004, "Spider Orb", "orbs"},
    {35, "Yellow Jump Pad", "pads"},
    {140, "Pink Jump Pad", "pads"},
    {1332, "Red Jump Pad", "pads"},
    {67, "Blue Gravity Pad", "pads"},
    {3005, "Spider Pad", "pads"},
    {503, "Circular Radial Glow", "deco"},
    {1011, "Edge Soft Glow Strip", "deco"},
    {1764, "Vector Solid Circle", "deco"},
    {1765, "Vector Solid Pixel Square", "deco"},
    {914, "Custom Text Object", "deco"},
    {1329, "User Coin", "collectibles"},
    {31, "Start Position", "special"},
    {899, "Color Trigger", "triggers"},
    {901, "Move Trigger", "triggers"},
    {1006, "Pulse Trigger", "triggers"},
    {1007, "Alpha Trigger", "triggers"},
    {1049, "Toggle Trigger", "triggers"},
    {1268, "Spawn Trigger", "triggers"},
    {1346, "Rotate Trigger", "triggers"},
    {1347, "Follow Trigger", "triggers"},
    {1520, "Shake Trigger", "triggers"},
    {1616, "Stop Trigger", "triggers"},
    {1811, "Instant Count Trigger", "triggers"},
    {1814, "Follow Player Y Trigger", "triggers"},
    {1815, "Collision Trigger", "triggers"},
    {1816, "Collision Block", "triggers"},
    {1817, "Pickup Item Trigger", "triggers"},
    {1912, "Random Trigger", "triggers"},
    {1913, "Camera Zoom Trigger", "triggers"},
    {1914, "Static Camera Trigger", "triggers"},
    {1916, "Camera Offset Trigger", "triggers"},
    {1917, "Reverse Gameplay Trigger", "triggers"},
    {1934, "Song Trigger", "triggers"},
    {2015, "Camera Rotate Trigger", "triggers"},
    {2067, "Scale Trigger", "triggers"},
    {2903, "Gradient Trigger", "triggers"},
    {2904, "Shader Trigger", "triggers"},
    {3600, "End Trigger", "triggers"},
    {3602, "SFX Trigger", "triggers"},
    {3607, "Sequence Trigger", "triggers"},
    {3608, "TimeWarp Trigger", "triggers"},
};

// Live Lua Backend connecting LuaEngine directly to EditorEngine
class GeodeLuaEditorBackend final : public ILuaEditorBackend {
public:
    std::vector<uint64_t> commitBatchRaw(
        std::vector<std::string> const& rawObjects,
        std::string& errorOut
    ) override {
        if (rawObjects.empty()) return {};
        std::string batch = GDObjectCodec::joinObjectBatch(rawObjects);
        auto res = EditorEngine::get().placeRawObjectString(batch, false);
        if (res.isError) {
            errorOut = res.summary;
            return {};
        }
        return extractHandleList(res.structured, "handles");
    }

    matjson::Value queryObjects(matjson::Value const& filter) override {
        auto res = EditorEngine::get().queryObjects(filter);
        if (res.isError) return matjson::makeObject({{"objects", std::vector<matjson::Value>{}}});
        return res.structured;
    }

    bool modifyObject(uint64_t handle, matjson::Value const& patch, std::string& errorOut) override {
        matjson::Value args = matjson::makeObject({
            {"modifications", std::vector<matjson::Value>{
                [&]() {
                    matjson::Value m = patch.isObject() ? patch : matjson::makeObject({});
                    m["handle"] = handle;
                    return m;
                }()
            }},
        });
        auto res = EditorEngine::get().modifyObjects(args);
        if (res.isError) {
            errorOut = res.summary;
            return false;
        }
        return true;
    }

    size_t deleteObjects(std::vector<uint64_t> const& handles, std::string& errorOut) override {
        std::vector<matjson::Value> arr;
        arr.reserve(handles.size());
        for (uint64_t h : handles) arr.push_back(h);
        auto res = EditorEngine::get().deleteObjects(matjson::makeObject({{"handles", arr}}));
        if (res.isError) {
            errorOut = res.summary;
            return 0;
        }
        return static_cast<size_t>(optInt(res.structured, "deleted_count").value_or(0));
    }

    std::vector<int> allocateIds(
        std::string const& idType,
        int count,
        std::string const& namePrefix,
        std::string& errorOut
    ) override {
        matjson::Value args = matjson::makeObject({
            {"type", idType},
            {"count", count},
        });
        if (!namePrefix.empty()) args["name_prefix"] = namePrefix;
        auto res = EditorEngine::get().allocateIds(args);
        if (res.isError) {
            errorOut = res.summary;
            return {};
        }
        std::vector<int> out;
        if (res.structured.contains("ids") && res.structured["ids"].isArray()) {
            for (auto const& v : res.structured["ids"].asArray().unwrap()) {
                if (auto i = v.asInt()) out.push_back(static_cast<int>(i.unwrap()));
            }
        }
        return out;
    }

    bool setColorChannel(int channelId, matjson::Value const& spec, std::string& errorOut) override {
        matjson::Value args = spec.isObject() ? spec : matjson::makeObject({});
        args["channel"] = channelId;
        auto res = EditorEngine::get().setColorChannel(args);
        if (res.isError) {
            errorOut = res.summary;
            return false;
        }
        return true;
    }

    bool setLevelSettings(matjson::Value const& spec, std::string& errorOut) override {
        auto res = EditorEngine::get().setLevelSettings(spec);
        if (res.isError) {
            errorOut = res.summary;
            return false;
        }
        return true;
    }

    double timeToX(double seconds) override {
        auto* editor = LevelEditorLayer::get();
        if (!editor) return seconds * 311.58;
        return static_cast<double>(editor->posForTime(static_cast<float>(seconds)).x);
    }

    double xToTime(double x) override {
        auto* editor = LevelEditorLayer::get();
        if (!editor) return x / 311.58;
        return static_cast<double>(editor->timeForPos(CCPoint{static_cast<float>(x), 0.f}, 0, 0, false, 0));
    }

    matjson::Value getEditorState() override {
        return EditorEngine::get().getQuickStatus();
    }

    bool setCamera(double x, double y, std::optional<double> zoom) override {
        matjson::Value args = matjson::makeObject({{"x", x}, {"y", y}});
        if (zoom) args["zoom"] = *zoom;
        return !EditorEngine::get().setEditorCamera(args).isError;
    }

    bool selectHandles(std::vector<uint64_t> const& handles) override {
        std::vector<matjson::Value> arr;
        for (uint64_t h : handles) arr.push_back(h);
        return !EditorEngine::get().selectObjects(matjson::makeObject({{"handles", arr}})).isError;
    }

    std::vector<std::string> listPrefabs() override {
        std::vector<std::string> out;
        for (auto const& item : PrefabManager::get().listPrefabs()) {
            if (auto s = item["name"].asString()) out.push_back(s.unwrap());
        }
        return out;
    }

    std::vector<std::string> buildPrefabStampRaw(
        std::string const& prefabName,
        matjson::Value const& opts,
        std::string& errorOut
    ) override {
        auto prefabOpt = PrefabManager::get().loadPrefab(prefabName, errorOut);
        if (!prefabOpt) return {};
        auto const& prefab = *prefabOpt;

        TransformRemapOptions t;
        t.pivotX = prefab.anchorX;
        t.pivotY = prefab.anchorY;
        t.offsetX = optDouble(opts, "x").value_or(0.0) - prefab.anchorX;
        t.offsetY = optDouble(opts, "y").value_or(0.0) - prefab.anchorY;
        t.rotateDeg = optDouble(opts, "rot").value_or(0.0);
        double uniformScale = optDouble(opts, "scale").value_or(1.0);
        t.scaleX = optDouble(opts, "scale_x").value_or(uniformScale);
        t.scaleY = optDouble(opts, "scale_y").value_or(uniformScale);
        t.flipX = optBool(opts, "flip_x").value_or(false);
        t.flipY = optBool(opts, "flip_y").value_or(false);
        t.groupOffset = optInt(opts, "group_offset").value_or(0);
        t.colorOffset = optInt(opts, "color_offset").value_or(0);
        t.overrideLayer = optInt(opts, "layer");
        t.addGroup = optInt(opts, "add_group");

        if (optBool(opts, "auto_remap_groups").value_or(false) && !prefab.usedGroups.empty()) {
            auto* editor = LevelEditorLayer::get();
            if (editor) {
                std::unordered_set<int> exclude;
                for (int oldG : prefab.usedGroups) {
                    int newG = editor->getNextFreeGroupID(exclude);
                    if (newG > 0) {
                        exclude.insert(newG);
                        t.explicitGroupMap[oldG] = newG;
                    }
                }
            }
        }

        std::vector<std::string> out;
        out.reserve(prefab.objects.size());
        for (auto const& raw : prefab.objects) {
            out.push_back(GDObjectCodec::transformAndRemapObject(raw, t));
        }
        return out;
    }
};

// Safely transitions into LevelEditorLayer for `level`.
// If a LevelEditorLayer or PlayLayer is currently active, creating a second LevelEditorLayer
// before the old one is destroyed causes the old destructor (~LevelEditorLayer) to run on the
// next frame and clobber GameManager::m_levelEditorLayer / m_gameLayer to nullptr, crashing
// EditorUI::updateButtons. Going through a 1-frame intermediate CCScene guarantees the old
// editor is fully destroyed before the new LevelEditorLayer initializes.
class DeferredEditorTransitionLayer final : public CCLayer {
public:
    Ref<GJGameLevel> m_level;
    bool m_triggered = false;

    static CCScene* createScene(GJGameLevel* level) {
        auto* scene = CCScene::create();
        auto* layer = new DeferredEditorTransitionLayer();
        if (layer && layer->init()) {
            layer->m_level = level;
            layer->autorelease();
            scene->addChild(layer);
        } else {
            delete layer;
        }
        return scene;
    }

    void onEnterTransitionDidFinish() override {
        CCLayer::onEnterTransitionDidFinish();
        if (m_triggered) return;
        m_triggered = true;

        Ref<GJGameLevel> lvl = m_level;
        geode::queueInMainThread([lvl]() {
            if (!lvl) return;
            if (auto* gm = GameManager::sharedState()) {
                gm->m_editorEnabled = true;
            }
            auto* editor = LevelEditorLayer::create(lvl, false);
            if (!editor) return;
            auto* editorScene = CCScene::create();
            editorScene->addChild(editor);
            CCDirector::sharedDirector()->replaceScene(editorScene);
        });
    }
};

bool openLevelInEditorSafely(GJGameLevel* level, bool& usedDeferredOut, std::string& errorOut) {
    if (!level) {
        errorOut = "Null GJGameLevel";
        return false;
    }

    auto* existingEditor = LevelEditorLayer::get();
    auto* existingPlay = PlayLayer::get();

    if (existingEditor || existingPlay) {
        if (existingEditor && existingEditor->m_playbackActive) {
            existingEditor->onStopPlaytest();
        }
        usedDeferredOut = true;
        auto* transitionScene = DeferredEditorTransitionLayer::createScene(level);
        CCDirector::sharedDirector()->replaceScene(transitionScene);
        return true;
    }

    usedDeferredOut = false;
    if (auto* gm = GameManager::sharedState()) {
        gm->m_editorEnabled = true;
    }
    auto* editor = LevelEditorLayer::create(level, false);
    if (!editor) {
        errorOut = "Failed to create LevelEditorLayer";
        return false;
    }
    auto* scene = CCScene::create();
    scene->addChild(editor);
    CCDirector::sharedDirector()->replaceScene(scene);
    return true;
}

} // namespace

EditorEngine& EditorEngine::get() {
    static EditorEngine instance;
    return instance;
}

int EditorEngine::getMaxBatchObjects() const {
    return static_cast<int>(Mod::get()->getSettingValue<int64_t>("max-batch-objects"));
}

bool EditorEngine::getAutoUndo() const {
    return Mod::get()->getSettingValue<bool>("auto-undo");
}

int EditorEngine::getScriptInstructionBudget() const {
    return static_cast<int>(Mod::get()->getSettingValue<int64_t>("script-max-instructions"));
}

LevelEditorLayer* EditorEngine::requireEditor(std::string& errOut) {
    auto* editor = LevelEditorLayer::get();
    if (!editor) {
        errOut = "Geometry Dash Level Editor is not currently open. Use list_local_levels + open_local_level or create_and_open_level first.";
        return nullptr;
    }
    ObjectRegistry::get().syncWithLayer(editor);
    return editor;
}

void EditorEngine::refreshEditorUi(LevelEditorLayer* editor) {
    if (!editor) return;
    editor->recreateGroups();
    if (editor->m_editorUI) {
        editor->m_editorUI->updateButtons();
        editor->m_editorUI->updateGroupIDLabel();
        editor->m_editorUI->updateObjectInfoLabel();
        editor->m_editorUI->updateSlider();
    }
}

matjson::Value EditorEngine::serializeGameObjectBrief(uint64_t handle, GameObject* obj) {
    if (!obj) return matjson::makeObject({});
    auto groups = getGroupsOfObject(obj);
    std::vector<matjson::Value> gArr;
    gArr.reserve(groups.size());
    for (int g : groups) gArr.push_back(g);

    matjson::Value out = matjson::makeObject({
        {"handle", handle},
        {"id", obj->m_objectID},
        {"x", obj->getPositionX()},
        {"y", obj->getPositionY()},
        {"rot", obj->getRotation()},
        {"scale_x", obj->m_scaleX},
        {"scale_y", obj->m_scaleY},
        {"flip_x", obj->m_isFlipX},
        {"flip_y", obj->m_isFlipY},
        {"layer", static_cast<int>(obj->m_editorLayer)},
        {"layer2", static_cast<int>(obj->m_editorLayer2)},
        {"z_layer", static_cast<int>(obj->m_zLayer)},
        {"z_layer_name", GDObjectCodec::zLayerIdToName(static_cast<int>(obj->m_zLayer))},
        {"z_order", obj->m_zOrder},
        {"color1", obj->m_baseColor ? obj->m_baseColor->m_colorID : 0},
        {"color2", obj->m_detailColor ? obj->m_detailColor->m_colorID : 0},
        {"groups", std::move(gArr)},
        {"is_trigger", obj->m_isTrigger},
        {"selected", obj->m_isSelected},
    });
    if (auto* textObj = typeinfo_cast<TextGameObject*>(obj)) {
        out["text"] = textObj->m_text;
    }
    return out;
}

std::vector<uint64_t> EditorEngine::resolveTargetHandles(LevelEditorLayer* editor, matjson::Value const& args) {
    if (!editor) return {};
    auto handles = extractHandleList(args, "handles");
    if (!handles.empty()) return handles;

    if (optBool(args, "use_selection").value_or(false) && editor->m_editorUI) {
        if (auto* sel = editor->m_editorUI->getSelectedObjects()) {
            for (auto* obj : CCArrayExt<GameObject*>(sel)) {
                if (obj) handles.push_back(ObjectRegistry::get().ensureHandle(obj));
            }
        }
        return handles;
    }

    if (auto group = optInt(args, "group")) {
        if (editor->m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
                if (obj && objectHasGroup(obj, *group)) {
                    handles.push_back(ObjectRegistry::get().ensureHandle(obj));
                }
            }
        }
    }
    return handles;
}

matjson::Value EditorEngine::getQuickStatus() {
    auto* editor = LevelEditorLayer::get();
    if (!editor) {
        return matjson::makeObject({
            {"in_editor", false},
        });
    }

    int objCount = editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0;
    int selCount = 0;
    if (editor->m_editorUI) {
        if (auto* sel = editor->m_editorUI->getSelectedObjects()) {
            selCount = static_cast<int>(sel->count());
        }
    }

    float zoom = editor->m_objectLayer ? editor->m_objectLayer->getScale() : 1.0f;
    CCPoint camPos = editor->m_objectLayer ? editor->m_objectLayer->getPosition() : CCPoint{0, 0};

    return matjson::makeObject({
        {"in_editor", true},
        {"level_name", editor->m_level ? editor->m_level->m_levelName : std::string("Untitled")},
        {"object_count", objCount},
        {"selected_count", selCount},
        {"current_layer", static_cast<int>(editor->m_currentLayer)},
        {"length_x", editor->getLastObjectX()},
        {"zoom", zoom},
        {"layer_pos_x", camPos.x},
        {"layer_pos_y", camPos.y},
        {"playback_active", editor->m_playbackActive},
        {"undo_count", editor->m_undoObjects ? static_cast<int>(editor->m_undoObjects->count()) : 0},
        {"redo_count", editor->m_redoObjects ? static_cast<int>(editor->m_redoObjects->count()) : 0},
    });
}

ToolResult EditorEngine::getEditorState(matjson::Value const&) {
    auto status = getQuickStatus();
    auto* editor = LevelEditorLayer::get();
    if (editor) {
        ObjectRegistry::get().syncWithLayer(editor);
        float maxX = editor->getLastObjectX();
        status["length_seconds"] = editor->timeForPos(CCPoint{maxX, 0.f}, 0, 0, false, 0);
        if (editor->m_level) {
            status["level_desc"] = editor->m_level->m_levelDesc;
            status["song_id"] = editor->m_level->m_songID;
            status["audio_track"] = editor->m_level->m_audioTrack;
            status["revision"] = editor->m_level->m_levelRev;
        }
        status["tracked_handles"] = ObjectRegistry::get().size();
    }
    return ToolResult::ok(std::move(status), editor ? "editor open" : "not in editor");
}

ToolResult EditorEngine::listLocalLevels(matjson::Value const& args) {
    auto* llm = LocalLevelManager::get();
    if (!llm || !llm->m_localLevels) {
        return ToolResult::error("LocalLevelManager is not available");
    }

    int limit = std::clamp(optInt(args, "limit").value_or(50), 1, 500);
    int offset = std::max(0, optInt(args, "offset").value_or(0));
    std::string search = toLowerAscii(optString(args, "search").value_or(""));

    std::vector<matjson::Value> levels;
    int total = static_cast<int>(llm->m_localLevels->count());
    int matched = 0;

    for (int i = 0; i < total; ++i) {
        auto* lvl = typeinfo_cast<GJGameLevel*>(llm->m_localLevels->objectAtIndex(i));
        if (!lvl) continue;

        if (!search.empty()) {
            if (toLowerAscii(lvl->m_levelName).find(search) == std::string::npos) {
                continue;
            }
        }

        if (matched >= offset && static_cast<int>(levels.size()) < limit) {
            levels.push_back(matjson::makeObject({
                {"index", i},
                {"name", lvl->m_levelName},
                {"description", lvl->m_levelDesc},
                {"object_count", lvl->m_objectCount.value()},
                {"song_id", lvl->m_songID},
                {"audio_track", lvl->m_audioTrack},
                {"length_type", lvl->m_levelLength},
                {"is_platformer", lvl->isPlatformer()},
            }));
        }
        ++matched;
    }

    return ToolResult::ok(matjson::makeObject({
        {"total_local_levels", total},
        {"matched", matched},
        {"levels", std::move(levels)},
    }), fmt::format("{} local levels", matched));
}

ToolResult EditorEngine::createAndOpenLevel(matjson::Value const& args) {
    auto* glm = GameLevelManager::sharedState();
    if (!glm) {
        return ToolResult::error("GameLevelManager is unavailable");
    }

    auto* level = glm->createNewLevel();
    if (!level) {
        return ToolResult::error("Failed to create new local level");
    }

    if (auto name = optString(args, "name"); name && !name->empty()) {
        level->m_levelName = *name;
    }
    if (auto desc = optString(args, "description")) {
        level->m_levelDesc = *desc;
    }
    if (auto audioTrack = optInt(args, "audio_track")) {
        level->m_audioTrack = *audioTrack;
    }
    if (auto songId = optInt(args, "song_id")) {
        level->m_songID = *songId;
    }

    bool deferred = false;
    std::string openErr;
    if (!openLevelInEditorSafely(level, deferred, openErr)) {
        return ToolResult::error(openErr);
    }

    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"level_name", level->m_levelName},
        {"audio_track", level->m_audioTrack},
        {"song_id", level->m_songID},
        {"deferred_transition", deferred},
    }), fmt::format("created '{}'", level->m_levelName));
}

ToolResult EditorEngine::openLocalLevel(matjson::Value const& args) {
    auto* llm = LocalLevelManager::get();
    if (!llm || !llm->m_localLevels) {
        return ToolResult::error("LocalLevelManager is unavailable");
    }

    GJGameLevel* target = nullptr;
    int total = static_cast<int>(llm->m_localLevels->count());

    if (auto idx = optInt(args, "index")) {
        if (*idx < 0 || *idx >= total) {
            return ToolResult::error(fmt::format("Level index {} out of range (0..{})", *idx, total - 1));
        }
        target = typeinfo_cast<GJGameLevel*>(llm->m_localLevels->objectAtIndex(*idx));
    } else if (auto name = optString(args, "name")) {
        std::string lowTarget = toLowerAscii(*name);
        for (int i = 0; i < total; ++i) {
            auto* lvl = typeinfo_cast<GJGameLevel*>(llm->m_localLevels->objectAtIndex(i));
            if (lvl && toLowerAscii(lvl->m_levelName) == lowTarget) {
                target = lvl;
                break;
            }
        }
    } else {
        return ToolResult::error("Specify either 'index' or 'name' to open a local level");
    }

    if (!target) {
        return ToolResult::error("Requested local level not found");
    }

    bool deferred = false;
    std::string openErr;
    if (!openLevelInEditorSafely(target, deferred, openErr)) {
        return ToolResult::error(openErr);
    }

    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"level_name", target->m_levelName},
        {"object_count", target->m_objectCount.value()},
        {"deferred_transition", deferred},
    }), fmt::format("opened '{}'", target->m_levelName));
}

ToolResult EditorEngine::saveLevel(matjson::Value const&) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    bool ok = editor->saveLevel();
    return ToolResult::ok(matjson::makeObject({
        {"ok", ok},
        {"level_name", editor->m_level ? editor->m_level->m_levelName : std::string("")},
        {"object_count", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
    }), ok ? "saved level" : "save returned false");
}

ToolResult EditorEngine::exportLevelString(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    std::string levelStr = editor->getLevelString();
    bool objectsOnly = optBool(args, "objects_only").value_or(false);
    if (objectsOnly) {
        auto firstSemi = levelStr.find(';');
        if (firstSemi != std::string::npos) {
            levelStr = levelStr.substr(firstSemi + 1);
        }
    }

    int maxChars = optInt(args, "max_chars").value_or(0);
    bool truncated = false;
    if (maxChars > 0 && static_cast<int>(levelStr.size()) > maxChars) {
        levelStr.resize(static_cast<size_t>(maxChars));
        truncated = true;
    }

    return ToolResult::ok(matjson::makeObject({
        {"level_string", levelStr},
        {"byte_length", levelStr.size()},
        {"truncated", truncated},
        {"object_count", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
    }), fmt::format("exported {} bytes", levelStr.size()));
}

ToolResult EditorEngine::importLevelString(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto objStrOpt = optString(args, "objects_string");
    if (!objStrOpt || objStrOpt->empty()) {
        return ToolResult::error("Missing non-empty 'objects_string'");
    }

    std::string payload = *objStrOpt;
    // Strip level settings header if caller passed a full level string starting with kS38 / kA...
    if (payload.starts_with("kS") || payload.starts_with("kA")) {
        auto semi = payload.find(';');
        if (semi != std::string::npos) {
            payload = payload.substr(semi + 1);
        }
    }

    if (optBool(args, "clear_existing").value_or(false) && editor->m_objects) {
        std::vector<GameObject*> toRemove;
        for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (obj) toRemove.push_back(obj);
        }
        bool noUndo = !getAutoUndo();
        for (auto* obj : toRemove) {
            editor->removeObject(obj, noUndo);
        }
        ActivityLog::get().addObjectsDeleted(toRemove.size());
    }

    return placeRawObjectString(payload, optBool(args, "select").value_or(false));
}

ToolResult EditorEngine::undoAction(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    int steps = std::clamp(optInt(args, "steps").value_or(1), 1, 50);
    int performed = 0;
    for (int i = 0; i < steps; ++i) {
        if (!editor->m_undoObjects || editor->m_undoObjects->count() == 0) break;
        if (editor->m_editorUI) {
            editor->m_editorUI->undoLastAction(nullptr);
        } else {
            editor->undoLastAction();
        }
        ++performed;
    }
    ObjectRegistry::get().syncWithLayer(editor);
    refreshEditorUi(editor);

    return ToolResult::ok(matjson::makeObject({
        {"undone_steps", performed},
        {"remaining_undo", editor->m_undoObjects ? static_cast<int>(editor->m_undoObjects->count()) : 0},
        {"object_count", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
    }), fmt::format("undid {} step(s)", performed));
}

ToolResult EditorEngine::redoAction(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    int steps = std::clamp(optInt(args, "steps").value_or(1), 1, 50);
    int performed = 0;
    for (int i = 0; i < steps; ++i) {
        if (!editor->m_redoObjects || editor->m_redoObjects->count() == 0) break;
        if (editor->m_editorUI) {
            editor->m_editorUI->redoLastAction(nullptr);
        } else {
            editor->redoLastAction();
        }
        ++performed;
    }
    ObjectRegistry::get().syncWithLayer(editor);
    refreshEditorUi(editor);

    return ToolResult::ok(matjson::makeObject({
        {"redone_steps", performed},
        {"remaining_redo", editor->m_redoObjects ? static_cast<int>(editor->m_redoObjects->count()) : 0},
        {"object_count", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
    }), fmt::format("redid {} step(s)", performed));
}

ToolResult EditorEngine::playtestControl(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    std::string action = toLowerAscii(optString(args, "action").value_or("start"));
    if (action == "start") {
        if (editor->m_editorUI) editor->m_editorUI->onPlaytest(nullptr);
        else editor->onPlaytest();
    } else if (action == "stop") {
        if (editor->m_editorUI) editor->m_editorUI->onStopPlaytest(nullptr);
        else editor->onStopPlaytest();
    } else if (action == "pause") {
        editor->onPausePlaytest();
    } else if (action == "resume") {
        editor->onResumePlaytest();
    } else if (action == "music_playback" || action == "playback") {
        if (editor->m_editorUI) editor->m_editorUI->onPlayback(nullptr);
    } else {
        return ToolResult::error(fmt::format("Unknown playtest action '{}'. Use start, stop, pause, resume, or playback.", action));
    }

    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"action", action},
        {"playback_active", editor->m_playbackActive},
    }), fmt::format("playtest {}", action));
}

ToolResult EditorEngine::placeRawObjectString(std::string const& batchStr, bool selectCreated) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto pieces = GDObjectCodec::splitObjectBatch(batchStr);
    if (pieces.empty()) {
        return ToolResult::ok(matjson::makeObject({
            {"placed_count", 0},
            {"handles", std::vector<matjson::Value>{}},
        }), "0 objects placed");
    }

    int maxBatch = getMaxBatchObjects();
    if (static_cast<int>(pieces.size()) > maxBatch) {
        return ToolResult::error(fmt::format(
            "Batch size {} exceeds configured max-batch-objects limit ({})",
            pieces.size(), maxBatch
        ));
    }

    std::string normalized = GDObjectCodec::joinObjectBatch(pieces);
    bool noUndo = !getAutoUndo();
    CCArray* created = editor->createObjectsFromString(normalized, noUndo, true);

    std::vector<matjson::Value> handles;
    if (created) {
        handles.reserve(created->count());
        for (auto* obj : CCArrayExt<GameObject*>(created)) {
            if (!obj) continue;
            uint64_t h = ObjectRegistry::get().ensureHandle(obj);
            handles.push_back(h);
            editor->updateObjectSection(obj);
        }
        editor->updateObjectColors(created);

        if (selectCreated && editor->m_editorUI) {
            editor->m_editorUI->deselectAll();
            editor->m_editorUI->selectObjects(created, true);
        }
    }

    refreshEditorUi(editor);
    ActivityLog::get().addObjectsPlaced(handles.size());

    return ToolResult::ok(matjson::makeObject({
        {"placed_count", handles.size()},
        {"handles", std::move(handles)},
        {"total_objects", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
    }), fmt::format("placed {} object(s)", created ? created->count() : 0));
}

ToolResult EditorEngine::placeObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    if (!args.contains("objects") || !args["objects"].isArray()) {
        return ToolResult::error("Missing required array field 'objects'");
    }

    auto const& arr = args["objects"].asArray().unwrap();
    int maxBatch = getMaxBatchObjects();
    if (static_cast<int>(arr.size()) > maxBatch) {
        return ToolResult::error(fmt::format(
            "Batch size {} exceeds max-batch-objects limit ({})", arr.size(), maxBatch
        ));
    }

    std::vector<std::string> encoded;
    encoded.reserve(arr.size());
    for (size_t i = 0; i < arr.size(); ++i) {
        std::string encodeErr;
        auto objStr = GDObjectCodec::encodeObjectJson(arr[i], encodeErr);
        if (!objStr) {
            return ToolResult::error(fmt::format("Object at index {}: {}", i, encodeErr));
        }
        encoded.push_back(std::move(*objStr));
    }

    return placeRawObjectString(
        GDObjectCodec::joinObjectBatch(encoded),
        optBool(args, "select").value_or(false)
    );
}

ToolResult EditorEngine::modifyObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    // Supports either `modifications: [{handle, ...}, ...]` OR shared `handles: [...]` + `patch: {...}`
    std::vector<std::pair<uint64_t, matjson::Value>> jobs;

    if (args.contains("modifications") && args["modifications"].isArray()) {
        for (auto const& item : args["modifications"].asArray().unwrap()) {
            if (!item.isObject()) continue;
            uint64_t h = item["handle"].asUInt().unwrapOr(0);
            if (h > 0) jobs.emplace_back(h, item);
        }
    } else if (args.contains("patch") && args["patch"].isObject()) {
        auto handles = resolveTargetHandles(editor, args);
        for (uint64_t h : handles) {
            jobs.emplace_back(h, args["patch"]);
        }
    } else {
        return ToolResult::error("Provide either 'modifications' array or ('handles'/'group'/'use_selection' + 'patch')");
    }

    if (static_cast<int>(jobs.size()) > getMaxBatchObjects()) {
        return ToolResult::error("Modification batch exceeds max-batch-objects limit");
    }

    size_t modifiedCount = 0;
    size_t missingCount = 0;
    auto* colorRefreshArr = CCArray::create();

    for (auto const& [handle, patch] : jobs) {
        GameObject* obj = ObjectRegistry::get().findObject(handle);
        if (!obj) {
            ++missingCount;
            continue;
        }

        // If raw GD `props` or `id` change is requested, cleanly recreate preserving the handle
        bool needsRecreate = patch.contains("props") || patch.contains("id") || patch.contains("hsv1") || patch.contains("hsv2");
        if (needsRecreate) {
            std::string existingStr = obj->getSaveString(editor);
            auto map = GDObjectCodec::parseObjectString(existingStr);

            if (auto id = optInt(patch, "id")) map.set("1", std::to_string(*id));
            if (auto x = optDouble(patch, "x")) map.set("2", GDObjectCodec::formatNumber(*x));
            if (auto y = optDouble(patch, "y")) map.set("3", GDObjectCodec::formatNumber(*y));
            if (auto dx = optDouble(patch, "dx")) {
                double curX = GDObjectCodec::parseDouble(map.get("2")).value_or(0.0);
                map.set("2", GDObjectCodec::formatNumber(curX + *dx));
            }
            if (auto dy = optDouble(patch, "dy")) {
                double curY = GDObjectCodec::parseDouble(map.get("3")).value_or(0.0);
                map.set("3", GDObjectCodec::formatNumber(curY + *dy));
            }
            if (auto rot = optDouble(patch, "rot")) map.set("6", GDObjectCodec::formatNumber(*rot));
            if (auto fx = optBool(patch, "flip_x")) { if (*fx) map.set("4", "1"); else map.erase("4"); }
            if (auto fy = optBool(patch, "flip_y")) { if (*fy) map.set("5", "1"); else map.erase("5"); }
            if (auto c1 = optInt(patch, "color1")) map.set("21", std::to_string(*c1));
            if (auto c2 = optInt(patch, "color2")) map.set("22", std::to_string(*c2));
            if (auto l1 = optInt(patch, "layer")) map.set("20", std::to_string(*l1));
            if (auto l2 = optInt(patch, "layer2")) map.set("61", std::to_string(*l2));
            if (auto zo = optInt(patch, "z_order")) map.set("25", std::to_string(*zo));
            if (auto txt = optString(patch, "text")) map.set("31", GDObjectCodec::base64Encode(*txt, false));
            if (auto h1 = optString(patch, "hsv1")) { map.set("41", "1"); map.set("43", *h1); }
            if (auto h2 = optString(patch, "hsv2")) { map.set("42", "1"); map.set("44", *h2); }

            if (patch.contains("props") && patch["props"].isObject()) {
                for (auto const& [k, v] : patch["props"]) {
                    if (auto s = v.asString()) map.set(k, s.unwrap());
                    else if (auto b = v.asBool()) map.set(k, b.unwrap() ? "1" : "0");
                    else if (auto i = v.asInt()) map.set(k, std::to_string(i.unwrap()));
                    else if (auto d = v.asDouble()) map.set(k, GDObjectCodec::formatNumber(d.unwrap()));
                }
            }

            std::string rebuilt = map.serialize() + ";";
            CCArray* created = editor->createObjectsFromString(rebuilt, true, true);
            if (created && created->count() > 0) {
                auto* newObj = typeinfo_cast<GameObject*>(created->objectAtIndex(0));
                if (newObj) {
                    editor->removeObject(obj, true);
                    ObjectRegistry::get().rebindHandle(handle, obj, newObj);
                    editor->updateObjectSection(newObj);
                    colorRefreshArr->addObject(newObj);
                    ++modifiedCount;
                }
            }
            continue;
        }

        // Fast in-place edits
        bool posChanged = false;
        CCPoint pos = obj->getPosition();
        if (auto x = optDouble(patch, "x")) { pos.x = static_cast<float>(*x); posChanged = true; }
        if (auto y = optDouble(patch, "y")) { pos.y = static_cast<float>(*y); posChanged = true; }
        if (auto dx = optDouble(patch, "dx")) { pos.x += static_cast<float>(*dx); posChanged = true; }
        if (auto dy = optDouble(patch, "dy")) { pos.y += static_cast<float>(*dy); posChanged = true; }
        if (posChanged) {
            obj->setPosition(pos);
            obj->setStartPos(pos);
            obj->m_positionX = pos.x;
            obj->m_positionY = pos.y;
            editor->updateObjectSection(obj);
        }

        if (auto rot = optDouble(patch, "rot")) {
            obj->setRotation(static_cast<float>(*rot));
            obj->m_startRotationX = static_cast<float>(*rot);
            obj->m_startRotationY = static_cast<float>(*rot);
        }
        if (auto drot = optDouble(patch, "drot")) {
            float nr = obj->getRotation() + static_cast<float>(*drot);
            obj->setRotation(nr);
            obj->m_startRotationX = nr;
            obj->m_startRotationY = nr;
        }

        if (auto fx = optBool(patch, "flip_x")) obj->setFlipX(*fx);
        if (auto fy = optBool(patch, "flip_y")) obj->setFlipY(*fy);

        auto scaleUniform = optDouble(patch, "scale");
        auto sx = optDouble(patch, "scale_x");
        auto sy = optDouble(patch, "scale_y");
        if (scaleUniform || sx || sy) {
            float newSx = static_cast<float>(sx.value_or(scaleUniform.value_or(obj->m_scaleX)));
            float newSy = static_cast<float>(sy.value_or(scaleUniform.value_or(obj->m_scaleY)));
            obj->m_scaleX = newSx;
            obj->m_scaleY = newSy;
            obj->setScaleX(newSx);
            obj->setScaleY(newSy);
        }

        if (auto l1 = optInt(patch, "layer")) obj->m_editorLayer = static_cast<short>(*l1);
        if (auto l2 = optInt(patch, "layer2")) obj->m_editorLayer2 = static_cast<short>(*l2);

        if (patch.contains("z_layer")) {
            if (auto zl = optInt(patch, "z_layer")) {
                obj->m_zLayer = static_cast<ZLayer>(*zl);
            } else if (auto zls = optString(patch, "z_layer")) {
                if (auto res = GDObjectCodec::zLayerNameToId(*zls)) {
                    obj->m_zLayer = static_cast<ZLayer>(*res);
                }
            }
        }
        if (auto zo = optInt(patch, "z_order")) obj->m_zOrder = *zo;

        if (auto c1 = optInt(patch, "color1")) {
            if (obj->m_baseColor) obj->m_baseColor->m_colorID = *c1;
            colorRefreshArr->addObject(obj);
        }
        if (auto c2 = optInt(patch, "color2")) {
            if (obj->m_detailColor) obj->m_detailColor->m_colorID = *c2;
            colorRefreshArr->addObject(obj);
        }

        if (patch.contains("groups") && patch["groups"].isArray()) {
            // Replace groups
            for (int oldG : getGroupsOfObject(obj)) {
                editor->removeFromGroup(obj, oldG);
            }
            for (auto const& gVal : patch["groups"].asArray().unwrap()) {
                if (auto gi = gVal.asInt(); gi && gi.unwrap() > 0) {
                    editor->addToGroup(obj, static_cast<int>(gi.unwrap()), false);
                }
            }
        }
        if (patch.contains("add_groups") && patch["add_groups"].isArray()) {
            for (auto const& gVal : patch["add_groups"].asArray().unwrap()) {
                if (auto gi = gVal.asInt(); gi && gi.unwrap() > 0) {
                    editor->addToGroup(obj, static_cast<int>(gi.unwrap()), false);
                }
            }
        }
        if (patch.contains("remove_groups") && patch["remove_groups"].isArray()) {
            for (auto const& gVal : patch["remove_groups"].asArray().unwrap()) {
                if (auto gi = gVal.asInt(); gi && gi.unwrap() > 0) {
                    editor->removeFromGroup(obj, static_cast<int>(gi.unwrap()));
                }
            }
        }

        if (auto txt = optString(patch, "text")) {
            if (auto* textObj = typeinfo_cast<TextGameObject*>(obj)) {
                textObj->updateTextObject(*txt, false);
            }
        }

        if (auto b = optBool(patch, "no_glow")) obj->m_hasNoGlow = *b;
        if (auto b = optBool(patch, "dont_fade")) obj->m_isDontFade = *b;
        if (auto b = optBool(patch, "dont_enter")) obj->m_isDontEnter = *b;
        if (auto b = optBool(patch, "high_detail")) obj->m_isHighDetail = *b;
        if (auto b = optBool(patch, "hide")) obj->m_isHide = *b;
        if (auto b = optBool(patch, "no_touch")) obj->m_isNoTouch = *b;
        if (auto b = optBool(patch, "passable")) obj->m_isPassable = *b;
        if (auto lg = optInt(patch, "linked_group")) obj->m_linkedGroup = *lg;

        obj->updateStartValues();
        ++modifiedCount;
    }

    if (colorRefreshArr->count() > 0) {
        editor->updateObjectColors(colorRefreshArr);
    }
    refreshEditorUi(editor);

    return ToolResult::ok(matjson::makeObject({
        {"modified_count", modifiedCount},
        {"missing_handles", missingCount},
    }), fmt::format("modified {} object(s)", modifiedCount));
}

ToolResult EditorEngine::deleteObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    std::vector<uint64_t> handles = resolveTargetHandles(editor, args);

    // Also support deleting by spatial region or object ID
    if (handles.empty() && (args.contains("region") || args.contains("object_id") || args.contains("layer"))) {
        auto minX = args.contains("region") ? optDouble(args["region"], "min_x") : std::nullopt;
        auto maxX = args.contains("region") ? optDouble(args["region"], "max_x") : std::nullopt;
        auto minY = args.contains("region") ? optDouble(args["region"], "min_y") : std::nullopt;
        auto maxY = args.contains("region") ? optDouble(args["region"], "max_y") : std::nullopt;
        auto oid = optInt(args, "object_id");
        auto layer = optInt(args, "layer");

        if (editor->m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
                if (!obj) continue;
                if (minX && obj->getPositionX() < *minX) continue;
                if (maxX && obj->getPositionX() > *maxX) continue;
                if (minY && obj->getPositionY() < *minY) continue;
                if (maxY && obj->getPositionY() > *maxY) continue;
                if (oid && obj->m_objectID != *oid) continue;
                if (layer && obj->m_editorLayer != *layer && obj->m_editorLayer2 != *layer) continue;
                handles.push_back(ObjectRegistry::get().ensureHandle(obj));
            }
        }
    }

    auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);
    if (resolved.empty()) {
        return ToolResult::ok(matjson::makeObject({
            {"deleted_count", 0},
            {"total_objects", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
        }), "0 objects deleted");
    }

    if (static_cast<int>(resolved.size()) > getMaxBatchObjects()) {
        return ToolResult::error(fmt::format(
            "Delete batch ({}) exceeds max-batch-objects limit ({})",
            resolved.size(), getMaxBatchObjects()
        ));
    }

    bool useUndo = getAutoUndo();
    size_t deletedCount = 0;

    if (useUndo && editor->m_editorUI) {
        auto* arr = CCArray::create();
        for (auto const& [_h, obj] : resolved) {
            arr->addObject(obj);
        }
        editor->m_editorUI->deselectAll();
        editor->m_editorUI->selectObjects(arr, true);
        size_t beforeCount = editor->m_objects ? editor->m_objects->count() : 0;
        editor->m_editorUI->onDeleteSelected(nullptr);
        size_t afterCount = editor->m_objects ? editor->m_objects->count() : 0;
        deletedCount = (beforeCount >= afterCount) ? (beforeCount - afterCount) : 0;

        // Clean up any remaining targeted objects (e.g. if locked layer prevented onDeleteSelected)
        ObjectRegistry::get().syncWithLayer(editor);
        for (auto const& [h, _oldPtr] : resolved) {
            if (auto* stillAlive = ObjectRegistry::get().findObject(h)) {
                editor->removeObject(stillAlive, true);
                ++deletedCount;
            }
        }
    } else {
        for (auto const& [_h, obj] : resolved) {
            editor->removeObject(obj, true);
            ++deletedCount;
        }
    }

    ObjectRegistry::get().syncWithLayer(editor);
    refreshEditorUi(editor);
    ActivityLog::get().addObjectsDeleted(deletedCount);

    return ToolResult::ok(matjson::makeObject({
        {"deleted_count", deletedCount},
        {"total_objects", editor->m_objects ? static_cast<int>(editor->m_objects->count()) : 0},
    }), fmt::format("deleted {} object(s)", deletedCount));
}

ToolResult EditorEngine::duplicateObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto handles = resolveTargetHandles(editor, args);
    auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);
    if (resolved.empty()) {
        return ToolResult::error("No target objects found to duplicate");
    }

    int count = std::clamp(optInt(args, "count").value_or(1), 1, 200);
    double dx = optDouble(args, "dx").value_or(0.0);
    double dy = optDouble(args, "dy").value_or(0.0);
    double drot = optDouble(args, "drot").value_or(0.0);
    int groupOffsetStep = optInt(args, "group_offset_step").value_or(0);
    int colorOffsetStep = optInt(args, "color_offset_step").value_or(0);
    bool autoRemapGroups = optBool(args, "auto_remap_groups").value_or(false);

    if (static_cast<int>(resolved.size()) * count > getMaxBatchObjects()) {
        return ToolResult::error("Duplicate output count exceeds max-batch-objects limit");
    }

    // Gather source strings & compute centroid pivot + used groups
    std::vector<std::string> sourceStrings;
    sourceStrings.reserve(resolved.size());
    std::set<int> usedGroups;
    double sumX = 0.0, sumY = 0.0;

    for (auto const& [_h, obj] : resolved) {
        std::string s = obj->getSaveString(editor);
        auto parsed = GDObjectCodec::parseObjectString(s);
        for (int g : GDObjectCodec::extractObjectGroups(parsed)) usedGroups.insert(g);
        for (int g : GDObjectCodec::extractTriggerTargetGroups(parsed)) usedGroups.insert(g);
        sumX += obj->getPositionX();
        sumY += obj->getPositionY();
        sourceStrings.push_back(std::move(s));
    }

    double pivotX = optDouble(args, "pivot_x").value_or(sumX / static_cast<double>(resolved.size()));
    double pivotY = optDouble(args, "pivot_y").value_or(sumY / static_cast<double>(resolved.size()));

    std::vector<std::string> allCopies;
    allCopies.reserve(sourceStrings.size() * static_cast<size_t>(count));
    std::unordered_set<int> excludeGroups;
    std::vector<matjson::Value> copyRemaps;

    for (int copyIdx = 1; copyIdx <= count; ++copyIdx) {
        TransformRemapOptions t;
        t.pivotX = pivotX;
        t.pivotY = pivotY;
        t.offsetX = dx * copyIdx;
        t.offsetY = dy * copyIdx;
        t.rotateDeg = drot * copyIdx;
        t.groupOffset = groupOffsetStep * copyIdx;
        t.colorOffset = colorOffsetStep * copyIdx;

        if (autoRemapGroups && !usedGroups.empty()) {
            matjson::Value mapObj = matjson::makeObject({});
            for (int oldG : usedGroups) {
                int newG = editor->getNextFreeGroupID(excludeGroups);
                if (newG > 0) {
                    excludeGroups.insert(newG);
                    t.explicitGroupMap[oldG] = newG;
                    mapObj[std::to_string(oldG)] = newG;
                }
            }
            copyRemaps.push_back(std::move(mapObj));
        }

        for (auto const& src : sourceStrings) {
            allCopies.push_back(GDObjectCodec::transformAndRemapObject(src, t));
        }
    }

    auto placed = placeRawObjectString(
        GDObjectCodec::joinObjectBatch(allCopies),
        optBool(args, "select").value_or(false)
    );
    if (!placed.isError && !copyRemaps.empty()) {
        placed.structured["group_remaps"] = std::move(copyRemaps);
        placed.content[0].text = placed.structured.dump(matjson::NO_INDENTATION);
    }
    return placed;
}

ToolResult EditorEngine::transformObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto handles = resolveTargetHandles(editor, args);
    auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);
    if (resolved.empty()) {
        return ToolResult::error("No target objects found to transform");
    }

    std::string op = toLowerAscii(optString(args, "operation").value_or("translate"));

    // Compute centroid pivot by default
    double minX = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    for (auto const& [_h, obj] : resolved) {
        double x = obj->getPositionX();
        double y = obj->getPositionY();
        minX = std::min(minX, x); maxX = std::max(maxX, x);
        minY = std::min(minY, y); maxY = std::max(maxY, y);
    }
    CCPoint pivot{
        static_cast<float>(optDouble(args, "pivot_x").value_or((minX + maxX) * 0.5)),
        static_cast<float>(optDouble(args, "pivot_y").value_or((minY + maxY) * 0.5)),
    };

    auto* arr = CCArray::create();
    for (auto const& [_h, obj] : resolved) arr->addObject(obj);

    if (op == "translate" || op == "move") {
        float dx = static_cast<float>(optDouble(args, "dx").value_or(0.0));
        float dy = static_cast<float>(optDouble(args, "dy").value_or(0.0));
        for (auto const& [_h, obj] : resolved) {
            if (editor->m_editorUI) {
                editor->m_editorUI->moveObject(obj, CCPoint{dx, dy});
            } else {
                CCPoint p = obj->getPosition() + CCPoint{dx, dy};
                obj->setPosition(p);
                obj->setStartPos(p);
                editor->updateObjectSection(obj);
            }
        }
    } else if (op == "rotate") {
        float deg = static_cast<float>(optDouble(args, "degrees").value_or(0.0));
        bool lockRotation = optBool(args, "lock_rotation").value_or(false);
        if (editor->m_editorUI) {
            editor->m_editorUI->rotateObjects(arr, deg, pivot, lockRotation);
        }
    } else if (op == "scale") {
        float uniform = static_cast<float>(optDouble(args, "scale").value_or(1.0));
        float sx = static_cast<float>(optDouble(args, "scale_x").value_or(uniform));
        float sy = static_cast<float>(optDouble(args, "scale_y").value_or(uniform));
        bool lockMove = optBool(args, "lock_position").value_or(false);
        ObjectScaleType st = ObjectScaleType::XY;
        if (args.contains("scale_x") && !args.contains("scale_y")) st = ObjectScaleType::X;
        else if (args.contains("scale_y") && !args.contains("scale_x")) st = ObjectScaleType::Y;
        if (editor->m_editorUI) {
            editor->m_editorUI->scaleObjects(arr, sx, sy, pivot, st, lockMove);
        }
    } else if (op == "flip_x") {
        if (editor->m_editorUI) editor->m_editorUI->flipObjectsX(arr);
    } else if (op == "flip_y") {
        if (editor->m_editorUI) editor->m_editorUI->flipObjectsY(arr);
    } else if (op == "align_x" || op == "align_y") {
        bool yAxis = (op == "align_y");
        if (editor->m_editorUI) editor->m_editorUI->alignObjects(arr, yAxis);
    } else if (op == "distribute_x" || op == "distribute_y") {
        bool yAxis = (op == "distribute_y");
        if (resolved.size() >= 3) {
            std::sort(resolved.begin(), resolved.end(), [yAxis](auto const& a, auto const& b) {
                return yAxis
                    ? (a.second->getPositionY() < b.second->getPositionY())
                    : (a.second->getPositionX() < b.second->getPositionX());
            });
            double start = yAxis ? resolved.front().second->getPositionY() : resolved.front().second->getPositionX();
            double end = yAxis ? resolved.back().second->getPositionY() : resolved.back().second->getPositionX();
            double step = (end - start) / static_cast<double>(resolved.size() - 1);
            for (size_t i = 1; i + 1 < resolved.size(); ++i) {
                auto* obj = resolved[i].second;
                double target = start + step * static_cast<double>(i);
                CCPoint delta = yAxis
                    ? CCPoint{0.f, static_cast<float>(target - obj->getPositionY())}
                    : CCPoint{static_cast<float>(target - obj->getPositionX()), 0.f};
                if (editor->m_editorUI) editor->m_editorUI->moveObject(obj, delta);
            }
        }
    } else if (op == "snap_grid") {
        double grid = std::max(0.5, optDouble(args, "grid_size").value_or(30.0));
        double offset = optDouble(args, "grid_offset").value_or(15.0);
        for (auto const& [_h, obj] : resolved) {
            double nx = std::round((obj->getPositionX() - offset) / grid) * grid + offset;
            double ny = std::round((obj->getPositionY() - offset) / grid) * grid + offset;
            CCPoint delta{
                static_cast<float>(nx - obj->getPositionX()),
                static_cast<float>(ny - obj->getPositionY()),
            };
            if (editor->m_editorUI) editor->m_editorUI->moveObject(obj, delta);
        }
    } else {
        return ToolResult::error(fmt::format(
            "Unknown transform operation '{}'. Supported: translate, rotate, scale, flip_x, flip_y, align_x, align_y, distribute_x, distribute_y, snap_grid",
            op
        ));
    }

    for (auto const& [_h, obj] : resolved) {
        editor->updateObjectSection(obj);
    }
    refreshEditorUi(editor);

    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"operation", op},
        {"affected_count", resolved.size()},
    }), fmt::format("{} on {} object(s)", op, resolved.size()));
}

ToolResult EditorEngine::queryObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto minX = optDouble(args, "min_x");
    auto maxX = optDouble(args, "max_x");
    auto minY = optDouble(args, "min_y");
    auto maxY = optDouble(args, "max_y");
    auto idFilter = optInt(args, "id");
    auto groupFilter = optInt(args, "group");
    auto layerFilter = optInt(args, "layer");
    auto colorFilter = optInt(args, "color");
    auto zLayerFilter = optInt(args, "z_layer");
    auto triggersOnly = optBool(args, "triggers_only");
    auto selectedOnly = optBool(args, "selected_only");
    bool includeProps = optBool(args, "include_props").value_or(false);
    int limit = std::clamp(optInt(args, "limit").value_or(200), 1, 2000);
    int offset = std::max(0, optInt(args, "offset").value_or(0));

    std::vector<matjson::Value> results;
    int totalMatched = 0;

    if (editor->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!obj) continue;
            if (minX && obj->getPositionX() < *minX) continue;
            if (maxX && obj->getPositionX() > *maxX) continue;
            if (minY && obj->getPositionY() < *minY) continue;
            if (maxY && obj->getPositionY() > *maxY) continue;
            if (idFilter && obj->m_objectID != *idFilter) continue;
            if (groupFilter && !objectHasGroup(obj, *groupFilter)) continue;
            if (layerFilter && obj->m_editorLayer != *layerFilter && obj->m_editorLayer2 != *layerFilter) continue;
            if (colorFilter) {
                int c1 = obj->m_baseColor ? obj->m_baseColor->m_colorID : 0;
                int c2 = obj->m_detailColor ? obj->m_detailColor->m_colorID : 0;
                if (c1 != *colorFilter && c2 != *colorFilter) continue;
            }
            if (zLayerFilter && static_cast<int>(obj->m_zLayer) != *zLayerFilter) continue;
            if (triggersOnly && *triggersOnly && !obj->m_isTrigger) continue;
            if (selectedOnly && *selectedOnly && !obj->m_isSelected) continue;

            if (totalMatched >= offset && static_cast<int>(results.size()) < limit) {
                uint64_t h = ObjectRegistry::get().ensureHandle(obj);
                auto item = serializeGameObjectBrief(h, obj);
                if (includeProps) {
                    item["raw"] = obj->getSaveString(editor);
                }
                results.push_back(std::move(item));
            }
            ++totalMatched;
        }
    }

    return ToolResult::ok(matjson::makeObject({
        {"total_matched", totalMatched},
        {"returned", results.size()},
        {"offset", offset},
        {"objects", std::move(results)},
    }), fmt::format("matched {} object(s)", totalMatched));
}

ToolResult EditorEngine::getObjectDetails(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto handles = resolveTargetHandles(editor, args);
    auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);

    std::vector<matjson::Value> out;
    out.reserve(resolved.size());
    for (auto const& [h, obj] : resolved) {
        std::string raw = obj->getSaveString(editor);
        auto detail = GDObjectCodec::decodeObjectStringToJson(raw, true);
        detail["handle"] = h;
        detail["is_trigger"] = obj->m_isTrigger;
        detail["selected"] = obj->m_isSelected;
        detail["raw"] = raw;
        out.push_back(std::move(detail));
    }

    return ToolResult::ok(matjson::makeObject({
        {"count", out.size()},
        {"objects", std::move(out)},
    }), fmt::format("inspected {} object(s)", resolved.size()));
}

ToolResult EditorEngine::selectObjects(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);
    if (!editor->m_editorUI) return ToolResult::error("EditorUI is unavailable");

    std::string mode = toLowerAscii(optString(args, "mode").value_or("replace"));
    if (mode == "clear" || optBool(args, "clear").value_or(false)) {
        editor->m_editorUI->deselectAll();
        refreshEditorUi(editor);
        return ToolResult::ok(matjson::makeObject({{"selected_count", 0}}), "cleared selection");
    }
    if (mode == "all") {
        editor->m_editorUI->selectAll();
        refreshEditorUi(editor);
        int cnt = editor->m_editorUI->getSelectedObjects()
            ? static_cast<int>(editor->m_editorUI->getSelectedObjects()->count()) : 0;
        return ToolResult::ok(matjson::makeObject({{"selected_count", cnt}}), fmt::format("selected all ({})", cnt));
    }

    auto handles = resolveTargetHandles(editor, args);
    auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);
    if (mode == "replace") {
        editor->m_editorUI->deselectAll();
    }

    auto* arr = CCArray::create();
    for (auto const& [_h, obj] : resolved) arr->addObject(obj);
    if (arr->count() > 0) {
        editor->m_editorUI->selectObjects(arr, true);
    }

    refreshEditorUi(editor);
    int cnt = editor->m_editorUI->getSelectedObjects()
        ? static_cast<int>(editor->m_editorUI->getSelectedObjects()->count()) : 0;
    return ToolResult::ok(matjson::makeObject({
        {"selected_count", cnt},
    }), fmt::format("selected {} object(s)", cnt));
}

ToolResult EditorEngine::searchObjectCatalog(matjson::Value const& args) {
    std::string query = toLowerAscii(optString(args, "query").value_or(""));
    std::string category = toLowerAscii(optString(args, "category").value_or(""));
    int limit = std::clamp(optInt(args, "limit").value_or(50), 1, 200);

    std::vector<matjson::Value> matches;
    std::unordered_set<int> seenIds;

    // 1. Search curated semantic catalog first
    for (auto const& item : kCuratedCatalog) {
        if (!category.empty() && toLowerAscii(item.category) != category) continue;
        std::string nameLow = toLowerAscii(item.name);
        std::string idStr = std::to_string(item.id);
        if (!query.empty() && nameLow.find(query) == std::string::npos &&
            toLowerAscii(item.category).find(query) == std::string::npos &&
            idStr.find(query) == std::string::npos) {
            continue;
        }
        seenIds.insert(item.id);
        matches.push_back(matjson::makeObject({
            {"id", item.id},
            {"name", item.name},
            {"category", item.category},
            {"source", "curated"},
        }));
        if (static_cast<int>(matches.size()) >= limit) break;
    }

    // 2. Search live GD ObjectToolbox frame names (4000+ objects)
    if (static_cast<int>(matches.size()) < limit && category.empty()) {
        if (auto* toolbox = ObjectToolbox::sharedState()) {
            for (auto const& [id, frame] : toolbox->m_allKeys) {
                if (seenIds.contains(id)) continue;
                std::string frameLow = toLowerAscii(frame);
                std::string idStr = std::to_string(id);
                if (!query.empty() && frameLow.find(query) == std::string::npos && idStr.find(query) == std::string::npos) {
                    continue;
                }
                matches.push_back(matjson::makeObject({
                    {"id", id},
                    {"frame", frame},
                    {"grid_size", toolbox->gridNodeSizeForKey(id)},
                    {"source", "toolbox"},
                }));
                if (static_cast<int>(matches.size()) >= limit) break;
            }
        }
    }

    return ToolResult::ok(matjson::makeObject({
        {"count", matches.size()},
        {"results", std::move(matches)},
    }), fmt::format("{} catalog match(es)", matches.size()));
}

ToolResult EditorEngine::createTrigger(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto typeOpt = optString(args, "type");
    if (!typeOpt || typeOpt->empty()) {
        return ToolResult::error("Missing required string field 'type' (e.g. 'move', 'color', 'pulse', 'alpha', 'spawn', 'rotate', 'scale', 'camera_zoom')");
    }

    matjson::Value spec = args;
    if (auto atTime = optDouble(args, "at_time")) {
        spec["x"] = static_cast<double>(editor->posForTime(static_cast<float>(*atTime)).x);
        if (!spec.contains("y")) spec["y"] = 345.0; // Clean trigger lane above gameplay
    }

    std::string encErr;
    auto encoded = GDObjectCodec::encodeTriggerJson(*typeOpt, spec, encErr);
    if (!encoded) return ToolResult::error(encErr);

    auto res = placeRawObjectString(*encoded + ";", optBool(args, "select").value_or(false));
    if (!res.isError) {
        res.structured["trigger_type"] = *typeOpt;
        res.structured["x"] = optDouble(spec, "x").value_or(0.0);
        res.structured["y"] = optDouble(spec, "y").value_or(0.0);
        res.content[0].text = res.structured.dump(matjson::NO_INDENTATION);
    }
    return res;
}

ToolResult EditorEngine::createTriggerChain(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    if (!args.contains("steps") || !args["steps"].isArray()) {
        return ToolResult::error("Missing required 'steps' array");
    }
    auto const& steps = args["steps"].asArray().unwrap();
    if (steps.empty()) {
        return ToolResult::error("'steps' array cannot be empty");
    }

    double baseX = optDouble(args, "x").value_or(0.0);
    if (auto atTime = optDouble(args, "at_time")) {
        baseX = static_cast<double>(editor->posForTime(static_cast<float>(*atTime)).x);
    }
    double baseY = optDouble(args, "y").value_or(375.0);
    double stepSpacingX = optDouble(args, "spacing_x").value_or(30.0);
    bool loopChain = optBool(args, "loop").value_or(false);
    double loopDelay = optDouble(args, "loop_delay").value_or(0.5);
    bool multiTrigger = optBool(args, "multi_trigger").value_or(true);

    std::unordered_set<int> exclude;
    std::vector<int> stepGroups;
    stepGroups.reserve(steps.size());
    for (size_t i = 0; i < steps.size(); ++i) {
        int g = editor->getNextFreeGroupID(exclude);
        if (g <= 0) return ToolResult::error("Ran out of free group IDs for trigger chain");
        exclude.insert(g);
        stepGroups.push_back(g);
    }

    std::vector<std::string> rawBatch;
    int entryGroup = stepGroups[0];

    // Optional starter spawn trigger at baseX so the chain automatically fires when player reaches baseX
    bool createStarter = optBool(args, "create_starter").value_or(true);
    if (createStarter) {
        matjson::Value starter = matjson::makeObject({
            {"x", baseX},
            {"y", baseY},
            {"target_group", entryGroup},
            {"delay", optDouble(args, "initial_delay").value_or(0.0)},
            {"spawn_ordered", true},
            {"multi_trigger", multiTrigger},
        });
        if (auto sg = optInt(args, "starter_group")) {
            starter["groups"] = std::vector<matjson::Value>{*sg};
            starter["spawn_triggered"] = true;
        }
        std::string encErr;
        auto s = GDObjectCodec::encodeTriggerJson("spawn", starter, encErr);
        if (!s) return ToolResult::error(encErr);
        rawBatch.push_back(*s);
    }

    // Build each step: one or more triggers on stepGroups[i], plus a spawn trigger to stepGroups[i+1]
    for (size_t i = 0; i < steps.size(); ++i) {
        auto const& step = steps[i];
        if (!step.isObject()) {
            return ToolResult::error(fmt::format("Step {} must be an object", i));
        }

        double sx = baseX + static_cast<double>(i + 1) * stepSpacingX;
        double sy = baseY;
        int curGroup = stepGroups[i];

        // Support either a single trigger object in step OR `triggers: [...]` array in step
        std::vector<matjson::Value> stepTriggers;
        if (step.contains("triggers") && step["triggers"].isArray()) {
            for (auto const& t : step["triggers"].asArray().unwrap()) {
                stepTriggers.push_back(t);
            }
        } else {
            stepTriggers.push_back(step);
        }

        for (size_t j = 0; j < stepTriggers.size(); ++j) {
            matjson::Value trig = stepTriggers[j];
            std::string ttype = optString(trig, "type").value_or("");
            if (ttype.empty()) {
                return ToolResult::error(fmt::format("Step {} trigger {} missing 'type'", i, j));
            }
            trig["x"] = sx;
            trig["y"] = sy + static_cast<double>(j) * 30.0;
            trig["spawn_triggered"] = true;
            trig["multi_trigger"] = multiTrigger;

            // Attach curGroup to trigger's own group list
            std::vector<matjson::Value> groupsArr;
            if (trig.contains("groups") && trig["groups"].isArray()) {
                groupsArr = trig["groups"].asArray().unwrap();
            }
            groupsArr.push_back(curGroup);
            trig["groups"] = std::move(groupsArr);

            std::string encErr;
            auto encoded = GDObjectCodec::encodeTriggerJson(ttype, trig, encErr);
            if (!encoded) return ToolResult::error(fmt::format("Step {}: {}", i, encErr));
            rawBatch.push_back(*encoded);
        }

        // Link to next step (or back to entryGroup if looping)
        bool hasNext = (i + 1 < steps.size());
        if (hasNext || loopChain) {
            int nextGroup = hasNext ? stepGroups[i + 1] : entryGroup;
            double delayAfter = optDouble(step, "delay_after")
                .value_or(hasNext ? optDouble(step, "duration").value_or(0.25) : loopDelay);

            matjson::Value nextSpawn = matjson::makeObject({
                {"x", sx},
                {"y", sy - 30.0},
                {"target_group", nextGroup},
                {"delay", std::max(0.0, delayAfter)},
                {"spawn_triggered", true},
                {"multi_trigger", multiTrigger},
                {"spawn_ordered", true},
                {"groups", std::vector<matjson::Value>{curGroup}},
            });
            std::string encErr;
            auto encoded = GDObjectCodec::encodeTriggerJson("spawn", nextSpawn, encErr);
            if (!encoded) return ToolResult::error(encErr);
            rawBatch.push_back(*encoded);
        }
    }

    auto res = placeRawObjectString(GDObjectCodec::joinObjectBatch(rawBatch), false);
    if (!res.isError) {
        std::vector<matjson::Value> sgArr;
        for (int g : stepGroups) sgArr.push_back(g);
        res.structured["entry_group"] = entryGroup;
        res.structured["step_groups"] = std::move(sgArr);
        res.structured["step_count"] = steps.size();
        res.structured["loop"] = loopChain;
        res.content[0].text = res.structured.dump(matjson::NO_INDENTATION);
    }
    return res;
}

ToolResult EditorEngine::timePositionConvert(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    matjson::Value out = matjson::makeObject({});

    if (auto sec = optDouble(args, "seconds")) {
        CCPoint p = editor->posForTime(static_cast<float>(*sec));
        out["seconds"] = *sec;
        out["x"] = p.x;
        out["grid_x"] = p.x / 30.0;
    } else if (auto x = optDouble(args, "x")) {
        float t = editor->timeForPos(CCPoint{static_cast<float>(*x), 0.f}, 0, 0, false, 0);
        out["x"] = *x;
        out["seconds"] = t;
    } else if (args.contains("bpm")) {
        double bpm = std::max(1.0, optDouble(args, "bpm").value_or(128.0));
        double offsetSec = optDouble(args, "offset_seconds").value_or(0.0);
        int startBeat = optInt(args, "start_beat").value_or(0);
        int count = std::clamp(optInt(args, "beat_count").value_or(16), 1, 512);
        double subDiv = std::max(0.25, optDouble(args, "beat_step").value_or(1.0));
        double secPerBeat = 60.0 / bpm;

        std::vector<matjson::Value> beats;
        beats.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            double beat = startBeat + i * subDiv;
            double sec = offsetSec + beat * secPerBeat;
            float x = editor->posForTime(static_cast<float>(sec)).x;
            beats.push_back(matjson::makeObject({
                {"beat", beat},
                {"seconds", sec},
                {"x", x},
            }));
        }
        out["bpm"] = bpm;
        out["beats"] = std::move(beats);
    } else {
        return ToolResult::error("Provide 'seconds', 'x', or 'bpm' (with optional offset_seconds, start_beat, beat_count, beat_step)");
    }

    return ToolResult::ok(std::move(out), "converted time/position");
}

ToolResult EditorEngine::allocateIds(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    std::string type = toLowerAscii(optString(args, "type").value_or("group"));
    int count = std::clamp(optInt(args, "count").value_or(1), 1, 100);
    std::string namePrefix = optString(args, "name_prefix").value_or("");
    std::vector<std::string> explicitNames;
    if (args.contains("names") && args["names"].isArray()) {
        for (auto const& v : args["names"].asArray().unwrap()) {
            if (auto s = v.asString()) explicitNames.push_back(s.unwrap());
        }
    }

    std::unordered_set<int> exclude;
    std::vector<matjson::Value> allocated;
    allocated.reserve(static_cast<size_t>(count));

    // For color channels, pre-scan used color channels so multi-allocation never duplicates
    std::unordered_set<int> usedColors;
    if (type == "color") {
        if (editor->m_objects) {
            for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
                if (!obj) continue;
                if (obj->m_baseColor && obj->m_baseColor->m_colorID > 0) usedColors.insert(obj->m_baseColor->m_colorID);
                if (obj->m_detailColor && obj->m_detailColor->m_colorID > 0) usedColors.insert(obj->m_detailColor->m_colorID);
            }
        }
    }

    for (int i = 0; i < count; ++i) {
        int id = 0;
        int nameType = -1;

        if (type == "group") {
            id = editor->getNextFreeGroupID(exclude);
            nameType = 0;
        } else if (type == "color") {
            if (i == 0) {
                id = editor->getNextColorChannel();
            } else {
                id = 1;
                while (id < 1000 && (usedColors.contains(id) || exclude.contains(id))) ++id;
            }
            usedColors.insert(id);
            nameType = -1;
        } else if (type == "item") {
            id = editor->getNextFreeItemID(exclude);
            nameType = 1;
        } else if (type == "block") {
            id = editor->getNextFreeBlockID(exclude);
            nameType = 2;
        } else if (type == "timer") {
            id = editor->getNextFreeTimerID(exclude);
        } else if (type == "control") {
            id = editor->getNextFreeControlID(exclude);
        } else if (type == "editor_layer" || type == "layer") {
            id = editor->getNextFreeEditorLayer(exclude);
        } else if (type == "order_channel") {
            id = editor->getNextFreeOrderChannel(exclude);
        } else if (type == "enter_channel") {
            id = editor->getNextFreeEnterChannel(exclude);
        } else if (type == "area_effect") {
            id = editor->getNextFreeAreaEffectID(exclude);
        } else if (type == "sfx") {
            id = editor->getNextFreeSFXID(exclude);
        } else if (type == "sfx_group") {
            id = editor->getNextFreeSFXGroupID(exclude);
        } else if (type == "gradient") {
            id = editor->getNextFreeGradientID(exclude);
        } else {
            return ToolResult::error(fmt::format("Unknown ID type '{}'", type));
        }

        if (id <= 0) {
            return ToolResult::error(fmt::format("No more free '{}' IDs available", type));
        }

        exclude.insert(id);
        allocated.push_back(id);

        // Assign optional human-readable name in GD 2.2 LevelSettingsObject
        if (nameType >= 0 && editor->m_levelSettings) {
            std::string idName;
            if (i < static_cast<int>(explicitNames.size())) {
                idName = explicitNames[static_cast<size_t>(i)];
            } else if (!namePrefix.empty()) {
                idName = (count == 1) ? namePrefix : fmt::format("{}_{}", namePrefix, i + 1);
            }
            if (!idName.empty()) {
                editor->m_levelSettings->setIDName(id, idName, nameType);
            }
        }
    }

    return ToolResult::ok(matjson::makeObject({
        {"type", type},
        {"ids", std::move(allocated)},
    }), fmt::format("allocated {} {} ID(s)", count, type));
}

ToolResult EditorEngine::listUsedIds(matjson::Value const&) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    std::map<int, int> groupCounts;
    std::map<int, int> colorCounts;
    std::map<int, int> layerCounts;

    if (editor->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!obj) continue;
            for (int g : getGroupsOfObject(obj)) groupCounts[g]++;
            if (obj->m_baseColor && obj->m_baseColor->m_colorID > 0) colorCounts[obj->m_baseColor->m_colorID]++;
            if (obj->m_detailColor && obj->m_detailColor->m_colorID > 0) colorCounts[obj->m_detailColor->m_colorID]++;
            layerCounts[obj->m_editorLayer]++;
            if (obj->m_editorLayer2 > 0) layerCounts[obj->m_editorLayer2]++;
        }
    }

    auto mapToArr = [&](std::map<int, int> const& m, int nameType) {
        std::vector<matjson::Value> arr;
        for (auto const& [id, count] : m) {
            matjson::Value entry = matjson::makeObject({{"id", id}, {"count", count}});
            if (nameType >= 0 && editor->m_levelSettings) {
                std::string nm = editor->m_levelSettings->getIDName(id, nameType);
                if (!nm.empty()) entry["name"] = nm;
            }
            arr.push_back(std::move(entry));
        }
        return arr;
    };

    return ToolResult::ok(matjson::makeObject({
        {"groups", mapToArr(groupCounts, 0)},
        {"colors", mapToArr(colorCounts, -1)},
        {"layers", mapToArr(layerCounts, -1)},
    }), fmt::format("{} groups, {} colors used", groupCounts.size(), colorCounts.size()));
}

ToolResult EditorEngine::getColorChannels(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);
    if (!editor->m_levelSettings || !editor->m_levelSettings->m_effectManager) {
        return ToolResult::error("GJEffectManager is unavailable");
    }

    auto* em = editor->m_levelSettings->m_effectManager;
    std::vector<int> requested;
    if (args.contains("channels") && args["channels"].isArray()) {
        for (auto const& v : args["channels"].asArray().unwrap()) {
            if (auto i = v.asInt()) requested.push_back(static_cast<int>(i.unwrap()));
        }
    }

    auto serializeAction = [](int chId, ColorAction* act) {
        return matjson::makeObject({
            {"channel", chId},
            {"r", static_cast<int>(act->m_fromColor.r)},
            {"g", static_cast<int>(act->m_fromColor.g)},
            {"b", static_cast<int>(act->m_fromColor.b)},
            {"opacity", act->m_fromOpacity},
            {"blending", act->m_blending},
            {"player_color", act->m_playerColor},
            {"copy_id", act->m_copyID},
            {"copy_opacity", act->m_copyOpacity},
        });
    };

    std::vector<matjson::Value> out;
    if (!requested.empty()) {
        for (int ch : requested) {
            if (auto* act = em->getColorAction(ch)) {
                out.push_back(serializeAction(ch, act));
            }
        }
    } else {
        if (auto* all = em->getAllColorActions()) {
            for (auto* act : CCArrayExt<ColorAction*>(all)) {
                if (act) out.push_back(serializeAction(act->m_colorID, act));
            }
        }
    }

    return ToolResult::ok(matjson::makeObject({
        {"count", out.size()},
        {"channels", std::move(out)},
    }), fmt::format("{} color channel(s)", out.size()));
}

ToolResult EditorEngine::setColorChannel(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);
    if (!editor->m_levelSettings || !editor->m_levelSettings->m_effectManager) {
        return ToolResult::error("GJEffectManager is unavailable");
    }

    auto chOpt = optInt(args, "channel");
    if (!chOpt || *chOpt <= 0) {
        return ToolResult::error("Missing required integer 'channel' (1..999 or 1000=BG, 1001=G1, 1002=Line, 1003=3DL, 1004=Obj, 1009=G2)");
    }

    int ch = *chOpt;
    auto* em = editor->m_levelSettings->m_effectManager;
    auto* action = em->getColorAction(ch);
    if (!action) {
        action = ColorAction::create();
        if (!action) return ToolResult::error("Failed to create ColorAction");
        action->m_colorID = ch;
        em->setColorAction(action, ch);
    }

    ccColor3B col = action->m_fromColor;
    if (auto hex = optString(args, "hex")) {
        std::string h = *hex;
        if (!h.empty() && h[0] == '#') h.erase(0, 1);
        if (h.size() == 6) {
            auto parseHexByte = [](std::string_view s) -> uint8_t {
                unsigned int v = 0;
                std::from_chars(s.data(), s.data() + s.size(), v, 16);
                return static_cast<uint8_t>(v & 0xFF);
            };
            col.r = parseHexByte(std::string_view(h).substr(0, 2));
            col.g = parseHexByte(std::string_view(h).substr(2, 2));
            col.b = parseHexByte(std::string_view(h).substr(4, 2));
        }
    }
    if (auto r = optInt(args, "r")) col.r = static_cast<GLubyte>(std::clamp(*r, 0, 255));
    if (auto g = optInt(args, "g")) col.g = static_cast<GLubyte>(std::clamp(*g, 0, 255));
    if (auto b = optInt(args, "b")) col.b = static_cast<GLubyte>(std::clamp(*b, 0, 255));

    action->m_fromColor = col;
    action->m_color = col;

    if (auto op = optDouble(args, "opacity")) {
        float clamped = static_cast<float>(std::clamp(*op, 0.0, 1.0));
        action->m_fromOpacity = clamped;
        action->m_currentOpacity = clamped;
    }
    if (auto bl = optBool(args, "blending")) action->m_blending = *bl;
    if (auto pc = optInt(args, "player_color")) action->m_playerColor = *pc;
    if (auto cid = optInt(args, "copy_id")) action->m_copyID = *cid;
    if (auto cop = optBool(args, "copy_opacity")) action->m_copyOpacity = *cop;

    em->calculateBaseActiveColors();
    em->processColors();
    if (editor->m_objects) {
        editor->updateObjectColors(editor->m_objects);
    }

    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"channel", ch},
        {"r", static_cast<int>(col.r)},
        {"g", static_cast<int>(col.g)},
        {"b", static_cast<int>(col.b)},
        {"opacity", action->m_fromOpacity},
        {"blending", action->m_blending},
    }), fmt::format("channel {} = rgb({},{},{})", ch, col.r, col.g, col.b));
}

ToolResult EditorEngine::getLevelSettings(matjson::Value const&) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);
    if (!editor->m_levelSettings) return ToolResult::error("LevelSettingsObject is unavailable");

    auto* s = editor->m_levelSettings;
    return ToolResult::ok(matjson::makeObject({
        {"start_mode", gamemodeIntToName(s->m_startMode)},
        {"start_mode_id", s->m_startMode},
        {"start_speed", speedEnumToName(s->m_startSpeed)},
        {"start_mini", s->m_startMini},
        {"start_dual", s->m_startDual},
        {"two_player", s->m_twoPlayerMode},
        {"platformer", s->m_platformerMode},
        {"mirror_mode", s->m_mirrorMode},
        {"reverse_gameplay", s->m_reverseGameplay},
        {"rotate_gameplay", s->m_rotateGameplay},
        {"is_flipped", s->m_isFlipped},
        {"background", s->m_backgroundIndex},
        {"ground", s->m_groundIndex},
        {"ground_line", s->m_groundLineIndex},
        {"middleground", s->m_middleGroundIndex},
        {"font", s->m_fontIndex},
        {"song_offset", s->m_songOffset},
        {"fade_in", s->m_fadeIn},
        {"fade_out", s->m_fadeOut},
        {"allow_multi_rotation", s->m_allowMultiRotation},
        {"allow_static_rotate", s->m_allowStaticRotate},
        {"enable_22_changes", s->m_enable22Changes},
        {"guideline_string", s->m_guidelineString},
        {"level_name", editor->m_level ? editor->m_level->m_levelName : std::string("")},
        {"audio_track", editor->m_level ? editor->m_level->m_audioTrack : 0},
        {"song_id", editor->m_level ? editor->m_level->m_songID : 0},
    }), "read level settings");
}

ToolResult EditorEngine::setLevelSettings(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);
    if (!editor->m_levelSettings) return ToolResult::error("LevelSettingsObject is unavailable");

    auto* s = editor->m_levelSettings;

    if (auto modeStr = optString(args, "start_mode")) {
        s->m_startMode = gamemodeNameToInt(*modeStr);
    } else if (auto modeInt = optInt(args, "start_mode")) {
        s->m_startMode = std::clamp(*modeInt, 0, 7);
    }

    if (auto spdStr = optString(args, "start_speed")) {
        s->m_startSpeed = static_cast<Speed>(speedNameToEnumInt(*spdStr));
    } else if (auto spdInt = optInt(args, "start_speed")) {
        s->m_startSpeed = static_cast<Speed>(std::clamp(*spdInt, 0, 4));
    }

    if (auto b = optBool(args, "start_mini")) s->m_startMini = *b;
    if (auto b = optBool(args, "start_dual")) s->m_startDual = *b;
    if (auto b = optBool(args, "two_player")) s->m_twoPlayerMode = *b;
    if (auto b = optBool(args, "platformer")) s->m_platformerMode = *b;
    if (auto b = optBool(args, "mirror_mode")) s->m_mirrorMode = *b;
    if (auto b = optBool(args, "reverse_gameplay")) s->m_reverseGameplay = *b;
    if (auto b = optBool(args, "rotate_gameplay")) s->m_rotateGameplay = *b;
    if (auto b = optBool(args, "is_flipped")) s->m_isFlipped = *b;
    if (auto i = optInt(args, "background")) s->m_backgroundIndex = std::max(0, *i);
    if (auto i = optInt(args, "ground")) s->m_groundIndex = std::max(0, *i);
    if (auto i = optInt(args, "ground_line")) s->m_groundLineIndex = std::max(0, *i);
    if (auto i = optInt(args, "middleground")) s->m_middleGroundIndex = std::max(0, *i);
    if (auto i = optInt(args, "font")) s->m_fontIndex = std::max(0, *i);
    if (auto f = optDouble(args, "song_offset")) s->m_songOffset = static_cast<float>(*f);
    if (auto b = optBool(args, "fade_in")) s->m_fadeIn = *b;
    if (auto b = optBool(args, "fade_out")) s->m_fadeOut = *b;
    if (auto b = optBool(args, "allow_multi_rotation")) s->m_allowMultiRotation = *b;
    if (auto b = optBool(args, "allow_static_rotate")) s->m_allowStaticRotate = *b;
    if (auto gs = optString(args, "guideline_string")) {
        s->m_guidelineString = *gs;
        s->m_guidelinesUpdated = true;
    }

    if (editor->m_level) {
        if (auto name = optString(args, "level_name"); name && !name->empty()) editor->m_level->m_levelName = *name;
        if (auto desc = optString(args, "level_desc")) editor->m_level->m_levelDesc = *desc;
        if (auto at = optInt(args, "audio_track")) editor->m_level->m_audioTrack = *at;
        if (auto sid = optInt(args, "song_id")) editor->m_level->m_songID = *sid;
    }

    editor->levelSettingsUpdated();
    return getLevelSettings(matjson::makeObject({}));
}

ToolResult EditorEngine::setEditorLayer(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    if (auto layer = optInt(args, "layer")) {
        editor->m_currentLayer = static_cast<short>(std::clamp(*layer, -1, 9999));
    }
    if (auto lockLayer = optInt(args, "lock_layer")) {
        if (*lockLayer >= 0 && *lockLayer < 10000) {
            if (editor->m_lockedLayers.size() <= static_cast<size_t>(*lockLayer)) {
                editor->m_lockedLayers.resize(static_cast<size_t>(*lockLayer) + 1, false);
            }
            editor->m_lockedLayers[static_cast<size_t>(*lockLayer)] = optBool(args, "locked").value_or(true);
        }
    }
    refreshEditorUi(editor);
    return ToolResult::ok(matjson::makeObject({
        {"current_layer", static_cast<int>(editor->m_currentLayer)},
    }), fmt::format("active layer {}", editor->m_currentLayer));
}

ToolResult EditorEngine::setEditorCamera(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);
    if (!editor->m_editorUI) return ToolResult::error("EditorUI is unavailable");

    double targetX = optDouble(args, "x").value_or(0.0);
    double targetY = optDouble(args, "y").value_or(120.0);
    bool hasTarget = args.contains("x") || args.contains("y");
    std::optional<double> zoom = optDouble(args, "zoom");

    // Focus automatically on a group, handles, or bounding region
    if (args.contains("focus_group") || args.contains("focus_handles")) {
        std::vector<uint64_t> handles = extractHandleList(args, "focus_handles");
        if (auto fg = optInt(args, "focus_group")) {
            if (editor->m_objects) {
                for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
                    if (obj && objectHasGroup(obj, *fg)) {
                        handles.push_back(ObjectRegistry::get().ensureHandle(obj));
                    }
                }
            }
        }
        auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);
        if (!resolved.empty()) {
            double minX = 1e18, maxX = -1e18, minY = 1e18, maxY = -1e18;
            for (auto const& [_h, obj] : resolved) {
                minX = std::min<double>(minX, obj->getPositionX());
                maxX = std::max<double>(maxX, obj->getPositionX());
                minY = std::min<double>(minY, obj->getPositionY());
                maxY = std::max<double>(maxY, obj->getPositionY());
            }
            targetX = (minX + maxX) * 0.5;
            targetY = (minY + maxY) * 0.5;
            hasTarget = true;
            if (!zoom) {
                auto win = CCDirector::sharedDirector()->getWinSize();
                double spanX = std::max(180.0, (maxX - minX) + 180.0);
                double spanY = std::max(120.0, (maxY - minY) + 150.0);
                double fitZoom = std::min(win.width / spanX, win.height / spanY);
                zoom = std::clamp(fitZoom, 0.15, 2.0);
            }
        }
    }

    if (zoom) {
        float clampedZoom = static_cast<float>(std::clamp(*zoom, 0.1, 4.0));
        editor->m_editorUI->updateZoom(clampedZoom);
    }

    if (hasTarget) {
        editor->m_editorUI->centerCameraOnPoint(CCPoint{
            static_cast<float>(targetX),
            static_cast<float>(targetY),
        });
        editor->m_editorUI->constrainGameLayerPosition(0.f, 0.f);
        editor->m_editorUI->updateSlider();
    }

    float actualZoom = editor->m_objectLayer ? editor->m_objectLayer->getScale() : 1.0f;
    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"x", targetX},
        {"y", targetY},
        {"zoom", actualZoom},
    }), fmt::format("camera ({:.0f}, {:.0f}) @ {:.2f}x", targetX, targetY, actualZoom));
}

ToolResult EditorEngine::captureViewport(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    // Optional temporary camera positioning before capture
    bool restoreCamera = optBool(args, "restore_camera").value_or(false);
    CCPoint savedLayerPos = editor->m_objectLayer ? editor->m_objectLayer->getPosition() : CCPoint{0, 0};
    float savedZoom = editor->m_objectLayer ? editor->m_objectLayer->getScale() : 1.0f;
    bool movedCamera = args.contains("x") || args.contains("y") || args.contains("zoom") ||
                       args.contains("focus_group") || args.contains("focus_handles");

    if (movedCamera) {
        (void) setEditorCamera(args);
    }

    bool hideUi = optBool(args, "hide_ui").value_or(true);
    bool uiWasVisible = editor->m_editorUI ? editor->m_editorUI->isVisible() : false;
    if (hideUi && editor->m_editorUI) {
        editor->m_editorUI->setVisible(false);
    }

    // Force visibility pass so offscreen objects moved into view are drawn cleanly
    editor->updateVisibility(0.f);

    auto winSize = CCDirector::sharedDirector()->getWinSize();
    int rtW = std::max(64, static_cast<int>(std::round(winSize.width)));
    int rtH = std::max(64, static_cast<int>(std::round(winSize.height)));

    Ref<CCRenderTexture> rt = CCRenderTexture::create(rtW, rtH);
    if (!rt) {
        if (hideUi && editor->m_editorUI) editor->m_editorUI->setVisible(uiWasVisible);
        return ToolResult::error("Failed to create CCRenderTexture for viewport capture");
    }

    rt->beginWithClear(0.05f, 0.06f, 0.10f, 1.0f);
    editor->visit();
    rt->end();

    // Restore editor UI & camera right after capture
    if (hideUi && editor->m_editorUI) {
        editor->m_editorUI->setVisible(uiWasVisible);
    }
    if (movedCamera && restoreCamera && editor->m_objectLayer && editor->m_editorUI) {
        editor->m_editorUI->updateZoom(savedZoom);
        editor->m_objectLayer->setPosition(savedLayerPos);
        editor->m_editorUI->updateSlider();
    }

    CCImage* img = rt->newCCImage(true);
    if (!img || !img->getData()) {
        delete img;
        return ToolResult::error("CCRenderTexture::newCCImage returned null image data");
    }

    uint32_t srcW = static_cast<uint32_t>(img->getWidth());
    uint32_t srcH = static_cast<uint32_t>(img->getHeight());
    std::vector<uint8_t> rgbaBuf;
    uint8_t const* rgbaPtr = nullptr;

    if (img->hasAlpha()) {
        rgbaPtr = img->getData();
    } else {
        // Expand RGB888 -> RGBA8888
        rgbaBuf.resize(static_cast<size_t>(srcW) * srcH * 4);
        uint8_t const* src = img->getData();
        for (size_t i = 0, n = static_cast<size_t>(srcW) * srcH; i < n; ++i) {
            rgbaBuf[i * 4 + 0] = src[i * 3 + 0];
            rgbaBuf[i * 4 + 1] = src[i * 3 + 1];
            rgbaBuf[i * 4 + 2] = src[i * 3 + 2];
            rgbaBuf[i * 4 + 3] = 255;
        }
        rgbaPtr = rgbaBuf.data();
    }

    uint32_t maxW = static_cast<uint32_t>(std::clamp(optInt(args, "max_width").value_or(1024), 128, 2560));
    uint32_t maxH = static_cast<uint32_t>(std::clamp(optInt(args, "max_height").value_or(640), 128, 1440));

    auto downsampled = PngEncoder::downsampleRgba(rgbaPtr, srcW, srcH, maxW, maxH, false);
    delete img;

    auto pngBytes = PngEncoder::encodeRgbaToPng(downsampled.pixels.data(), downsampled.width, downsampled.height);
    if (pngBytes.empty()) {
        return ToolResult::error("Failed to encode viewport capture as PNG");
    }

    std::string savedPath;
    if (auto saveFile = optString(args, "save_to_file"); saveFile && !saveFile->empty()) {
        auto dir = Mod::get()->getConfigDir() / "captures";
        (void) geode::utils::file::createDirectoryAll(dir);
        std::string safe = PrefabManager::sanitizeName(*saveFile);
        if (!safe.empty()) {
            auto fullPath = dir / (safe + ".png");
            auto wres = geode::utils::file::writeBinary(fullPath, pngBytes);
            if (wres) savedPath = fullPath.string();
        }
    }

    std::string b64 = GDObjectCodec::base64EncodeBytes(pngBytes.data(), pngBytes.size(), false);
    matjson::Value meta = matjson::makeObject({
        {"width", downsampled.width},
        {"height", downsampled.height},
        {"png_bytes", pngBytes.size()},
        {"hide_ui", hideUi},
        {"zoom", editor->m_objectLayer ? editor->m_objectLayer->getScale() : 1.0f},
    });
    if (!savedPath.empty()) meta["saved_path"] = savedPath;

    return ToolResult::okWithImage(
        std::move(meta),
        std::move(b64),
        fmt::format("captured {}x{} PNG ({} KB)", downsampled.width, downsampled.height, pngBytes.size() / 1024)
    );
}

ToolResult EditorEngine::analyzeLevel(matjson::Value const&) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    int totalObjects = 0;
    int triggerCount = 0;
    double minX = 1e18, maxX = -1e18, minY = 1e18, maxY = -1e18;
    std::map<int, int> objectIdHistogram;
    std::map<std::string, int> triggerHistogram;
    std::set<int> definedGroups;
    std::set<int> referencedTriggerGroups;
    std::map<int, std::vector<int>> spawnGraph; // source group -> target groups
    std::vector<matjson::Value> warnings;

    if (editor->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!obj) continue;
            ++totalObjects;
            objectIdHistogram[obj->m_objectID]++;

            double x = obj->getPositionX();
            double y = obj->getPositionY();
            minX = std::min(minX, x); maxX = std::max(maxX, x);
            minY = std::min(minY, y); maxY = std::max(maxY, y);

            auto objGroups = getGroupsOfObject(obj);
            for (int g : objGroups) definedGroups.insert(g);

            if (obj->m_isTrigger) {
                ++triggerCount;
                std::string tname = GDObjectCodec::triggerObjectIdToName(obj->m_objectID);
                triggerHistogram[tname]++;

                auto parsed = GDObjectCodec::parseObjectString(obj->getSaveString(editor));
                auto targets = GDObjectCodec::extractTriggerTargetGroups(parsed);
                for (int tg : targets) {
                    referencedTriggerGroups.insert(tg);
                    if (obj->m_objectID == 1268) {
                        for (int sg : objGroups) {
                            spawnGraph[sg].push_back(tg);
                        }
                    }
                }
            }
        }
    }

    // Check for triggers targeting groups that have 0 objects
    std::vector<matjson::Value> orphanTargets;
    for (int tg : referencedTriggerGroups) {
        if (!definedGroups.contains(tg)) {
            orphanTargets.push_back(tg);
        }
    }
    if (!orphanTargets.empty()) {
        warnings.push_back(matjson::makeObject({
            {"kind", "dangling_trigger_targets"},
            {"message", "Some triggers target group IDs with no objects assigned."},
            {"groups", orphanTargets},
        }));
    }
    if (totalObjects > 40000) {
        warnings.push_back(matjson::makeObject({
            {"kind", "high_object_count"},
            {"message", fmt::format("Level has {} objects (>40,000 may cause low-end lag; consider high_detail flag on deco).", totalObjects)},
        }));
    }

    // Top 15 most used object IDs
    std::vector<std::pair<int, int>> sortedIds(objectIdHistogram.begin(), objectIdHistogram.end());
    std::sort(sortedIds.begin(), sortedIds.end(), [](auto const& a, auto const& b) {
        return a.second > b.second;
    });
    std::vector<matjson::Value> topIds;
    for (size_t i = 0; i < std::min<size_t>(15, sortedIds.size()); ++i) {
        topIds.push_back(matjson::makeObject({{"id", sortedIds[i].first}, {"count", sortedIds[i].second}}));
    }

    matjson::Value trigCounts = matjson::makeObject({});
    for (auto const& [k, v] : triggerHistogram) trigCounts[k] = v;

    matjson::Value spawnGraphJson = matjson::makeObject({});
    for (auto const& [sg, tgs] : spawnGraph) {
        std::vector<matjson::Value> arr;
        for (int g : tgs) arr.push_back(g);
        spawnGraphJson[std::to_string(sg)] = std::move(arr);
    }

    double estSeconds = (totalObjects > 0)
        ? editor->timeForPos(CCPoint{static_cast<float>(maxX), 0.f}, 0, 0, false, 0)
        : 0.0;

    return ToolResult::ok(matjson::makeObject({
        {"object_count", totalObjects},
        {"trigger_count", triggerCount},
        {"unique_object_ids", objectIdHistogram.size()},
        {"used_group_count", definedGroups.size()},
        {"estimated_seconds", estSeconds},
        {"bounds", totalObjects > 0 ? matjson::makeObject({
            {"min_x", minX}, {"max_x", maxX}, {"min_y", minY}, {"max_y", maxY}
        }) : matjson::Value(nullptr)},
        {"top_object_ids", std::move(topIds)},
        {"triggers_by_type", std::move(trigCounts)},
        {"spawn_graph", std::move(spawnGraphJson)},
        {"warnings", std::move(warnings)},
    }), fmt::format("{} objects, {} triggers, {} warning(s)", totalObjects, triggerCount, warnings.size()));
}

ToolResult EditorEngine::inspectGridAscii(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    double startX = optDouble(args, "min_x").value_or(0.0);
    double startY = optDouble(args, "min_y").value_or(0.0);
    double cellSize = std::max(5.0, optDouble(args, "cell_size").value_or(30.0));
    int cols = std::clamp(optInt(args, "cols").value_or(60), 10, 120);
    int rows = std::clamp(optInt(args, "rows").value_or(20), 5, 50);

    std::vector<std::string> grid(static_cast<size_t>(rows), std::string(static_cast<size_t>(cols), '.'));

    auto glyphForObj = [](GameObject* obj) -> char {
        if (obj->m_isTrigger) return 'T';
        switch (obj->m_objectType) {
            case GameObjectType::Solid: return '#';
            case GameObjectType::Slope: return '/';
            case GameObjectType::Hazard:
            case GameObjectType::AnimatedHazard: return '^';
            case GameObjectType::YellowJumpRing:
            case GameObjectType::PinkJumpRing:
            case GameObjectType::RedJumpRing:
            case GameObjectType::GravityRing:
            case GameObjectType::GreenRing:
            case GameObjectType::DropRing:
            case GameObjectType::DashRing:
            case GameObjectType::GravityDashRing:
            case GameObjectType::SpiderOrb: return 'O';
            case GameObjectType::YellowJumpPad:
            case GameObjectType::PinkJumpPad:
            case GameObjectType::RedJumpPad:
            case GameObjectType::GravityPad:
            case GameObjectType::SpiderPad: return '_';
            case GameObjectType::CubePortal:
            case GameObjectType::ShipPortal:
            case GameObjectType::BallPortal:
            case GameObjectType::UfoPortal:
            case GameObjectType::WavePortal:
            case GameObjectType::RobotPortal:
            case GameObjectType::SpiderPortal:
            case GameObjectType::SwingPortal:
            case GameObjectType::InverseGravityPortal:
            case GameObjectType::NormalGravityPortal:
            case GameObjectType::MiniSizePortal:
            case GameObjectType::RegularSizePortal:
            case GameObjectType::DualPortal:
            case GameObjectType::SoloPortal: return 'P';
            case GameObjectType::UserCoin:
            case GameObjectType::SecretCoin: return '$';
            default: return '*';
        }
    };

    int drawn = 0;
    if (editor->m_objects) {
        for (auto* obj : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!obj) continue;
            int col = static_cast<int>(std::floor((obj->getPositionX() - startX) / cellSize));
            int row = static_cast<int>(std::floor((obj->getPositionY() - startY) / cellSize));
            if (col < 0 || col >= cols || row < 0 || row >= rows) continue;
            int displayRow = rows - 1 - row;
            char g = glyphForObj(obj);
            // Prioritize hazards/solids/portals over deco '*'
            char cur = grid[static_cast<size_t>(displayRow)][static_cast<size_t>(col)];
            if (cur == '.' || cur == '*' || cur == 'T') {
                grid[static_cast<size_t>(displayRow)][static_cast<size_t>(col)] = g;
            }
            ++drawn;
        }
    }

    std::string ascii;
    ascii.reserve(static_cast<size_t>(rows) * (cols + 12));
    for (int r = 0; r < rows; ++r) {
        double worldY = startY + (rows - 1 - r) * cellSize;
        ascii += fmt::format("{:5.0f}|{}\n", worldY, grid[static_cast<size_t>(r)]);
    }

    return ToolResult::ok(matjson::makeObject({
        {"min_x", startX},
        {"max_x", startX + cols * cellSize},
        {"min_y", startY},
        {"max_y", startY + rows * cellSize},
        {"cell_size", cellSize},
        {"objects_in_view", drawn},
        {"legend", "#=solid /=slope ^=hazard O=orb _=pad P=portal T=trigger $=coin *=deco .=empty"},
        {"ascii", ascii},
    }), fmt::format("grid {}x{} ({} objs)", cols, rows, drawn));
}

ToolResult EditorEngine::runLuaScript(matjson::Value const& args) {
    std::string code;
    if (auto c = optString(args, "code"); c && !c->empty()) {
        code = *c;
    } else if (auto scriptName = optString(args, "script_name"); scriptName && !scriptName->empty()) {
        std::string loadErr;
        auto loaded = PrefabManager::get().loadScript(*scriptName, loadErr);
        if (!loaded) return ToolResult::error(loadErr);
        code = *loaded;
    } else {
        return ToolResult::error("Provide either 'code' or 'script_name'");
    }

    bool dryRun = optBool(args, "dry_run").value_or(false);
    if (!dryRun) {
        std::string err;
        if (!requireEditor(err)) return ToolResult::error(err);
    }

    LuaExecutionOptions opts;
    opts.maxInstructions = std::min(
        getScriptInstructionBudget(),
        std::max(10000, optInt(args, "max_instructions").value_or(getScriptInstructionBudget()))
    );
    opts.maxObjects = std::min(
        getMaxBatchObjects(),
        std::max(100, optInt(args, "max_objects").value_or(getMaxBatchObjects()))
    );
    opts.dryRun = dryRun;
    if (args.contains("params") && args["params"].isObject()) {
        opts.params = args["params"];
    }

    GeodeLuaEditorBackend backend;
    auto execRes = LuaEngine::execute(code, backend, opts);
    ActivityLog::get().incrementScriptsRun();

    if (!execRes.ok) {
        matjson::Value errData = matjson::makeObject({
            {"ok", false},
            {"error", execRes.error},
            {"stdout", execRes.stdoutText},
            {"duration_ms", execRes.durationMs},
            {"instructions_executed", execRes.instructionsExecuted},
        });
        ToolResult r;
        r.isError = true;
        r.summary = execRes.error;
        r.structured = errData;
        r.content.push_back(ToolContentBlock::makeText(errData.dump(matjson::NO_INDENTATION)));
        return r;
    }

    std::vector<matjson::Value> handlesArr;
    handlesArr.reserve(execRes.createdHandles.size());
    for (uint64_t h : execRes.createdHandles) handlesArr.push_back(h);

    matjson::Value data = matjson::makeObject({
        {"ok", true},
        {"dry_run", dryRun},
        {"objects_placed", execRes.objectsPlaced},
        {"objects_modified", execRes.objectsModified},
        {"objects_deleted", execRes.objectsDeleted},
        {"handles", std::move(handlesArr)},
        {"stdout", execRes.stdoutText},
        {"result", execRes.returnValue},
        {"duration_ms", execRes.durationMs},
        {"instructions_executed", execRes.instructionsExecuted},
    });
    return ToolResult::ok(
        std::move(data),
        fmt::format("Lua {}: {} objs in {:.1f}ms", dryRun ? "dry-run" : "ran", execRes.objectsPlaced, execRes.durationMs)
    );
}

ToolResult EditorEngine::saveScript(matjson::Value const& args) {
    auto name = optString(args, "name");
    auto code = optString(args, "code");
    if (!name || name->empty() || !code) {
        return ToolResult::error("Provide 'name' and 'code'");
    }
    std::string err;
    if (!PrefabManager::get().saveScript(*name, *code, err)) {
        return ToolResult::error(err);
    }
    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"name", PrefabManager::sanitizeName(*name)},
        {"bytes", code->size()},
    }), fmt::format("saved script '{}'", *name));
}

ToolResult EditorEngine::listScripts(matjson::Value const&) {
    auto list = PrefabManager::get().listScripts();
    return ToolResult::ok(matjson::makeObject({
        {"count", list.size()},
        {"scripts", std::move(list)},
    }), fmt::format("{} saved script(s)", list.size()));
}

ToolResult EditorEngine::getScript(matjson::Value const& args) {
    auto name = optString(args, "name");
    if (!name || name->empty()) return ToolResult::error("Missing 'name'");
    std::string err;
    auto code = PrefabManager::get().loadScript(*name, err);
    if (!code) return ToolResult::error(err);
    return ToolResult::ok(matjson::makeObject({
        {"name", PrefabManager::sanitizeName(*name)},
        {"code", *code},
    }), fmt::format("loaded script '{}'", *name));
}

ToolResult EditorEngine::deleteScript(matjson::Value const& args) {
    auto name = optString(args, "name");
    if (!name || name->empty()) return ToolResult::error("Missing 'name'");
    std::string err;
    if (!PrefabManager::get().deleteScript(*name, err)) return ToolResult::error(err);
    return ToolResult::ok(matjson::makeObject({{"ok", true}, {"name", *name}}), fmt::format("deleted script '{}'", *name));
}

ToolResult EditorEngine::savePrefab(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto nameOpt = optString(args, "name");
    if (!nameOpt || nameOpt->empty()) return ToolResult::error("Missing prefab 'name'");

    auto handles = resolveTargetHandles(editor, args);
    if (handles.empty() && !args.contains("handles") && !args.contains("group")) {
        // Default to current selection when no target specified
        matjson::Value selArgs = matjson::makeObject({{"use_selection", true}});
        handles = resolveTargetHandles(editor, selArgs);
    }

    auto resolved = ObjectRegistry::get().resolveHandles(editor, handles);
    if (resolved.empty()) {
        return ToolResult::error("No objects selected or specified to save as prefab");
    }

    PrefabData prefab;
    prefab.name = PrefabManager::sanitizeName(*nameOpt);
    prefab.description = optString(args, "description").value_or("");

    std::set<int> groupsSet, colorsSet;
    double sumX = 0.0, sumY = 0.0;

    for (auto const& [_h, obj] : resolved) {
        std::string raw = obj->getSaveString(editor);
        auto parsed = GDObjectCodec::parseObjectString(raw);
        for (int g : GDObjectCodec::extractObjectGroups(parsed)) groupsSet.insert(g);
        for (int g : GDObjectCodec::extractTriggerTargetGroups(parsed)) groupsSet.insert(g);
        for (int c : GDObjectCodec::extractColorChannels(parsed)) colorsSet.insert(c);
        sumX += obj->getPositionX();
        sumY += obj->getPositionY();
        prefab.objects.push_back(std::move(raw));
    }

    prefab.anchorX = optDouble(args, "anchor_x").value_or(sumX / static_cast<double>(resolved.size()));
    prefab.anchorY = optDouble(args, "anchor_y").value_or(sumY / static_cast<double>(resolved.size()));
    prefab.usedGroups.assign(groupsSet.begin(), groupsSet.end());
    prefab.usedColors.assign(colorsSet.begin(), colorsSet.end());

    std::string saveErr;
    if (!PrefabManager::get().savePrefab(prefab, saveErr)) {
        return ToolResult::error(saveErr);
    }

    return ToolResult::ok(matjson::makeObject({
        {"ok", true},
        {"name", prefab.name},
        {"object_count", prefab.objects.size()},
        {"anchor_x", prefab.anchorX},
        {"anchor_y", prefab.anchorY},
        {"used_groups_count", prefab.usedGroups.size()},
    }), fmt::format("saved prefab '{}' ({} objs)", prefab.name, prefab.objects.size()));
}

ToolResult EditorEngine::stampPrefab(matjson::Value const& args) {
    std::string err;
    auto* editor = requireEditor(err);
    if (!editor) return ToolResult::error(err);

    auto nameOpt = optString(args, "name");
    if (!nameOpt || nameOpt->empty()) return ToolResult::error("Missing prefab 'name'");

    GeodeLuaEditorBackend backend;
    std::string stampErr;
    auto transformed = backend.buildPrefabStampRaw(*nameOpt, args, stampErr);
    if (!stampErr.empty()) return ToolResult::error(stampErr);

    return placeRawObjectString(
        GDObjectCodec::joinObjectBatch(transformed),
        optBool(args, "select").value_or(false)
    );
}

ToolResult EditorEngine::listPrefabs(matjson::Value const&) {
    auto list = PrefabManager::get().listPrefabs();
    return ToolResult::ok(matjson::makeObject({
        {"count", list.size()},
        {"prefabs", std::move(list)},
    }), fmt::format("{} prefab(s)", list.size()));
}

ToolResult EditorEngine::deletePrefab(matjson::Value const& args) {
    auto name = optString(args, "name");
    if (!name || name->empty()) return ToolResult::error("Missing prefab 'name'");
    std::string err;
    if (!PrefabManager::get().deletePrefab(*name, err)) return ToolResult::error(err);
    return ToolResult::ok(matjson::makeObject({{"ok", true}, {"name", *name}}), fmt::format("deleted prefab '{}'", *name));
}

// Helper for concise JSON Schema construction
namespace {
matjson::Value schemaObj(
    std::vector<std::pair<std::string, matjson::Value>> props,
    std::vector<std::string> required = {}
) {
    matjson::Value p = matjson::makeObject({});
    for (auto& [k, v] : props) p[k] = std::move(v);
    std::vector<matjson::Value> req;
    for (auto& r : required) req.push_back(std::move(r));
    return matjson::makeObject({
        {"type", "object"},
        {"properties", std::move(p)},
        {"required", std::move(req)},
    });
}

matjson::Value sProp(std::string type, std::string desc) {
    return matjson::makeObject({{"type", std::move(type)}, {"description", std::move(desc)}});
}

matjson::Value sArr(std::string itemType, std::string desc) {
    return matjson::makeObject({
        {"type", "array"},
        {"items", matjson::makeObject({{"type", std::move(itemType)}})},
        {"description", std::move(desc)},
    });
}
} // namespace

void EditorEngine::registerAllToolsAndResources() {
    auto& reg = ToolRegistry::get();
    reg.registerBuiltInDocsAndPrompts();

    // --- Live MCP Resources ---
    reg.registerResource({
        "gd://status",
        "Live Geometry Dash Editor Status",
        "Current server status, active editor level name, object count, selection count, zoom, and stats.",
        "application/json",
        [this]() {
            return matjson::makeObject({
                {"uri", "gd://status"},
                {"mimeType", "application/json"},
                {"text", getEditorState(matjson::makeObject({})).structured.dump(2)},
            });
        }
    });

    reg.registerResource({
        "gd://level/summary",
        "Active Level Analysis Summary",
        "Object histogram, trigger graph, bounds, estimated duration, and validation warnings for the active editor level.",
        "application/json",
        [this]() {
            return matjson::makeObject({
                {"uri", "gd://level/summary"},
                {"mimeType", "application/json"},
                {"text", analyzeLevel(matjson::makeObject({})).structured.dump(2)},
            });
        }
    });

    reg.registerResource({
        "gd://level/colors",
        "Active Level Color Channels",
        "All configured color channels in the active level.",
        "application/json",
        [this]() {
            return matjson::makeObject({
                {"uri", "gd://level/colors"},
                {"mimeType", "application/json"},
                {"text", getColorChannels(matjson::makeObject({})).structured.dump(2)},
            });
        }
    });

    reg.registerResource({
        "gd://level/settings",
        "Active Level Settings",
        "Gamemode, speed, background, ground, platformer, and audio settings of the active level.",
        "application/json",
        [this]() {
            return matjson::makeObject({
                {"uri", "gd://level/settings"},
                {"mimeType", "application/json"},
                {"text", getLevelSettings(matjson::makeObject({})).structured.dump(2)},
            });
        }
    });

    // --- Lifecycle & Navigation Tools ---
    reg.registerTool({
        "get_editor_state",
        "Inspect whether the GD Level Editor is open and return level metadata, object count, selection count, camera zoom, undo depth, and length.",
        schemaObj({}),
        true,
        [this](auto const& a) { return getEditorState(a); }
    });

    reg.registerTool({
        "list_local_levels",
        "List the user's saved local Geometry Dash editor levels with index, name, object count, and audio track.",
        schemaObj({
            {"search", sProp("string", "Optional case-insensitive substring filter on level name")},
            {"limit", sProp("integer", "Max levels to return (default 50)")},
            {"offset", sProp("integer", "Pagination offset")},
        }),
        true,
        [this](auto const& a) { return listLocalLevels(a); }
    });

    reg.registerTool({
        "create_and_open_level",
        "Create a brand-new local Geometry Dash level and immediately open it in the Level Editor.",
        schemaObj({
            {"name", sProp("string", "Name for the new level")},
            {"description", sProp("string", "Level description")},
            {"audio_track", sProp("integer", "Official GD song index (0=Stereo Madness .. 21=Dash)")},
            {"song_id", sProp("integer", "Optional Newgrounds custom song ID")},
        }),
        false,
        [this](auto const& a) { return createAndOpenLevel(a); }
    });

    reg.registerTool({
        "open_local_level",
        "Open an existing local Geometry Dash level in the Level Editor by index or exact name.",
        schemaObj({
            {"index", sProp("integer", "0-based index from list_local_levels")},
            {"name", sProp("string", "Exact local level name (case-insensitive)")},
        }),
        false,
        [this](auto const& a) { return openLocalLevel(a); }
    });

    reg.registerTool({
        "save_level",
        "Save the currently open Geometry Dash editor level.",
        schemaObj({}),
        false,
        [this](auto const& a) { return saveLevel(a); }
    });

    reg.registerTool({
        "export_level_string",
        "Export the active level's raw GD 2.2 level string (settings header + semicolon-separated object strings).",
        schemaObj({
            {"objects_only", sProp("boolean", "If true, omit the kS/kA header and return only object entries")},
            {"max_chars", sProp("integer", "Optional truncation limit in characters")},
        }),
        true,
        [this](auto const& a) { return exportLevelString(a); }
    });

    reg.registerTool({
        "import_level_string",
        "Import raw GD 2.2 semicolon-separated object strings into the active level, optionally clearing existing objects first.",
        schemaObj({
            {"objects_string", sProp("string", "Raw GD object string(s) or full level string")},
            {"clear_existing", sProp("boolean", "If true, delete all existing objects before importing")},
            {"select", sProp("boolean", "Select newly imported objects")},
        }, {"objects_string"}),
        false,
        [this](auto const& a) { return importLevelString(a); }
    });

    reg.registerTool({
        "undo",
        "Undo the last N editor actions using Geometry Dash's native undo stack.",
        schemaObj({{"steps", sProp("integer", "Number of undo steps (default 1)")}}),
        false,
        [this](auto const& a) { return undoAction(a); }
    });

    reg.registerTool({
        "redo",
        "Redo the last N undone editor actions.",
        schemaObj({{"steps", sProp("integer", "Number of redo steps (default 1)")}}),
        false,
        [this](auto const& a) { return redoAction(a); }
    });

    reg.registerTool({
        "playtest_control",
        "Control editor playtesting or music playback (start, stop, pause, resume, playback).",
        schemaObj({{"action", sProp("string", "One of: start, stop, pause, resume, playback")}}, {"action"}),
        false,
        [this](auto const& a) { return playtestControl(a); }
    });

    // --- Batch CRUD & Transforms ---
    reg.registerTool({
        "place_objects",
        "Place a batch of up to 15,000 GD objects atomically (single Ctrl+Z undo step). Returns stable 64-bit handles for every placed object.",
        schemaObj({
            {"objects", matjson::makeObject({
                {"type", "array"},
                {"description", "Array of object specs: {id, x, y, rot?, scale?, scale_x?, scale_y?, flip_x?, flip_y?, layer?, layer2?, color1?, color2?, z_layer?, z_order?, groups?, text?, no_glow?, dont_fade?, dont_enter?, high_detail?, hide?, no_touch?, passable?, hsv1?, hsv2?, props?, raw?}"},
                {"items", matjson::makeObject({{"type", "object"}})},
            })},
            {"select", sProp("boolean", "If true, select the newly placed objects")},
        }, {"objects"}),
        false,
        [this](auto const& a) { return placeObjects(a); }
    });

    reg.registerTool({
        "modify_objects",
        "Modify properties of existing objects by handles, group, or selection. Supports per-object `modifications: [{handle, ...}]` or bulk `handles`/`group`/`use_selection` + shared `patch`.",
        schemaObj({
            {"modifications", matjson::makeObject({
                {"type", "array"},
                {"description", "Per-object patches: [{handle, x?, y?, dx?, dy?, rot?, drot?, scale_x?, scale_y?, flip_x?, flip_y?, layer?, z_layer?, z_order?, color1?, color2?, groups?, add_groups?, remove_groups?, text?, no_glow?, hide?, props?}]"},
                {"items", matjson::makeObject({{"type", "object"}})},
            })},
            {"handles", sArr("integer", "Target handles when using shared 'patch'")},
            {"group", sProp("integer", "Target group ID when using shared 'patch'")},
            {"use_selection", sProp("boolean", "Target currently selected objects when using shared 'patch'")},
            {"patch", sProp("object", "Shared property patch applied to all targeted objects")},
        }),
        false,
        [this](auto const& a) { return modifyObjects(a); }
    });

    reg.registerTool({
        "delete_objects",
        "Delete objects atomically by handles, group, selection, spatial region, object_id, or editor layer.",
        schemaObj({
            {"handles", sArr("integer", "Handles to delete")},
            {"group", sProp("integer", "Delete all objects in this group ID")},
            {"use_selection", sProp("boolean", "Delete currently selected objects")},
            {"region", sProp("object", "Spatial box {min_x?, max_x?, min_y?, max_y?}")},
            {"object_id", sProp("integer", "Filter deletions by GD object ID")},
            {"layer", sProp("integer", "Filter deletions by editor layer")},
        }),
        false,
        [this](auto const& a) { return deleteObjects(a); }
    });

    reg.registerTool({
        "duplicate_objects",
        "Duplicate objects 1..200 times with progressive translation, rotation, and optional automatic fresh group ID remapping (so duplicated trigger rigs work independently!).",
        schemaObj({
            {"handles", sArr("integer", "Source object handles")},
            {"group", sProp("integer", "Source group ID")},
            {"use_selection", sProp("boolean", "Duplicate currently selected objects")},
            {"count", sProp("integer", "Number of copies to create (default 1)")},
            {"dx", sProp("number", "X offset per copy")},
            {"dy", sProp("number", "Y offset per copy")},
            {"drot", sProp("number", "Clockwise rotation degrees per copy")},
            {"pivot_x", sProp("number", "Optional rotation pivot X")},
            {"pivot_y", sProp("number", "Optional rotation pivot Y")},
            {"auto_remap_groups", sProp("boolean", "Auto-allocate fresh non-colliding group IDs for each copy (updates triggers too!)")},
            {"group_offset_step", sProp("integer", "Fixed group ID increment per copy")},
            {"color_offset_step", sProp("integer", "Fixed color channel increment per copy")},
            {"select", sProp("boolean", "Select created copies")},
        }),
        false,
        [this](auto const& a) { return duplicateObjects(a); }
    });

    reg.registerTool({
        "transform_objects",
        "Apply geometric transformations to objects: translate, rotate, scale, flip_x, flip_y, align_x, align_y, distribute_x, distribute_y, or snap_grid.",
        schemaObj({
            {"operation", sProp("string", "translate, rotate, scale, flip_x, flip_y, align_x, align_y, distribute_x, distribute_y, snap_grid")},
            {"handles", sArr("integer", "Target object handles")},
            {"group", sProp("integer", "Target group ID")},
            {"use_selection", sProp("boolean", "Transform currently selected objects")},
            {"dx", sProp("number", "Delta X for translate")},
            {"dy", sProp("number", "Delta Y for translate")},
            {"degrees", sProp("number", "Clockwise rotation degrees for rotate")},
            {"scale", sProp("number", "Uniform scale factor")},
            {"scale_x", sProp("number", "X scale factor")},
            {"scale_y", sProp("number", "Y scale factor")},
            {"pivot_x", sProp("number", "Optional pivot X (defaults to selection center)")},
            {"pivot_y", sProp("number", "Optional pivot Y (defaults to selection center)")},
            {"lock_rotation", sProp("boolean", "Keep individual object orientation while orbiting around pivot")},
            {"lock_position", sProp("boolean", "Scale objects in-place without moving centers")},
            {"grid_size", sProp("number", "Grid cell size for snap_grid (default 30)")},
            {"grid_offset", sProp("number", "Grid center offset for snap_grid (default 15)")},
        }, {"operation"}),
        false,
        [this](auto const& a) { return transformObjects(a); }
    });

    // --- Query & Catalog ---
    reg.registerTool({
        "query_objects",
        "Query live editor objects by spatial bounds, object ID, group ID, editor layer, color channel, Z-layer, trigger status, or selection with pagination.",
        schemaObj({
            {"min_x", sProp("number", "Minimum X")},
            {"max_x", sProp("number", "Maximum X")},
            {"min_y", sProp("number", "Minimum Y")},
            {"max_y", sProp("number", "Maximum Y")},
            {"id", sProp("integer", "Filter by GD object ID")},
            {"group", sProp("integer", "Filter by group ID")},
            {"layer", sProp("integer", "Filter by editor layer")},
            {"color", sProp("integer", "Filter by base or detail color channel")},
            {"z_layer", sProp("integer", "Filter by Z-layer integer")},
            {"triggers_only", sProp("boolean", "Return only trigger objects")},
            {"selected_only", sProp("boolean", "Return only selected objects")},
            {"include_props", sProp("boolean", "Include raw GD object save string")},
            {"limit", sProp("integer", "Max results (default 200, max 2000)")},
            {"offset", sProp("integer", "Pagination offset")},
        }),
        true,
        [this](auto const& a) { return queryObjects(a); }
    });

    reg.registerTool({
        "get_object_details",
        "Inspect complete decoded properties and raw GD property maps for specific handles, group, or selection.",
        schemaObj({
            {"handles", sArr("integer", "Object handles to inspect")},
            {"group", sProp("integer", "Inspect all objects in group")},
            {"use_selection", sProp("boolean", "Inspect currently selected objects")},
        }),
        true,
        [this](auto const& a) { return getObjectDetails(a); }
    });

    reg.registerTool({
        "select_objects",
        "Update the editor's active object selection (replace, add, clear, or all).",
        schemaObj({
            {"mode", sProp("string", "replace (default), add, clear, or all")},
            {"handles", sArr("integer", "Handles to select")},
            {"group", sProp("integer", "Group ID to select")},
        }),
        false,
        [this](auto const& a) { return selectObjects(a); }
    });

    reg.registerTool({
        "search_object_catalog",
        "Search curated Geometry Dash object IDs and all 4000+ live ObjectToolbox sprites by keyword, category (blocks, slopes, hazards, portals, orbs, pads, deco, triggers), or ID.",
        schemaObj({
            {"query", sProp("string", "Keyword, sprite frame substring, or object ID")},
            {"category", sProp("string", "Optional curated category filter")},
            {"limit", sProp("integer", "Max results (default 50)")},
        }),
        true,
        [this](auto const& a) { return searchObjectCatalog(a); }
    });

    // --- Triggers & Music Sync ---
    reg.registerTool({
        "create_trigger",
        "Place a configured GD 2.1/2.2 trigger by name (move, color, pulse, alpha, toggle, spawn, rotate, scale, follow, shake, stop, pickup, instant_count, random, camera_zoom, camera_static, camera_offset, camera_rotate, timewarp, end, etc.). Supports `at_time` for automatic music-sync X placement!",
        schemaObj({
            {"type", sProp("string", "Trigger name (e.g. move, color, pulse, alpha, toggle, spawn, rotate, scale, shake, camera_zoom, timewarp)")},
            {"x", sProp("number", "X coordinate (optional if at_time is provided)")},
            {"y", sProp("number", "Y coordinate (default 345 when using at_time)")},
            {"at_time", sProp("number", "Song timestamp in seconds; computes exact X via GD speed portals")},
            {"target_group", sProp("integer", "Target group ID")},
            {"target_channel", sProp("integer", "Target color channel (for color/pulse triggers)")},
            {"center_group", sProp("integer", "Center pivot group (for rotate/scale triggers)")},
            {"duration", sProp("number", "Effect duration in seconds")},
            {"easing", sProp("string", "Easing name (none, ease_in_out, sine_out, exponential_out, elastic_out, back_out, bounce_out, etc.)")},
            {"dx", sProp("number", "Move X offset in GD units (30 = 1 block)")},
            {"dy", sProp("number", "Move Y offset in GD units")},
            {"degrees", sProp("number", "Rotation degrees")},
            {"r", sProp("integer", "Red 0..255")},
            {"g", sProp("integer", "Green 0..255")},
            {"b", sProp("integer", "Blue 0..255")},
            {"opacity", sProp("number", "Opacity 0..1")},
            {"blending", sProp("boolean", "Enable additive blending")},
            {"zoom", sProp("number", "Camera zoom multiplier")},
            {"delay", sProp("number", "Spawn trigger delay in seconds")},
            {"activate", sProp("boolean", "Activate group flag (toggle / count)")},
            {"spawn_triggered", sProp("boolean", "Fire via Spawn trigger")},
            {"touch_triggered", sProp("boolean", "Fire on player touch")},
            {"multi_trigger", sProp("boolean", "Allow repeated triggering")},
            {"groups", sArr("integer", "Group IDs assigned to the trigger itself")},
            {"props", sProp("object", "Additional raw GD trigger property overrides")},
        }, {"type"}),
        false,
        [this](auto const& a) { return createTrigger(a); }
    });

    reg.registerTool({
        "create_trigger_chain",
        "Build a complete ordered Spawn-trigger sequence (or looping animation!) with automatically allocated step group IDs and chained Spawn delays.",
        schemaObj({
            {"x", sProp("number", "Start X coordinate")},
            {"y", sProp("number", "Base Y coordinate (default 375)")},
            {"at_time", sProp("number", "Optional song timestamp in seconds for chain start")},
            {"initial_delay", sProp("number", "Delay before step 0 fires (default 0)")},
            {"loop", sProp("boolean", "If true, last step loops back to step 0 continuously")},
            {"loop_delay", sProp("number", "Delay before looping back to step 0")},
            {"create_starter", sProp("boolean", "Create initial entry Spawn trigger (default true)")},
            {"starter_group", sProp("integer", "Optional group ID making the starter spawn-triggered too")},
            {"steps", matjson::makeObject({
                {"type", "array"},
                {"description", "Ordered steps; each step is either a trigger object {type, ..., delay_after?} or {triggers: [...], delay_after?}"},
                {"items", matjson::makeObject({{"type", "object"}})},
            })},
        }, {"steps"}),
        false,
        [this](auto const& a) { return createTriggerChain(a); }
    });

    reg.registerTool({
        "time_position_convert",
        "Convert between song time (seconds), GD X position, or generate exact BPM beat-to-X tables respecting all speed portals in the level.",
        schemaObj({
            {"seconds", sProp("number", "Convert song seconds -> X coordinate")},
            {"x", sProp("number", "Convert X coordinate -> song seconds")},
            {"bpm", sProp("number", "Generate beat grid X coordinates for this BPM")},
            {"offset_seconds", sProp("number", "Song beat-0 offset in seconds")},
            {"start_beat", sProp("integer", "First beat index (default 0)")},
            {"beat_count", sProp("integer", "Number of beats to compute (default 16)")},
            {"beat_step", sProp("number", "Beat subdivision step (e.g. 0.5 for eighth notes, 1.0 for quarter notes)")},
        }),
        true,
        [this](auto const& a) { return timePositionConvert(a); }
    });

    // --- IDs, Colors & Settings ---
    reg.registerTool({
        "allocate_ids",
        "Allocate 1..100 guaranteed-free IDs using GD's native allocators (group, color, item, block, timer, control, editor_layer, order_channel, enter_channel, area_effect, sfx, sfx_group, gradient) and optionally name them.",
        schemaObj({
            {"type", sProp("string", "group (default), color, item, block, timer, control, editor_layer, order_channel, enter_channel, area_effect, sfx, sfx_group, gradient")},
            {"count", sProp("integer", "How many distinct free IDs to allocate (default 1)")},
            {"name_prefix", sProp("string", "Optional readable label prefix stored in GD 2.2 group/item/block names")},
            {"names", sArr("string", "Optional per-ID explicit names")},
        }),
        false,
        [this](auto const& a) { return allocateIds(a); }
    });

    reg.registerTool({
        "list_used_ids",
        "List all currently used group IDs (with names and object counts), color channels, and editor layers.",
        schemaObj({}),
        true,
        [this](auto const& a) { return listUsedIds(a); }
    });

    reg.registerTool({
        "get_color_channels",
        "Inspect active level color channels (RGB, opacity, blending, copy ID).",
        schemaObj({{"channels", sArr("integer", "Optional specific channel IDs to inspect; omit for all active channels")}}),
        true,
        [this](auto const& a) { return getColorChannels(a); }
    });

    reg.registerTool({
        "set_color_channel",
        "Configure a color channel (1..999 or 1000=BG, 1001=G1, 1002=Line, 1003=3DL, 1004=Obj, 1009=G2) with RGB or hex color, opacity, and blending.",
        schemaObj({
            {"channel", sProp("integer", "Color channel ID")},
            {"hex", sProp("string", "Optional #RRGGBB hex color")},
            {"r", sProp("integer", "Red 0..255")},
            {"g", sProp("integer", "Green 0..255")},
            {"b", sProp("integer", "Blue 0..255")},
            {"opacity", sProp("number", "Opacity 0.0..1.0")},
            {"blending", sProp("boolean", "Additive blending on/off")},
            {"player_color", sProp("integer", "0=none, 1=P1, 2=P2")},
            {"copy_id", sProp("integer", "Copy another color channel ID")},
            {"copy_opacity", sProp("boolean", "Also copy opacity")},
        }, {"channel"}),
        false,
        [this](auto const& a) { return setColorChannel(a); }
    });

    reg.registerTool({
        "get_level_settings",
        "Read the active level's settings (start gamemode, speed, mini, dual, platformer, background, ground, middleground, font, song offset, guidelines).",
        schemaObj({}),
        true,
        [this](auto const& a) { return getLevelSettings(a); }
    });

    reg.registerTool({
        "set_level_settings",
        "Update active level settings (start_mode, start_speed, start_mini, start_dual, two_player, platformer, background, ground, ground_line, middleground, font, song_offset, fade_in, fade_out, level_name, audio_track, song_id).",
        schemaObj({
            {"start_mode", sProp("string", "cube, ship, ball, ufo, wave, robot, spider, swing")},
            {"start_speed", sProp("string", "slow, normal, fast, faster, fastest")},
            {"start_mini", sProp("boolean", "Start mini")},
            {"start_dual", sProp("boolean", "Start dual")},
            {"two_player", sProp("boolean", "2-player mode")},
            {"platformer", sProp("boolean", "Platformer mode")},
            {"background", sProp("integer", "Background index")},
            {"ground", sProp("integer", "Ground texture index")},
            {"ground_line", sProp("integer", "Ground line index")},
            {"middleground", sProp("integer", "Middleground index")},
            {"font", sProp("integer", "Text font index")},
            {"song_offset", sProp("number", "Song start offset in seconds")},
            {"fade_in", sProp("boolean", "Music fade in")},
            {"fade_out", sProp("boolean", "Music fade out")},
            {"level_name", sProp("string", "Rename level")},
            {"audio_track", sProp("integer", "Official GD song index")},
            {"song_id", sProp("integer", "Custom Newgrounds song ID")},
        }),
        false,
        [this](auto const& a) { return setLevelSettings(a); }
    });

    reg.registerTool({
        "set_editor_layer",
        "Switch the active editor layer (-1 = All) or lock/unlock a specific editor layer.",
        schemaObj({
            {"layer", sProp("integer", "Layer index (-1 for All)")},
            {"lock_layer", sProp("integer", "Optional layer index to lock/unlock")},
            {"locked", sProp("boolean", "Lock state for lock_layer")},
        }),
        false,
        [this](auto const& a) { return setEditorLayer(a); }
    });

    // --- Camera, Vision & Diagnostics ---
    reg.registerTool({
        "set_editor_camera",
        "Move and zoom the editor camera to coordinates (x, y) or automatically frame a group/handles.",
        schemaObj({
            {"x", sProp("number", "World X to center on")},
            {"y", sProp("number", "World Y to center on")},
            {"zoom", sProp("number", "Editor zoom level (0.1 .. 4.0)")},
            {"focus_group", sProp("integer", "Automatically center & fit camera around all objects in this group")},
            {"focus_handles", sArr("integer", "Automatically center & fit camera around these object handles")},
        }),
        false,
        [this](auto const& a) { return setEditorCamera(a); }
    });

    reg.registerTool({
        "capture_viewport",
        "Capture a live OpenGL PNG screenshot of the Geometry Dash editor viewport and return it directly as an MCP image block for visual inspection!",
        schemaObj({
            {"x", sProp("number", "Optional world X to pan to before capturing")},
            {"y", sProp("number", "Optional world Y to pan to before capturing")},
            {"zoom", sProp("number", "Optional zoom level before capturing")},
            {"focus_group", sProp("integer", "Optional group ID to frame before capturing")},
            {"focus_handles", sArr("integer", "Optional handles to frame before capturing")},
            {"restore_camera", sProp("boolean", "Restore previous camera position/zoom after capture")},
            {"hide_ui", sProp("boolean", "Hide editor toolbars for a clean level view (default true)")},
            {"max_width", sProp("integer", "Max output PNG width in pixels (default 1024)")},
            {"max_height", sProp("integer", "Max output PNG height in pixels (default 640)")},
            {"save_to_file", sProp("string", "Optional filename (without .png) to also save into mod config/captures/")},
        }),
        true,
        [this](auto const& a) { return captureViewport(a); }
    });

    reg.registerTool({
        "analyze_level",
        "Run comprehensive static analysis on the active level: object/trigger histograms, bounds, estimated length, spawn trigger graph, and dangling-target warnings.",
        schemaObj({}),
        true,
        [this](auto const& a) { return analyzeLevel(a); }
    });

    reg.registerTool({
        "inspect_grid_ascii",
        "Render a compact ASCII spatial grid of any region of the level showing solids (#), slopes (/), hazards (^), orbs (O), pads (_), portals (P), triggers (T), coins ($), and deco (*).",
        schemaObj({
            {"min_x", sProp("number", "Left world X bound (default 0)")},
            {"min_y", sProp("number", "Bottom world Y bound (default 0)")},
            {"cell_size", sProp("number", "World units per character cell (default 30 = 1 block)")},
            {"cols", sProp("integer", "Grid width in characters (default 60)")},
            {"rows", sProp("integer", "Grid height in lines (default 20)")},
        }),
        true,
        [this](auto const& a) { return inspectGridAscii(a); }
    });

    // --- Sandboxed Lua 5.4 Scripting ---
    reg.registerTool({
        "run_lua_script",
        "Execute a procedural Lua 5.4 script inside a sandboxed VM with gd.*, geom.*, color.*, and prefab.* libraries. All placements commit as ONE atomic undo step. Supports dry_run and injected PARAMS table.",
        schemaObj({
            {"code", sProp("string", "Inline Lua 5.4 source code to execute")},
            {"script_name", sProp("string", "Alternatively, name of a saved script from list_scripts")},
            {"params", sProp("object", "Optional JSON object exposed to Lua as the global PARAMS table")},
            {"dry_run", sProp("boolean", "If true, simulate execution and report object counts/stdout without touching the level")},
            {"max_instructions", sProp("integer", "Optional instruction limit override")},
            {"max_objects", sProp("integer", "Optional object cap override")},
        }),
        false,
        [this](auto const& a) { return runLuaScript(a); }
    });

    reg.registerTool({
        "save_script",
        "Save a reusable Lua 5.4 procedural generator script to disk so it can be run by agents or from the in-game Ctrl+Shift+M panel.",
        schemaObj({
            {"name", sProp("string", "Script name (alphanumeric, _, -)")},
            {"code", sProp("string", "Lua 5.4 source code")},
        }, {"name", "code"}),
        false,
        [this](auto const& a) { return saveScript(a); }
    });

    reg.registerTool({
        "list_scripts",
        "List all saved Lua 5.4 scripts available on disk.",
        schemaObj({}),
        true,
        [this](auto const& a) { return listScripts(a); }
    });

    reg.registerTool({
        "get_script",
        "Read the source code of a saved Lua 5.4 script.",
        schemaObj({{"name", sProp("string", "Saved script name")}}, {"name"}),
        true,
        [this](auto const& a) { return getScript(a); }
    });

    reg.registerTool({
        "delete_script",
        "Delete a saved Lua 5.4 script from disk.",
        schemaObj({{"name", sProp("string", "Saved script name")}}, {"name"}),
        false,
        [this](auto const& a) { return deleteScript(a); }
    });

    // --- Reusable Prefabs ---
    reg.registerTool({
        "save_prefab",
        "Save a set of objects (by handles, group, or current selection) as a reusable JSON prefab on disk with anchor origin and tracked groups/colors.",
        schemaObj({
            {"name", sProp("string", "Prefab name")},
            {"description", sProp("string", "Short description of the prefab")},
            {"handles", sArr("integer", "Handles to capture")},
            {"group", sProp("integer", "Group ID to capture")},
            {"use_selection", sProp("boolean", "Capture currently selected objects (default if neither handles nor group given)")},
            {"anchor_x", sProp("number", "Optional custom origin X (defaults to centroid)")},
            {"anchor_y", sProp("number", "Optional custom origin Y (defaults to centroid)")},
        }, {"name"}),
        false,
        [this](auto const& a) { return savePrefab(a); }
    });

    reg.registerTool({
        "stamp_prefab",
        "Instantiate a saved prefab at (x, y) with rotation, scale, flip, layer override, and optional automatic fresh group ID remapping.",
        schemaObj({
            {"name", sProp("string", "Saved prefab name")},
            {"x", sProp("number", "Destination X for prefab anchor")},
            {"y", sProp("number", "Destination Y for prefab anchor")},
            {"rot", sProp("number", "Clockwise rotation degrees")},
            {"scale", sProp("number", "Uniform scale multiplier")},
            {"scale_x", sProp("number", "X scale multiplier")},
            {"scale_y", sProp("number", "Y scale multiplier")},
            {"flip_x", sProp("boolean", "Mirror horizontally")},
            {"flip_y", sProp("boolean", "Mirror vertically")},
            {"auto_remap_groups", sProp("boolean", "Auto-allocate fresh non-colliding group IDs for all groups/triggers inside the prefab")},
            {"group_offset", sProp("integer", "Fixed group ID offset")},
            {"color_offset", sProp("integer", "Fixed color channel offset")},
            {"layer", sProp("integer", "Override editor layer")},
            {"add_group", sProp("integer", "Also add this group ID to every stamped object")},
            {"select", sProp("boolean", "Select newly stamped objects")},
        }, {"name"}),
        false,
        [this](auto const& a) { return stampPrefab(a); }
    });

    reg.registerTool({
        "list_prefabs",
        "List all saved reusable prefabs on disk.",
        schemaObj({}),
        true,
        [this](auto const& a) { return listPrefabs(a); }
    });

    reg.registerTool({
        "delete_prefab",
        "Delete a saved prefab from disk.",
        schemaObj({{"name", sProp("string", "Prefab name")}}, {"name"}),
        false,
        [this](auto const& a) { return deletePrefab(a); }
    });
}

} // namespace editor_mcp
