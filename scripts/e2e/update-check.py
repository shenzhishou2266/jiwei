"""更新检查 e2e：本地 HTTP 清单，只发 1 个 GET，不下载任何 zip。

用法：python scripts/e2e/update-check.py
"""

from __future__ import annotations

import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from _common import ROOT, check, cleanup_appdata, isolated_appdata, parse_report, require_exe, run, wait_report


class ManifestHandler(BaseHTTPRequestHandler):
    status = 200
    body = b""
    requests: list[str] = []

    def do_GET(self) -> None:  # noqa: N802 (http.server 的命名)
        type(self).requests.append(self.path)
        self.send_response(type(self).status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(type(self).body)))
        self.end_headers()
        self.wfile.write(type(self).body)

    def log_message(self, *_args) -> None:  # 安静
        pass


def serve(status: int, payload: dict | bytes) -> tuple[ThreadingHTTPServer, int]:
    ManifestHandler.status = status
    ManifestHandler.requests = []
    if isinstance(payload, bytes):
        ManifestHandler.body = payload
    else:
        ManifestHandler.body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    server = ThreadingHTTPServer(("127.0.0.1", 0), ManifestHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    return server, server.server_port


def check_once(appdata, url: str, expected_state: str, label: str) -> dict[str, str]:
    report = Path(appdata) / f"update-{label}.txt"
    result = run(["--debug-update-check", str(report), url], appdata_env, timeout=30)
    if result.returncode != 0:
        raise SystemExit(f"FAIL: {label} 退出码 {result.returncode}\n{result.stderr}")
    fields = parse_report(wait_report(report))
    check(fields.get("state") == expected_state, f"{label}: state={fields.get('state')}")
    check(
        fields.get("pageUrl") == "https://github.com/shenzhishou2266/jiwei-releases/releases",
        f"{label}: 发布页是编译期常量",
    )
    return fields


require_exe()
env, appdata = isolated_appdata()
appdata_env = env
try:
    server, port = serve(
        200,
        {
            "version": "9.9.9",
            "notes": "这是一次本地清单检查。",
            "published_at": "2026-11-03T10:00:00Z",
            "revoked": False,
        },
    )
    fields = check_once(appdata, f"http://127.0.0.1:{port}/version.json", "available", "available")
    check(len(ManifestHandler.requests) == 1, "只发 1 个 GET")
    check(all("version.json" in path for path in ManifestHandler.requests), "只请求清单")
    check(not any(path.endswith(".zip") for path in ManifestHandler.requests), "没有下载 zip")
    check(fields.get("remoteVersion") == "9.9.9", "远端版本来自清单")
    check(int(fields.get("notesBytes", "0")) > 0, "notes 长度可读")
    server.shutdown()

    server, port = serve(404, b'{"message":"Not Found"}')
    check_once(appdata, f"http://127.0.0.1:{port}/version.json", "norelease", "norelease")
    server.shutdown()

    server, port = serve(200, b"{not json")
    check_once(appdata, f"http://127.0.0.1:{port}/version.json", "failed", "badjson")
    server.shutdown()

    server, port = serve(
        200, {"version": "1.2", "notes": "bad version"}
    )
    check_once(appdata, f"http://127.0.0.1:{port}/version.json", "failed", "badversion")
    server.shutdown()

    server, port = serve(200, {"version": "9.9.9", "revoked": True})
    check_once(appdata, f"http://127.0.0.1:{port}/version.json", "revoked", "revoked")
    server.shutdown()
finally:
    cleanup_appdata(appdata)

print("update-check e2e: OK")
