"""开机自启 e2e：唯一测试值名，验证引号 / 开→关 / 旧路径 / StartupApproved 只读。

用法：python scripts/e2e/autostart.py
"""

from __future__ import annotations

import os
import winreg
from pathlib import Path

from _common import (
    EXE,
    check,
    cleanup_appdata,
    isolated_appdata,
    parse_report,
    require_exe,
    run,
    wait_report,
    write_settings,
)

RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"
APPROVED_KEY = r"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"


def delete_value(path: str, name: str) -> None:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path, 0, winreg.KEY_SET_VALUE) as key:
            winreg.DeleteValue(key, name)
    except FileNotFoundError:
        pass


require_exe()
env, appdata = isolated_appdata()
value_name = f"jiwei-e2e-autostart-{os.getpid()}"
delete_value(RUN_KEY, value_name)
delete_value(APPROVED_KEY, value_name)
try:
    write_settings(appdata, {"AutostartEnabled": True})
    report = Path(appdata) / "autostart-on.txt"
    result = run(["--debug-autostart-write", "on", value_name, str(report)], env)
    check(result.returncode == 0, "写入测试 Run 值")
    fields = parse_report(wait_report(report))
    check(fields.get("ok") == "1", "写入返回 ok")
    check(fields.get("commandLine", "").startswith('"'), "命令行带引号")
    check("--autostart" in fields.get("commandLine", ""), "命令行带 --autostart")

    report = Path(appdata) / "autostart-read.txt"
    run(["--debug-autostart", str(report), value_name], env)
    fields = parse_report(wait_report(report))
    check(fields.get("valuePresent") == "1", "Run 值存在")
    check(fields.get("status") == "on", "设置开 + 路径匹配 = on")
    check(fields.get("pathMatches") == "1", "路径比较匹配当前 exe")
    check(fields.get("developmentBuild") == "1", "从构建目录运行标注为开发构建")

    # 旧路径：直接写一个不存在的 exe，启动自愈应报 stale。
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(
            key, value_name, 0, winreg.REG_SZ, '"C:\\Old\\积微.exe" --autostart'
        )
    report = Path(appdata) / "autostart-stale.txt"
    run(["--debug-autostart", str(report), value_name], env)
    fields = parse_report(wait_report(report))
    check(fields.get("status") == "stale", "旧路径 = stale")

    # StartupApproved 只读：0x03 = 禁用（不写回、不自动改回）。
    with winreg.CreateKeyEx(winreg.HKEY_CURRENT_USER, APPROVED_KEY, 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, value_name, 0, winreg.REG_BINARY, b"\x03" + b"\x00" * 11)
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, value_name, 0, winreg.REG_SZ, f'"{EXE}" --autostart')
    report = Path(appdata) / "autostart-disabled.txt"
    run(["--debug-autostart", str(report), value_name], env)
    fields = parse_report(wait_report(report))
    check(fields.get("status") == "disabled", "StartupApproved 0x03 = disabled")
    check(fields.get("startupApprovedHex", "").startswith("03"), "报告 StartupApproved 原始 hex")

    write_settings(appdata, {"AutostartEnabled": False})
    report = Path(appdata) / "autostart-off.txt"
    result = run(["--debug-autostart-write", "off", value_name, str(report)], env)
    check(result.returncode == 0, "删除测试 Run 值")
    fields = parse_report(wait_report(report))
    check(fields.get("ok") == "1", "删除返回 ok")
finally:
    delete_value(RUN_KEY, value_name)
    delete_value(APPROVED_KEY, value_name)
    cleanup_appdata(appdata)

print("autostart e2e: OK")
