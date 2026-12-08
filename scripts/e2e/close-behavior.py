"""关闭窗口两档 e2e：收托盘 = 进程存活且主窗隐藏；完全退出 = 进程退出 0。

用法：python scripts/e2e/close-behavior.py
"""

from __future__ import annotations

import time
from pathlib import Path

from _common import (
    check,
    cleanup_appdata,
    isolated_appdata,
    parse_report,
    require_exe,
    start,
    stop,
    wait_report,
)

require_exe()
env, appdata = isolated_appdata()
try:
    tray_report = Path(appdata) / "close-tray.txt"
    tray = start(["--debug-close-now", "tray", str(tray_report)], env)
    fields = parse_report(wait_report(tray_report))
    time.sleep(0.5)
    check(tray.poll() is None, "收托盘：进程仍存活")
    check(fields.get("mainVisible") == "0", "收托盘：主窗已隐藏")
    check(fields.get("trayCreated") == "1", "收托盘：托盘存在")
    check(fields.get("closeBehavior") == "Tray", "收托盘：关闭档为 Tray")
    stop(tray)

    exit_report = Path(appdata) / "close-exit.txt"
    exit_process = start(["--debug-close-now", "exit", str(exit_report)], env)
    exit_code = exit_process.wait(timeout=20)
    fields = parse_report(wait_report(exit_report))
    check(exit_code == 0, "完全退出：进程退出码 0")
    check(fields.get("closeBehavior") == "Exit", "完全退出：关闭档为 Exit")
finally:
    cleanup_appdata(appdata)

print("close-behavior e2e: OK")
