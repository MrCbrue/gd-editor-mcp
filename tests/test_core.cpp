#include "editor/GDObjectCodec.hpp"
#include "editor/PngEncoder.hpp"
#include "scripting/LuaEngine.hpp"
#include "server/HttpCodec.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace editor_mcp;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, char const* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] Line " << line << ": " << expr << "\n";
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

class MockLuaBackend final : public ILuaEditorBackend {
public:
    std::vector<std::string> committed;
    int nextGroup = 10;
    int nextColor = 5;
    int nextItem = 1;
    std::vector<std::pair<int, matjson::Value>> colorsSet;

    std::vector<uint64_t> commitBatchRaw(std::vector<std::string> const& rawObjects, std::string&) override {
        std::vector<uint64_t> handles;
        for (auto const& s : rawObjects) {
            committed.push_back(s);
            handles.push_back(committed.size());
        }
        return handles;
    }

    matjson::Value queryObjects(matjson::Value const&) override {
        return matjson::makeObject({{"objects", std::vector<matjson::Value>{}}});
    }

    bool modifyObject(uint64_t, matjson::Value const&, std::string&) override { return true; }
    size_t deleteObjects(std::vector<uint64_t> const& h, std::string&) override { return h.size(); }

    std::vector<int> allocateIds(std::string const& idType, int count, std::string const&, std::string&) override {
        std::vector<int> out;
        for (int i = 0; i < count; ++i) {
            if (idType == "color") out.push_back(nextColor++);
            else if (idType == "item") out.push_back(nextItem++);
            else out.push_back(nextGroup++);
        }
        return out;
    }

    bool setColorChannel(int ch, matjson::Value const& spec, std::string&) override {
        colorsSet.emplace_back(ch, spec);
        return true;
    }

    bool setLevelSettings(matjson::Value const&, std::string&) override { return true; }
    double timeToX(double sec) override { return sec * 311.58; }
    double xToTime(double x) override { return x / 311.58; }
    matjson::Value getEditorState() override {
        return matjson::makeObject({{"in_editor", true}, {"object_count", committed.size()}});
    }
    bool setCamera(double, double, std::optional<double>) override { return true; }
    bool selectHandles(std::vector<uint64_t> const&) override { return true; }
    std::vector<std::string> listPrefabs() override { return {"pillar"}; }
    std::vector<std::string> buildPrefabStampRaw(std::string const& name, matjson::Value const& opts, std::string& err) override {
        if (name != "pillar") {
            err = "Prefab not found";
            return {};
        }
        TransformRemapOptions t;
        t.offsetX = opts["x"].asDouble().unwrapOr(0.0);
        t.offsetY = opts["y"].asDouble().unwrapOr(0.0);
        return {
            GDObjectCodec::transformAndRemapObject("1,211,2,0,3,15,57,1", t),
            GDObjectCodec::transformAndRemapObject("1,211,2,0,3,45,57,1", t),
        };
    }
};

void testGDObjectCodec() {
    std::string err;
    auto enc = GDObjectCodec::encodeObjectJson(matjson::makeObject({
        {"id", 914},
        {"x", 150.5},
        {"y", 75},
        {"rot", 45},
        {"scale_x", 1.5},
        {"scale_y", 2.0},
        {"z_layer", "T2"},
        {"z_order", 10},
        {"color1", 4},
        {"groups", std::vector<matjson::Value>{1, 7, 12}},
        {"text", "Hello GD!"},
        {"dont_fade", true},
        {"no_glow", true},
    }), err);
    CHECK(enc.has_value());
    CHECK(err.empty());

    auto dec = GDObjectCodec::decodeObjectStringToJson(*enc, true);
    CHECK(dec["id"].asInt().unwrapOr(0) == 914);
    CHECK(std::abs(dec["x"].asDouble().unwrapOr(0.0) - 150.5) < 1e-4);
    CHECK(std::abs(dec["y"].asDouble().unwrapOr(0.0) - 75.0) < 1e-4);
    CHECK(std::abs(dec["rot"].asDouble().unwrapOr(0.0) - 45.0) < 1e-4);
    CHECK(std::abs(dec["scale_x"].asDouble().unwrapOr(0.0) - 1.5) < 1e-4);
    CHECK(std::abs(dec["scale_y"].asDouble().unwrapOr(0.0) - 2.0) < 1e-4);
    CHECK(dec["z_layer"].asInt().unwrapOr(0) == 7);
    CHECK(dec["text"].asString().unwrapOr("") == "Hello GD!");

    // Named Move Trigger
    auto moveTrig = GDObjectCodec::encodeTriggerJson("move", matjson::makeObject({
        {"x", 300}, {"y", 345},
        {"target_group", 5},
        {"dx", 90}, {"dy", -30},
        {"duration", 0.75},
        {"easing", "sine_in_out"},
        {"spawn_triggered", true},
        {"multi_trigger", true},
    }), err);
    CHECK(moveTrig.has_value());
    auto moveMap = GDObjectCodec::parseObjectString(*moveTrig);
    CHECK(moveMap.get("1") == "901");
    CHECK(moveMap.get("51") == "5");
    CHECK(moveMap.get("28") == "90");
    CHECK(moveMap.get("29") == "-30");
    CHECK(moveMap.get("30") == "13"); // SineInOut
    CHECK(moveMap.get("62") == "1");
    CHECK(moveMap.get("87") == "1");

    // Transform & Remap: 90 deg CW around (0,0) maps (30, 0) -> (0, -30) and remaps group 5 -> 42
    TransformRemapOptions t;
    t.pivotX = 0; t.pivotY = 0;
    t.rotateDeg = 90.0;
    t.offsetX = 100.0; t.offsetY = 50.0;
    t.explicitGroupMap[5] = 42;
    std::string transformed = GDObjectCodec::transformAndRemapObject("1,901,2,30,3,0,51,5,57,5", t);
    auto tMap = GDObjectCodec::parseObjectString(transformed);
    CHECK(std::abs(GDObjectCodec::parseDouble(tMap.get("2")).value_or(999) - 100.0) < 1e-3);
    CHECK(std::abs(GDObjectCodec::parseDouble(tMap.get("3")).value_or(999) - 20.0) < 1e-3);
    CHECK(tMap.get("51") == "42");
    CHECK(tMap.get("57") == "42");

    // Pulse trigger targeting color channel (52=0) must remap color channel, NOT group!
    TransformRemapOptions tc;
    tc.explicitGroupMap[3] = 99;
    tc.explicitColorMap[3] = 77;
    std::string pulseTransformed = GDObjectCodec::transformAndRemapObject("1,1006,2,0,3,0,51,3,52,0", tc);
    auto pMap = GDObjectCodec::parseObjectString(pulseTransformed);
    CHECK(pMap.get("51") == "77");
}

void testHttpCodec() {
    // 1. Standard POST with Content-Length
    std::string rawPost =
        "POST /mcp?foo=bar%20baz&x=1 HTTP/1.1\r\n"
        "Host: 127.0.0.1:49220\r\n"
        "Content-Type: application/json\r\n"
        "Authorization: Bearer tok123\r\n"
        "Content-Length: 15\r\n"
        "\r\n"
        "{\"hello\":\"gd!\"}";
    auto r1 = HttpCodec::parseRequest(rawPost);
    CHECK(r1.status == HttpParseStatus::Complete);
    CHECK(r1.request.method == "POST");
    CHECK(r1.request.path == "/mcp");
    CHECK(r1.request.getHeader("authorization") == "Bearer tok123");
    CHECK(r1.request.body == "{\"hello\":\"gd!\"}");
    auto q = HttpCodec::parseQuery(r1.request.query);
    CHECK(q["foo"] == "bar baz");
    CHECK(q["x"] == "1");

    // 2. Chunked transfer encoding
    std::string rawChunked =
        "POST /mcp HTTP/1.1\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "5\r\n{\"a\":\r\n"
        "3\r\n12}\r\n"
        "0\r\n\r\n";
    auto r2 = HttpCodec::parseRequest(rawChunked);
    CHECK(r2.status == HttpParseStatus::Complete);
    CHECK(r2.request.body == "{\"a\":12}");

    // 3. Partial/Incomplete detection
    auto r3 = HttpCodec::parseRequest(std::string_view(rawPost).substr(0, rawPost.size() - 4));
    CHECK(r3.status == HttpParseStatus::Incomplete);

    // 4. Payload too large detection
    auto r4 = HttpCodec::parseRequest(rawPost, 8);
    CHECK(r4.status == HttpParseStatus::PayloadTooLarge);

    // 5. Response formatting
    auto resp = HttpCodec::buildResponse(200, "OK", "application/json", "{\"ok\":true}", {{"Mcp-Session-Id", "s1"}});
    CHECK(resp.find("HTTP/1.1 200 OK\r\n") == 0);
    CHECK(resp.find("Content-Length: 11\r\n") != std::string::npos);
    CHECK(resp.find("Mcp-Session-Id: s1\r\n") != std::string::npos);
    CHECK(resp.find("Access-Control-Allow-Origin: *\r\n") != std::string::npos);
}

void testPngEncoder() {
    uint32_t w = 64, h = 48;
    std::vector<uint8_t> rgba(w * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            size_t idx = (y * w + x) * 4;
            bool checker = ((x / 8) + (y / 8)) % 2 == 0;
            rgba[idx + 0] = static_cast<uint8_t>(checker ? (x * 4) : 20);
            rgba[idx + 1] = static_cast<uint8_t>(y * 5);
            rgba[idx + 2] = static_cast<uint8_t>(checker ? 220 : 90);
            rgba[idx + 3] = 255;
        }
    }

    auto png = PngEncoder::encodeRgbaToPng(rgba.data(), w, h);
    CHECK(png.size() > 64);
    // Verify PNG signature
    CHECK(png[0] == 137 && png[1] == 80 && png[2] == 78 && png[3] == 71);
    // Verify solid compression ratio vs raw 12288 bytes
    CHECK(png.size() < rgba.size());

    // Downsample test 64x48 -> 32x24
    auto small = PngEncoder::downsampleRgba(rgba.data(), w, h, 32, 24, false);
    CHECK(small.width == 32 && small.height == 24);
    CHECK(small.pixels.size() == 32 * 24 * 4);

    // Save PNG for external Python zlib/PNG pixel-exact verification
    std::ofstream out("test_encoder_output.png", std::ios::binary);
    if (out) {
        out.write(reinterpret_cast<char const*>(png.data()), static_cast<std::streamsize>(png.size()));
    }
}

void testLuaEngineAndSandbox() {
    MockLuaBackend backend;

    // 1. Procedural geometry, color, noise, PARAMS, trigger_chain, prefab.stamp
    LuaExecutionOptions opts;
    opts.params = matjson::makeObject({{"count", 12}, {"label", "ok"}});
    auto res = LuaEngine::execute(R"LUA(
        gd.seed(42)
        local r1 = gd.rand()
        local g = gd.alloc_group(1, "ring")
        local c = gd.alloc_color(1)
        local rgb = color.hsv_to_rgb(190, 0.9, 1.0)
        gd.set_color(c, {r = rgb.r, g = rgb.g, b = rgb.b, blending = true})
        local pts = geom.circle(300, 150, 90, PARAMS.count)
        for i, p in ipairs(pts) do
            local n = gd.fbm2d(i * 0.2, 0.5, 3)
            gd.place({id = 211, x = p.x, y = p.y + n * 10, rot = p.rot, color1 = c, groups = {g}})
        end
        local p3 = geom.project3d(50, 50, 50, 400, 300, 30, 45, 0)
        gd.place({id = 1764, x = p3.x, y = p3.y, scale = p3.scale})
        prefab.stamp("pillar", {x = 600, y = 0})
        local chain = gd.trigger_chain({
            at_time = 2.0,
            steps = {
                {type = "move", target_group = g, dx = 60, dy = 0, duration = 0.5, easing = "sine_out"},
                {type = "alpha", target_group = g, opacity = 0.2, duration = 0.3},
            }
        })
        print("placed ring:", PARAMS.label, r1)
        return {group = g, placed_chain = chain.placed, param_count = PARAMS.count}
    )LUA", backend, opts);

    CHECK(res.ok);
    CHECK(res.objectsPlaced == 12 + 1 + 2 + 4); // 12 circle + 1 3d + 2 prefab + 4 chain (starter+step1+spawn+step2)
    CHECK(res.stdoutText.find("placed ring:\tok") != std::string::npos);
    CHECK(res.returnValue["param_count"].asInt().unwrapOr(0) == 12);
    CHECK(backend.colorsSet.size() == 1);

    // 2. Sandbox security: io, os, package, debug, dofile, loadfile, require must all be nil
    auto sandRes = LuaEngine::execute(R"LUA(
        return {
            io = (io == nil),
            os = (os == nil),
            pkg = (package == nil),
            dbg = (debug == nil),
            dofile = (dofile == nil),
            loadfile = (loadfile == nil),
            req = (require == nil),
            bin_blocked = (load("\27Lua") == nil)
        }
    )LUA", backend);
    CHECK(sandRes.ok);
    CHECK(sandRes.returnValue["io"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["os"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["pkg"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["dbg"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["dofile"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["loadfile"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["req"].asBool().unwrapOr(false));
    CHECK(sandRes.returnValue["bin_blocked"].asBool().unwrapOr(false));

    // 3. Infinite loop watchdog protection
    LuaExecutionOptions loopOpts;
    loopOpts.maxInstructions = 50000;
    auto loopRes = LuaEngine::execute("while true do end", backend, loopOpts);
    CHECK(!loopRes.ok);
    CHECK(loopRes.error.find("instruction budget") != std::string::npos);

    // 4. Max object cap enforcement
    LuaExecutionOptions capOpts;
    capOpts.maxObjects = 25;
    auto capRes = LuaEngine::execute("for i=1,100 do gd.place({id=1,x=i*30,y=15}) end", backend, capOpts);
    CHECK(!capRes.ok);
    CHECK(capRes.error.find("max object placement limit") != std::string::npos);

    // 5. Dry-run mode does not touch backend.committed
    size_t beforeCount = backend.committed.size();
    LuaExecutionOptions dryOpts;
    dryOpts.dryRun = true;
    auto dryRes = LuaEngine::execute("for i=1,5 do gd.place({id=1,x=i*30,y=15}) end", backend, dryOpts);
    CHECK(dryRes.ok);
    CHECK(dryRes.objectsPlaced == 5);
    CHECK(backend.committed.size() == beforeCount);

    // 6. Verify all 4 real showcase Lua scripts execute cleanly!
    std::vector<std::string> showcaseFiles = {
        "scripts/01_neon_tunnel.lua",
        "scripts/02_wave_corridor.lua",
        "scripts/03_kinetic_boss_rig.lua",
        "scripts/04_3d_wireframe_cube.lua",
    };
    for (auto const& path : showcaseFiles) {
        std::ifstream f(path);
        if (!f) {
            f.open("../" + path);
        }
        CHECK(f.good());
        if (f) {
            std::stringstream ss;
            ss << f.rdbuf();
            MockLuaBackend sb;
            auto sr = LuaEngine::execute(ss.str(), sb);
            if (!sr.ok) {
                std::cerr << "Showcase script failed (" << path << "): " << sr.error << "\n";
            }
            CHECK(sr.ok);
            CHECK(sr.objectsPlaced > 10);
            std::cout << "  [Showcase OK] " << path << " -> " << sr.objectsPlaced
                      << " objects (" << sr.durationMs << " ms)\n";
        }
    }
}

} // namespace

int main() {
    std::cout << "Running Editor MCP Core & Lua 5.4 Unit Tests...\n";
    testGDObjectCodec();
    testHttpCodec();
    testPngEncoder();
    testLuaEngineAndSandbox();
    std::cout << "Results: " << g_passed << " passed, " << g_failed << " failed.\n";
    return g_failed == 0 ? 0 : 1;
}
