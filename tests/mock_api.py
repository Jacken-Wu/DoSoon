"""Exercise WinHTTP against a disposable local OpenAI-compatible image endpoint."""
import base64
import json
import struct
import subprocess
import tempfile
import threading
import zlib
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 16, 16, 8, 2, 0, 0, 0))
       + chunk(b"IDAT", zlib.compress(bytes(49) * 16)) + chunk(b"IEND", b""))
calls = []


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        assert self.path == "/v1/chat/completions"
        raw = self.rfile.read(int(self.headers["Content-Length"]))
        assert b"never-send-this-app" not in raw and b"sample.png" not in raw
        body = json.loads(raw)
        assert body["model"] == "demo"
        text, image = body["messages"][1]["content"]
        assert text["type"] == "text" and image["type"] == "image_url"
        kind, data = image["image_url"]["url"].split(",")
        assert kind == "data:image/png;base64"
        binary = base64.b64decode(data, validate=True)
        assert binary.startswith(b"\x89PNG")
        calls.append(self.headers.get("Authorization"))
        if calls[-1] == "Bearer wrong":
            self.send_error(401)
            return
        if calls[-1] == "Bearer demo-key":
            assert binary != png and "测试" in text["text"]
            answer = "OK"
        else:
            assert binary == png and r'复核 "报价" 与路径 C:\demo' in text["text"]
            answer = json.dumps({"tasks": [{"title": "复核报价", "steps": []}]})
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(json.dumps({"choices": [{"message": {"content": answer}}]}).encode())


if __name__ == "__main__":
    exe = Path(__file__).resolve().parents[1] / "build" / "tests.exe"
    with HTTPServer(("127.0.0.1", 0), Handler) as server, tempfile.TemporaryDirectory() as tmp:
        Path(tmp, "sample.png").write_bytes(png)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            subprocess.run([exe, str(server.server_port)], cwd=tmp, timeout=25, check=True)
            assert calls == ["Bearer demo-key", "Bearer wrong", None]
        finally:
            server.shutdown()
