"""单实例 e2e：交棒唤出、探针绕过、主实例被杀后重拿锁。

用法：python scripts/e2e/single-instance.py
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
    run,
    start,
    stop,
    wait_report,
)

require_exe()
env, appdata = isolated_appdata()
host = None
try:
    host_report = Path(appdata) / "si-host.txt"
    host = start(["--debug-single-instance-host", str(host_report)], env)
    wait_report(host_report)

    second = run(["--page", "settings"], env, timeout=20)
    check(second.returncode == 0, "第二个进程交棒后退出 0")
    fields = parse_report(wait_report(host_report))
    check(int(fields.get("activationCount", "0")) >= 1, "主实例收到激活消息")
    check("settings" in fields.get("lastPayload", ""), "激活消息带 --page settings")

    # 探针绕过：host 还在跑，另一个探针进程不该交棒，自己写自己的报告。
    probe_report = Path(appdata) / "si-probe.txt"
    probe = run(["--debug-close-policy", str(probe_report)], env, timeout=20)
    check(probe.returncode == 0, "探针进程不被单实例拦住")
    check(wait_report(probe_report).strip() != "", "探针自己写了报告")

    # 主实例被杀：命名互斥量随进程消失，新的 host 应能重拿锁。
    stop(host)
    host = None
    time.sleep(0.5)
    host_report2 = Path(appdata) / "si-host2.txt"
    host = start(["--debug-single-instance-host", str(host_report2)], env)
    fields = parse_report(wait_report(host_report2))
    check(fields.get("role") == "host", "崩溃后重新拿到锁")
finally:
    stop(host)
    cleanup_appdata(appdata)

print("single-instance e2e: OK")
