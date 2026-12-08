# 探针目录：`--probe-list`（ADR-0017）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

这个仓库有 **160 多个探针 flag**（`--probe-list` 目前打出 165 行；当前数量见
[docs/status.md](../status.md)），而此前**没有任何地方给出完整清单**——只能翻
`ProbeRunner::runProbes()` 那个上千行的分发函数，或者读本文档里零散的引用（写这道闸时实测：
README 当时只提到其中一部分——那个数字是**当时**的）。现在有一份可打印的目录：

```powershell
# WIN32 子系统：stdout 要重定向到文件才拿得到（或直接看控制台重定向）
build\win-release\app\Release\jiwei.exe --probe-list > build\shots\probe-list.txt
Get-Content build\shots\probe-list.txt
```

目录在 [`app/src/probes/ProbeCatalog.cpp`](../../app/src/probes/ProbeCatalog.cpp)（flag + 一句话），
`ProbeCatalogTest` **两向盯着它**：

- 代码里出现、目录里没有 → 失败并列出（漏加新探针）
- 目录里有、代码里没有 → 失败并列出（探针删了、目录没跟上）

写这道闸时它立刻抓出两个**虚构 flag**：`--goal`（就是上面那条 README 示例）与
`--report-tab`——两个我都凭印象写进了目录，全仓没有任何解析代码。同时补上了两个真实存在但
从未被记录的：`--timer`、`--settings-tab`。扫描现在覆盖 `app/src/probes/*.cpp` 全部文件，
再补 `main.cpp` / `MainWindow.cpp`——少扫一个就会把真实 flag 误报成陈旧项
（`--autoplay` 就是这样被误报过一次）。

## 闹钟探针

闹钟的验收全部走探针报告（假时钟 / 假音频 / 临时 `alarms.json`），不依赖真实 07:00、
真实休眠或耳朵。统一先隔离数据目录：

```powershell
$env:APPDATA = "$env:TEMP\jiwei-alarms"
New-Item -ItemType Directory -Force "$env:APPDATA\积微" | Out-Null
```

| flag | 覆盖 | 判据 |
| --- | --- | --- |
| `--probe-alarms` | 只读快照 | 打印 `snapshot_json` / `selected_page` / `load_error`；读前后 SHA-256 相同 |
| `--debug-alarm-edit` | 增删改 / 上限 / 坏文件 / 写失败 / 启用 | 每步落盘；8 页 / 20 条、页名 / 文本 / 音效、非法时间、`.bak`、写失败回滚；新增与编辑都落下启用开关 |
| `--debug-alarm-tick` | 假时钟判定 | 差 1 秒 / 正好 / +119s / +121s / 跨日 / 合并 / 页 / 单条 / 回拨 / 改时间 |
| `--debug-alarm-catchup` | 真实仓库 + 假时钟 | 启动补 / 重启去重 / 1 小时休眠补与跳 / 跨日 / 改时间 |
| `--debug-alarm-clock-gate` | 两只表 | 无活跃 `wakeups=0`；窗口外细拍 0；窗口内细拍 ≈ 秒 |
| `--debug-alarm-ring` | 响铃状态机 | 页 / 条目 / 音色 / 实际文件 / 总开关 / 剩余毫秒；合并、停响、音频让路 |
| `--debug-alarm-data-path` | 外部改动 / 换目录 | 外部改 `alarms.json` 被重载；`applyDataPath` 后路径 / 选中页 / `LastFired` 跟着走 |
| `--debug-alarm-geometry` | 真实页面版式 | 三点式 48×16、页签行 35、行 56、对话框 380 / 330、8 页横滚、20 行滚动、800×600 与 960×620 不裁切；可选 PNG 目录两种尺寸各抓一张 |
| `--debug-widget-open-mode` | 小组件边界 | 主页在 Alarm → 打开主窗回计时模式、`page=home`、闹钟选中页不变 |
| `--page home --alarm --grab-page` | 真实页面截图 | 配 fixtures 抓空页 / 页总开关关 / 响铃 / 列表 |

新增探针必须进 `ProbeCatalog.cpp`；`ProbeCatalogTest` 两向盯着代码与目录。

