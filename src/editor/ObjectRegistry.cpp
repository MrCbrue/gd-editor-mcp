#include "ObjectRegistry.hpp"

#include <Geode/modify/LevelEditorLayer.hpp>
#include <unordered_set>

using namespace geode::prelude;

namespace editor_mcp {

ObjectRegistry& ObjectRegistry::get() {
    static ObjectRegistry instance;
    return instance;
}

void ObjectRegistry::resetForLayer(LevelEditorLayer* layer) {
    m_activeLayer = layer;
    m_nextHandle = 1;
    m_handleToObj.clear();
    m_objToHandle.clear();

    if (!layer || !layer->m_objects) return;
    for (auto* obj : CCArrayExt<GameObject*>(layer->m_objects)) {
        if (obj) {
            ensureHandle(obj);
        }
    }
}

void ObjectRegistry::clearIfMatches(LevelEditorLayer* layer) {
    if (m_activeLayer == layer) {
        m_activeLayer = nullptr;
        m_handleToObj.clear();
        m_objToHandle.clear();
    }
}

uint64_t ObjectRegistry::ensureHandle(GameObject* obj) {
    if (!obj) return 0;
    auto it = m_objToHandle.find(obj);
    if (it != m_objToHandle.end()) {
        return it->second;
    }
    uint64_t h = m_nextHandle++;
    m_objToHandle.emplace(obj, h);
    m_handleToObj.emplace(h, obj);
    return h;
}

void ObjectRegistry::unregisterObject(GameObject* obj) {
    if (!obj) return;
    auto it = m_objToHandle.find(obj);
    if (it == m_objToHandle.end()) return;
    uint64_t h = it->second;
    m_objToHandle.erase(it);
    m_handleToObj.erase(h);
}

void ObjectRegistry::rebindHandle(uint64_t handle, GameObject* oldObj, GameObject* newObj) {
    if (oldObj) {
        m_objToHandle.erase(oldObj);
    }
    if (!newObj || handle == 0) {
        m_handleToObj.erase(handle);
        return;
    }
    // If newObj already got a temporary handle, remove that temporary mapping first
    if (auto it = m_objToHandle.find(newObj); it != m_objToHandle.end()) {
        m_handleToObj.erase(it->second);
        m_objToHandle.erase(it);
    }
    m_handleToObj[handle] = newObj;
    m_objToHandle[newObj] = handle;
}

void ObjectRegistry::syncWithLayer(LevelEditorLayer* layer) {
    if (!layer) {
        m_activeLayer = nullptr;
        m_handleToObj.clear();
        m_objToHandle.clear();
        return;
    }
    if (m_activeLayer != layer) {
        resetForLayer(layer);
        return;
    }
    if (!layer->m_objects) {
        m_handleToObj.clear();
        m_objToHandle.clear();
        return;
    }

    std::unordered_set<GameObject*> alive;
    alive.reserve(layer->m_objects->count() + 16);
    for (auto* obj : CCArrayExt<GameObject*>(layer->m_objects)) {
        if (obj) {
            alive.insert(obj);
            ensureHandle(obj);
        }
    }

    // Prune any handle whose GameObject* is no longer in m_objects (e.g. deleted via undo/clear)
    for (auto it = m_handleToObj.begin(); it != m_handleToObj.end(); ) {
        if (!alive.contains(it->second)) {
            m_objToHandle.erase(it->second);
            it = m_handleToObj.erase(it);
        } else {
            ++it;
        }
    }
}

GameObject* ObjectRegistry::findObject(uint64_t handle) const {
    auto it = m_handleToObj.find(handle);
    return (it == m_handleToObj.end()) ? nullptr : it->second;
}

std::optional<uint64_t> ObjectRegistry::findHandle(GameObject* obj) const {
    auto it = m_objToHandle.find(obj);
    if (it == m_objToHandle.end()) return std::nullopt;
    return it->second;
}

std::vector<std::pair<uint64_t, GameObject*>> ObjectRegistry::resolveHandles(
    LevelEditorLayer* layer,
    std::vector<uint64_t> const& handles
) {
    syncWithLayer(layer);
    std::vector<std::pair<uint64_t, GameObject*>> out;
    out.reserve(handles.size());
    std::unordered_set<uint64_t> seen;
    for (uint64_t h : handles) {
        if (seen.insert(h).second) {
            if (auto* obj = findObject(h)) {
                out.emplace_back(h, obj);
            }
        }
    }
    return out;
}

} // namespace editor_mcp

class $modify(McpObjectRegistryHook, LevelEditorLayer) {
    struct Fields {
        LevelEditorLayer* self = nullptr;
        ~Fields() {
            if (self) {
                editor_mcp::ObjectRegistry::get().clearIfMatches(self);
            }
        }
    };

    bool init(GJGameLevel* level, bool noUI) {
        if (!LevelEditorLayer::init(level, noUI)) {
            return false;
        }
        m_fields->self = this;
        editor_mcp::ObjectRegistry::get().resetForLayer(this);
        return true;
    }

    void removeObject(GameObject* object, bool noUndo) {
        editor_mcp::ObjectRegistry::get().unregisterObject(object);
        LevelEditorLayer::removeObject(object, noUndo);
    }
};
