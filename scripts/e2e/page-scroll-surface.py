"""滚动页的内容列必须是一整块不透明画布（ScrollSurface）。

统计页 / 设置页曾经是普通透明 `QWidget`：`QScrollArea` 判断不了“能搬像素”，
滚轮每一步都退化成重画整个视口（实测 3.6–5.0 ms/步；换成 ScrollSurface 后
统计 1.1–1.5 ms、设置 <0.1 ms）。这里用 `--debug-page-timing` 的三个字段
钉住这条口径，防止以后又把内容列改回透明底。

判据：`scroll.statsOpaque` / `scroll.goalsOpaque` / `scroll.settingsOpaque` 都是 1
（1 = 内容列带 WA_OpaquePaintEvent 且在 paintEvent 里画满底色；0 = 退回透明）。

用法：python scripts/e2e/page-scroll-surface.py
"""

from __future__ import annotations

from pathlib import Path

from _common import (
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
try:
    report = Path(appdata) / "page-timing.txt"
    result = run(["--debug-page-timing", str(report)], env, timeout=60)
    check(result.returncode == 0, "页面计时探针退出 0")
    fields = parse_report(wait_report(report, timeout=30))
    for page, label in (
        ("stats", "统计页"),
        ("goals", "目标页"),
        ("settings", "设置页"),
    ):
        check(
            fields.get(f"scroll.{page}Opaque") == "1",
            f"{label}滚动内容列是不透明画布",
        )
finally:
    cleanup_appdata(appdata)

print("page-scroll-surface e2e: OK")
