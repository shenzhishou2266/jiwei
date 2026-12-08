# 统计与报表的读门面（`data/StatsRepository.{h,cpp}`，ADR-0010）

> 从 [README](../../README.md) 拆出；为什么这样定见文中的 ADR 链接。

目标一侧早有门面，统计与报表一侧没有：`StatsPage::loadData()` 是 138 行里 29 次 FFI 调用
（还混着一处写操作：清理孤立会话），`ReportWindow` 自己维护区间句柄缓存、容量上限、失效标记
与裸指针身份比较。现在两族各只剩一个入口，返回的都是**值对象快照**：

```cpp
const StatsSnapshot snapshot = m_context.stats->stats();          // 今日/昨日/本周/… + 84 格热力图
const ReportSnapshot report = m_context.stats->report(start, end); // 总览 8 指标 + 目标行 + 缓存键
```

- **句柄在函数返回前就归还了**，"借用指针不要释放"那套约定止步于仓库；页面里不再出现
  `jiwei_stats_*` / `jiwei_report_*`。
- **区间缓存搬进仓库**（键 = 起始日 | 结束日 | **加载日**，容量 24）。加载日进键修掉一个
  既有缺陷：跨零点后"今日"变了，同一区间必须重算，否则报表翻过午夜会一直显示昨天的数。
- **失效走 ADR-0008 那条令牌接缝**：`onDataChanged()` 把两份缓存一起作废。统计页与报表窗
  接的是**仓库的** `changed()` 而不是监视器的 `dataChanged()`——页面不必知道缓存什么时候失效。
- **清理孤立会话**（原先混在页面/读路径里）现在是**启动写会话的显式维护动作**
  （`main.cpp` 的 `GoalRepository::Edit::removeOrphanedSessions()`）；`StatsRepository` 只读。
  只在真删掉东西时落盘。核心的谓词是「**id 或标题任一命中现有目标就保留**」——只换 id、
  留着真标题的记录会被正确地保留下来。清理用启动写会话**已经打开的那棵目标树**
  （`jiwei_sessions_cleanup_orphaned_in`，[ADR-0086](../adr/0086-孤儿会话清理用已打开的目标树.md)），
  启动时 goals.json 因此只解析**一遍**（此前清理会再整份解析一遍）。

单元测试 `app/tests/StatsRepositoryTest.cpp`（5 项）覆盖今日/昨日口径、84 格热力图、
区间语义（加一天总时长必须变大、各目标之和与总览对得上）、缓存作废后重算、同区间复用，
以及"读路径不写盘、孤立会话清理是显式维护动作"。**孤立记录真的被从文件里删掉**那一层由脚本
验证（单元测试里直接调那个 FFI 会让 Qt 测试进程崩，根因未查清）：

```powershell
python build\tools\test-orphan-cleanup.py   # 隔离 APPDATA：跑一次应用（启动维护）→ 行数应当少 1
```

> 写这个测试时踩的两个坑，都写进注释了：会话时间**必须带时区偏移**（RFC3339，否则整份
> sessions.json 读不出来，症状只是"数字全是 0"）；夹具**不要手搓** Preserve 对象
> （`$id` 引用极易写错），直接用 `build/m6-data` 里的真实文件当底座。

## 核心门面：FFI 的三件仪式与错误文本各归一处（`core/Guard.h`、`core/CoreError.h`，ADR-0009）

FFI 头文件当前有 166 条导出，app/src 触达其中绝大多数（含探针）；此前只有 goals 与 settings 两族有守卫，其余四族
（stats / report / timeline / timer）的句柄、错误与字符串**散在页面里**，具体是：

| 摩擦 | 评审时的事实 |
| --- | --- |
| 字符串归还 | **5 种写法并存**：`FfiStr`、私有的 `HandleGuard`、`FlatGoalsGuard`、局部 `takeString`（Settings.cpp 一份、TimelineWindow 又重写一份）、裸 `jiwei_string_free` |
| 句柄释放 | 没有任何类型保障——"必须走 FFI 的 free，用 delete 是堆破坏"只写在 `clearReportCache()` 的注释里 |
| 错误文本 | `jiwei_last_error()` 全仓只有 4 处直接调用；**更多失败分支连读都没读**，句柄拿不到就 `return`，界面上什么都没发生 |
| 目标写入 | 八处 `openForWrite()` + 裸 `jiwei_goals_*` + 手写返回值解析，几乎逐字重复；`addGoalRelativeToCurrent` 失败时静默返回空串 |

现在：

```cpp
// 1. 守卫（core/Guard.h）：句柄类型从释放函数的签名推出，调用点只写释放函数
using GoalsGuard = HandleGuard<jiwei_goals_free>;
using ReportHandle = /* 只可移动的独占所有者，析构 jiwei_report_free */;
FfiString title(jiwei_goal_title(path, id));      // 析构即 jiwei_string_free
HandleGuard<jiwei_stats_free> stats(jiwei_stats_load(sessions, goals));

// 2. 错误文本（core/CoreError.h）：唯一读取点
const QString reason = coreerror::last();

// 3. 目标写入（data/GoalRepository.h）：一次写会话，结果是 MutationResult
m_context.goals->edit([&](GoalRepository::Edit &edit) {
    const MutationResult result = edit.addRootGoal(title, description, type);
    reportMutation(result, QStringLiteral("添加目标失败"));   // 失败必提示，不再静默
});

// 4. 时间线条目写入（ADR-0039）：同一个写会话的三个入口——两个窗口的六个写入点都经它
m_context.goals->edit([&](GoalRepository::Edit &edit) {
    result = edit.addTimelineEntry(goalId, content, entryType, attachments);
    // 更新与删除交回"可以清文件"的自产附件（已解码）：result.removedAttachments
    result = edit.updateTimelineEntry(goalId, index, content, attachments);
    result = edit.deleteTimelineEntry(goalId, index);
});
```

**写入的八处仪式全删了**，页面里 `jiwei_goals_*` 与 `jiwei_string_free` 归零。
**时间线条目写入随后也住进了同一个写会话**（`addTimelineEntry` / `updateTimelineEntry` /
`deleteTimelineEntry`，[ADR-0039](../adr/0039-时间线条目写入收进写会话.md)）——两个窗
的六个写入点（新增×2、更新×3、删除×1）不再自己拿句柄调 FFI；附件的编码与核心交回的
"要清哪些文件"都在那一层（`data/TimelineAttachments.h`），两窗与设置页的保存失败文案
共用一份写法（`controls/SaveFailureText.h`）。`openForWrite()` 只作为时间线**读取**与
探针的内部接缝保留。`MutationResult` 刻意不是 `bool`：它带 `error` 与载荷（新建回 id、
删除回被删子树、重复目标回新次数、时间线更新/删除回可以清的自产附件），让"只写
`if (!ok) return;`"这种写法显得不自然——此前那八处静默失败是真实缺陷，不是风格问题。

> 守卫**不要**套借用指针：批次 ABI 下发的行结构里字符串指向句柄内部（随句柄存活），
> 套进 `FfiString` 会重复释放（见 `FlatGoalsGuard::rows()` 的约定）。

单元测试是 `app/tests/GoalsEditTest.cpp`（12 项）：六种变更各自走通**并能在下次读快照里
看到效果**（不是只看返回值）、载荷语义、以及核心拒绝时 `success=false` 且 `error` 非空；
时间线条目那四条打在写会话的新入口上（新增走通且**真实回读**看得到、更新与删除交回的
"要清哪些文件"、失败有原因）。
写入链路的端到端验证用现成的探针入口（它走的就是真实的 `fieldsSaved` → `edit()` 那段）：

```powershell
python build\tools\test-goals-write.py   # 隔离 APPDATA，走详情窗"保存"→ 检查 goals.json 里的标题后缀
```

## 数据变更：一个令牌，一处通知（`data/DataChange.{h,cpp}`，ADR-0008）

"数据文件变了没有"此前有三份实现：Rust `settings_stamp()`（mtime 纳秒 + size + **内容哈希**，
只管 settings.json）、`TimelineWindow::dataStamp()`（毫秒 mtime + size，**只看 goals.json**，
且只在 `showEvent` 里比一次）、`ReportWindow::dataStamp()`（两文件 `lastModified()` 取较新者，
无 size 无哈希，另配一套 `QFileSystemWatcher` + 300ms 去抖 + 重挂）。后果是**两档静默漏报**
（NTFS 同一刻度内连写两次，mtime 与 size 都不变）与**四种刷新行为**；其中"时间线要关一次
再开才更新"是用户能撞到的。

现在收成一处，口径 = **mtime + size + FNV-1a 内容哈希**（与 Rust 那份同一档）：

| 层 | 内容 |
| --- | --- |
| 纯函数 | `stampOf(path)` / `changedPaths(paths, seen)` —— 只碰文件系统，不碰 Qt 对象与时钟 |
| 监视器 | `Watcher`（QObject + 事件闸门）→ 变了发一次 `dataChanged()`；`QFileSystemWatcher` 只标脏，脏了才按同一令牌口径算指纹；事件源不可用回落 1s 轮询（[ADR-0076](../adr/0076-数据变更事件只做闸门指纹仍是判据.md)）。**tick 只派活**：读内容 + 哈希在工作线程（[ADR-0071](../adr/0071-数据变更指纹的读与哈希放到工作线程.md)） |
| 装配 | `AppContext` 持有唯一那个 Watcher；`applyDataPath()` 换目录时一并 `setPaths()` 重建基线 |

**指纹的读与哈希不在 GUI 线程（[ADR-0071](../adr/0071-数据变更指纹的读与哈希放到工作线程.md)，架构审查候选 1）**：
这一拍原来每秒在 GUI 线程整份读三个文件 + FNV 哈希；2 万条 / 6.9 MB 的 `goals.json` 实测
**≈ 8–9 ms**，空闲时也照付（"内容相同"必须读内容才算得出来）。现在 `Watcher::pollAsync()`
只复制路径清单 + `setFuture`，`QtConcurrent` 工作线程算完经 `QFutureWatcher` 回到 GUI 线程比对；
同步的 `changedPaths()` 与异步结果共用同一段 `applyStamps()`。GUI 那一拍从 ≈9 ms 降到
**16–84 µs**（稳定后 ≈20 µs；首轮含线程池唤醒），`hashUs` 仍是 9 ms 左右——只是换了线程。一轮在飞时下一拍直接跳过（不排队），
`rebase()` / `rebase(path)` / `changed()` 会推进基线版本，让派活之后回来的旧结果作废。

**事件只做闸门，指纹仍是判据（[ADR-0076](../adr/0076-数据变更事件只做闸门指纹仍是判据.md)，架构审查候选 2）**：
ADR-0071 只是把"每秒读 + 哈希"挪出 GUI 线程，文件没变时仍在空转。现在 `Watcher` 挂一个
`QFileSystemWatcher`（每个父目录 + 每个已存在文件），事件只置脏、100ms 去抖后仍走
`pollAsync()`；判据、`applyStamps()`、`rebase()`、generation 都没动。事件源建不起来 /
目录消失补挂失败 → 关闭闸门、回落今天的 1s 轮询（fail-open）。6.9 MB 夹具实测：空闲 60s
的 `stampOf` 次数 **180 → 0**，事件到达后才付那一拍（9 ms 量级）。`--debug-watch-timing`
报 `gate=` / `idleStamps=`。

各窗口从"自己算指纹"改成**订阅**：`GoalsPage` / `StatsPage` / `TimelineWindow` / `ReportWindow`
在构造时连一次（`StatsPage` 因此不必"切走再切回"，`TimelineWindow` 因此不必"关一次再开"）；
`ReportWindow` 只标脏、在可见时重取（写操作可能跨两个文件，通知落在中间态）。

**每个读者只对自己读的那几份文件作出反应（[ADR-0074](../adr/0074-变化清单按我读哪些文件过滤.md)，架构审查候选 4）**：
`Watcher` 同时发 `dataChangedPaths()`（这一拍变了哪几个文件）。`anyPathChanged(paths, {我读的})`
是唯一判定入口：目标页只认 `goals.json`、统计仓库只认 `sessions + goals`、设置快照与计时句柄
只认 `settings.json`；时间线早就是这样（ADR-0057），这一轮把其余读者补齐。于是改主题
（settings.json）不再让目标页整份解析、统计缓存也不再因它作废；换数据目录时
`notifyStale()` 仍报全部文件，所有读者照旧重取。`dataChanged()` 保留为粗粒度信号（测试用；
生产读者都走 paths）。

**隐藏页只在可见时刷新（[ADR-0065](../adr/0065-隐藏页数据变化只记脏显示时补一次.md)）**：
`StatsPage` / `GoalsPage` 共用 `controls/RefreshGate`——数据变化时可见就刷、不可见只记一个
bool；`showEvent` 只看脏不脏，脏（含首次显示）才补一次。统计页构造时不再预载（启动时隐藏页
先算一遍、首次打开再算一遍的那笔已经去掉），`GoalsPage` 的 `m_pendingFirstRefresh` 也并进
同一个闸门（原来只在 `showEvent` 清、`refresh()` 根本不看）。时间线 / 报表窗仍是各自原有的
`m_reloadPending` / `isVisible()` 写法：口径相同，没有为统一而改。`RefreshGateTest` 钉住
"可见立即刷、隐藏只记脏、显示补一次"；`test-datachange-stats-live.py` 仍验证**可见页**在外部
写入后会自己刷新。

设置读侧也并到这条缝上：settings.json 由同一个 Watcher 盯着，变了就 `Settings::reload()`，
于是 `Settings::current()` **不再每次调用都比一遍文件指纹**——此前小组件 100ms 的刷新会让它
每秒整读一遍 settings.json 并哈希（10 次/秒），两个计时页再各 1 次，为的只是读一个
`whiteNoiseEnabled`。本进程自己写完设置时，`Settings` 通知监视器 `rebase(刚写的路径)` 对齐基线，
所以"自己写的那次"不会被下一个 tick 报成外部改动；**只重算 settings.json 这一份**，不再为
无关的 goals.json / sessions.json 重读重哈希（[ADR-0085](../adr/0085-滑杆只预览停手才提交且自写回声只重算一份.md)）。
拖一次音量滑杆因此从「100 次写 + 100 轮三文件指纹」变成「1 次写 + 1 份指纹」。

> `Settings::onChanged` 用**回调表**而不是 `Q_OBJECT` 信号：Settings 与 DataChange 编在同一个
> 静态库里，AUTOMOC 会为带 `Q_OBJECT` 的类生成一份 moc 编进 `mocs_compilation`，与本 TU 里的
> 定义在静态库内直接 LNK2005（实测）。owner 用 `QPointer` 记，销毁后通知时顺手注销。

单元测试是 `app/tests/DataChangeTest.cpp`（ADR-0076 后 30 个用例；ADR-0085 再加 1 项：
`rebase(settings.json)` 只重算这一份，goals.json 的变化不会被无关文件的对齐吞掉）：
同刻度连写的判定、文件出现/删除、"同一次变化只报一次"、自己写的不算外部改动、换目录重建基线、
定时器路径真的会通知、以及 `anyPathChanged()`（读者只对"自己读的文件"作出反应，ADR-0074）；
ADR-0071 另加 4 项钉住异步路径（注入一个会阻塞的算指纹函数，证明它跑在工作线程、GUI 线程
没被挡住；在飞时不叠任务；同尺寸换内容仍抓得住；派活后 `rebase()` 让旧结果作废）。ADR-0076
再加 7 项走**事件路径**：空闲不长 `stampCount`、三个文件各写一次只报各自、同尺寸重写、
删除+重建、自写 `rebase()` 静默、换目录重建订阅、事件源不可用时 20ms 轮询仍抓到文件首次出现。
`StatsRepositoryTest` 另有一条：settings.json 变化不让统计缓存作废、sessions.json 变化才发
`changed()`（走真实 `Watcher::changed()`）。
**端到端**三个脚本（`build/tools/`，用 Python 起进程以便准确传 argv 并隔离 `APPDATA`）：

```powershell
python build\tools\test-datachange-watch.py        # 时间线窗开着时进程外追加记录 → listContainer 变高
python build\tools\test-datachange-stats-live.py   # 统计页开着时进程外追加今日会话 → 整页截图变化
python build\tools\test-settings-live.py           # 小组件开着时进程外改 settings.json → 白噪音按钮出现

# 量"指纹那一拍"：gate=1 / idleStamps=0 是事件闸门；dispatchUs 很小且与文件大小无关，
# hashUs 才是跟着数据走的那一笔（第二个参数 = 先空闲多少秒，可省略）
$env:APPDATA = (Resolve-Path "build\r13-appdata-scale").Path
cmd /c "build\win-release\app\Release\jiwei.exe --debug-watch-timing build\shots\watch-timing.txt 60"
Get-Content build\shots\watch-timing.txt

# 量计时时钟（ADR-0077）：空闲 60s 的 clockWakeups/clockTicks 应为 0，开始/暂停/恢复、
# 隐藏页补刷与倒计时自然完成都要在这一条报告里。脚本会复制一份可写夹具（会写 sessions.json）。
python build\tools\test-clock-gate.py 60
```

两个脚本用的都是"周期导出/抓取"探针（`--debug-dump-repeat <n> <间隔ms>` /
`--grab-repeat <n> <间隔ms>`，序号插在扩展名之前：`shot.png` → `shot.2.png`）。
**扩展名必须留在末尾**：`shot.png.2` 的扩展名不再是 `png`，Qt 按扩展名找图片编解码器，
`QPixmap::save()` 会返回 false——实测就是"第一张写出来了、后面几张静默消失"。
