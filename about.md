# Editor MCP

**Editor MCP** turns the Geometry Dash 2.2 Level Editor into a programmable, agent-ready creative workstation powered by the **Model Context Protocol (MCP)** and an embedded **Lua 5.4** procedural generation engine.

## Highlights

- **Native MCP Streamable HTTP Server (`POST /mcp`) + REST API** bound safely to `127.0.0.1:49220` using Geode's async `arc` runtime with zero main-thread blocking.
- **42 Rich Editor Tools** covering:
  - Level lifecycle (`list_local_levels`, `create_and_open_level`, `open_local_level`, `save_level`, `export_level_string`, `import_level_string`, `undo`, `redo`, `playtest_control`)
  - High-speed atomic batch placement, modification, deletion, duplication (with automatic group remapping), and geometric transforms (`place_objects`, `modify_objects`, `delete_objects`, `duplicate_objects`, `transform_objects`)
  - Spatial & semantic querying (`query_objects`, `get_object_details`, `select_objects`, `search_object_catalog`)
  - First-class 2.1/2.2 triggers, BPM/music-time conversion, and auto-wired spawn trigger chains (`create_trigger`, `create_trigger_chain`, `time_position_convert`)
  - Native ID allocation & naming, color channels, level settings, and editor layers (`allocate_ids`, `list_used_ids`, `get_color_channels`, `set_color_channel`, `get_level_settings`, `set_level_settings`, `set_editor_layer`)
  - **Visual Feedback & Diagnostics**: camera control, OpenGL viewport PNG screenshots returned directly as MCP image content blocks (`capture_viewport`), ASCII grid inspection (`inspect_grid_ascii`), and full trigger/level analytics (`analyze_level`)
- **Sandboxed Lua 5.4 Procedural Engine** with built-in `gd.*`, `geom.*`, `color.*`, and `prefab.*` standard libraries, deterministic RNG, 2D Simplex/Value noise, 3D wireframe projection, instruction-budget watchdog, and single-undo atomic batch flushing.
- **Reusable Prefab Library**: save selected structures to disk and stamp them anywhere with rotation, scaling, mirroring, and automatic group/color channel remapping.
- **In-Game Control Panel** (`Ctrl+Shift+M` or the editor HUD badge) with server status, one-click MCP config copy, read-only lock, live activity log, and built-in Lua script runner.
