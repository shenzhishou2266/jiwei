# 闹钟验收

> 永久矩阵：命令 + 判据。特性叙事见 [docs/features/alarms.md](../features/alarms.md)；
> 探针目录见 [docs/features/probes.md](../features/probes.md)。判定与补响的时钟判据都用
> **假时钟**，不依赖真实 07:00、真实系统休眠或耳朵；唯一例外是
> `--debug-alarm-clock-gate`——它用真实 `QTimer` 数唤醒次数（只量两只表走没走，不判定到点）。

## 1. 单元 / 回归

```powershell
cargo test --manifest-path rust/Cargo.toml
ctest --preset win-release -R "Alarm|HomeMode"
ctest --preset win-release
build/win-release/app/Release/jiwei-ffi-check.exe
```

| 层 | 判据 | 本次结果 |
| --- | --- | --- |
| Rust | 新增 alarms 用例全绿；FFI 导出闸门 | **170 passed / 0 failed**（128 core + 3 real_data + 28 ffi-lib + 3 read + 6 write + 2 parity + 0 doc） |
| C++ 定向 | `AlarmRepositoryTest` / `AlarmModelTest` / `AlarmErrorsTest` / `AlarmEditFlowTest` / `AlarmDecisionTest` / `AlarmSchedulerTest` / `AlarmRingTest` / `AlarmBalloonTest` / `AlarmPageViewTest` / `HomeModeTest` | **10/10 passed** |
| FFI | `jiwei-ffi-check.exe` 返回 0 | **0** |
| 全量 C++ | 现有目标不红 | **105/105 passed**（本机全量；含新增 `AlarmBalloonTest`） |

## 2. 探针矩阵

统一先隔离数据目录：

```powershell
$env:APPDATA = "$env:TEMP\jiwei-alarms"
New-Item -ItemType Directory -Force "$env:APPDATA\积微" | Out-Null
```

| 探针 | 覆盖 | 判据 | 本次 |
| --- | --- | --- | --- |
| `--probe-alarms <报告>` | 只读快照 | `snapshot_json` / `selected_page` / `load_error`；`file_unchanged=1` | 两页 + 选中页 B，SHA-256 不变 |
| `--debug-alarm-edit <报告>` | 增删改 / 上限 / 坏文件 / 写失败 / 启用开关 | 每步 ok；新增与编辑都落下启用开关（0 → 1）；8 页 / 20 条拒绝；页名 / 文本 / 音效 / 时间错误；`.bak`；写失败回滚 | 全部符合，`restart_page_state=pages:1 alarms:1` |
| `--debug-alarm-tick <报告>` | 假时钟判定 | 差 1 秒 / 正好 / +119s / +121s / 跨日 / 合并 / 页 / 单条 / 回拨 / 改时间 | 24 个 case 全符合 |
| `--debug-alarm-catchup <报告>` | 真实仓库 + 假时钟 | 启动补、重启去重、1 小时休眠补 / 跳、跨日、改时间 | 10 个 case 全符合 |
| `--debug-alarm-clock-gate <报告> [秒]` | 两只表 | 无活跃 `wakeups=0`；窗口外细拍 0；窗口内细拍 ≈ 秒 | `noActive wakeups=0`、`activeFar fineWakeups=0`、`activeNear fineWakeups>=2`（3 秒档） |
| `--debug-alarm-ring <报告>` | 响铃状态机 | 页 / 条目 / 音色 / 实际文件 / 总开关 / 剩余毫秒；合并、停响、音频让路 | 14 个 case，`resolved=11 lastFired_writes=11` |
| `--debug-alarm-data-path <报告> <目录>` | 外部改动 / 换目录 | 真的外部改写 `alarms.json` 后被重载（`external_changed>=1`）；换目录路径 / 选中页 / `LastFired` 跟着走 | 全部符合（`selected=ext-page`、`lastFired=ext-alarm@2026-11-02T07:00`） |
| `--debug-alarm-geometry <报告> [PNG 目录]` | 真实页面版式 | 见 §3 | 全部符合 |
| `--debug-widget-open-mode <报告>` | 小组件边界 | 主页 Alarm → 打开主窗回计时模式、`page=home`、闹钟选中页不变 | 番茄钟 / 计时器两次都符合 |
| `--page home --alarm --grab-page <png>` | 真实页面截图 | 落盘非空 | 通过 |

新探针都已在 `--probe-list` 目录；`ProbeCatalogTest` 两向一致。

## 3. 几何

`--debug-alarm-geometry` 用真实页面（不是原型）测：

| 项 | 值 |
| --- | --- |
| 三点式控件 | **48×16**，3 个 16×16 可点区 |
| 内容列 | **680** 固定、居中（`alarmColumn`） |
| 页签行 / 横向滚动区 | **35 / 35** |
| 页头控件顺序 | `⋯` 在「此页启用」左边、开关最右（`page_controls_more_left=1`） |
| 页总开关 / 单条开关 | **34×20** |
| 行高 | **62** |
| 时间 / 标签 / 错误 | 字号 **27 / 11 / 10**；时间列随内容，音效不再显示 |
| 页设置 / 编辑对话框 | **380 / 420** 宽；编辑时间滚轮 **280×130**（时 / 分两列、三档） |
| 列表滚动条 | `ThinScrollBar` 10px、槽位常驻（`ScrollBarAlwaysOn`） |
| 时间步进 | 滚轮 / ↑↓ / 点击 / 按住上下数字连续走 / 输入数字；时 23→0、分 59→00（`time_wrap=hour:1 minute:1`） |
| 滚动动画 | 单击 / 滚轮 OutCubic 150–300ms；跨多格按距离加长 |
| 长按连续滚动 | 固定速度 1 行 / 75ms（16ms 定时器按实际经过时间推进）；鼠标与方向键同速；松手 120ms 吸附 |
| 按住加速 | 鼠标 / 方向键按住 500ms 至少走 2 格（`wheel_hold_steps` / `wheel_key_hold_steps`） |
| 新增默认时刻 | **00:00**（不跟当前时间；`edit_initial_ok=1`、`default_new_alarm_time=00:00`） |
| 响铃进度条 | **3** |
| 模式切换 | 计时器→闹钟、隐藏态先记脏：滚动内容铺满视口（`mode_switch_content_covers=1`） |
| 8 页 | 页签横向溢出、`+` 禁用（tooltip「最多 8 个闹钟页」） |
| 20 行 | 列表可滚动、`alarmAddRow` 禁用（tooltip「每页最多 20 条」） |
| 800×600 / 960×620 | 三点式、页签行、页总开关都在页内，不裁切 |

真实截图（gitignored，不随仓库提交）：`D:\WORKSPACEprogram\MyProject\jiwei\.openchamber\screenshots\alarms-10-*.png`。
共 **42 张**：`empty-all` / `list` / `page-off` / `empty-page` / `ring-1` / `ring-n` /
`ring-sound-off` / `pages-8` / `many-20` 各 800×600 与 960×620 × 浅 / 暗，
`dialog-edit` / `dialog-edit-scroll`（滚动中间帧） / `dialog-page-settings` × 浅 / 暗。

## 4. 端到端

```powershell
python build\tools\test-alarms.py
```

脚本在 `build/tools/`（被 `.gitignore` 忽略，按仓库惯例不入库），隔离 `APPDATA`，
断言全部来自探针输出（**93 项检查**）：

1. 两页 / 选中页 / 只读探针不改盘；
2. 切页不补、页总开关关不响；
3. 启动补响、重启去重、1 小时休眠补 / 跳；
4. 同分钟合并、跨应响分钟并入、10 秒、手动关；
5. 8 页 / 每页 20 条上限；
6. 坏文件（原文件不变、首次保存 `.bak`）；
7. 写失败（错误文本、开关回滚）；
8. 新增 / 编辑都落下启用开关；
9. 数据目录切换（真的外部改写后被重载、路径 / 选中页 / `LastFired` 跟随）；
10. 小组件打开主窗回计时模式、闹钟选中页不变；
11. 几何 + 真实截图；
12. 回归：`--debug-clock-gate` 空闲 `idleWakeups=0`；
13. 启动耗时阈值（`build.homeUs` 与 `startupVisibleMs`）。

本次 **RESULT: PASS**（93/93）。

## 5. 性能

`--debug-page-timing`（隔离 `APPDATA`）：

| 量 | 基线 | 本次 | 判据 |
| --- | --- | --- | --- |
| `build.homeUs` | 10274 | **14654**（+4380） | 增量 ≤ 10ms 且总量 ≤ 20ms |
| `build.statsUs` | — | 4884 | — |
| `build.goalsUs` | — | 968 | — |
| `build.settingsUs` | — | 29923 | — |
| `startupVisibleMs` | 576 | **415** | ≤ 基线 + 30ms |
| `startupPaintedMs` | — | 451 | — |

## 6. 明确不验

- 真实音频是否被耳朵听到（只验最终文件与播放调用）。
- Windows 静音 / 输出设备被拔（不检测）。
- 真实系统休眠时长 / 真实 07:00 墙钟（一律假时钟）。
- 系统通知 / 任务栏闪烁（out of scope）；托盘气泡的**系统显示与点击**不做自动断言
  （文案由 `AlarmBalloonTest` 钉住，气泡本身人工在真托盘上确认一次）。
- 10 秒的墙钟精度（允许 9.8–10.3s；只断言到点后状态是空闲）。
- 早期原型本身（未随仓库发布，只作版式基线）。

## 7. 本次偏差

- **`ThemeWindowsTest` 本机已通过**：本轮全量 105/105；此前记录的无输出 / 非 0 退出没有复现。
- 闹钟探针从 `ProbeDiagnostics.cpp` 搬到 `probes/AlarmProbes.cpp`（同
  `TimelineProbes` 接缝），报告字段与取样点逐字未变；`ProbeCatalogTest` 仍两向一致。
- 响铃进度条改用控制器同一个时钟（`AlarmPageWidget::setClock`），探针假时钟不会再
  和 10 秒状态各走一套；`--debug-alarm-ring` 的 `remainingMs` 仍是同一口径。
- 页删除确认改用仓库快照里的**原页名**；改名后点删除提示的是真正要删的那一页。
- 新增 / 编辑对话框的启用开关已接进 FFI 写事务（`add_alarm` / `update_alarm` 都带
  `enabled`），`--debug-alarm-edit` 断言 `0 → 1`。
- 闹钟页版式换成 A 版：680 内容列、行 62 / 时间 27 / 标签 11、编辑 420 三档滚轮、
  页设置 380；几何表与截图已按新值更新。
- 未改 `GLOSSARY.md` / `docs/features/release.md` / `scripts/package.ps1`（用户本地的未提交修改）。
