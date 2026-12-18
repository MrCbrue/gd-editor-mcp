# Geometry Dash Editor MCP (`andrew.editor-mcp`)

A complete **Geode v6.1.0** mod for **Geometry Dash 2.2091** that exposes the GD Level Editor as a full **Model Context Protocol (MCP)** Streamable HTTP server, REST API, and sandboxed **Lua 5.4** procedural level-generation engine.

Built for autonomous AI agents and power-creators designing intricate, high-object-count Geometry Dash levels.

---

## Features

- **Native MCP Streamable HTTP Server (`POST /mcp`)** — Runs asynchronously on Geode's `arc` I/O runtime bound safely to `127.0.0.1:49220` with zero main-thread stalls, optional Bearer token auth, CORS support, JSON-RPC 2.0 batching, and a live **Read-Only Lock** toggle.
- **42 Specialized Editor Tools** — Full level lifecycle (with safe deferred editor-to-editor scene transitions), atomic batch placement/modification/deletion (up to 15,000 objects per batch in a single `Ctrl+Z` undo step), duplication with automatic fresh group-ID remapping, geometric transforms, 2.2 named trigger builders & auto-wired looping Spawn chains, BPM-to-X music sync, native ID allocators & naming, color channels, level settings, and live `ObjectToolbox` catalog search across 4,000+ objects.
- **Multimodal Visual Feedback (`capture_viewport`)** — Captures the live OpenGL editor canvas via `CCRenderTexture`, downsamples & compresses to PNG in pure C++ in memory, and returns a native MCP `image` content block so vision-capable agents can see what they built and iterate.
- **Sandboxed Lua 5.4.8 Procedural Engine** — Execute complex generative geometry directly inside GD with built-in `gd.*`, `geom.*` (`line`, `arc`, `circle`, `ellipse`, `bezier`, `rect`, `fill_rect`, `polygon`, `spiral`, `wave`, `project3d`), `color.*`, `prefab.*`, deterministic RNG, and 2D Perlin/FBM noise. Protected by an instruction-count watchdog and object cap, with `dry_run` preview and persistent script library.
- **Reusable Prefab System** — Save any selection or group to disk and stamp it anywhere with rotation, scaling, mirroring, and automatic non-colliding group remapping across both geometry and triggers.
- **In-Game Editor HUD & Control Panel (`Ctrl+Shift+M`)** — Compact `MCP` status button inside the editor's playback menu, one-click MCP config copy, real-time agent activity log, and interactive Lua 5.4 script runner.
- **Zero-Dependency Python Stdio Bridge** — Connect Claude Desktop, Cursor, or any stdio MCP host immediately via [`bridge/gd_editor_mcp_bridge.py`](bridge/gd_editor_mcp_bridge.py).

---

## Installation (Compiled Release)

1. Install [Geode](https://geode-sdk.org/) (`v6.1.0+`) for **Geometry Dash 2.2091** (Windows x64).
2. Download `andrew.editor-mcp.geode` from the latest **GitHub Release**.
3. Copy `andrew.editor-mcp.geode` into your Geometry Dash `geode/mods/` folder (e.g. `C:\Program Files (x86)\Steam\steamapps\common\Geometry Dash\geode\mods\`) — or install it from file inside the Geode in-game menu.
4. Launch Geometry Dash. The MCP server starts automatically on `http://127.0.0.1:49220/mcp`.
5. Open any level in the editor and press **`Ctrl+Shift+M`** (or click the **MCP** badge) to check status, copy your MCP client JSON config, toggle Read-Only Lock, or view the live activity log.

> Recommended companion mod: **`geode.node-ids` (`>=v1.23.0`)** so the `MCP` HUD button aligns inside the editor's playback menu.

---

## Connecting an MCP Client

### Streamable HTTP (Direct)

```json
{
  "mcpServers": {
    "gd-editor": {
      "type": "http",
      "url": "http://127.0.0.1:49220/mcp"
    }
  }
}
```

### Stdio Bridge (Claude Desktop / Stdio-Only Hosts)

```json
{
  "mcpServers": {
    "gd-editor": {
      "command": "python",
      "args": [
        "/path/to/gd-editor-mcp/bridge/gd_editor_mcp_bridge.py",
        "--url",
        "http://127.0.0.1:49220/mcp"
      ]
    }
  }
}
```

See [`docs/AGENT_GUIDE.md`](docs/AGENT_GUIDE.md) for authentication, REST endpoints, complete 42-tool reference, and recommended agent workflows.

---

## Project Layout

```text
├── .github/workflows/build.yml     # GitHub Actions Geode Win64 build & tag release workflow
├── CMakeLists.txt                  # Geode v6.1.0 + Arc Net/Time + Lua 5.4.8 + Unit Tests
├── mod.json                        # Mod manifest & Settings v3 schema
├── logo.png                        # Mod icon
├── about.md / changelog.md         # In-game Geode mod description & changelog
├── src/
│   ├── main.cpp                    # Mod lifecycle, settings listeners & keybind hook
│   ├── core/                       # Thread-safe ActivityLog & main-thread coroutine bridge
│   ├── server/                     # HTTP/1.1 codec, ToolRegistry (42 tools), Arc MCP server
│   ├── editor/                     # GDObjectCodec, PngEncoder, ObjectRegistry, EditorEngine
│   ├── scripting/                  # Sandboxed Lua 5.4 engine & PrefabManager
│   └── ui/                         # Editor HUD indicator & tabbed McpControlPopup
├── bridge/
│   └── gd_editor_mcp_bridge.py     # Zero-dependency stdio <-> Streamable HTTP MCP bridge
├── scripts/                        # 4 showcase procedural Lua generators
├── docs/
│   └── AGENT_GUIDE.md              # Agent setup, MCP configs, workflows & API guide
└── tests/
    ├── test_core.cpp               # Standalone C++ unit tests (codecs, PNG, Lua sandbox)
    └── test_bridge.py              # End-to-end Python MCP bridge & framing tests
```

---

## Building from Source (Windows / Geode v6.1.0)

Requires Geode CLI `4.x`, Geode SDK `v6.1.0`, CMake `3.25+`, Ninja, and Clang/LLVM (x86_64 MSVC target).

```powershell
# Build & package andrew.editor-mcp.geode
geode build --ninja --config RelWithDebInfo -- -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
```

### Running Tests

```powershell
# C++ core + Lua 5.4 unit test suite
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DEDITOR_MCP_BUILD_TESTS=ON
cmake --build build --target editor_mcp_tests
.\build\editor_mcp_tests.exe

# Python stdio-to-HTTP MCP bridge tests
python tests/test_bridge.py
```

---

## License

MIT License — see [`LICENSE`](LICENSE).
