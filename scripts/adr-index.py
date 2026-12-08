#!/usr/bin/env python3
"""ADR 索引：生成 docs/adr/README.md，并检查结构。

用法：
    python scripts/adr-index.py            # 重新生成索引
    python scripts/adr-index.py --check    # 只检查（索引是否最新 + 结构）
    python scripts/adr-index.py --list     # 打印解析结果，不写文件
    python scripts/adr-index.py --all      # 连未跟踪的 ADR 一起纳入（默认只用 git 已跟踪的）

口径：
- ADR 是 `docs/adr/NNNN-slug.md`，编号连续、唯一。
- 标题是第一行 `# `；`# 0013 — ...` 与 `# 0013 - ...` 都认。
- 状态只在**标题后的第一段引用块**里找：含 `状态` 且至少引用一个 `ADR-NNNN` 才算。
  没有这一段 = `有效`。
- 关系动词取 `取代` / `修订`（含“修正”“独立成”）/ `改写`（含“改了口径”“已改”）；
  同一段里的多个 ADR 引用共享这个动词。
- 只读文件，不依赖网络或第三方库。
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ADR_DIR = ROOT / "docs" / "adr"
INDEX = ADR_DIR / "README.md"

FILE_RE = re.compile(r"^(\d{4})-(.+)\.md$")
ADR_REF_RE = re.compile(r"ADR[- ]?(\d{4})")
LINK_RE = re.compile(r"\]\((\d{4})-[^)]*\)")
TITLE_PREFIX_RE = re.compile(r"^\s*(\d{4})\s*[—\-–:：]?\s*")

REL_VERBS = (
    ("取代", "取代"),
    ("修订", "修订"),
    ("修正", "修订"),
    ("独立成", "修订"),
    ("改写", "改写"),
    ("改了口径", "改写"),
    ("已改", "改写"),
)


@dataclass
class Adr:
    number: int
    path: Path
    slug: str
    title: str
    status: str = "有效"
    relations: list[tuple[int, str]] = field(default_factory=list)  # (target, verb)
    errors: list[str] = field(default_factory=list)


def tracked_files() -> list[Path]:
    """git 已跟踪的 ADR；不是 git 仓库时回落到目录扫描。"""
    try:
        out = subprocess.run(
            ["git", "ls-files", "-z", "--", "docs/adr"],
            cwd=ROOT,
            capture_output=True,
            check=True,
        ).stdout
    except (OSError, subprocess.CalledProcessError):
        return sorted(ADR_DIR.glob("*.md"))
    paths = []
    for raw in out.split(b"\0"):
        if not raw:
            continue
        rel = raw.decode("utf-8")
        p = ROOT / rel
        if p.name == INDEX.name:
            continue
        paths.append(p)
    return sorted(paths)


def all_files() -> list[Path]:
    return sorted(p for p in ADR_DIR.glob("*.md") if p.name != INDEX.name)


def status_block(lines: list[str]) -> str:
    """标题后的第一段引用块（允许标题与它之间有空行）。"""
    i = 0
    while i < len(lines) and not lines[i].startswith("# "):
        i += 1
    i += 1
    while i < len(lines) and not lines[i].strip():
        i += 1
    block = []
    while i < len(lines) and lines[i].startswith(">"):
        block.append(lines[i].lstrip(">").strip())
        i += 1
    return " ".join(block)


def parse_adr(path: Path) -> Adr:
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()
    m = FILE_RE.match(path.name)
    if not m:
        raise ValueError(f"文件名不是 NNNN-slug.md：{path.name}")
    number = int(m.group(1))
    slug = m.group(2)
    heading = next((l for l in lines if l.startswith("# ")), "")
    title = heading[2:].strip()
    title = TITLE_PREFIX_RE.sub("", title).strip()
    adr = Adr(number=number, path=path, slug=slug, title=title)
    if not title:
        adr.errors.append("缺少 `# 标题`")

    block = status_block(lines)
    if re.search(r"状态\s*[：:]", block):
        refs = sorted({int(x) for x in ADR_REF_RE.findall(block)})
        if refs:
            verb = "相关"
            for needle, mapped in REL_VERBS:
                if needle in block:
                    verb = mapped
                    break
            adr.relations = [(n, verb) for n in refs if n != number]
            if "取代" in block and "部分" in block:
                adr.status = "部分被取代"
            elif "取代" in block:
                adr.status = "已被取代"
            else:
                adr.status = "有后续修订"
    return adr


def parse_all(files: list[Path]) -> tuple[list[Adr], list[str]]:
    adrs = []
    errors = []
    for path in files:
        try:
            adrs.append(parse_adr(path))
        except ValueError as exc:
            errors.append(str(exc))
    adrs.sort(key=lambda a: a.number)
    return adrs, errors


def structural_errors(adrs: list[Adr]) -> list[str]:
    errors = []
    by_number = {}
    for adr in adrs:
        if adr.number in by_number:
            errors.append(f"{adr.number:04d} 编号重复：{by_number[adr.number].name} / {adr.path.name}")
        by_number[adr.number] = adr.path
        errors.extend(f"{adr.path.name}：{e}" for e in adr.errors)

    numbers = sorted(by_number)
    if numbers:
        expected = list(range(1, numbers[-1] + 1))
        missing = [n for n in expected if n not in by_number]
        if missing:
            errors.append("编号不连续，缺：" + ", ".join(f"{n:04d}" for n in missing))

    # 关系目标必须存在、不能指向自己、不能成环。
    edges = {a.number: [] for a in adrs}
    for adr in adrs:
        for target, verb in adr.relations:
            if target not in by_number:
                errors.append(f"{adr.number:04d} 的状态引用了不存在的 ADR-{target:04d}")
                continue
            edges[adr.number].append(target)

    def visit(node: int, stack: list[int]) -> None:
        if node in stack:
            cycle = " -> ".join(f"{n:04d}" for n in stack[stack.index(node):] + [node])
            errors.append("状态关系成环：" + cycle)
            return
        for nxt in edges.get(node, []):
            visit(nxt, stack + [node])

    for n in edges:
        visit(n, [])

    # 正文里的 ADR-NNNN 引用与索引链接都要落得下去。
    for adr in adrs:
        text = adr.path.read_text(encoding="utf-8")
        for ref in sorted({int(x) for x in ADR_REF_RE.findall(text)}):
            if ref not in by_number:
                errors.append(f"{adr.path.name} 正文引用了不存在的 ADR-{ref:04d}")
        for ref in sorted({int(x) for x in LINK_RE.findall(text)}):
            if ref not in by_number:
                errors.append(f"{adr.path.name} 的链接指向不存在的 ADR-{ref:04d}")
    return errors


def relation_text(adr: Adr, by_number: dict[int, Adr]) -> str:
    parts = []
    for target, verb in adr.relations:
        parts.append(f"被 {target:04d} {verb}")
    for other in by_number.values():
        for target, verb in other.relations:
            if target == adr.number:
                parts.append(f"{verb} {other.number:04d}")
    return "；".join(parts) if parts else "—"


def render(adrs: list[Adr]) -> str:
    by_number = {a.number: a for a in adrs}
    counts = {"有效": 0, "部分被取代": 0, "已被取代": 0, "有后续修订": 0}
    for adr in adrs:
        counts[adr.status] = counts.get(adr.status, 0) + 1

    lines = [
        "# ADR 索引",
        "",
        "> 本文件由 `scripts/adr-index.py` 生成，**不要手改**。",
        "> 改完 ADR 后重新生成：`python scripts/adr-index.py`；",
        "> 检查：`python scripts/adr-index.py --check`（ctest 的 `AdrIndexTest` 也跑它）。",
        ">",
        "> 状态口径：只看标题后的第一段引用块里 `> **状态：…**` 那一行；没有它 = `有效`。",
        "> `取代` / `修订` / `改写` 指向的 ADR 必须存在；索引同时给出反向关系。",
        "> 只纳入 git 已跟踪的 ADR；还在写、尚未提交的用 `--all` 预览（提交后重跑本脚本）。",
        "",
        f"共 {len(adrs)} 份 ADR："
        f"有效 {counts.get('有效', 0)}、"
        f"部分被取代 {counts.get('部分被取代', 0)}、"
        f"已被取代 {counts.get('已被取代', 0)}、"
        f"有后续修订 {counts.get('有后续修订', 0)}。",
        "",
        "| 编号 | 标题 | 状态 | 取代关系 |",
        "| --- | --- | --- | --- |",
    ]
    for adr in adrs:
        link = f"[{adr.number:04d}]({adr.path.name})"
        title = adr.title.replace("|", "\\|")
        lines.append(
            f"| {link} | {title} | {adr.status} | {relation_text(adr, by_number)} |"
        )
    lines.append("")
    return "\n".join(lines)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="只检查，不写文件")
    parser.add_argument("--list", action="store_true", help="打印解析结果，不写文件")
    parser.add_argument("--all", action="store_true", help="连未跟踪的 ADR 一起纳入")
    args = parser.parse_args(argv)

    present = all_files()
    if args.all:
        files = present
    else:
        files = tracked_files()
        untracked = [p for p in present if p not in set(files)]
        if untracked:
            print(
                "注意：%d 份未跟踪的 ADR 未纳入索引（%s）；提交后重跑本脚本。"
                % (
                    len(untracked),
                    ", ".join(p.name[:4] for p in untracked),
                ),
                file=sys.stderr,
            )
    adrs, errors = parse_all(files)
    errors += structural_errors(adrs)

    if args.list:
        for adr in adrs:
            rel = ", ".join(f"{n:04d}({v})" for n, v in adr.relations) or "-"
            print(f"{adr.number:04d}  {adr.status:<6}  {rel:<24}  {adr.title}")
        return 1 if errors else 0

    generated = render(adrs)
    if args.check:
        if INDEX.exists():
            current = INDEX.read_text(encoding="utf-8")
            if current != generated:
                errors.append("docs/adr/README.md 与生成结果不一致；运行 python scripts/adr-index.py")
        else:
            errors.append("缺少 docs/adr/README.md；运行 python scripts/adr-index.py")
        if errors:
            for e in errors:
                print("ERROR:", e, file=sys.stderr)
            return 1
        print(f"ADR 索引 OK：{len(adrs)} 份，编号连续、引用与状态关系都能落地。")
        return 0

    INDEX.write_text(generated, encoding="utf-8", newline="\n")
    for e in errors:
        print("WARN:", e, file=sys.stderr)
    print(f"已写入 {INDEX.relative_to(ROOT)}：{len(adrs)} 份 ADR。")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
