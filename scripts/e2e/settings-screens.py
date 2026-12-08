"""设置页四类与关于 8 状态的截图 / 几何 e2e。

用法：python scripts/e2e/settings-screens.py
"""

from __future__ import annotations

from pathlib import Path

from _common import (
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
env, appdata = isolated_appdata()
shots = ROOT / "build" / "e2e-screens"
shots.mkdir(parents=True, exist_ok=True)
try:
    nav_report = Path(appdata) / "settings-nav.txt"
    result = run(["--page", "settings", "--debug-settings-nav", str(nav_report)], env)
    check(result.returncode == 0, "设置导航探针退出 0")
    fields = parse_report(wait_report(nav_report))
    check(fields.get("tabCount") == "4", "4 个 tab")
    check(fields.get("navWidth") == "440", "导航宽 440")
    check(
        fields.get("generalCardOrder")
        == "外观设置|小组件设置|窗口与启动|个人数据存储位置|语音听写",
        "通用页五组卡片顺序",
    )
    check(fields.get("autostartWarningExists") == "0", "自启正常态没有警告行")

    for tab in range(4):
        for theme in ("light", "dark"):
            target = shots / f"settings-tab{tab}-{theme}.png"
            args = ["--page", "settings", "--settings-tab", str(tab), "--grab-page", str(target)]
            if theme == "dark":
                args.append("--dark")
            result = run(args, env, timeout=30)
            check(result.returncode == 0 and target.exists(), f"截图 tab{tab} {theme}")

    for state in (
        "idle",
        "checking",
        "latest",
        "available",
        "skipped",
        "revoked",
        "norelease",
        "failed",
    ):
        target = shots / f"about-{state}.png"
        result = run(
            [
                "--page",
                "settings",
                "--settings-tab",
                "3",
                "--debug-about-state",
                state,
                "--grab-page",
                str(target),
            ],
            env,
            timeout=30,
        )
        check(result.returncode == 0 and target.exists(), f"关于状态截图 {state}")
finally:
    cleanup_appdata(appdata)

print(f"settings-screens e2e: OK（截图在 {shots}）")
