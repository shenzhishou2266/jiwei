#!/usr/bin/env python3
"""生成 docs/status.md：测试目标数、探针数、源码体积、ADR / 特性页数量。

用法：
    python scripts/repo-stats.py            # 重新生成 docs/status.md
    python scripts/repo-stats.py --check    # 只检查是否最新（ctest 的 RepoStatsTest 跑它）

口径：
- 测试目标数取 `ctest --test-dir build/win-release -N` 的 `Total Tests`（没有构建目录时写“—”）。
- 探针数取 `ProbeCatalog.cpp` 里的 `QStringLiteral("--flag")`；`--probe-list` 的输出与它同源。
- 体积/行数只数 `app/src/**/*.{h,cpp}` 与 `rust/crates/**/*.rs`，不数 build/ 产物。
- 不写时间戳：同一份源码重复生成逐字节相同，才能用 `--check` 当闸门。
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STATUS = ROOT / "docs" / "status.md"
BUILD_DIR = ROOT / "build" / "win-release"

FLAG_RE = re.compile(r'QStringLiteral\("(--[^"]+)"\)')


def count_tests() -> int | None:
    if not BUILD_DIR.exists():
        return None
    try:
        out = subprocess.run(
            ["ctest", "--test-dir", str(BUILD_DIR), "-N"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            check=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    match = re.search(r"Total Tests:\s*(\d+)", out)
    return int(match.group(1)) if match else None


def count_probes() -> int:
    text = (ROOT / "app" / "src" / "probes" / "ProbeCatalog.cpp").read_text(encoding="utf-8")
    return len(FLAG_RE.findall(text))


def tree_stats(pattern: str) -> tuple[int, int, int]:
    files = sorted(ROOT.glob(pattern))
    total_bytes = 0
    total_lines = 0
    for path in files:
        if not path.is_file():
            continue
        total_bytes += path.stat().st_size
        total_lines += len(path.read_text(encoding="utf-8", errors="replace").splitlines())
    return len(files), total_bytes, total_lines


def count_adrs() -> int:
    return len(list((ROOT / "docs" / "adr").glob("[0-9][0-9][0-9][0-9]-*.md")))


def count_feature_pages() -> int:
    return len([p for p in (ROOT / "docs" / "features").glob("*.md") if p.name != "README.md"])


def format_mb(total_bytes: int) -> str:
    return f"{total_bytes / (1024.0 * 1024.0):.1f} MB"


def status_text() -> str:
    tests = count_tests()
    probes = count_probes()
    app_files, app_bytes, app_lines = tree_stats("app/src/**/*.h")
    app_files2, app_bytes2, app_lines2 = tree_stats("app/src/**/*.cpp")
    app_files += app_files2
    app_bytes += app_bytes2
    app_lines += app_lines2
    rust_files, rust_bytes, rust_lines = tree_stats("rust/crates/**/*.rs")

    test_text = f"{tests}（ctest -N）" if tests is not None else "—（未配置 build/win-release）"
    lines = [
        "# 当前状态",
        "",
        "> 本文件由 `scripts/repo-stats.py` 生成，**不要手改**。",
        "> 重新生成：`python scripts/repo-stats.py`；",
        "> 检查：`python scripts/repo-stats.py --check`（ctest 的 `RepoStatsTest` 也跑它）。",
        "> 入口见 [README](../README.md)。",
        "",
        "| 指标 | 数值 |",
        "| --- | --- |",
        f"| C++ 测试目标 | {test_text} |",
        f"| 探针 flag | {probes}（`ProbeCatalog.cpp`） |",
        f"| app/src | {format_mb(app_bytes)} / {app_lines:,} 行（{app_files} 个文件） |",
        f"| Rust crates | {format_mb(rust_bytes)} / {rust_lines:,} 行（{rust_files} 个文件） |",
        f"| ADR | {count_adrs()} |",
        f"| 特性页 | {count_feature_pages()} |",
        "",
    ]
    return "\n".join(lines)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="只检查，不写文件")
    args = parser.parse_args(argv)

    if not args.check and count_tests() is None:
        print("ERROR: 未找到 build/win-release（或 ctest 不可用）；先配置/构建再生成状态。",
              file=sys.stderr)
        return 1

    generated = status_text()
    if args.check:
        if not STATUS.exists():
            print("ERROR: 缺少 docs/status.md；运行 python scripts/repo-stats.py", file=sys.stderr)
            return 1
        current = STATUS.read_text(encoding="utf-8")
        if current != generated:
            print("ERROR: docs/status.md 与生成结果不一致；运行 python scripts/repo-stats.py",
                  file=sys.stderr)
            return 1
        print("仓库状态 OK：数字与生成结果一致。")
        return 0

    STATUS.write_text(generated, encoding="utf-8", newline="\n")
    print(f"已写入 {STATUS.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
