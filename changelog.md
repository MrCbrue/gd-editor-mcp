# v1.0.0

- Initial complete release of **Editor MCP** for Geometry Dash 2.2091 / Geode v6.1.0.
- Full MCP 2025-03-26 Streamable HTTP JSON-RPC 2.0 server (`POST /mcp`) and REST endpoints (`GET /health`, `GET /api/tools`, `POST /api/call`, `GET /api/events`) with optional Bearer token auth and Read-Only safety toggle.
- **42 editor tools** including level lifecycle with safe deferred editor-to-editor transitions, atomic batch placement/modification/deletion, geometric transforms, duplication with group remapping, 2.2 trigger helpers & spawn-chain builder, BPM/music-time conversion, native ID allocation & naming, color channel & level settings editors, OpenGL viewport PNG capture, ASCII grid inspector, and static level/trigger analyzer.
- Embedded sandboxed Lua 5.4.8 procedural scripting engine with `gd`, `geom`, `color`, and `prefab` libraries, instruction-count watchdog, and persistent script/prefab storage.
- In-game Editor HUD status button integrated cleanly into `playback-menu` and tabbed MCP Control Panel (`Ctrl+Shift+M`).
- Companion zero-dependency Python 3 stdio-to-HTTP MCP bridge (`bridge/gd_editor_mcp_bridge.py`) and showcase procedural Lua generators.
