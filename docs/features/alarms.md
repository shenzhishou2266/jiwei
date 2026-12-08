# 闹钟

> 首页第三种模式：按每天固定时分提醒，不产生会话、不进统计、不影响目标。
> 数据是独立的 [`alarms.json`](../adr/0128-alarms-json-独立成一份.md)，调度器住应用层
> （[ADR-0129](../adr/0129-闹钟调度器住-cpp-应用层.md)），响铃是一个 10 秒状态
> （[ADR-0130](../adr/0130-响铃-10-秒上限与合并.md)）。

## 怎么用

- **三模式**：首页右上角是 macOS 三点式控件（48×16，三个 16×16 可点区），
  番茄钟 / 计时器 / 闹钟。选中点拉成 14×6 的 accent pill；逐点 tooltip。
- **页头 / 页签**：内容列固定 680 居中；页头「闹钟」24px + 「当前页 · N 个闹钟」12px。
  页签行 35px，页签文字 13px，选中页是深色 pill，末尾 `+` 新增页；右端依次是
  带浅色底、更醒目的 `⋯` 页设置按钮、「此页启用」标签、页总开关。页按创建顺序排列，暂不支持拖拽。
- **列表**：卡片 14px 圆角；每行 62px：时间 27px DemiBold、下面标签 11px muted，
  右侧 34×20 单条开关；整行点击编辑，悬停露出铅笔 / 垃圾桶图标；行间 1px 分隔线
  左右缩进 16；最后一行下面「＋ 添加闹钟」36px 文本行。空页只有「这一页还没有闹钟」
  15px + 32px 按钮。**音效不再显示在列表行**，改在编辑页选。
- **编辑**：模态 420px；时 / 分三档滚轮（280×130，中间一条选中带；滚轮、↑↓、
  点击上下数字、**按住上下数字连续变化**、直接敲数字、PageUp/PageDown 都能改）；
  数字带滚动动画（单击 / 滚轮 OutCubic 150–300ms，跨多格会滚得更快；
  长按改用固定速度 1 行 / 75ms 连续推进，鼠标长按与键盘方向键同速，松手 120ms
  吸到最近一格）。下面一行
  「每天 · HH:MM 响铃」；属性组三行 44px：标签（右对齐内联输入）、提示音（菜单三选一）、
  启用；底部取消 / 保存 32px。Enter 保存、Esc 取消。新闹钟默认 **00:00**、音效一、启用开。
  **编辑页不再放删除**：删除走列表行悬停的垃圾桶。
  **新增与编辑都会把「启用」开关写进 `alarms.json`**（不是只改界面）。
- **页设置**：380px；标题 + 一行「页名」属性 + 说明行 + 底部「删除此页」（左下红字，
  最后一页禁用）/ 取消 / 保存；新增页没有删除。
- **上限**：8 页 / 每页 20 条。到顶按钮禁用并给 tooltip，核心也拒绝手改绕过的超限。
  页名 trim 后必填、唯一、最多 16 字；文本可空、最多 24 字，空文本显示「未命名闹钟」。
- **非法时间**：手改文件出现的非 `HH:mm` 保留原串，行标红并标「时间无效」，
  单条开关禁用（tooltip「先修正时间」），调度永不候选。
- **响铃**：页签下方一张卡片（`页名 · N 个闹钟`、逐条 `HH:mm 文本`、「关闭」、3px 进度条）。
  同一分钟的多条合并成一次；同页后来又来的并入当前卡片，10 秒**不延长**；10 秒或手动关
  即收；切页 / 关页总开关 / 删页 / 删最后一条立即停，切回不恢复。提示音总开关关闭时
  多一行「提示音已关闭，只会高亮」，仍高亮并算已响。
- **托盘气泡**：响铃时如果托盘存在（关闭档 = 收进托盘，或本次是自启会话），托盘图标补一条
  **静音**系统气泡：标题是提醒文本（单条「起床」；多条「起床 等 N 条」），正文只放时间
  （单条「07:00」；多条按去重顺序用 `、` 连接，同分钟只写一次）。系统气泡时长由 Windows
  决定（通常约 5 秒）；点气泡恢复主窗并落到闹钟页，**不清响铃**
  ——页面自己的卡片 / 10 秒 / 「关闭」照旧。完全退出档没有托盘，因此没有气泡
  （[ADR-0154](../adr/0154-闹钟响铃补一条托盘气泡.md)）。
- **补响**：启动晚了一分钟、系统休眠醒来，2 分钟内补一次；超过就跳过等明天。
  切页 / 打开总开关 / 改时间等“事后变化”不追溯（[ADR-0135](../adr/0135-补响只在启动与休眠.md)）。
- **数据目录**：`alarms.json` 随设置里的数据目录一起换；换目录停响铃、重读、催一次 stale。
- **坏文件**：原文件一字节不动，页面顶部横幅说明原因，内存给一份空白「日常」；
  第一次保存前备份成 `alarms.json.bak`（[ADR-0133](../adr/0133-闹钟写事务每次读最新.md)）。
- **桌面小组件不改**：仍是番茄钟 / 计时器两态，不进闹钟、不显示页名、响铃不提示；
  从小组件打开主窗回到它自己的计时模式（[ADR-0136](../adr/0136-小组件不进闹钟第三态.md)）。
  托盘气泡也不依赖小组件：它只由托盘是否存在决定。

## 数据与调度

`alarms.json` 是带版本的一份文档：`Version` / `SelectedPageId` / `Pages` / `LastFired`。
`LastFired` 按**应响日 + 应响时分**去重，与用户数据同文件
（[ADR-0132](../adr/0132-lastfired-与用户数据同文件.md)）；每次编辑是一条
“读最新 → 应用 → 整份写”的写事务，不做临时文件 + rename。
未知 id 或坏日期 / 坏时分的标记在内存里剪掉（保存时也不再写回）；写 `LastFired`
失败会弹一次「保存失败」说明原因，但**不打断这一轮响铃**。

有活跃闹钟时一只 60 秒粗表一直走、完整判定；1 秒细表只在 due ± 2 分钟窗口内走；
没有活跃闹钟时两只表都停（[ADR-0134](../adr/0134-闹钟-60-秒粗表与窗口细表.md)）。
层语义（选中页 / 页总开关 / 单条启用 / 提示音总开关）见
[ADR-0131](../adr/0131-闹钟的三层开关.md)。

## 命令

```powershell
# 单元 / 回归
cargo test --manifest-path rust/Cargo.toml
ctest --preset win-release -R "Alarm|HomeMode"
ctest --preset win-release
build/win-release/app/Release/jiwei-ffi-check.exe

# 只读快照（不写盘）
$env:APPDATA = "$env:TEMP\jiwei-alarms"
New-Item -ItemType Directory -Force "$env:APPDATA\积微" | Out-Null
build\win-release\app\Release\jiwei.exe --probe-alarms build\shots\alarms.txt

# 端到端（隔离 APPDATA；脚本在 build/tools/，不入库）
python build\tools\test-alarms.py

# 几何 + 截图（可选 PNG 目录；按 800×600 / 960×620 各抓一张）
build\win-release\app\Release\jiwei.exe --debug-alarm-geometry build\shots\geometry.txt build\shots\alarms
build\win-release\app\Release\jiwei.exe --dark --debug-alarm-geometry build\shots\geometry-dark.txt build\shots\alarms-dark

# 真实页面截图
build\win-release\app\Release\jiwei.exe --page home --alarm --grab-page build\shots\alarms-home.png
```

探针完整目录见 [`--probe-list`](probes.md)；验收矩阵与判据见
[docs/verification/alarms.md](../verification/alarms.md)。
