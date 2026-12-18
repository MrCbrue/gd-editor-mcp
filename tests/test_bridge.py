#!/usr/bin/env python3
"""
End-to-end verification tests for:
1. bridge/gd_editor_mcp_bridge.py (NDJSON + LSP Content-Length framing, Bearer auth,
   Mcp-Session-Id propagation, 202 notification handling, offline resilience).
2. Pixel-exact PNG decoding of test_encoder_output.png produced by C++ PngEncoder.
"""

from __future__ import annotations

import http.server
import json
import os
import struct
import subprocess
import sys
import threading
import zlib


class MockMcpHandler(http.server.BaseHTTPRequestHandler):
    received_headers: list[dict[str, str]] = []

    def log_message(self, format, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)
        MockMcpHandler.received_headers.append(
            {
                "auth": self.headers.get("Authorization", ""),
                "session": self.headers.get("Mcp-Session-Id", ""),
            }
        )
        if self.headers.get("Authorization") != "Bearer test-secret":
            self.send_response(401)
            self.end_headers()
            self.wfile.write(b'{"error":"unauthorized"}')
            return

        msg = json.loads(body.decode("utf-8"))
        method = msg.get("method", "")
        if "id" not in msg or method.startswith("notifications/"):
            self.send_response(202)
            self.end_headers()
            return

        if method == "initialize":
            resp = {
                "jsonrpc": "2.0",
                "id": msg["id"],
                "result": {"protocolVersion": "2025-03-26", "serverInfo": {"name": "mock"}},
            }
            payload = json.dumps(resp).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Mcp-Session-Id", "session-abc-123")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return

        resp = {
            "jsonrpc": "2.0",
            "id": msg["id"],
            "result": {"echo_method": method, "session_seen": self.headers.get("Mcp-Session-Id")},
        }
        payload = json.dumps(resp).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


def test_bridge():
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MockMcpHandler)
    port = server.server_address[1]
    t = threading.Thread(target=server.serve_forever, daemon=True)
    t.start()

    bridge_path = os.path.join(os.path.dirname(__file__), "..", "bridge", "gd_editor_mcp_bridge.py")
    url = f"http://127.0.0.1:{port}/mcp"

    try:
        # 1. NDJSON framing + session propagation + 202 notification
        ndjson_in = (
            json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}) + "\n"
            + json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n"
            + json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/list"}) + "\n"
        ).encode("utf-8")

        proc = subprocess.run(
            [sys.executable, bridge_path, "--url", url, "--token", "test-secret"],
            input=ndjson_in,
            capture_output=True,
            timeout=10,
            check=True,
        )
        lines = [json.loads(line) for line in proc.stdout.decode("utf-8").splitlines() if line.strip()]
        assert len(lines) == 2, f"Expected 2 responses (notification silent), got {len(lines)}"
        assert lines[0]["id"] == 1
        assert lines[1]["id"] == 2
        assert lines[1]["result"]["session_seen"] == "session-abc-123"

        # 2. LSP Content-Length framing
        req_bytes = json.dumps({"jsonrpc": "2.0", "id": 9, "method": "ping"}).encode("utf-8")
        lsp_in = f"Content-Length: {len(req_bytes)}\r\n\r\n".encode("ascii") + req_bytes
        proc2 = subprocess.run(
            [sys.executable, bridge_path, "--url", url, "--token", "test-secret"],
            input=lsp_in,
            capture_output=True,
            timeout=10,
            check=True,
        )
        out2 = proc2.stdout
        assert out2.startswith(b"Content-Length: "), f"Expected LSP header, got {out2[:40]!r}"
        _, body2 = out2.split(b"\r\n\r\n", 1)
        parsed2 = json.loads(body2.decode("utf-8"))
        assert parsed2["id"] == 9 and parsed2["result"]["echo_method"] == "ping"

        # 3. Offline graceful error reporting
        offline_in = (json.dumps({"jsonrpc": "2.0", "id": 77, "method": "ping"}) + "\n").encode("utf-8")
        proc3 = subprocess.run(
            [sys.executable, bridge_path, "--url", "http://127.0.0.1:1/mcp", "--timeout", "1"],
            input=offline_in,
            capture_output=True,
            timeout=10,
            check=True,
        )
        err_resp = json.loads(proc3.stdout.decode("utf-8").strip())
        assert err_resp["id"] == 77
        assert err_resp["error"]["code"] == -32001
        print("[PASS] Python MCP stdio bridge tests (NDJSON, Content-Length, auth, session, offline)")
    finally:
        server.shutdown()
        server.server_close()


def test_cpp_png_output(png_path: str):
    if not os.path.exists(png_path):
        print(f"[SKIP] PNG file not found at {png_path}")
        return
    with open(png_path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "Invalid PNG signature"

    pos = 8
    idat = bytearray()
    w = h = 0
    while pos < len(data):
        length = struct.unpack(">I", data[pos : pos + 4])[0]
        ctype = data[pos + 4 : pos + 8]
        chunk = data[pos + 8 : pos + 8 + length]
        crc_got = struct.unpack(">I", data[pos + 8 + length : pos + 12 + length])[0]
        crc_exp = zlib.crc32(ctype + chunk) & 0xFFFFFFFF
        assert crc_got == crc_exp, f"CRC mismatch on chunk {ctype!r}"
        if ctype == b"IHDR":
            w, h, depth, coltype, comp, filt, interlace = struct.unpack(">IIBBBBB", chunk)
            assert (w, h, depth, coltype) == (64, 48, 8, 6)
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break
        pos += 12 + length

    raw = zlib.decompress(bytes(idat))
    row_stride = 1 + w * 4
    assert len(raw) == h * row_stride

    # Reverse PNG Sub filter (type 1) and verify EVERY SINGLE RGBA pixel matches C++ test pattern!
    for y in range(h):
        row_start = y * row_stride
        assert raw[row_start] == 1
        recon = bytearray(w * 4)
        for i in range(w * 4):
            left = recon[i - 4] if i >= 4 else 0
            recon[i] = (raw[row_start + 1 + i] + left) & 0xFF
        for x in range(w):
            checker = ((x // 8) + (y // 8)) % 2 == 0
            exp = (x * 4 if checker else 20, y * 5, 220 if checker else 90, 255)
            got = tuple(recon[x * 4 : x * 4 + 4])
            assert got == exp, f"Pixel mismatch at ({x},{y}): got {got}, expected {exp}"

    print(f"[PASS] C++ PngEncoder output verified pixel-for-pixel ({w}x{h} RGBA, {len(data)} bytes)")


if __name__ == "__main__":
    test_bridge()
    png_candidate = sys.argv[1] if len(sys.argv) > 1 else "test_encoder_output.png"
    test_cpp_png_output(png_candidate)
