#include "LuaEngine.hpp"

#include "../editor/GDObjectCodec.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fmt/format.h>
#include <numbers>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

namespace editor_mcp {

namespace {

constexpr int kHookStride = 4096;
constexpr size_t kMaxStdoutBytes = 128 * 1024;
constexpr char const* kCtxRegistryKey = "__editor_mcp_lua_ctx";

struct LuaRuntimeContext {
    ILuaEditorBackend* backend = nullptr;
    LuaExecutionOptions options;
    std::string stdoutBuf;
    std::vector<std::string> pendingBatch;
    std::vector<uint64_t> createdHandles;
    std::vector<std::string> dryRunObjects;
    size_t totalObjectsPlaced = 0;
    size_t totalObjectsModified = 0;
    size_t totalObjectsDeleted = 0;
    uint64_t instructionCount = 0;
    uint64_t rngState = 0x9E3779B97F4A7C15ULL;
    bool aborted = false;
    std::string abortReason;

    double nextRand01() {
        uint64_t x = rngState;
        if (x == 0) x = 0x9E3779B97F4A7C15ULL;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        rngState = x;
        uint64_t out = x * 0x2545F4914F6CDD1DULL;
        return static_cast<double>(out >> 11) * (1.0 / 9007199254740992.0);
    }

    void appendStdout(std::string_view text) {
        if (stdoutBuf.size() >= kMaxStdoutBytes) return;
        size_t avail = kMaxStdoutBytes - stdoutBuf.size();
        if (text.size() <= avail) {
            stdoutBuf.append(text);
        } else {
            stdoutBuf.append(text.substr(0, avail));
            stdoutBuf += "\n[stdout truncated]";
        }
    }
};

LuaRuntimeContext* getCtx(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kCtxRegistryKey);
    auto* ctx = static_cast<LuaRuntimeContext*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return ctx;
}

void instructionCountHook(lua_State* L, lua_Debug*) {
    auto* ctx = getCtx(L);
    if (!ctx) return;
    ctx->instructionCount += kHookStride;
    if (ctx->instructionCount > static_cast<uint64_t>(ctx->options.maxInstructions)) {
        ctx->aborted = true;
        ctx->abortReason = fmt::format(
            "Script exceeded instruction budget ({} instructions)",
            ctx->options.maxInstructions
        );
        luaL_error(L, "%s", ctx->abortReason.c_str());
    }
}

// --- Lua <-> matjson conversion ---
matjson::Value luaToJson(lua_State* L, int idx, int depth = 0) {
    if (depth > 20) return nullptr;
    int absIdx = lua_absindex(L, idx);
    int type = lua_type(L, absIdx);
    switch (type) {
        case LUA_TNIL:
        case LUA_TNONE:
            return nullptr;
        case LUA_TBOOLEAN:
            return lua_toboolean(L, absIdx) != 0;
        case LUA_TNUMBER: {
            if (lua_isinteger(L, absIdx)) {
                return static_cast<int64_t>(lua_tointeger(L, absIdx));
            }
            double d = static_cast<double>(lua_tonumber(L, absIdx));
            if (!std::isfinite(d)) return 0.0;
            return d;
        }
        case LUA_TSTRING: {
            size_t len = 0;
            char const* s = lua_tolstring(L, absIdx, &len);
            return std::string(s, len);
        }
        case LUA_TTABLE: {
            // Detect whether table is a pure 1..N array
            bool isArray = true;
            lua_Integer maxIdx = 0;
            size_t count = 0;

            lua_pushnil(L);
            while (lua_next(L, absIdx) != 0) {
                if (lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2)) {
                    lua_Integer k = lua_tointeger(L, -2);
                    if (k >= 1) {
                        if (k > maxIdx) maxIdx = k;
                    } else {
                        isArray = false;
                    }
                } else {
                    isArray = false;
                }
                ++count;
                lua_pop(L, 1);
            }

            if (count == 0) {
                return matjson::makeObject({});
            }
            if (isArray && static_cast<size_t>(maxIdx) == count) {
                std::vector<matjson::Value> arr;
                arr.reserve(count);
                for (lua_Integer i = 1; i <= maxIdx; ++i) {
                    lua_rawgeti(L, absIdx, i);
                    arr.push_back(luaToJson(L, -1, depth + 1));
                    lua_pop(L, 1);
                }
                return arr;
            }

            matjson::Value obj = matjson::makeObject({});
            lua_pushnil(L);
            while (lua_next(L, absIdx) != 0) {
                std::string key;
                if (lua_type(L, -2) == LUA_TSTRING) {
                    size_t klen = 0;
                    char const* ks = lua_tolstring(L, -2, &klen);
                    key.assign(ks, klen);
                } else if (lua_type(L, -2) == LUA_TNUMBER) {
                    if (lua_isinteger(L, -2)) key = std::to_string(lua_tointeger(L, -2));
                    else key = GDObjectCodec::formatNumber(static_cast<double>(lua_tonumber(L, -2)));
                }
                if (!key.empty()) {
                    obj[key] = luaToJson(L, -1, depth + 1);
                }
                lua_pop(L, 1);
            }
            return obj;
        }
        default:
            return nullptr;
    }
}

void pushJsonToLua(lua_State* L, matjson::Value const& val, int depth = 0) {
    if (depth > 20 || val.isNull()) {
        lua_pushnil(L);
        return;
    }
    if (auto b = val.asBool()) {
        lua_pushboolean(L, b.unwrap() ? 1 : 0);
        return;
    }
    if (auto i = val.asInt()) {
        lua_pushinteger(L, static_cast<lua_Integer>(i.unwrap()));
        return;
    }
    if (auto u = val.asUInt()) {
        lua_pushinteger(L, static_cast<lua_Integer>(u.unwrap()));
        return;
    }
    if (auto d = val.asDouble()) {
        lua_pushnumber(L, d.unwrap());
        return;
    }
    if (auto s = val.asString()) {
        auto const& str = s.unwrap();
        lua_pushlstring(L, str.data(), str.size());
        return;
    }
    if (val.isArray()) {
        auto const& arr = val.asArray().unwrap();
        lua_createtable(L, static_cast<int>(arr.size()), 0);
        for (size_t i = 0; i < arr.size(); ++i) {
            pushJsonToLua(L, arr[i], depth + 1);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        return;
    }
    if (val.isObject()) {
        lua_newtable(L);
        for (auto const& [k, v] : val) {
            lua_pushlstring(L, k.data(), k.size());
            pushJsonToLua(L, v, depth + 1);
            lua_settable(L, -3);
        }
        return;
    }
    lua_pushnil(L);
}

// --- Smooth 2D Value/Gradient Noise ---
double fade(double t) {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

double grad2d(int ix, int iy, double dx, double dy) {
    uint32_t h = static_cast<uint32_t>(ix) * 374761393u + static_cast<uint32_t>(iy) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    switch (h & 7u) {
        case 0: return dx + dy;
        case 1: return -dx + dy;
        case 2: return dx - dy;
        case 3: return -dx - dy;
        case 4: return dx;
        case 5: return -dx;
        case 6: return dy;
        default: return -dy;
    }
}

double perlin2d(double x, double y) {
    int x0 = static_cast<int>(std::floor(x));
    int y0 = static_cast<int>(std::floor(y));
    double fx = x - x0;
    double fy = y - y0;
    double u = fade(fx);
    double v = fade(fy);

    double n00 = grad2d(x0, y0, fx, fy);
    double n10 = grad2d(x0 + 1, y0, fx - 1.0, fy);
    double n01 = grad2d(x0, y0 + 1, fx, fy - 1.0);
    double n11 = grad2d(x0 + 1, y0 + 1, fx - 1.0, fy - 1.0);

    double nx0 = n00 + u * (n10 - n00);
    double nx1 = n01 + u * (n11 - n01);
    return std::clamp(nx0 + v * (nx1 - nx0), -1.0, 1.0);
}

// --- Safe print() ---
int luaSafePrint(lua_State* L) {
    auto* ctx = getCtx(L);
    if (!ctx) return 0;
    int n = lua_gettop(L);
    for (int i = 1; i <= n; ++i) {
        if (i > 1) ctx->appendStdout("\t");
        size_t len = 0;
        char const* s = luaL_tolstring(L, i, &len);
        if (s) ctx->appendStdout(std::string_view(s, len));
        lua_pop(L, 1);
    }
    ctx->appendStdout("\n");
    return 0;
}

// Safe load() disallowing binary bytecode
int luaSafeLoad(lua_State* L) {
    size_t len = 0;
    char const* chunk = luaL_checklstring(L, 1, &len);
    char const* chunkName = luaL_optstring(L, 2, chunk);
    int envIdx = lua_isnoneornil(L, 4) ? 0 : 4;

    int status = luaL_loadbufferx(L, chunk, len, chunkName, "t"); // text-only!
    if (status == LUA_OK) {
        if (envIdx != 0) {
            lua_pushvalue(L, envIdx);
            lua_setupvalue(L, -2, 1);
        }
        return 1;
    }
    lua_pushnil(L);
    lua_insert(L, -2);
    return 2;
}

void enforceObjectLimit(lua_State* L, LuaRuntimeContext* ctx, size_t adding) {
    if (ctx->totalObjectsPlaced + ctx->pendingBatch.size() + adding > static_cast<size_t>(ctx->options.maxObjects)) {
        luaL_error(L, "Script exceeded max object placement limit (%d)", ctx->options.maxObjects);
    }
}

bool flushPending(LuaRuntimeContext* ctx, std::vector<uint64_t>& flushedOut, std::string& errOut) {
    if (ctx->pendingBatch.empty()) return true;

    if (ctx->options.dryRun) {
        for (auto& s : ctx->pendingBatch) {
            ctx->dryRunObjects.push_back(std::move(s));
            ++ctx->totalObjectsPlaced;
            uint64_t synthetic = ctx->totalObjectsPlaced;
            ctx->createdHandles.push_back(synthetic);
            flushedOut.push_back(synthetic);
        }
        ctx->pendingBatch.clear();
        return true;
    }

    auto handles = ctx->backend->commitBatchRaw(ctx->pendingBatch, errOut);
    if (!errOut.empty()) return false;

    ctx->totalObjectsPlaced += ctx->pendingBatch.size();
    ctx->pendingBatch.clear();
    for (uint64_t h : handles) {
        ctx->createdHandles.push_back(h);
        flushedOut.push_back(h);
    }
    return true;
}

// --- gd.* bindings ---
int luaGdPlace(lua_State* L) {
    auto* ctx = getCtx(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    enforceObjectLimit(L, ctx, 1);

    matjson::Value spec = luaToJson(L, 1);
    std::string err;
    auto encoded = GDObjectCodec::encodeObjectJson(spec, err);
    if (!encoded) {
        return luaL_error(L, "gd.place: %s", err.c_str());
    }
    ctx->pendingBatch.push_back(std::move(*encoded));
    lua_pushinteger(L, static_cast<lua_Integer>(ctx->totalObjectsPlaced + ctx->pendingBatch.size()));
    return 1;
}

int luaGdPlaceRaw(lua_State* L) {
    auto* ctx = getCtx(L);
    size_t len = 0;
    char const* raw = luaL_checklstring(L, 1, &len);
    auto pieces = GDObjectCodec::splitObjectBatch(std::string_view(raw, len));
    enforceObjectLimit(L, ctx, pieces.size());
    for (auto& p : pieces) ctx->pendingBatch.push_back(std::move(p));
    lua_pushinteger(L, static_cast<lua_Integer>(pieces.size()));
    return 1;
}

int luaGdFlush(lua_State* L) {
    auto* ctx = getCtx(L);
    std::vector<uint64_t> handles;
    std::string err;
    if (!flushPending(ctx, handles, err)) {
        return luaL_error(L, "gd.flush: %s", err.c_str());
    }
    lua_createtable(L, static_cast<int>(handles.size()), 0);
    for (size_t i = 0; i < handles.size(); ++i) {
        lua_pushinteger(L, static_cast<lua_Integer>(handles[i]));
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int luaGdTrigger(lua_State* L) {
    auto* ctx = getCtx(L);
    char const* typeName = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    enforceObjectLimit(L, ctx, 1);

    matjson::Value spec = luaToJson(L, 2);
    if (spec.contains("at_time")) {
        double sec = spec["at_time"].asDouble().unwrapOr(0.0);
        spec["x"] = ctx->backend->timeToX(sec);
        if (!spec.contains("y")) spec["y"] = 345.0;
    }

    std::string err;
    auto encoded = GDObjectCodec::encodeTriggerJson(typeName, spec, err);
    if (!encoded) {
        return luaL_error(L, "gd.trigger: %s", err.c_str());
    }
    ctx->pendingBatch.push_back(std::move(*encoded));
    lua_pushinteger(L, static_cast<lua_Integer>(ctx->totalObjectsPlaced + ctx->pendingBatch.size()));
    return 1;
}

int luaGdTriggerChain(lua_State* L) {
    auto* ctx = getCtx(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    matjson::Value opts = luaToJson(L, 1);

    if (!opts.contains("steps") || !opts["steps"].isArray()) {
        return luaL_error(L, "gd.trigger_chain requires 'steps' array");
    }
    auto const& steps = opts["steps"].asArray().unwrap();
    if (steps.empty()) {
        return luaL_error(L, "gd.trigger_chain 'steps' cannot be empty");
    }

    double baseX = opts["x"].asDouble().unwrapOr(0.0);
    if (opts.contains("at_time")) {
        baseX = ctx->backend->timeToX(opts["at_time"].asDouble().unwrapOr(0.0));
    }
    double baseY = opts["y"].asDouble().unwrapOr(375.0);
    double spacing = opts["spacing_x"].asDouble().unwrapOr(30.0);
    bool loopChain = opts["loop"].asBool().unwrapOr(false);
    double loopDelay = opts["loop_delay"].asDouble().unwrapOr(0.5);
    bool createStarter = opts["create_starter"].asBool().unwrapOr(true);

    std::string allocErr;
    auto stepGroups = ctx->backend->allocateIds("group", static_cast<int>(steps.size()), "", allocErr);
    if (stepGroups.size() != steps.size()) {
        return luaL_error(L, "gd.trigger_chain failed to allocate groups: %s", allocErr.c_str());
    }

    std::vector<std::string> generated;
    if (createStarter) {
        matjson::Value starter = matjson::makeObject({
            {"x", baseX}, {"y", baseY},
            {"target_group", stepGroups[0]},
            {"delay", opts["initial_delay"].asDouble().unwrapOr(0.0)},
            {"spawn_ordered", true},
            {"multi_trigger", true},
        });
        std::string err;
        auto enc = GDObjectCodec::encodeTriggerJson("spawn", starter, err);
        if (!enc) return luaL_error(L, "gd.trigger_chain: %s", err.c_str());
        generated.push_back(std::move(*enc));
    }

    for (size_t i = 0; i < steps.size(); ++i) {
        auto const& step = steps[i];
        double sx = baseX + static_cast<double>(i + 1) * spacing;
        int curGroup = stepGroups[i];

        std::vector<matjson::Value> triggers;
        if (step.isObject() && step.contains("triggers") && step["triggers"].isArray()) {
            triggers = step["triggers"].asArray().unwrap();
        } else {
            triggers.push_back(step);
        }

        for (size_t j = 0; j < triggers.size(); ++j) {
            matjson::Value trig = triggers[j];
            std::string ttype = trig["type"].asString().unwrapOr("");
            if (ttype.empty()) return luaL_error(L, "gd.trigger_chain step %d missing type", static_cast<int>(i + 1));
            trig["x"] = sx;
            trig["y"] = baseY + static_cast<double>(j) * 30.0;
            trig["spawn_triggered"] = true;
            trig["multi_trigger"] = true;
            std::vector<matjson::Value> grps;
            if (trig.contains("groups") && trig["groups"].isArray()) grps = trig["groups"].asArray().unwrap();
            grps.push_back(curGroup);
            trig["groups"] = std::move(grps);

            std::string err;
            auto enc = GDObjectCodec::encodeTriggerJson(ttype, trig, err);
            if (!enc) return luaL_error(L, "gd.trigger_chain step %d: %s", static_cast<int>(i + 1), err.c_str());
            generated.push_back(std::move(*enc));
        }

        bool hasNext = (i + 1 < steps.size());
        if (hasNext || loopChain) {
            int nextG = hasNext ? stepGroups[i + 1] : stepGroups[0];
            double delayAfter = step.contains("delay_after")
                ? step["delay_after"].asDouble().unwrapOr(0.25)
                : (hasNext ? step["duration"].asDouble().unwrapOr(0.25) : loopDelay);
            matjson::Value sp = matjson::makeObject({
                {"x", sx}, {"y", baseY - 30.0},
                {"target_group", nextG},
                {"delay", std::max(0.0, delayAfter)},
                {"spawn_triggered", true},
                {"multi_trigger", true},
                {"spawn_ordered", true},
                {"groups", std::vector<matjson::Value>{curGroup}},
            });
            std::string err;
            auto enc = GDObjectCodec::encodeTriggerJson("spawn", sp, err);
            if (!enc) return luaL_error(L, "gd.trigger_chain spawn: %s", err.c_str());
            generated.push_back(std::move(*enc));
        }
    }

    enforceObjectLimit(L, ctx, generated.size());
    for (auto& g : generated) ctx->pendingBatch.push_back(std::move(g));

    matjson::Value ret = matjson::makeObject({
        {"entry_group", stepGroups[0]},
        {"placed", generated.size()},
    });
    std::vector<matjson::Value> sg;
    for (int g : stepGroups) sg.push_back(g);
    ret["step_groups"] = std::move(sg);
    pushJsonToLua(L, ret);
    return 1;
}

int luaGdQuery(lua_State* L) {
    auto* ctx = getCtx(L);
    matjson::Value filter = lua_istable(L, 1) ? luaToJson(L, 1) : matjson::makeObject({});
    auto res = ctx->backend->queryObjects(filter);
    pushJsonToLua(L, res["objects"]);
    return 1;
}

int luaGdModify(lua_State* L) {
    auto* ctx = getCtx(L);
    uint64_t handle = static_cast<uint64_t>(luaL_checkinteger(L, 1));
    luaL_checktype(L, 2, LUA_TTABLE);
    if (ctx->options.dryRun) {
        ++ctx->totalObjectsModified;
        lua_pushboolean(L, 1);
        return 1;
    }
    std::string err;
    bool ok = ctx->backend->modifyObject(handle, luaToJson(L, 2), err);
    if (!ok) return luaL_error(L, "gd.modify: %s", err.c_str());
    ++ctx->totalObjectsModified;
    lua_pushboolean(L, 1);
    return 1;
}

int luaGdDelete(lua_State* L) {
    auto* ctx = getCtx(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<uint64_t> handles;
    lua_Integer n = luaL_len(L, 1);
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (lua_isinteger(L, -1)) {
            lua_Integer v = lua_tointeger(L, -1);
            if (v > 0) handles.push_back(static_cast<uint64_t>(v));
        }
        lua_pop(L, 1);
    }
    if (ctx->options.dryRun) {
        ctx->totalObjectsDeleted += handles.size();
        lua_pushinteger(L, static_cast<lua_Integer>(handles.size()));
        return 1;
    }
    std::string err;
    size_t deleted = ctx->backend->deleteObjects(handles, err);
    if (!err.empty()) return luaL_error(L, "gd.delete: %s", err.c_str());
    ctx->totalObjectsDeleted += deleted;
    lua_pushinteger(L, static_cast<lua_Integer>(deleted));
    return 1;
}

int allocHelper(lua_State* L, std::string const& typeName, int countArgIdx, int nameArgIdx) {
    auto* ctx = getCtx(L);
    bool explicitMulti = !lua_isnoneornil(L, countArgIdx) && luaL_checkinteger(L, countArgIdx) > 1;
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, countArgIdx, 1), 1, 100));
    std::string prefix = luaL_optstring(L, nameArgIdx, "");

    std::string err;
    auto ids = ctx->backend->allocateIds(typeName, count, prefix, err);
    if (ids.empty()) {
        return luaL_error(L, "gd.alloc_%s: %s", typeName.c_str(), err.c_str());
    }
    if (!explicitMulti && ids.size() == 1) {
        lua_pushinteger(L, ids[0]);
        return 1;
    }
    lua_createtable(L, static_cast<int>(ids.size()), 0);
    for (size_t i = 0; i < ids.size(); ++i) {
        lua_pushinteger(L, ids[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int luaGdAllocGroup(lua_State* L) { return allocHelper(L, "group", 1, 2); }
int luaGdAllocColor(lua_State* L) { return allocHelper(L, "color", 1, 2); }
int luaGdAllocItem(lua_State* L) { return allocHelper(L, "item", 1, 2); }
int luaGdAllocId(lua_State* L) {
    char const* typeName = luaL_checkstring(L, 1);
    return allocHelper(L, typeName, 2, 3);
}

int luaGdSetColor(lua_State* L) {
    auto* ctx = getCtx(L);
    int ch = static_cast<int>(luaL_checkinteger(L, 1));
    luaL_checktype(L, 2, LUA_TTABLE);
    if (ctx->options.dryRun) {
        lua_pushboolean(L, 1);
        return 1;
    }
    std::string err;
    if (!ctx->backend->setColorChannel(ch, luaToJson(L, 2), err)) {
        return luaL_error(L, "gd.set_color: %s", err.c_str());
    }
    lua_pushboolean(L, 1);
    return 1;
}

int luaGdSetSettings(lua_State* L) {
    auto* ctx = getCtx(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    if (ctx->options.dryRun) {
        lua_pushboolean(L, 1);
        return 1;
    }
    std::string err;
    if (!ctx->backend->setLevelSettings(luaToJson(L, 1), err)) {
        return luaL_error(L, "gd.set_settings: %s", err.c_str());
    }
    lua_pushboolean(L, 1);
    return 1;
}

int luaGdTimeToX(lua_State* L) {
    auto* ctx = getCtx(L);
    double sec = luaL_checknumber(L, 1);
    lua_pushnumber(L, ctx->backend->timeToX(sec));
    return 1;
}

int luaGdXToTime(lua_State* L) {
    auto* ctx = getCtx(L);
    double x = luaL_checknumber(L, 1);
    lua_pushnumber(L, ctx->backend->xToTime(x));
    return 1;
}

int luaGdState(lua_State* L) {
    auto* ctx = getCtx(L);
    pushJsonToLua(L, ctx->backend->getEditorState());
    return 1;
}

int luaGdCamera(lua_State* L) {
    auto* ctx = getCtx(L);
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    std::optional<double> zoom;
    if (!lua_isnoneornil(L, 3)) zoom = luaL_checknumber(L, 3);
    if (ctx->options.dryRun) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, ctx->backend->setCamera(x, y, zoom) ? 1 : 0);
    return 1;
}

int luaGdSelect(lua_State* L) {
    auto* ctx = getCtx(L);
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<uint64_t> handles;
    lua_Integer n = luaL_len(L, 1);
    for (lua_Integer i = 1; i <= n; ++i) {
        lua_rawgeti(L, 1, i);
        if (lua_isinteger(L, -1)) handles.push_back(static_cast<uint64_t>(lua_tointeger(L, -1)));
        lua_pop(L, 1);
    }
    if (ctx->options.dryRun) {
        lua_pushboolean(L, 1);
        return 1;
    }
    lua_pushboolean(L, ctx->backend->selectHandles(handles) ? 1 : 0);
    return 1;
}

int luaGdSeed(lua_State* L) {
    auto* ctx = getCtx(L);
    ctx->rngState = static_cast<uint64_t>(luaL_checkinteger(L, 1)) ^ 0x9E3779B97F4A7C15ULL;
    return 0;
}

int luaGdRand(lua_State* L) {
    auto* ctx = getCtx(L);
    double r = ctx->nextRand01();
    int nargs = lua_gettop(L);
    if (nargs == 0) {
        lua_pushnumber(L, r);
        return 1;
    }
    if (nargs == 1) {
        double hi = luaL_checknumber(L, 1);
        lua_pushnumber(L, r * hi);
        return 1;
    }
    double lo = luaL_checknumber(L, 1);
    double hi = luaL_checknumber(L, 2);
    lua_pushnumber(L, lo + r * (hi - lo));
    return 1;
}

int luaGdNoise2d(lua_State* L) {
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    lua_pushnumber(L, perlin2d(x, y));
    return 1;
}

int luaGdFbm2d(lua_State* L) {
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    int octaves = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 3, 4), 1, 10));
    double lacunarity = luaL_optnumber(L, 4, 2.0);
    double gain = luaL_optnumber(L, 5, 0.5);

    double sum = 0.0, amp = 1.0, freq = 1.0, norm = 0.0;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * perlin2d(x * freq, y * freq);
        norm += amp;
        amp *= gain;
        freq *= lacunarity;
    }
    lua_pushnumber(L, norm > 0.0 ? (sum / norm) : 0.0);
    return 1;
}

// --- geom.* procedural geometry library ---
void pushPointTable(lua_State* L, double x, double y, double rot, double t) {
    lua_createtable(L, 0, 4);
    lua_pushnumber(L, x); lua_setfield(L, -2, "x");
    lua_pushnumber(L, y); lua_setfield(L, -2, "y");
    lua_pushnumber(L, rot); lua_setfield(L, -2, "rot");
    lua_pushnumber(L, t); lua_setfield(L, -2, "t");
}

double tangentToGdDeg(double dx, double dy) {
    // GD clockwise rotation: +X is 0 deg, +Y is -90 deg
    return -std::atan2(dy, dx) * (180.0 / std::numbers::pi);
}

int luaGeomLine(lua_State* L) {
    double x1 = luaL_checknumber(L, 1), y1 = luaL_checknumber(L, 2);
    double x2 = luaL_checknumber(L, 3), y2 = luaL_checknumber(L, 4);
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 5, 10), 1, 50000));
    double rot = tangentToGdDeg(x2 - x1, y2 - y1);

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = (count > 1) ? static_cast<double>(i) / static_cast<double>(count - 1) : 0.0;
        pushPointTable(L, x1 + (x2 - x1) * t, y1 + (y2 - y1) * t, rot, t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int luaGeomArc(lua_State* L) {
    double cx = luaL_checknumber(L, 1), cy = luaL_checknumber(L, 2);
    double r = luaL_checknumber(L, 3);
    double startDeg = luaL_checknumber(L, 4), endDeg = luaL_checknumber(L, 5);
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 6, 16), 1, 50000));

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = (count > 1) ? static_cast<double>(i) / static_cast<double>(count - 1) : 0.0;
        double deg = startDeg + (endDeg - startDeg) * t;
        double rad = deg * (std::numbers::pi / 180.0);
        double x = cx + r * std::cos(rad);
        double y = cy + r * std::sin(rad);
        double dir = (endDeg >= startDeg) ? 1.0 : -1.0;
        double rot = tangentToGdDeg(-std::sin(rad) * dir, std::cos(rad) * dir);
        pushPointTable(L, x, y, rot, t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int luaGeomCircle(lua_State* L) {
    double cx = luaL_checknumber(L, 1), cy = luaL_checknumber(L, 2);
    double r = luaL_checknumber(L, 3);
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 4, 24), 1, 50000));

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(count);
        double rad = t * 2.0 * std::numbers::pi;
        double rot = tangentToGdDeg(-std::sin(rad), std::cos(rad));
        pushPointTable(L, cx + r * std::cos(rad), cy + r * std::sin(rad), rot, t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int luaGeomEllipse(lua_State* L) {
    double cx = luaL_checknumber(L, 1), cy = luaL_checknumber(L, 2);
    double rx = luaL_checknumber(L, 3), ry = luaL_checknumber(L, 4);
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 5, 24), 1, 50000));

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(count);
        double rad = t * 2.0 * std::numbers::pi;
        double rot = tangentToGdDeg(-rx * std::sin(rad), ry * std::cos(rad));
        pushPointTable(L, cx + rx * std::cos(rad), cy + ry * std::sin(rad), rot, t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

std::pair<double, double> readLuaPoint(lua_State* L, int idx) {
    luaL_checktype(L, idx, LUA_TTABLE);
    lua_getfield(L, idx, "x");
    double x = lua_isnil(L, -1) ? (lua_pop(L, 1), lua_rawgeti(L, idx, 1), luaL_checknumber(L, -1)) : luaL_checknumber(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, idx, "y");
    double y = lua_isnil(L, -1) ? (lua_pop(L, 1), lua_rawgeti(L, idx, 2), luaL_checknumber(L, -1)) : luaL_checknumber(L, -1);
    lua_pop(L, 1);
    return {x, y};
}

int luaGeomBezier(lua_State* L) {
    auto p0 = readLuaPoint(L, 1);
    auto p1 = readLuaPoint(L, 2);
    auto p2 = readLuaPoint(L, 3);
    bool cubic = lua_istable(L, 4);
    auto p3 = cubic ? readLuaPoint(L, 4) : std::pair<double, double>{0, 0};
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, cubic ? 5 : 4, 24), 2, 50000));

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(count - 1);
        double u = 1.0 - t;
        double x, y, dx, dy;
        if (cubic) {
            x = u*u*u*p0.first + 3*u*u*t*p1.first + 3*u*t*t*p2.first + t*t*t*p3.first;
            y = u*u*u*p0.second + 3*u*u*t*p1.second + 3*u*t*t*p2.second + t*t*t*p3.second;
            dx = 3*u*u*(p1.first - p0.first) + 6*u*t*(p2.first - p1.first) + 3*t*t*(p3.first - p2.first);
            dy = 3*u*u*(p1.second - p0.second) + 6*u*t*(p2.second - p1.second) + 3*t*t*(p3.second - p2.second);
        } else {
            x = u*u*p0.first + 2*u*t*p1.first + t*t*p2.first;
            y = u*u*p0.second + 2*u*t*p1.second + t*t*p2.second;
            dx = 2*u*(p1.first - p0.first) + 2*t*(p2.first - p1.first);
            dy = 2*u*(p1.second - p0.second) + 2*t*(p2.second - p1.second);
        }
        pushPointTable(L, x, y, tangentToGdDeg(dx, dy), t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int luaGeomRect(lua_State* L) {
    double x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2);
    double w = luaL_checknumber(L, 3), h = luaL_checknumber(L, 4);
    double step = std::max(1.0, luaL_optnumber(L, 5, 30.0));

    int nx = std::max(1, static_cast<int>(std::round(w / step)));
    int ny = std::max(1, static_cast<int>(std::round(h / step)));
    lua_newtable(L);
    int idx = 1;
    for (int i = 0; i <= nx; ++i) {
        pushPointTable(L, x + i * step, y, 0.0, 0.0); lua_rawseti(L, -2, idx++);
        if (ny > 0) { pushPointTable(L, x + i * step, y + ny * step, 180.0, 0.5); lua_rawseti(L, -2, idx++); }
    }
    for (int j = 1; j < ny; ++j) {
        pushPointTable(L, x, y + j * step, -90.0, 0.25); lua_rawseti(L, -2, idx++);
        pushPointTable(L, x + nx * step, y + j * step, 90.0, 0.75); lua_rawseti(L, -2, idx++);
    }
    return 1;
}

int luaGeomFillRect(lua_State* L) {
    double x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2);
    double w = luaL_checknumber(L, 3), h = luaL_checknumber(L, 4);
    double stepX = std::max(1.0, luaL_optnumber(L, 5, 30.0));
    double stepY = std::max(1.0, luaL_optnumber(L, 6, stepX));

    int nx = std::clamp(static_cast<int>(std::floor(w / stepX)) + 1, 1, 500);
    int ny = std::clamp(static_cast<int>(std::floor(h / stepY)) + 1, 1, 500);
    lua_createtable(L, nx * ny, 0);
    int idx = 1;
    for (int j = 0; j < ny; ++j) {
        for (int i = 0; i < nx; ++i) {
            pushPointTable(L, x + i * stepX, y + j * stepY, 0.0, 0.0);
            lua_rawseti(L, -2, idx++);
        }
    }
    return 1;
}

int luaGeomPolygon(lua_State* L) {
    double cx = luaL_checknumber(L, 1), cy = luaL_checknumber(L, 2);
    double r = luaL_checknumber(L, 3);
    int sides = static_cast<int>(std::clamp<lua_Integer>(luaL_checkinteger(L, 4), 3, 128));
    double rotDeg = luaL_optnumber(L, 5, 0.0);
    int perEdge = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 6, 1), 1, 500));

    lua_createtable(L, sides * perEdge, 0);
    int idx = 1;
    for (int s = 0; s < sides; ++s) {
        double a0 = (rotDeg + (360.0 * s) / sides) * (std::numbers::pi / 180.0);
        double a1 = (rotDeg + (360.0 * (s + 1)) / sides) * (std::numbers::pi / 180.0);
        double x0 = cx + r * std::cos(a0), y0 = cy + r * std::sin(a0);
        double x1 = cx + r * std::cos(a1), y1 = cy + r * std::sin(a1);
        double edgeRot = tangentToGdDeg(x1 - x0, y1 - y0);
        for (int k = 0; k < perEdge; ++k) {
            double t = static_cast<double>(k) / static_cast<double>(perEdge);
            pushPointTable(L, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, edgeRot, static_cast<double>(idx - 1) / (sides * perEdge));
            lua_rawseti(L, -2, idx++);
        }
    }
    return 1;
}

int luaGeomSpiral(lua_State* L) {
    double cx = luaL_checknumber(L, 1), cy = luaL_checknumber(L, 2);
    double r0 = luaL_checknumber(L, 3), r1 = luaL_checknumber(L, 4);
    double turns = luaL_checknumber(L, 5);
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 6, 64), 2, 50000));

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(count - 1);
        double r = r0 + (r1 - r0) * t;
        double theta = t * turns * 2.0 * std::numbers::pi;
        double dr = (r1 - r0);
        double dtheta = turns * 2.0 * std::numbers::pi;
        double dx = dr * std::cos(theta) - r * dtheta * std::sin(theta);
        double dy = dr * std::sin(theta) + r * dtheta * std::cos(theta);
        pushPointTable(L, cx + r * std::cos(theta), cy + r * std::sin(theta), tangentToGdDeg(dx, dy), t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int luaGeomWave(lua_State* L) {
    double x0 = luaL_checknumber(L, 1), x1 = luaL_checknumber(L, 2);
    double yCenter = luaL_checknumber(L, 3);
    double amp = luaL_checknumber(L, 4);
    double freq = luaL_checknumber(L, 5);
    int count = static_cast<int>(std::clamp<lua_Integer>(luaL_optinteger(L, 6, 32), 2, 50000));
    double phase = luaL_optnumber(L, 7, 0.0);

    lua_createtable(L, count, 0);
    for (int i = 0; i < count; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(count - 1);
        double x = x0 + (x1 - x0) * t;
        double angle = t * freq * 2.0 * std::numbers::pi + phase;
        double y = yCenter + amp * std::sin(angle);
        double dx = (x1 - x0);
        double dy = amp * freq * 2.0 * std::numbers::pi * std::cos(angle);
        pushPointTable(L, x, y, tangentToGdDeg(dx, dy), t);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

int luaGeomProject3D(lua_State* L) {
    double x = luaL_checknumber(L, 1);
    double y = luaL_checknumber(L, 2);
    double z = luaL_checknumber(L, 3);
    double fov = luaL_optnumber(L, 4, 400.0);
    double camDist = luaL_optnumber(L, 5, 300.0);
    double rx = luaL_optnumber(L, 6, 0.0) * (std::numbers::pi / 180.0);
    double ry = luaL_optnumber(L, 7, 0.0) * (std::numbers::pi / 180.0);
    double rz = luaL_optnumber(L, 8, 0.0) * (std::numbers::pi / 180.0);

    // Rotate X -> Y -> Z
    double y1 = y * std::cos(rx) - z * std::sin(rx);
    double z1 = y * std::sin(rx) + z * std::cos(rx);
    double x2 = x * std::cos(ry) + z1 * std::sin(ry);
    double z2 = -x * std::sin(ry) + z1 * std::cos(ry);
    double x3 = x2 * std::cos(rz) - y1 * std::sin(rz);
    double y3 = x2 * std::sin(rz) + y1 * std::cos(rz);

    double depth = std::max(1.0, camDist + z2);
    double scale = fov / depth;
    lua_createtable(L, 0, 4);
    lua_pushnumber(L, x3 * scale); lua_setfield(L, -2, "x");
    lua_pushnumber(L, y3 * scale); lua_setfield(L, -2, "y");
    lua_pushnumber(L, scale); lua_setfield(L, -2, "scale");
    lua_pushnumber(L, depth); lua_setfield(L, -2, "depth");
    return 1;
}

// --- color.* utilities ---
void pushRgb(lua_State* L, int r, int g, int b) {
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, std::clamp(r, 0, 255)); lua_setfield(L, -2, "r");
    lua_pushinteger(L, std::clamp(g, 0, 255)); lua_setfield(L, -2, "g");
    lua_pushinteger(L, std::clamp(b, 0, 255)); lua_setfield(L, -2, "b");
}

int luaColorHsvToRgb(lua_State* L) {
    double h = std::fmod(luaL_checknumber(L, 1), 360.0);
    if (h < 0.0) h += 360.0;
    double s = std::clamp(luaL_checknumber(L, 2), 0.0, 1.0);
    double v = std::clamp(luaL_checknumber(L, 3), 0.0, 1.0);

    double c = v * s;
    double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
    double m = v - c;
    double r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else { r = c; b = x; }

    pushRgb(L, static_cast<int>(std::round((r + m) * 255)),
               static_cast<int>(std::round((g + m) * 255)),
               static_cast<int>(std::round((b + m) * 255)));
    return 1;
}

int luaColorRgbToHsv(lua_State* L) {
    double r = std::clamp(luaL_checknumber(L, 1) / 255.0, 0.0, 1.0);
    double g = std::clamp(luaL_checknumber(L, 2) / 255.0, 0.0, 1.0);
    double b = std::clamp(luaL_checknumber(L, 3) / 255.0, 0.0, 1.0);
    double mx = std::max({r, g, b});
    double mn = std::min({r, g, b});
    double d = mx - mn;
    double h = 0.0;
    if (d > 1e-6) {
        if (mx == r) h = 60.0 * std::fmod(((g - b) / d), 6.0);
        else if (mx == g) h = 60.0 * (((b - r) / d) + 2.0);
        else h = 60.0 * (((r - g) / d) + 4.0);
        if (h < 0.0) h += 360.0;
    }
    double s = (mx > 1e-6) ? (d / mx) : 0.0;
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, h); lua_setfield(L, -2, "h");
    lua_pushnumber(L, s); lua_setfield(L, -2, "s");
    lua_pushnumber(L, mx); lua_setfield(L, -2, "v");
    return 1;
}

int luaColorLerp(lua_State* L) {
    auto c1 = luaToJson(L, 1);
    auto c2 = luaToJson(L, 2);
    double t = std::clamp(luaL_checknumber(L, 3), 0.0, 1.0);
    double r1 = c1["r"].asDouble().unwrapOr(0), g1 = c1["g"].asDouble().unwrapOr(0), b1 = c1["b"].asDouble().unwrapOr(0);
    double r2 = c2["r"].asDouble().unwrapOr(0), g2 = c2["g"].asDouble().unwrapOr(0), b2 = c2["b"].asDouble().unwrapOr(0);
    pushRgb(L,
        static_cast<int>(std::round(r1 + (r2 - r1) * t)),
        static_cast<int>(std::round(g1 + (g2 - g1) * t)),
        static_cast<int>(std::round(b1 + (b2 - b1) * t)));
    return 1;
}

int luaColorHex(lua_State* L) {
    std::string hex = luaL_checkstring(L, 1);
    if (!hex.empty() && hex[0] == '#') hex.erase(0, 1);
    if (hex.size() != 6) return luaL_error(L, "color.hex expects #RRGGBB");
    auto hexByte = [](std::string_view sv) -> int {
        unsigned int v = 0;
        std::from_chars(sv.data(), sv.data() + sv.size(), v, 16);
        return static_cast<int>(v & 0xFF);
    };
    pushRgb(L, hexByte(std::string_view(hex).substr(0, 2)),
               hexByte(std::string_view(hex).substr(2, 2)),
               hexByte(std::string_view(hex).substr(4, 2)));
    return 1;
}

// --- prefab.* bindings ---
int luaPrefabList(lua_State* L) {
    auto* ctx = getCtx(L);
    auto names = ctx->backend->listPrefabs();
    lua_createtable(L, static_cast<int>(names.size()), 0);
    for (size_t i = 0; i < names.size(); ++i) {
        lua_pushlstring(L, names[i].data(), names[i].size());
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int luaPrefabStamp(lua_State* L) {
    auto* ctx = getCtx(L);
    char const* name = luaL_checkstring(L, 1);
    matjson::Value opts = lua_istable(L, 2) ? luaToJson(L, 2) : matjson::makeObject({});
    std::string err;
    auto rawObjs = ctx->backend->buildPrefabStampRaw(name, opts, err);
    if (!err.empty()) return luaL_error(L, "prefab.stamp: %s", err.c_str());
    enforceObjectLimit(L, ctx, rawObjs.size());
    for (auto& r : rawObjs) ctx->pendingBatch.push_back(std::move(r));
    lua_pushinteger(L, static_cast<lua_Integer>(rawObjs.size()));
    return 1;
}

void openSandboxedLibs(lua_State* L) {
    static constexpr luaL_Reg kSafeLibs[] = {
        {LUA_GNAME, luaopen_base},
        {LUA_TABLIBNAME, luaopen_table},
        {LUA_STRLIBNAME, luaopen_string},
        {LUA_UTF8LIBNAME, luaopen_utf8},
        {LUA_MATHLIBNAME, luaopen_math},
        {LUA_COLIBNAME, luaopen_coroutine},
        {nullptr, nullptr},
    };
    for (auto const* lib = kSafeLibs; lib->func != nullptr; ++lib) {
        luaL_requiref(L, lib->name, lib->func, 1);
        lua_pop(L, 1);
    }

    // Remove unsafe base functions and install safe print & text-only load
    for (char const* blocked : {"dofile", "loadfile", "collectgarbage"}) {
        lua_pushnil(L);
        lua_setglobal(L, blocked);
    }
    lua_pushcfunction(L, luaSafePrint);
    lua_setglobal(L, "print");
    lua_pushcfunction(L, luaSafeLoad);
    lua_setglobal(L, "load");

    // Register gd.*
    static constexpr luaL_Reg kGdFuncs[] = {
        {"place", luaGdPlace},
        {"place_raw", luaGdPlaceRaw},
        {"flush", luaGdFlush},
        {"trigger", luaGdTrigger},
        {"trigger_chain", luaGdTriggerChain},
        {"query", luaGdQuery},
        {"modify", luaGdModify},
        {"delete", luaGdDelete},
        {"alloc_group", luaGdAllocGroup},
        {"alloc_color", luaGdAllocColor},
        {"alloc_item", luaGdAllocItem},
        {"alloc_id", luaGdAllocId},
        {"set_color", luaGdSetColor},
        {"set_settings", luaGdSetSettings},
        {"time_to_x", luaGdTimeToX},
        {"x_to_time", luaGdXToTime},
        {"state", luaGdState},
        {"camera", luaGdCamera},
        {"select", luaGdSelect},
        {"seed", luaGdSeed},
        {"rand", luaGdRand},
        {"noise2d", luaGdNoise2d},
        {"fbm2d", luaGdFbm2d},
        {nullptr, nullptr},
    };
    luaL_newlib(L, kGdFuncs);
    lua_setglobal(L, "gd");

    // Register geom.*
    static constexpr luaL_Reg kGeomFuncs[] = {
        {"line", luaGeomLine},
        {"arc", luaGeomArc},
        {"circle", luaGeomCircle},
        {"ellipse", luaGeomEllipse},
        {"bezier", luaGeomBezier},
        {"rect", luaGeomRect},
        {"fill_rect", luaGeomFillRect},
        {"polygon", luaGeomPolygon},
        {"spiral", luaGeomSpiral},
        {"wave", luaGeomWave},
        {"project3d", luaGeomProject3D},
        {nullptr, nullptr},
    };
    luaL_newlib(L, kGeomFuncs);
    lua_setglobal(L, "geom");

    // Register color.*
    static constexpr luaL_Reg kColorFuncs[] = {
        {"hsv_to_rgb", luaColorHsvToRgb},
        {"rgb_to_hsv", luaColorRgbToHsv},
        {"lerp", luaColorLerp},
        {"hex", luaColorHex},
        {nullptr, nullptr},
    };
    luaL_newlib(L, kColorFuncs);
    lua_setglobal(L, "color");

    // Register prefab.*
    static constexpr luaL_Reg kPrefabFuncs[] = {
        {"list", luaPrefabList},
        {"stamp", luaPrefabStamp},
        {nullptr, nullptr},
    };
    luaL_newlib(L, kPrefabFuncs);
    lua_setglobal(L, "prefab");
}

} // namespace

LuaExecutionResult LuaEngine::execute(
    std::string const& code,
    ILuaEditorBackend& backend,
    LuaExecutionOptions const& options
) {
    auto t0 = std::chrono::steady_clock::now();
    LuaExecutionResult out;

    lua_State* L = luaL_newstate();
    if (!L) {
        out.ok = false;
        out.error = "Failed to allocate Lua 5.4 VM state";
        return out;
    }

    LuaRuntimeContext ctx;
    ctx.backend = &backend;
    ctx.options = options;

    lua_pushlightuserdata(L, &ctx);
    lua_setfield(L, LUA_REGISTRYINDEX, kCtxRegistryKey);

    openSandboxedLibs(L);

    // Inject PARAMS table
    pushJsonToLua(L, options.params);
    lua_setglobal(L, "PARAMS");

    // Install instruction-count watchdog hook
    lua_sethook(L, instructionCountHook, LUA_MASKCOUNT, kHookStride);

    // Compile script (text mode only — rejects binary chunks)
    int loadStatus = luaL_loadbufferx(L, code.data(), code.size(), "=editor_mcp_script", "t");
    if (loadStatus != LUA_OK) {
        char const* msg = lua_tostring(L, -1);
        out.ok = false;
        out.error = fmt::format("Lua syntax error: {}", msg ? msg : "unknown");
        lua_close(L);
        out.durationMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return out;
    }

    int callStatus = lua_pcall(L, 0, 1, 0);
    if (callStatus != LUA_OK) {
        char const* msg = lua_tostring(L, -1);
        out.ok = false;
        out.error = ctx.aborted ? ctx.abortReason : fmt::format("Lua runtime error: {}", msg ? msg : "unknown");
        out.stdoutText = std::move(ctx.stdoutBuf);
        out.instructionsExecuted = ctx.instructionCount;
        lua_close(L);
        out.durationMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return out;
    }

    // Capture return value
    out.returnValue = luaToJson(L, -1);
    lua_close(L);

    // Auto-flush any remaining buffered placements as one atomic GD batch
    std::vector<uint64_t> tailHandles;
    std::string flushErr;
    if (!flushPending(&ctx, tailHandles, flushErr)) {
        out.ok = false;
        out.error = fmt::format("Failed to commit script objects: {}", flushErr);
        out.stdoutText = std::move(ctx.stdoutBuf);
        out.instructionsExecuted = ctx.instructionCount;
        out.durationMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return out;
    }

    out.ok = true;
    out.stdoutText = std::move(ctx.stdoutBuf);
    out.objectsPlaced = ctx.totalObjectsPlaced;
    out.objectsModified = ctx.totalObjectsModified;
    out.objectsDeleted = ctx.totalObjectsDeleted;
    out.createdHandles = std::move(ctx.createdHandles);
    out.dryRunObjects = std::move(ctx.dryRunObjects);
    out.instructionsExecuted = ctx.instructionCount;
    out.durationMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

} // namespace editor_mcp
