#include "ToolRegistry.hpp"

#include "../core/ActivityLog.hpp"

#include <chrono>
#include <fmt/format.h>

namespace editor_mcp {

ToolRegistry& ToolRegistry::get() {
    static ToolRegistry instance;
    return instance;
}

void ToolRegistry::registerTool(ToolSpec spec) {
    if (!m_tools.contains(spec.name)) {
        m_toolOrder.push_back(spec.name);
    }
    m_tools[spec.name] = std::move(spec);
}

void ToolRegistry::registerResource(ResourceSpec spec) {
    if (!m_resources.contains(spec.uri)) {
        m_resourceOrder.push_back(spec.uri);
    }
    m_resources[spec.uri] = std::move(spec);
}

void ToolRegistry::registerPrompt(PromptSpec spec) {
    if (!m_prompts.contains(spec.name)) {
        m_promptOrder.push_back(spec.name);
    }
    m_prompts[spec.name] = std::move(spec);
}

bool ToolRegistry::hasTool(std::string const& name) const {
    return m_tools.contains(name);
}

bool ToolRegistry::isToolReadOnly(std::string const& name) const {
    auto it = m_tools.find(name);
    return it != m_tools.end() && it->second.readOnly;
}

matjson::Value ToolRegistry::listToolsJson() const {
    std::vector<matjson::Value> tools;
    tools.reserve(m_toolOrder.size());
    for (auto const& name : m_toolOrder) {
        auto const& t = m_tools.at(name);
        tools.push_back(matjson::makeObject({
            {"name", t.name},
            {"description", t.description},
            {"inputSchema", t.inputSchema},
            {"annotations", matjson::makeObject({
                {"readOnlyHint", t.readOnly},
                {"destructiveHint", !t.readOnly},
                {"openWorldHint", false},
            })},
        }));
    }
    return matjson::makeObject({{"tools", tools}});
}

matjson::Value ToolRegistry::listResourcesJson() const {
    std::vector<matjson::Value> resources;
    resources.reserve(m_resourceOrder.size());
    for (auto const& uri : m_resourceOrder) {
        auto const& r = m_resources.at(uri);
        resources.push_back(matjson::makeObject({
            {"uri", r.uri},
            {"name", r.name},
            {"description", r.description},
            {"mimeType", r.mimeType},
        }));
    }
    return matjson::makeObject({{"resources", resources}});
}

matjson::Value ToolRegistry::listPromptsJson() const {
    std::vector<matjson::Value> prompts;
    prompts.reserve(m_promptOrder.size());
    for (auto const& name : m_promptOrder) {
        auto const& p = m_prompts.at(name);
        std::vector<matjson::Value> args;
        for (auto const& a : p.arguments) {
            args.push_back(matjson::makeObject({
                {"name", a.name},
                {"description", a.description},
                {"required", a.required},
            }));
        }
        prompts.push_back(matjson::makeObject({
            {"name", p.name},
            {"description", p.description},
            {"arguments", args},
        }));
    }
    return matjson::makeObject({{"prompts", prompts}});
}

ToolResult ToolRegistry::callTool(
    std::string const& name,
    matjson::Value const& arguments,
    bool readOnlyMode
) const {
    auto start = std::chrono::steady_clock::now();

    auto it = m_tools.find(name);
    if (it == m_tools.end()) {
        auto res = ToolResult::error(fmt::format("Unknown tool '{}'", name));
        ActivityLog::get().record(name, res.summary, false, 0.0);
        return res;
    }

    auto const& spec = it->second;
    if (readOnlyMode && !spec.readOnly) {
        auto res = ToolResult::error(fmt::format(
            "Tool '{}' is blocked because Editor MCP Read-Only Mode is enabled.", name
        ));
        ActivityLog::get().record(name, "Blocked (read-only)", false, 0.0);
        return res;
    }

    matjson::Value safeArgs = arguments.isObject() ? arguments : matjson::makeObject({});
    ToolResult res = spec.handler ? spec.handler(safeArgs) : ToolResult::error("Tool has no handler");

    auto elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start
    ).count();

    ActivityLog::get().record(name, res.summary, !res.isError, elapsedMs);
    return res;
}

std::optional<matjson::Value> ToolRegistry::readResource(std::string const& uri) const {
    auto it = m_resources.find(uri);
    if (it == m_resources.end() || !it->second.reader) {
        return std::nullopt;
    }
    return it->second.reader();
}

std::optional<matjson::Value> ToolRegistry::getPrompt(
    std::string const& name,
    matjson::Value const& args
) const {
    auto it = m_prompts.find(name);
    if (it == m_prompts.end() || !it->second.builder) {
        return std::nullopt;
    }
    matjson::Value safeArgs = args.isObject() ? args : matjson::makeObject({});
    return it->second.builder(safeArgs);
}

void ToolRegistry::registerBuiltInDocsAndPrompts() {
    registerResource({
        "gd://docs/object-ids",
        "Geometry Dash 2.2 Common Object IDs & Coordinate Guide",
        "Quick reference for GD grid coordinates (30 units = 1 block), common blocks, spikes, portals, orbs, pads, glows, and 2.2 triggers.",
        "text/markdown",
        []() {
            static constexpr char const* kDoc = R"GD(# Geometry Dash 2.2 Editor Coordinate & Object Reference

## Coordinate System
- **1 Grid Block = 30.0 units** (`x` right, `y` up).
- Ground surface is `y = 0`; the first resting block row sits centered at `y = 15`, second at `y = 45`, third at `y = 75` (`y = 15 + row * 30`).
- Player starts near `x = 0, y = 15`. Leave ~300 units (`x = 0..300`) as a comfortable lead-in before hazards.
- **Rotation (`rot`)**: clockwise degrees in GD (`90` = 90 deg CW, `180` = upside down).
- **Z-Layer (`z_layer`)**: `B5=-5, B4=-3, B3=-1, B2=1, B1=3, Default=0, T1=5, T2=7, T3=9, T4=11`.
- **Special Color Channels**: `1000=BG, 1001=G1, 1002=Line, 1003=3DL, 1004=Obj, 1005=P1, 1006=P2, 1007=LBG, 1009=G2, 1010=Black, 1011=White, 1012=Lighter`.

## Essential Object IDs
- **Blocks & Slopes**: `1` Basic grid block, `2` Brick block, `211` Solid white colorable block (great for custom art!), `467` Grid half-slab, `468` Outline block, `507` Glow edge line, `1751` Solid bevel block, `289` 45-deg slope, `291` 22.5-deg shallow slope.
- **Hazards**: `8` Standard spike, `39` Half-spike, `103` Small spike, `1705` Sawblade small, `1706` Sawblade medium, `1707` Sawblade large, `88` Small gear, `89` Medium gear.
- **Portals**: `10` Normal gravity, `11` Upside-down gravity, `12` Cube, `13` Ship, `47` Ball, `111` UFO, `660` Wave, `745` Robot, `1331` Spider, `1933` Swing, `99` Normal size, `101` Mini size, `286` Dual ON, `287` Dual OFF, `45` Mirror ON, `46` Mirror OFF.
- **Speed Portals**: `200` 0.5x Slow, `201` 1x Normal, `202` 2x Fast, `203` 3x Faster, `1334` 4x Fastest.
- **Jump Orbs & Pads**: `36` Yellow orb, `141` Pink orb, `1333` Red orb, `84` Blue gravity orb, `1022` Green orb, `1330` Black drop orb, `1704` Green dash orb, `1751` Pink dash orb, `3004` Spider orb; `35` Yellow pad, `140` Pink pad, `1332` Red pad, `67` Blue pad, `3005` Spider pad.
- **Decoration & Glow**: `503` Circular radial glow, `1011` Soft edge glow, `1764` Basic circle (colorable vector shape!), `1765` Pixel square (colorable), `914` Text object (set `text` field!).
- **Triggers**: `899` Color, `901` Move, `1006` Pulse, `1007` Alpha, `1049` Toggle, `1268` Spawn, `1346` Rotate, `1347` Follow, `1520` Shake, `1616` Stop, `1811` Instant Count, `1814` Follow Player Y, `1815` Collision, `1816` Collision Block, `1817` Pickup, `1912` Random, `1913` Camera Zoom, `1914` Static Camera, `1916` Camera Offset, `1934` Song, `2067` Scale, `2903` Gradient, `2904` Shader, `3006` Reverse, `3600` End, `3602` SFX, `3608` TimeWarp.

Use `search_object_catalog` to search all 4000+ live GD 2.2 object IDs by keyword or frame name!
)GD";
            return matjson::makeObject({
                {"uri", "gd://docs/object-ids"},
                {"mimeType", "text/markdown"},
                {"text", kDoc},
            });
        }
    });

    registerResource({
        "gd://docs/triggers",
        "Geometry Dash 2.2 Trigger & Easing Reference",
        "Reference for trigger types, easing names, spawn chains, and raw GD property keys.",
        "text/markdown",
        []() {
            static constexpr char const* kDoc = R"GD(# Geometry Dash 2.2 Trigger & Property Reference

## Named Trigger Types (for `create_trigger` & `create_trigger_chain`)
- `move` (901): `target_group`, `dx`, `dy`, `duration`, `easing`, `easing_rate`, `lock_x`, `lock_y`
- `color` (899): `target_channel`, `r`, `g`, `b`, `opacity`, `duration`, `blending`, `copy_color_id`, `copy_opacity`
- `pulse` (1006): `target_group` or `target_channel`, `r`, `g`, `b`, `fade_in`, `hold`, `fade_out`, `pulse_mode` (0=color,1=hsv), `target_type` (0=channel,1=group), `exclusive`, `main_only`, `detail_only`
- `alpha` (1007): `target_group`, `opacity`, `duration`
- `toggle` (1049): `target_group`, `activate` (bool)
- `spawn` (1268): `target_group`, `delay`, `delay_variance`, `spawn_ordered`, `preview_disable`
- `rotate` (1346): `target_group`, `center_group`, `degrees`, `times_360`, `duration`, `easing`, `lock_rotation`
- `scale` (2067): `target_group`, `center_group`, `scale_x`, `scale_y`, `duration`, `easing`
- `follow` (1347): `target_group`, `follow_group`, `x_mod`, `y_mod`, `duration`
- `shake` (1520): `strength`, `interval`, `duration`
- `stop` (1616): `target_group`
- `pickup` (1817): `item_id`, `count`
- `instant_count` (1811): `item_id`, `target_group`, `count`, `comparison` (0=eq,1=gt,2=lt), `activate`
- `camera_zoom` (1913): `zoom`, `duration`, `easing`
- `camera_offset` (1916): `dx`, `dy`, `duration`, `easing`
- `camera_static` (1914): `target_group`, `exit_static`, `duration`, `easing`
- `timewarp` (3608): `time_mod`
- `random` (1912): `group_a`, `group_b`, `chance` (0..100)
- `end` (3600): ends level / custom target

## Named Easing Types
`none`, `ease_in_out`, `ease_in`, `ease_out`, `elastic_in_out`, `elastic_in`, `elastic_out`, `bounce_in_out`, `bounce_in`, `bounce_out`, `exponential_in_out`, `exponential_in`, `exponential_out`, `sine_in_out`, `sine_in`, `sine_out`, `back_in_out`, `back_in`, `back_out`

## Trigger Activation Flags (supported on all triggers)
- `spawn_triggered`: true -> fires when its own group is spawned by a Spawn trigger
- `touch_triggered`: true -> fires when player touches it
- `multi_trigger`: true -> can re-trigger repeatedly
- `at_time`: seconds -> automatically computes `x` via GD's `posForTime(seconds)`!
)GD";
            return matjson::makeObject({
                {"uri", "gd://docs/triggers"},
                {"mimeType", "text/markdown"},
                {"text", kDoc},
            });
        }
    });

    registerResource({
        "gd://docs/lua-api",
        "Editor MCP Sandboxed Lua 5.4 Procedural Scripting API",
        "Complete API reference for the embedded Lua 5.4 scripting engine (gd, geom, color, prefab modules).",
        "text/markdown",
        []() {
            static constexpr char const* kDoc = R"GD(# Editor MCP Lua 5.4 Scripting API

Scripts execute in a sandboxed Lua 5.4 VM (`math`, `string`, `table`, `utf8`, `coroutine`, safe `base`).
All `gd.place*` calls are buffered and committed in **one atomic GD batch** (single Ctrl+Z undo step!).

## `gd` Module
- `gd.place(spec)` — Place object table `{id, x, y, rot, scale, scale_x, scale_y, flip_x, flip_y, z_layer, z_order, layer, layer2, color1, color2, groups={...}, text="...", no_glow=true, hide=false, dont_fade=true, dont_enter=true, hsv1="...", props={["key"]="val"}}`. Returns batch index (1-based).
- `gd.place_raw(gdString)` — Append raw GD semicolon-delimited object string(s).
- `gd.flush()` — Immediately commit buffered placements and return an array of real object handles.
- `gd.trigger(type, spec)` — Place a named trigger (`"move"`, `"color"`, `"pulse"`, `"alpha"`, `"toggle"`, `"spawn"`, `"rotate"`, `"scale"`, `"shake"`, `"camera_zoom"`, etc.). Supports `at_time = seconds`!
- `gd.trigger_chain(opts)` — Build an ordered spawn trigger chain (`{x, y, at_time, start_group, steps={...}}`).
- `gd.query(filter)` — Query live objects `{min_x, max_x, min_y, max_y, group, id, layer, limit}`.
- `gd.modify(handle, patch)` — Modify an existing object by handle.
- `gd.delete(handles)` — Delete objects by handle array.
- `gd.alloc_group([count], [name])` — Allocate free group ID(s) using GD's native allocator.
- `gd.alloc_color([count], [name])` — Allocate free color channel ID(s).
- `gd.alloc_item([count], [name])` — Allocate free item ID(s).
- `gd.set_color(channel, {r, g, b, opacity, blending})` — Configure a color channel.
- `gd.time_to_x(seconds)` / `gd.x_to_time(x)` — Exact music-sync conversion using GD's speed portals.
- `gd.state()` — Returns `{object_count, level_name, length_x, current_layer, selected_count}`.
- `gd.camera(x, y, [zoom])` — Move editor camera.
- `gd.seed(n)` / `gd.rand([a], [b])` — Deterministic PRNG.
- `gd.noise2d(x, y)` / `gd.fbm2d(x, y, [octaves])` — Smooth 2D value/gradient noise in `[-1, 1]`.
- `print(...)` — Appends to script stdout returned to the agent.

## `geom` Module (returns arrays of `{x, y, rot}` points)
- `geom.line(x1, y1, x2, y2, count)`
- `geom.arc(cx, cy, radius, startDeg, endDeg, count)`
- `geom.circle(cx, cy, radius, count)`
- `geom.ellipse(cx, cy, rx, ry, count)`
- `geom.bezier(p0, p1, p2, p3, count)` (cubic or quadratic if `p3 == nil`)
- `geom.rect(x, y, w, h, step)` (hollow perimeter)
- `geom.fill_rect(x, y, w, h, stepX, stepY)` (filled grid)
- `geom.polygon(cx, cy, radius, sides, [rotDeg], [pointsPerEdge])`
- `geom.spiral(cx, cy, rStart, rEnd, turns, count)`
- `geom.wave(xStart, xEnd, yCenter, amplitude, frequency, count, [phase])`
- `geom.project3d(x, y, z, fov, camDist, [rx], [ry], [rz])` -> returns `{x, y, scale, depth}`

## `color` Module
- `color.hsv_to_rgb(h, s, v)` -> `{r, g, b}` (`h` in 0..360, `s,v` in 0..1)
- `color.rgb_to_hsv(r, g, b)` -> `{h, s, v}`
- `color.lerp(c1, c2, t)` -> `{r, g, b}`
- `color.hex("#rrggbb")` -> `{r, g, b}`

## `prefab` Module
- `prefab.list()` -> array of saved prefab names
- `prefab.stamp(name, {x, y, scale, rot, flip_x, flip_y, group_offset, color_offset, layer})`
)GD";
            return matjson::makeObject({
                {"uri", "gd://docs/lua-api"},
                {"mimeType", "text/markdown"},
                {"text", kDoc},
            });
        }
    });

    registerPrompt({
        "design-gd-level-section",
        "Step-by-step workflow for designing, building, verifying, and visually polishing a Geometry Dash level section.",
        {
            {"theme", "Visual theme & mood (e.g., cyberpunk neon city, volcanic cavern, minimalist geometric)", true},
            {"gamemode", "Primary gamemode (cube, ship, wave, ball, ufo, robot, spider, swing)", false},
            {"duration_seconds", "Target section length in seconds", false},
        },
        [](matjson::Value const& args) {
            std::string theme = args["theme"].asString().unwrapOr("neon geometric");
            std::string mode = args["gamemode"].asString().unwrapOr("cube");
            std::string dur = args["duration_seconds"].asString().unwrapOr("15");
            std::string text = fmt::format(
                "Design and build a Geometry Dash 2.2 level section with theme '{}', gamemode '{}', and duration ~{}s.\n"
                "Follow this workflow:\n"
                "1. Inspect the current editor state (`get_editor_state`, `get_level_settings`, `get_color_channels`).\n"
                "2. Allocate clean color channels & group IDs with descriptive names (`allocate_ids`).\n"
                "3. Configure a cohesive color palette (`set_color_channel`) using blending glow channels and dark high-contrast backgrounds.\n"
                "4. Build the playable gameplay layout first (platforms, jumps, portals, orbs) synced to time via `time_position_convert`, keeping fair sightreading and clearance.\n"
                "5. Layer rich block design, air deco, parallax backgrounds, and animated triggers using `run_lua_script` + `create_trigger_chain`.\n"
                "6. Visually inspect your result by moving the camera (`set_editor_camera`) and taking screenshots (`capture_viewport`) plus running `analyze_level`, then refine any alignment or readability flaws.",
                theme, mode, dur
            );
            return matjson::makeObject({
                {"description", "Guided GD level section workflow"},
                {"messages", std::vector<matjson::Value>{
                    matjson::makeObject({
                        {"role", "user"},
                        {"content", matjson::makeObject({{"type", "text"}, {"text", text}})},
                    }),
                }},
            });
        }
    });

    registerPrompt({
        "build-trigger-animation",
        "Workflow for authoring synchronized multi-stage trigger animations using spawn chains and easing.",
        {
            {"effect", "Description of the animated effect or boss attack", true},
            {"start_time", "Song timestamp in seconds when the animation begins", false},
        },
        [](matjson::Value const& args) {
            std::string effect = args["effect"].asString().unwrapOr("kinetic pulsing structure");
            std::string startTime = args["start_time"].asString().unwrapOr("5.0");
            std::string text = fmt::format(
                "Build a synchronized Geometry Dash 2.2 trigger animation for '{}' starting at {}s.\n"
                "1. Allocate dedicated named groups (`allocate_ids`) for each moving/rotating/pulsing rig part and its center pivot.\n"
                "2. Place the visual geometry with `run_lua_script` or `place_objects` assigning clean Z-orders and group memberships.\n"
                "3. Use `create_trigger_chain` with `at_time: {}` to wire spawn-ordered move, rotate, scale, pulse, and alpha triggers with expressive easings.\n"
                "4. Verify trigger references with `analyze_level` and visually check resting pose with `capture_viewport`.",
                effect, startTime, startTime
            );
            return matjson::makeObject({
                {"description", "Trigger animation authoring guide"},
                {"messages", std::vector<matjson::Value>{
                    matjson::makeObject({
                        {"role", "user"},
                        {"content", matjson::makeObject({{"type", "text"}, {"text", text}})},
                    }),
                }},
            });
        }
    });

    registerPrompt({
        "write-procedural-lua-generator",
        "Workflow for writing reusable procedural Lua 5.4 generators in Editor MCP.",
        {
            {"structure", "What to procedurally generate (e.g., spiral tunnel, fractal skyline, 3D wireframe)", true},
        },
        [](matjson::Value const& args) {
            std::string structure = args["structure"].asString().unwrapOr("procedural geometric backdrop");
            std::string text = fmt::format(
                "Write a clean, parameterized Lua 5.4 script to procedurally generate '{}' in Geometry Dash.\n"
                "1. Read `gd://docs/lua-api` for the `gd`, `geom`, `color`, and `prefab` libraries.\n"
                "2. Allocate fresh groups and color channels inside the script (`gd.alloc_group`, `gd.alloc_color`).\n"
                "3. Use `gd.seed(...)` so results are reproducible and iterate fast with `undo` + `run_lua_script`.\n"
                "4. Save polished generators with `save_script` so the user can re-run them anytime from the in-game Ctrl+Shift+M panel.\n"
                "5. Verify output with `capture_viewport`.",
                structure
            );
            return matjson::makeObject({
                {"description", "Procedural Lua generator guide"},
                {"messages", std::vector<matjson::Value>{
                    matjson::makeObject({
                        {"role", "user"},
                        {"content", matjson::makeObject({{"type", "text"}, {"text", text}})},
                    }),
                }},
            });
        }
    });
}

} // namespace editor_mcp
