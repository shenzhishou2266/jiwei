"""进程级 e2e 的共用小工具（ADR-0142–0146 的验收脚本）。

这些脚本**不进 ctest**：它们会起进程、写测试注册表值。每个脚本自己隔离 APPDATA、
用唯一值名 / 随机端口，并在结束时清理。
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "build" / "win-release" / "app" / "Release" / "jiwei.exe"


def require_exe() -> None:
    if not EXE.exists():
        raise SystemExit(f"缺少构建产物：{EXE}（先 cmake --build --preset win-release）")


def isolated_appdata() -> tuple[dict[str, str], Path]:
    appdata = Path(tempfile.mkdtemp(prefix="jiwei-e2e-appdata-"))
    env = os.environ.copy()
    env["APPDATA"] = str(appdata)
    return env, appdata


def settings_dir(appdata: Path) -> Path:
    path = appdata / "积微"
    path.mkdir(parents=True, exist_ok=True)
    return path


def write_settings(appdata: Path, values: dict) -> None:
    directory = settings_dir(appdata)
    (directory / "settings.json").write_text(
        json.dumps(values, ensure_ascii=False, indent=2), encoding="utf-8"
    )


def run(args: list[str], env: dict[str, str], timeout: float = 30) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(EXE), *args],
        cwd=str(ROOT),
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )


def start(args: list[str], env: dict[str, str]) -> subprocess.Popen:
    return subprocess.Popen(
        [str(EXE), *args],
        cwd=str(ROOT),
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def wait_report(path: Path, timeout: float = 15) -> str:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if path.exists() and path.stat().st_size > 0:
            return path.read_text(encoding="utf-8")
        time.sleep(0.1)
    raise SystemExit(f"等待报告超时：{path}")


def parse_report(text: str) -> dict[str, str]:
    result: dict[str, str] = {}
    for line in text.splitlines():
        if "=" in line:
            key, value = line.split("=", 1)
            result[key] = value
    return result


def stop(process: subprocess.Popen | None) -> None:
    if process is None:
        return
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()


def cleanup_appdata(appdata: Path) -> None:
    shutil.rmtree(appdata, ignore_errors=True)


def check(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit(f"FAIL: {message}")
    print(f"PASS: {message}")
