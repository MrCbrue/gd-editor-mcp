# Editor MCP — Agent & Integration Guide

This guide explains how to connect AI coding/creative agents (Claude Desktop, Cursor, Windsurf, Antigravity, or custom Python/Node clients) to **Geometry Dash** via **Editor MCP** and get the best results when creating complex levels.

---

## 1. Quick Start Connection

When Geometry Dash is running with **Editor MCP** installed and enabled, the mod listens on:

- **MCP Streamable HTTP Endpoint:** `http://127.0.0.1:49220/mcp`
- **Health Check:** `GET http://127.0.0.1:49220/health`
- **REST Tools List:** `GET http://127.0.0.1:49220/api/tools`
- **Direct REST Call:** `POST http://127.0.0.1:49220/api/call`
- **Live Activity Feed:** `GET http://127.0.0.1:49220/api/events?limit=50`

> Tip: Press **`Ctrl+Shift+M`** inside the GD editor (or click the **MCP** HUD badge) to open the Control Panel and click **Copy Config** to copy your exact JSON config!

### Option A: Direct Streamable HTTP MCP Client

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

If you set a **Bearer Auth Token** in the Geode mod settings:

```json
{
  "mcpServers": {
    "gd-editor": {
      "type": "http",
      "url": "http://127.0.0.1:49220/mcp",
      "headers": {
        "Authorization": "Bearer YOUR_SECRET_TOKEN"
      }
    }
  }
}
```

### Option B: Stdio MCP Bridge (Claude Desktop / Stdio-Only Hosts)

Use the zero-dependency Python 3 bridge at `bridge/gd_editor_mcp_bridge.py`:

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

---

## 2. Recommended Agent Workflow for Complex Levels

1. **Orient & Inspect**: Call `get_editor_state` (or `list_local_levels` + `create_and_open_level` / `open_local_level`) and read `gd://docs/object-ids`, `gd://docs/triggers`, and `gd://docs/lua-api`.
2. **Allocate Clean Namespaced IDs**: Call `allocate_ids` (`group`, `color`, `item`, `editor_layer`) with human-readable `name_prefix` labels so GD's own editor displays clean group names.
3. **Establish Palette & Settings**: Call `set_level_settings` (`start_mode`, `start_speed`, `background`, `ground`, `audio_track`) and `set_color_channel` (including `1000=BG`, `1001=G1`, `1002=Line`, `1004=Obj`, and blending glow channels).
4. **Sync to Music**: Use `time_position_convert` with `bpm` + `beat_count` to get exact X coordinates for every musical beat across speed portals.
5. **Build Gameplay First, Then Art & Effects**:
   - Place gameplay platforms, portals, orbs, and spikes via `place_objects` or `run_lua_script`.
   - Use `run_lua_script` for large procedural structures (arches, wave corridors, parallax cities, 3D wireframes, particle/glow fields). All objects placed by one script commit in **a single atomic Ctrl+Z undo step**!
   - Save reusable decorative structures or boss components with `save_prefab` and instantiate them anywhere with `stamp_prefab` (`auto_remap_groups: true` ensures every stamped copy's triggers work independently!).
   - Wire animations with `create_trigger` and `create_trigger_chain` (supports looping and `at_time`).
6. **Close the Visual Loop**:
   - Call `capture_viewport` (with `focus_group` or `x`, `y`, `zoom`) to receive a crisp PNG screenshot of the live GD editor right inside your MCP conversation!
   - Call `inspect_grid_ascii` for quick spatial collision/clearance checks.
   - Call `analyze_level` to catch dangling trigger targets or object-budget issues.
   - Call `save_level` regularly.

---

## 3. Complete MCP Tool Reference (42 Tools)

| Category | Tools |
| :--- | :--- |
| **Lifecycle & Session** | `get_editor_state`, `list_local_levels`, `create_and_open_level`, `open_local_level`, `save_level`, `export_level_string`, `import_level_string`, `undo`, `redo`, `playtest_control` |
| **Batch Editing & Transforms** | `place_objects`, `modify_objects`, `delete_objects`, `duplicate_objects`, `transform_objects` |
| **Querying & Catalog** | `query_objects`, `get_object_details`, `select_objects`, `search_object_catalog` |
| **Triggers & Music Sync** | `create_trigger`, `create_trigger_chain`, `time_position_convert` |
| **IDs, Colors & Settings** | `allocate_ids`, `list_used_ids`, `get_color_channels`, `set_color_channel`, `get_level_settings`, `set_level_settings`, `set_editor_layer` |
| **Camera, Vision & Analysis** | `set_editor_camera`, `capture_viewport`, `analyze_level`, `inspect_grid_ascii` |
| **Lua 5.4 Procedural Engine** | `run_lua_script`, `save_script`, `list_scripts`, `get_script`, `delete_script` |
| **Reusable Prefabs** | `save_prefab`, `stamp_prefab`, `list_prefabs`, `delete_prefab` |

---

## 4. Direct HTTP / Python Example

```python
import urllib.request, json

def call_gd(tool, arguments=None):
    req = urllib.request.Request(
        "http://127.0.0.1:49220/api/call",
        data=json.dumps({"tool": tool, "arguments": arguments or {}}).encode(),
        headers={"Content-Type": "application/json"},
    )
    with urllib.request.urlopen(req) as r:
        return json.loads(r.read().decode())

print(call_gd("get_editor_state"))
print(call_gd("place_objects", {
    "objects": [
        {"id": 1, "x": 315, "y": 15},
        {"id": 1, "x": 345, "y": 15},
        {"id": 8, "x": 345, "y": 45},
    ]
}))
```
