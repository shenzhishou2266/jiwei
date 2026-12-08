# 行池（`controls/RowHost.{h,cpp}`，ADR-0011 → [ADR-0073](../adr/0073-行宿主收窄到时间线真正用的接口.md)）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

它现在是**时间线的行池**：主键 → 控件的跨轮复用、一轮的取用账（`beginRound` / `claim` /
`hideUnclaimed`），以及固定的退役顺序。挂载、重排、窗口外的退役仍由时间线自己决定：

```cpp
m_rowHost.beginRound();
for (const RowPlan &plan : m_rowPlan) {
    QWidget *row = m_rowHost.claim(plan.key, [&]() { return buildEntryRow(plan); });
    // 挂哪儿、怎么排由调用方决定（时间线先摘布局项、再按结果顺序挂回）
    row->show();
}
m_rowHost.hideUnclaimed();   // 这一轮没取用的只隐藏，不销毁
```

- **退役顺序固定**为 hide → 脱离父级 → `deleteLater`。那条"直接删会闪出顶层小窗"的知识
  （时间线实测闪出 3 个 200x93 的顶层窗）现在只有这一个出处；
- `scrollValueOf()` / `setScrollValueOf()` 是静态的：页面里"重建前后存/取滚动位置"直接用它
  （目标页 `showEvent` 那三行手写改成调用它）。

**为什么只剩时间线一个调用方**（[ADR-0073](../adr/0073-行宿主收窄到时间线真正用的接口.md)）：
ADR-0011 当初把四个宿主的"重建形状"收进来，但真正键控复用的只有时间线。目标页是**嵌套挂载**
（子卡片挂进父卡片的布局），报表窗按**序号**复用（序号与身份无关），规则都不同；于是
`reconcile` / `Options` / 自动补挂 / 滚动恢复那一半没有生产调用方，只有测试在调。按删除测试
把那半删掉：公开接口从约 20 个方法/选项收到 **12 个公开名字**（5 个核心 + 3 个探针/调试用 +
构造/`setLayout` + 2 个静态 helper），`RowHostTest` 从 12 项改写成 9 项。目标页的键控池
**没有**接进来——它的嵌套挂载要另立 mount 策略，等真有第二个键控宿主时再说。

## 时间线：行有了稳定身份，于是能逐行增量更新（ADR-0013）

"刷新改对了"（ADR-0008 令牌）与"清场顺序收一处"（ADR-0011 宿主）做完之后，还剩一件事：
**每轮仍在重建整张列表**。先量再决定，新增的探针把一次刷新拆成两段：

| 行数 | 取数 | 建控件（改前） | 建控件（改后） |
| --- | --- | --- | --- |
| 20 | 0.32 ms | 9.7 ms | **0.04 ms** |
| 100 | 0.45 ms | 46 ms | **0.21 ms** |
| 400 | 0.91 ms | 198 ms | **1.3 ms** |

建控件随行数线性增长且占绝对多数，所以做了：`timelineRowKey(row)`（时间戳+分类+内容+**附件**）当
稳定身份——`index` 不行，它是核心给的位置下标，增删一条后面整批移位。`RowHost` 因此走键控
复用，加/删一条只动那一条；**附件也是身份的一部分**，所以编辑卡里插一张图、点缩略图的 ✕
都会换出一个新键，那张卡当场重建、缩略图当场跟着变（不再靠一个"附件变过"的布尔标记兜着，
见 ADR-0031 的后果一节）。

**挂载顺序有条硬约定**：复用到的控件已经在布局里，逐个 `addWidget()` 时 Qt **不保证**
按调用顺序整体重排——表现就是"点排序后第一项一直不变、还出现重复"。所以挂载前必须先把
布局清空（`while (count() > 0) delete takeAt(0)`，只摘布局项、不销毁控件），再按结果顺序
挂回。这条写在 `RowHost::claim()` 的文档里，由
`RowHostTest::reorderAfterTakeAllKeepsRequestedOrder` 钉住。

**性能那 12ms 的教训**：改完排序后仍有 12.4ms，我先把钱归因给 `addWidget`——量了细账才
发现三段加起来只有 0.7ms，真正的瓶颈是当时宿主里那句"为了恢复滚动位置先收敛布局"的
`layout()->activate()`（同步跑一遍完整布局，而它紧接着会被正常事件循环再跑一遍）。
去掉后 400 行 13.1ms → 1.3ms。那句在 `reconcile` 里，那一半后来按 ADR-0073 删掉了
（存的是滚动条数值，不是像素锚）。

**切筛选（全部/想法/操作/问题）为什么以前会闪一下**：因为 `claim()` 只认领本轮可见的行，
**被筛掉的行会被剪枝销毁**，切回来就得重建整行控件（一行是几十个控件：卡片、阴影、图片流、
右键菜单）。目标页的状态 tab 不闪，是因为它把卡片留在池子里、只改可见性。现在时间线也用
同一套：`beginRound()` → `claim()` 后自己 `show()`，收尾 `hideUnclaimed()`，切筛选时
**新建行数 = 0**，切回来是同一个控件原地显示。可见性契约：**没取用的 ⇒ 不可见**（宿主负责
隐藏，不销毁）；取用的行由调用方自己显示（`claim()` 不负责显示）。

**"只有时间线切 tab 会闪"的真正结构性差异**（把目标页、报表页、时间线放在一起量出来的）：
给目标页装了同字段的探针之后，差异一目了然——

| | 目标页切状态 tab | 时间线切类型筛选 |
| --- | --- | --- |
| 卡片/行重绘 | **0** | 收窄 0 / 展开 7~18 |
| 内容控件高度 | **恒定 551**（= 视口高） | 在 **1256 ⇄ 3412** 之间跳 |
| 滚动范围 | 不变 | 每次切换都重算（636 ⇄ 2792） |

目标页即使全量也放得下一屏，内容高度就是视口高，隐藏卡片**不改变高度**；时间线的内容高度
随可见行数增减，于是每切一次筛选滚动范围与滚动位置一起被重算。修法与目标页对齐：
**内容列高度只增不减**（下限钉在历史最高值，换数据目录重新起算），此后 `range` 恒定。
代价：筛选后内容变矮时可以往下滚进空白（目标页没这个现象）——这是钉住范围的必然取舍。

**停绘范围也要对齐**：目标页冻的是**整页**，而时间线原先只冻行容器——真正在切换时被重画的是
**滚动区视口**（`QScrollArea::viewport()`）。现在冻结提到 `m_scroll` 上。
（这个对象一开始量错了：只数顶层窗口与行控件时，"画了几帧"永远是 0。）

**间歇性问题的采法**：用户报的是"来回切四次左右偶尔闪一下"，所以探针改成
**A→B→A × 10 轮 = 90 步**，逐步骤记录：切换那一刻同步发生的绘制次数、切换后
30/60/120/240ms 的视口绘制累计、每次绘制发生在切换后多少微秒、行重绘总数与单行最多重绘。
90 步实测：**切换那一刻 0 次绘制、每步恰好 1 帧（发生在切换后 1.4~2.3ms）、单行最多 1 次**。

```powershell
# 量一次刷新：取数 / 计划 / 摆窗口三段分开；计划内部再拆筛排、身份键、附件、估高。
# `estimate=` 是"这一轮真算了几行多高"（每行两次 QTextLayout）——长列表的大头通常在这里。
# P1-7 起还拆出 claim 里的退役 / 形态指纹 / 建卡 / 上屏（`retireMicrosPerRound` 等）。
python build\tools\test-timeline-perf.py
build/win-release/app/Release/jiwei.exe --show timeline --debug-timeline-perf build/shots/perf.txt

# 打开 → 关闭的内存：三拍（constructed / open / afterClose），WS 与 private 都报，
# 同时报时间线自己的图片/视频备忘、容器头备忘、行池与控件数。
build/win-release/app/Release/jiwei.exe --show timeline --debug-timeline-mem build/shots/mem.txt
python build\tools\test-timeline-mem.py

# 只对 goals.json 重载 + 搜索去抖（P0-3）
python build\tools\test-timeline-reload.py
python build\tools\test-timeline-search.py

# 排序回归：期望顺序（纯函数）vs 控件实际顺序（布局序）
python build\tools\test-timeline-order.py

# 切筛选（多轮，间歇问题靠它）：重建行数 / 切换瞬间绘制 / 视口绘制次数 / 每行重绘 / 几何
python build\tools\test-timeline-intermittent.py
# 目标页：同一套字段，用来与前一条对照
build/win-release/app/Release/jiwei.exe --page goals --debug-goals-tab build/shots/goals-tab.txt
```

> 上面第一条曾经写成 `--show timeline --goal global-goal ...`。**`--goal` 不存在**——全仓没有
> 任何代码解析它，而 `--show timeline` 打开的默认就是全局目标的时间线，所以那条命令"看起来
> 能用"。现在探针有了目录（见下），这类"文档里有、代码里没有"的 flag 会让测试直接失败。

**打开时先出标题 / 筛选（2026-11）**：此前 `TimelineWindow` 在构造函数里同步 `reload()`，
数据多时窗口要等取数 + 建计划完成才 `show()`；即使窗口已经映射出来，第一帧也要等这批控件
画完，于是表现为整窗空白，时长随条目/图片数增长。现在构造函数只建壳；`showEvent()` 先让
标题、筛选行与背景上屏，再延迟 **16ms**（一帧）取数建行。代价是列表比原来晚一帧出现，
换来的是打开时不会先看到一整块空白。

**`--debug-timeline-mem` 读法（ADR-0046/0050 的后续探针）**：任务管理器那一列是 Working Set，
而"窗口关掉到底释放了什么"要看 Private Usage 与窗口自己的几张备忘/池子。报告三拍：
`constructed`（构造完成、还没 show）、`open`（首屏之后）、`afterClose`（`close()` 并销毁、
补跑 `DeferredDelete` 之后）。**首次取数已从构造函数挪到 `showEvent()` 之后 16ms**（见下面
"打开时先出标题/筛选"），所以 `constructed` 的 `plannedRows=0` 是预期，`open` 才是取数后的行数。
字段：

| 字段 | 含义 |
| --- | --- |
| `wsMB` / `privateMB` / `peakMB` | 进程 Working Set / Private Usage / 峰值（MB） |
| `plannedRows` / `builtRows` / `pooled` | 这一轮计划几行 / 真建了几行 / 池子里还活着几行 |
| `estimateComputes` | 精确 `estimatedRowHeight`（两次 `QTextLayout`）真算了几次 |
| `cheapHeightComputes` | 便宜估高（窗口外的行，不排版）算了几次 |
| `heightCache` | 跨 plan 的精确行高缓存条数 |
| `thumbDeferred` / `thumbUnavailable` | 缩略图里还没解析 / 已确认读不出几何（坏视频）的项数（ADR-0059） |
| `previewRebuilds` | 待存预览**真重建**了几次（滚动时不新增；ADR-0056） |
| `imageDecodes` / `imageEntries` / `imageBytes` / `imageSources` | 图片真解了几张 / 备忘几条 / 占多少字节 / 只读过文件头的路径数 |
| `videoEntries` / `videoBytes` | 视频抽帧备忘的条数与字节 |
| `mediaCacheId` | 这一窗口拿到的应用级媒体缓存租约 id（两个窗口相同 = 共用一份，ADR-0061） |
| `mediaCacheBytes` / `mediaCacheLimit` | **媒体缓存总账**此刻占了多少 / 上界（三份备忘共用一个预算，ADR-0087） |
| `mediaEntries` / `mediaReads` / `mediaBytes` | 容器头备忘的条数、真读盘次数与读入字节 |

`imageSources` 与 `imageEntries` 分开报是有意的：前者随"这一条挂了几张图"增长（只读文件头），
后者才是真的位图；两者混在一起就看不出"摆"与"画"各占多少。`python build\tools\test-timeline-mem.py`
用隔离数据目录跑一遍并断言三拍都在、`afterClose` 的 private 确实低于 `open`。

**估高分两档（[ADR-0055](../adr/0055-估高分两档位置用便宜估计可见行才精确.md)）**：窗口外的行
用 `row_height::approximateTextHeight` 估宽/折行（不跑 `QTextLayout`，故意偏高），只有这一轮要
建出来的行才精确估高；位置模型与容器总高按便宜估计固定，精确值的差额由下空档吸收。所以
`--debug-timeline-perf` 里 `estimateMicrosPerRound` 应当很小、`cheapEstimateMicrosPerRound`
才是窗口外那一段；`--timeline-window-probe` 的 `containerH` 仍然全程不变。

**待存预览只在计划重建时刷新（[ADR-0056](../adr/0056-待存预览只在计划重建时刷新.md)）**：
`setPending` 从 `updateRowWindow()` 挪到 `buildRows()`，并对"同一批内容"早退；滚动不再创建/
销毁预览控件。判据是探针里的 `previewRebuilds=`（滚动全程一个值）与 `previewMicrosPerRound`
（从 245~443 µs 降到 1 µs 以下）。

**时间线只对 `goals.json` 变化重载（[ADR-0057](../adr/0057-时间线只对-goals-变化重载并去抖.md)）**：
`Watcher` 新增 `dataChangedPaths`，时间线只认 `m_context.goalsPath`；重载去抖 150ms，窗口不可见
时只记脏、`showEvent` 补跑；搜索输入去抖 200ms。`dumpGeometry` 末尾报
`reloadCount=` / `watcherReloads=`，配 `test-timeline-reload.py` / `test-timeline-search.py`。

**滚动用前缀和找窗口（[ADR-0058](../adr/0058-滚动用前缀和找窗口.md)）**：`m_rowTops` 每份
计划/宽度算一次，`row_window::computeFromTops()` 二分出 `first/last`；窗口外退役只遍历池子、
只建窗口内行 + 强制行。`--timeline-window-probe` 每格报 `updateMicros=`（`setValue` 整段）与
`rowUpdateMicros=`（只 `updateRowWindow`）——20k 行跳 1/4 时约 10~13ms，其中主要是新进入窗口的
9~17 张卡片，扫描已经与总行数脱钩。

**附件尺寸延迟解析（[ADR-0059](../adr/0059-附件尺寸延迟解析且坏视频不再全建.md)）**：计划阶段
不再读图片文件头/视频容器头；窗口外的缩略图只记 `Deferred`（保守整盒 180x120），进入窗口才解析。
坏视频/丢失视频不再强制整条时间线都建（`needsFrameForGeometry` / `m_forcedBuildRows` 退掉，
窗口外只剩编辑中的行），真正可见时再抽帧、下一轮用控件真实高度校正，差额由下空档吸收。
`--timeline-window-probe` 新增 `thumbDeferred=` / `thumbUnavailable=` / `imageSources=` /
`mediaReads=`；`--debug-timeline-mem` 也报前两项。300 行每行一个坏视频：built/pooled
**300/300 → 5/5**、open private **113.3 → 84.2 MB**、WS **156.5 → 127.9 MB**；丢失视频
private **133.1 → 84.8 MB**。`test-timeline-window.py`（新增坏视频一档）与
`test-timeline-mem.py`（新增坏/丢失视频两档）守这两条。

单元测试 `app/tests/RowHostTest.cpp`（9 项，ADR-0073 收窄后的接口）：同键复用（同一实例）、
`beginRound` + `hideUnclaimed` 的可见性、`retireNow` 摘账与**退役顺序**（当场隐藏 + 已脱离
父级且未销毁）、整池 `clear`、空主键不进池、排序后重挂顺序、静态滚动 helper、空宿主 no-op。
`reconcile` / `Options` / 自动补挂 / 滚动恢复那几项随 ADR-0073 一起删掉了——它们对应的生产
调用方不存在。

**同一个目标只留一个时间线窗（[ADR-0060](../adr/0060-同一个目标只留一个时间线窗.md)）**：
`GoalsPage` 按 `goalId` 记住当前窗口，再点只 `raise`（最小化时先 `showNormal`），关窗后
`QPointer` 自动置空。不同目标仍可并排开。`--debug-timeline-single-window` 走用户同一入口点两次，
报窗口数与两边各自的图片/视频/容器头备忘；300 行夹具实测同目标第二次从 **2 个窗口 / 91.8 MB
private** 降到 **1 个 / 84.4 MB**。

**媒体缓存提到应用级（[ADR-0061](../adr/0061-媒体缓存提到应用级多窗口共用.md)）**：三份
备忘（图片尺寸 / 视频抽帧 / 容器头）收进 `MediaCaches`，由 `AppContext` 里的
`MediaCacheStore` 按 `shared_ptr` 租约分给所有时间线窗与快速记录窗；同一个附件只读一次、
缓存只有一份。最后一个窗口关掉时租约消失、缓存析构，所以 `afterClose` 仍然真的降内存。
`--debug-timeline-single-window` 的 mem 快照新增 `mediaCacheId=`：两个对照窗口报同一个 id；
`MediaCacheStoreTest` 钉住"最后一个租约释放后 `alive()==false`、下一次 acquire 是新的一份"。
`test-timeline-single-window.py` 已按"同一 id + 各 1 次读"断言。

**媒体缓存共用一本账（[ADR-0087](../adr/0087-媒体缓存共用一本账.md)）**：共享寿命之后，预算也收成
一个——`MediaCaches` 里一本 48 MB 的 `MediaBudget`，图片位图、视频缩略图、容器头事实都向它借；
超限时淘汰**全局最久没用**的那一条（所以图片与视频会互相挤出对方）。三份备忘不再各自封顶
（改前合计上界 96 MB），路径表（`m_sources` / `m_facts`）另有 4096 条硬上限；两张按路径的
探针计数表只在探针进程里挂、且再封 512 条。`--debug-timeline-mem` 新增
`mediaCacheBytes=` / `mediaCacheLimit=`；合成夹具（700 图 + 220 视频帧）实测
**private 143.3 → 95.1 MB、WS 201.4 → 153.3 MB、usedBytes 100.47 → 50.21 MB**；
真实小数据（57 图 / 2 视频）离上限很远，读数不变。复现：
`--debug-media-cache-budget <报告> --media-cache-mode separate|shared`。

**滚动成本拆分（P1-7）**：`--debug-timeline-perf` 增加 `retireMicrosPerRound` /
`staleMicrosPerRound` / `buildMicrosPerRound` / `showMicrosPerRound`，
`--timeline-window-probe` 每格也报 `claim/build/mount/estimate/retire/stale/show`。
20k 行跳 1/4：`rowUpdate` 8.1~11.1ms，其中 `show` 3.6~5.8ms、`build` 1.4~2.5ms、
`retire` 1.4~2.3ms、`mount≈0.02ms`——`build/tools/bench-timeline-scroll.py 20000` 是尺子。
卡片热路径去掉逐控件 `unpolish/polish` 之后，`build` 从 1.7~3.3ms 降到 1.4~2.5ms；
20k 刷新仍在约 125ms（[ADR-0062](../adr/0062-卡片热路径不再逐控件重刷样式.md)）。

**滚动更新按帧合并（[ADR-0079](../adr/0079-滚动更新按帧合并.md)）**：拖动滚动条时
`valueChanged` 一秒可能上百次，原来每一下都同步跑一遍 `updateRowWindow()`（20k 行 8~11ms），
滚动条自己的重绘也得排队，所以"不跟手"。现在 `valueChanged` 只启一只 **16ms 单次定时器**
（`kScrollUpdateCoalesceMs`），这一帧内的事件合成一次、回调读**当前**位置；拖动期间不再
逐位置建行，内容最多晚一帧落定。`--timeline-window-probe` 新增 `windowUpdates=`、
`burst8` 与 `timerBurst8`：每步恰好 +1，连续 8 个位置落定时 `burstUpdates=1`（改前是 8），
不 flush、走生产定时器的那一拍 `timerBurstUpdates=1`；`test-timeline-window.py` 断言这三条，
既有的容器高度 / 可见行 / 池子判据不变。探针在 `setValue()` 后要调 `flushScrollUpdate()`
当场落定，否则读到的是上一帧的窗口。

**轻量时间线整列建出来（[ADR-0080](../adr/0080-轻量时间线整列建出来滚动走原生.md)）**：
行窗口只建"视口 + 上下各一屏"，跳得比这个窗口大时新视口会先落在空档上（一帧底色）。
48 行 / 4724px 的 `agent开发实践` 就属于这种情况。现在 `planFitsFullBuild()` 给出一份
"轻到可以全建"的计划（**≤120 行、≤16 个附件、正文总字数 ≤12000**，每次 `buildRows()` 算一次），
满足就整列建出来：48 行构造期 `reload()` 7ms，滚动时 `rowUpdateMicros=0`、上下空档 0、
`windowUpdates` 全程不变——滚动是原生位块搬移，没有"窗口外的行"，也就没有目的地空白。
超过任一预算仍走行窗口（300 行夹具与 400/6400 行内存档的判据不变）。
`test-timeline-window.py` 新增"轻量 48 行"一档；60 行 `test-timeline-filter-long` 也改走全建，
`rebuiltRows=0` / 切换瞬间不重绘仍 PASS。

**当前真实数据不迁 model/view（[ADR-0081](../adr/0081-当前真实数据不迁移时间线到-model-view.md)）**：
用户当前 12 个目标合计 **149 条**时间线，最大的是 `agent开发实践` **48 行、无附件**；
48 行全建后滚动重算为 **0**，model/view 没有可省的“每次新建 9~19 张卡”。ADR-0063 的 go
门槛（真实 ≥5k 行、20k 尺子达标）没有一条被这次数据触发，所以继续 QWidget 行 + 行窗口 +
轻量全建；等出现 >120 行的真实长列表且能稳定感知卡顿，再按 ADR-0063 先做只读 spike，
不直接迁移。

## 时间线条目的四个分类（ADR-0018）

条目分类从早期的"操作/想法/问题"改成**系统/记录/思考/决策**四类，编号
**0=系统 1=记录 2=思考 3=决策**：

| 分类 | 编号 | 谁能创建 | 选中色 / 圆点色 |
| --- | --- | --- | --- |
| 系统 System | 0 | **只有核心自动写**（计时记录、目标状态镜像）；录入下拉里没有它 | 灰 `#6B7280` |
| 记录 Record | 1 | 用户 | 橙 `#F97316` |
| 思考 Thought | 2 | 用户 | 紫 `#7C3AED` |
| 决策 Decision | 3 | 用户 | 绿 `#10B981` |

三件事值得记下来：

1. **编号只增不改。** 历史的 1（想法）与 0（操作）原地改叫记录与系统，2（问题）→ 思考，
   只有"决策"取了新号 3。磁盘上的数字是跨版本的数据身份，换编号等于换数据含义。
2. **旧数据一次性迁移，判据是 settings.json 里的标记 `MigratedLegacyTimelineKinds`。**
   旧分类与新版**重号**（旧 2=问题 / 新 2=思考），所以"这条 2 是旧的还是新的"**数据本身
   答不了**。第一版判据是"文件里出现过决策(3) 就说明已经是新版"——用户数据里本来就有一条
   决策时整个迁移被跳过，旧问题留成 `2`、在界面上跑到"思考"那一档（就是"切 tab 分类不对"
   那个反馈）。复现脚本：`build\tools\test-migration-mixed.py`。
   迁移挂在 `main.cpp` 启动时的写会话里，**不挂在读取路径上**（统计页/目标页只读，
   不该写 goals.json）；核心的 `migrate_legacy_kinds` 只负责把 `2` 改写成 `1`，
   "该不该调"由标记决定。
3. **筛选胶囊与时间轴圆点同色**，口径都来自 `TimelineWindow.cpp` 的 `kindColor()`。
   "记录"的颜色改过两次（都是用户看出来的）：先是与"全部"**同一个色值**，改成紫罗兰之后
   又与"思考"只差 **3.8° 色相**，最终取橙 `#F97316`（与其余各色都拉开 120° 以上）。
   **定色要量、不要凭感觉**：`python build\tools\pick_record_color.py` 打出候选与已有各色的
   最小色相距离与白字对比度。
   分类编号、档位表、分类名与"用户能创建哪几类"都在 `windows/TimelineRows.h`
   （`TimelineKind` / `kFilterKinds` / `timelineKindLabel` / `timelineComboLabels`），
   两个窗口都读同一份，`TimelineRowsTest` 直接断言那张表。

```powershell
# 旧分类迁移只发生一次：跑两次应用，第一次 [0,1,2]→[0,1,1]，第二次文件不再被写
python build\tools\test-kind-migration.py
# 缺陷回归：文件里已有决策(3) 时旧问题也必须被迁走（旧判据在这里翻车）
python build\tools\test-migration-mixed.py

# 逐档核对选中色（--timeline-filter-index 0..4，把某档切到选中态再截图）
python build\tools\make_kind_fixture_from_seed.py "build\m6-data\积微\goals.json" "build\shots\appdata3\积微"
python build\tools\make_kind_subset.py "build\shots\appdata3\积微" 1,2,3
python build\tools\probe-kind-dots.py build\shots\kinds3.png   # 逐个分类量圆点颜色
python build\tools\probe-kind-tabs.py "build\shots\appdata3" "build\shots\tab"  # 逐档量选中色
python build\tools\pick_record_color.py                        # 给某个分类挑色时先跑这个
```

> 手搓 `goals.json` 容易在字段形状上做假（尤其 `$id` 撞号会让整个时间线读不出来却"
> 看起来格式没问题"），所以夹具一律从**已知能正常渲染**的真实数据派生。
>
> 夹具工具的两个坑都写在脚本文件头里：造"新版"数据（`2` = 思考）必须把
> `MigratedLegacyTimelineKinds` 置真，否则启动时那次迁移会把 `Type: 2` 按"旧问题"迁成记录，
> 想验的紫色圆点根本不会出现。
