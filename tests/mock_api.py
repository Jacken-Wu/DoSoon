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
        system = body["messages"][0]
        assert system["role"] == "system"
        rules = system["content"]
        text, image = body["messages"][1]["content"]
        assert text["type"] == "text" and image["type"] == "image_url"
        kind, data = image["image_url"]["url"].split(",")
        assert kind == "data:image/png;base64"
        binary = base64.b64decode(data, validate=True)
        assert binary.startswith(b"\x89PNG")
        calls.append(self.headers.get("Authorization"))
        assert "thinking" not in body
        if len(calls) <= 3:
            assert body["reasoning_effort"] == "medium"
        else:
            assert "reasoning_effort" not in body
        if calls[-1]:
            assert rules == "这是图像接口连通性测试。收到测试图片请只回答 OK。"
        if calls[-1] == "Bearer wrong":
            self.send_error(401)
            return
        if calls[-1] == "Bearer demo-key":
            assert binary != png and "测试" in text["text"]
            answer = "OK"
        else:
            assert '只输出 JSON' in rules and '{"tasks":[{"title":' in rules and '"steps":[' in rules
            assert '"event"' in rules and "子任务" in rules
            assert "本批项目数量" in rules and "明确的版本号" in rules
            if len(calls) == 3:
                assert rules.startswith('标题用"动词"开头。\r\n保留路径 C:\\demo\n只输出 JSON')
            else:
                assert rules.startswith("把截图作为上下文") and "用户备注优先" in rules
                assert rules.endswith("无明确对象且无备注时 tasks 为空数组。")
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
            assert calls == ["Bearer demo-key", "Bearer wrong", None, None]
        finally:
            server.shutdown()
