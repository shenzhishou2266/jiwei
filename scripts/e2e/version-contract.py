"""版本契约 e2e：CMake / 生成头 / exe 资源 / --diagnose 四方一致；package.ps1 不再收 -Version。

用法：python scripts/e2e/version-contract.py
"""

from __future__ import annotations

import re
import subprocess
from pathlib import Path

from _common import (
    EXE,
    ROOT,
    check,
    cleanup_appdata,
    isolated_appdata,
    parse_report,
    require_exe,
    run,
    wait_report,
)

require_exe()
cmake_text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
match = re.search(r"project\(jiwei VERSION ([0-9]+\.[0-9]+\.[0-9]+)", cmake_text)
if not match:
    raise SystemExit("FAIL: CMakeLists 里找不到 project(VERSION)")
cmake_version = match.group(1)
check(re.fullmatch(r"\d+\.\d+\.\d+", cmake_version) is not None, f"CMake 版本三段：{cmake_version}")

env, appdata = isolated_appdata()
try:
    report = Path(appdata) / "diagnose.txt"
    result = run(["--diagnose", str(report)], env, timeout=20)
    check(result.returncode == 0, "--diagnose 退出 0")
    fields = parse_report(wait_report(report))
    check(fields.get("appVersion") == cmake_version, "--diagnose appVersion 等于 CMake 版本")
finally:
    cleanup_appdata(appdata)

product = subprocess.run(
    [
        "powershell",
        "-NoProfile",
        "-Command",
        f"(Get-Item '{EXE}').VersionInfo.ProductVersion",
    ],
    capture_output=True,
    text=True,
    encoding="utf-8",
    errors="replace",
    check=True,
).stdout.strip()
check(product.split(".")[:3] == cmake_version.split("."), f"exe ProductVersion={product}")

package_text = (ROOT / "scripts" / "package.ps1").read_text(encoding="utf-8-sig")
check(re.search(r"\[string\]\$Version", package_text) is None, "package.ps1 不再有 -Version 参数")
check("ProductVersion" in package_text, "package.ps1 从 exe 读回版本")
check("jiwei-$Version-win64.zip" in package_text, "发布资产名 ASCII 且带版本")

print("version-contract e2e: OK")
