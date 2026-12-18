#!/usr/bin/env python3
"""
Geometry Dash Editor MCP — Stdio-to-Streamable-HTTP Bridge

Allows stdio-only MCP clients (Claude Desktop, Cursor, Windsurf, custom agents)
to connect seamlessly to the in-game Geometry Dash Editor MCP HTTP server
running on http://127.0.0.1:49220/mcp.

Zero third-party dependencies (Python 3.9+ stdlib only).

Usage:
    python gd_editor_mcp_bridge.py [--url http://127.0.0.1:49220/mcp] [--token SECRET]
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import urllib.error
import urllib.request
from typing import Any, Optional, Tuple


class McpHttpClient:
    def __init__(self, url: str, token: str = "", timeout: float = 120.0) -> None:
        self.url = url
        self.token = token
        self.timeout = timeout
        self.session_id: Optional[str] = None

    def send_jsonrpc(self, payload: Any) -> Optional[Any]:
        body = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        headers = {
            "Content-Type": "application/json",
            "Accept": "application/json",
        }
        if self.token:
            headers["Authorization"] = f"Bearer {self.token}"
        if self.session_id:
            headers["Mcp-Session-Id"] = self.session_id

        req = urllib.request.Request(self.url, data=body, headers=headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                sid = resp.headers.get("Mcp-Session-Id")
                if sid:
                    self.session_id = sid
                if resp.status == 202:
                    return None
                raw = resp.read()
                if not raw:
                    return None
                return json.loads(raw.decode("utf-8"))
        except urllib.error.HTTPError as exc:
            err_body = exc.read().decode("utf-8", errors="replace")
            try:
                parsed = json.loads(err_body)
                if isinstance(parsed, dict) and "jsonrpc" in parsed:
                    return parsed
            except Exception:
                pass
            return _make_error(
                payload,
                -32000,
                f"HTTP {exc.code} from GD Editor MCP server ({self.url}): {err_body[:300]}",
            )
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            return _make_error(
                payload,
                -32001,
                f"Cannot reach Geometry Dash Editor MCP at {self.url}: {exc}. "
                "Make sure Geometry Dash is running with the Editor MCP mod enabled.",
            )


def _make_error(payload: Any, code: int, message: str) -> Optional[dict[str, Any]]:
    if isinstance(payload, dict):
        if "id" not in payload or payload["id"] is None:
            return None
        return {
            "jsonrpc": "2.0",
            "id": payload["id"],
            "error": {"code": code, "message": message},
        }
    return {
        "jsonrpc": "2.0",
        "id": None,
        "error": {"code": code, "message": message},
    }


def read_stdio_message(stream) -> Tuple[Optional[Any], str]:
    """
    Reads one JSON-RPC message from stdin, auto-detecting either:
      - NDJSON (one JSON object/array per line — MCP stdio standard)
      - LSP-style Content-Length framed messages
    Returns (parsed_message_or_None_on_EOF, framing_mode).
    """
    while True:
        line = stream.readline()
        if not line:
            return None, "ndjson"
        stripped = line.strip()
        if not stripped:
            continue

        lower = stripped.lower()
        if lower.startswith(b"content-length:"):
            try:
                length = int(stripped.split(b":", 1)[1].strip())
            except ValueError:
                continue
            # Consume remaining headers until blank line
            while True:
                hdr = stream.readline()
                if not hdr or hdr in (b"\r\n", b"\n"):
                    break
            body = stream.read(length)
            if not body:
                return None, "lsp"
            return json.loads(body.decode("utf-8")), "lsp"

        return json.loads(stripped.decode("utf-8")), "ndjson"


def write_stdio_message(stream, msg: Any, mode: str) -> None:
    encoded = json.dumps(msg, separators=(",", ":")).encode("utf-8")
    if mode == "lsp":
        header = f"Content-Length: {len(encoded)}\r\n\r\n".encode("ascii")
        stream.write(header + encoded)
    else:
        stream.write(encoded + b"\n")
    stream.flush()


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        description="Stdio-to-HTTP MCP bridge for Geometry Dash Editor MCP"
    )
    parser.add_argument(
        "--url",
        default=os.environ.get("GD_EDITOR_MCP_URL", "http://127.0.0.1:49220/mcp"),
        help="Target GD Editor MCP HTTP URL (default: http://127.0.0.1:49220/mcp)",
    )
    parser.add_argument(
        "--token",
        default=os.environ.get("GD_EDITOR_MCP_TOKEN", ""),
        help="Optional Bearer token if configured in Editor MCP settings",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=120.0,
        help="HTTP request timeout in seconds (default: 120)",
    )
    args = parser.parse_args(argv)

    client = McpHttpClient(args.url, args.token, args.timeout)
    stdin_bin = sys.stdin.buffer
    stdout_bin = sys.stdout.buffer

    while True:
        try:
            msg, mode = read_stdio_message(stdin_bin)
        except json.JSONDecodeError as exc:
            err = {
                "jsonrpc": "2.0",
                "id": None,
                "error": {"code": -32700, "message": f"Invalid JSON on stdin: {exc}"},
            }
            write_stdio_message(stdout_bin, err, "ndjson")
            continue
        except KeyboardInterrupt:
            return 0

        if msg is None:
            return 0

        response = client.send_jsonrpc(msg)
        if response is not None:
            write_stdio_message(stdout_bin, response, mode)


if __name__ == "__main__":
    raise SystemExit(main())
