#pragma once

#include <Geode/Geode.hpp>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace editor_mcp {

/// Maps live GameObject* pointers in the active LevelEditorLayer to stable 64-bit handles.
/// Automatically cleared on editor exit and cleaned on object removal via LevelEditorLayer hooks.
class ObjectRegistry {
public:
    static ObjectRegistry& get();

    /// Reset registry for a new LevelEditorLayer session and index all existing objects.
    void resetForLayer(LevelEditorLayer* layer);

    /// Clear registry when a LevelEditorLayer is destroyed.
    void clearIfMatches(LevelEditorLayer* layer);

    /// Register a GameObject* (returns existing handle if already registered, or assigns a new one).
    uint64_t ensureHandle(GameObject* obj);

    /// Remove a GameObject* from the registry (called from removeObject hook).
    void unregisterObject(GameObject* obj);

    /// Rebind an existing handle to a replacement GameObject* (used when recreating an object on prop edits).
    void rebindHandle(uint64_t handle, GameObject* oldObj, GameObject* newObj);

    /// Synchronize against editor->m_objects so no stale pointer can ever be returned.
    void syncWithLayer(LevelEditorLayer* layer);

    /// Lookup live object by handle (returns nullptr if not found or deleted).
    GameObject* findObject(uint64_t handle) const;

    /// Lookup handle by object pointer.
    std::optional<uint64_t> findHandle(GameObject* obj) const;

    /// Resolve a list of handles into valid live GameObject* pointers (after syncing).
    std::vector<std::pair<uint64_t, GameObject*>> resolveHandles(
        LevelEditorLayer* layer,
        std::vector<uint64_t> const& handles
    );

    size_t size() const { return m_handleToObj.size(); }

private:
    ObjectRegistry() = default;

    LevelEditorLayer* m_activeLayer = nullptr;
    uint64_t m_nextHandle = 1;
    std::unordered_map<uint64_t, GameObject*> m_handleToObj;
    std::unordered_map<GameObject*, uint64_t> m_objToHandle;
};

} // namespace editor_mcp
