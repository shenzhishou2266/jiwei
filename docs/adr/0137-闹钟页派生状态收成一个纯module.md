# 0137 闹钟页的派生状态收成一个纯 module

> 架构审查候选 01（Strong）：闹钟页「显示什么」目前散在 6 个方法里，同一件事有 4 份页身份；
> 把这份派生收成一个纯值函数 `computeAlarmPageView`，页面只负责把值绑到控件。
> 本决定不碰写事务（候选 02）、不拆响铃卡（候选 03）、不改仓库读侧缓存（候选 04）。

## 背景

闹钟页在 01–10 十张票里长到 1,157 行（`app/src/pages/AlarmPage.cpp`），同时管页签、页总开关、
坏文件横幅、空页、列表行池、响铃卡、两扇对话框与写事务。其中「页面该显示什么」这部分是纯规则：

- **页身份有 4 份**：`m_snapshot.selectedPageId`、`m_viewPageId`、`m_shownPageId`，
  以及 `currentPage()` 里再回落一次 `selectedPage()`。`render()` 每次都把
  `m_viewPageId` 赋成 `snapshot.selectedPageId`，它实际上是派生值，却以一份独立成员存在。
- **派生规则散在 6 个方法里**：`tabsSignature()` / `rebuildTabs()` / `rebuildContent()` /
  `updateBanner()` / `updateListRows()` / `AlarmRowWidget::updateAlarm()`。页签文案、禁用页的
  ` ·` 后缀、空页副标题、页总开关说明、上限 tooltip、非法时间的红字、页关闭时的弱化，
  各自在用到的地方重算。
- **没有纯 test surface**：`AlarmPageWidget` / `AlarmDialogs` 没有单元测试；验证靠
  `AlarmProbes.cpp`（103 KB）驱动真实 `MainWindow`，只能量到最终控件与几何。
- **颜色与文案混在一起**：行控件在 `updateAlarm()` 里直接拼 `Theme::color(...)` 的样式表，
  所以「这一行是正常 / 弱化 / 错误」这个语义没有名字，只能从颜色值反读。

这是「同一条规则写两遍、改一处漏一处」的形状，不是性能问题。

## 决定

1. **新增纯头 `app/src/pages/AlarmPageView.h`**，interface 只有一个函数：

   ```cpp
   AlarmPageView computeAlarmPageView(const AlarmPageViewInput &input);
   ```

   `input = AlarmsSnapshot + dismissedError + AlarmRing`；`AlarmPageView` 是值，分四块：
   `Tabs`（页签列表、`+` 的可用态与 tooltip、页总开关的 checked / enabled）、
   `Content`（`currentPageId`、空页 / off-hint / 坏文件横幅的可见态与文案）、
   `Rows`（每行的时刻、文本、副文本、tone、单条开关的 checked / enabled / tooltip）、
   `Ring`（响铃卡的可见态、标题、逐条文案、提示音关闭行）。
   **规则全在 implementation 里**，调用方与测试只跨这一道 seam。

2. **只带 `currentPageId`，不带对话框页事实**。页面要页名 / 条数 / `canDeletePage` 时，
   用 `currentPageId` 从自己持有的 `m_snapshot` 取。view 只回答「页面显示什么」，
   不兼管对话框输入。

3. **颜色用语义 tone**：`AlarmTone { Normal, Muted, Error }`。`AlarmPageView` 不包含
   `Theme.h`，也不返回 `QColor` / `ThemeColor`；widget 负责 tone → `Theme::color` 的映射。
   这样换主题仍走既有的 QSS retint，module 的测试也只断言语义。

4. **响铃进度不进 PageView**。`PageView` 只带响铃卡的静态内容；100 ms 的进度仍由
   `ringProgressPermille(ring, now)` 单独算，定时器只刷进度条。否则一次响铃会把页签、
   空态、每行文案全部重算 10 次/秒。

5. **新增纯值头 `app/src/alarms/AlarmRing.h`**，把 `AlarmRingItem` / `AlarmRing` /
   `ringProgressPermille` / `alarmRingItemLess` 从 `AlarmRingController.h` 搬过去；
   controller 与 `AlarmPageView` 都依赖这个值头，`AlarmPageView` 不再看见 QObject 控制器。
   `Q_DECLARE_METATYPE(jiwei::AlarmRing)` 跟值类型一起走。

6. **页面侧的成员分工**：
   - 保留 `m_snapshot`（对话框与探针要页事实）、`m_dismissedError`（横幅的关闭身份）、
     `m_shownPageId`（同页编辑保持滚动、换页归零）、`m_ring`、响铃进度表。
   - 删除 `m_viewPageId`；当前页由 `view.content.currentPageId` 回答。
   - 删除 `tabsSignature()`；页签重建改为比较 view 的 `Tabs` 列表（`QVector` 相等），
     选中态已经在 `Tab::checked` 里，不会漏。
   - 行池仍按闹钟 id 复用；`AlarmRowWidget` 仍持有 `Alarm` 供编辑 / 删除 / 启用回调，
     `updateAlarm(alarm, rowView)` 的比较改用 `Row` 的值（漏一个字段就会让某一行不更新，
     这是接线时最需要盯的地方）。

7. **应用范围分开**：`render()` 只应用 `Tabs / Content / Rows`；`setRinging()` 应用
   `Ring`。否则每次编辑闹钟都会重建一次响铃卡里的 labels，响铃中编辑会看见卡片闪。

8. **删掉没人调用的 3 个 debug 入口**：`debugSelectPage` / `debugAddPage` / `debugAddAlarm`
   没有调用方；探针直接走 `AlarmRepository`。删除不改变任何外部行为。

9. **零行为变化**。探针对象名（`alarmRow` / `alarmRowTime` / `alarmPageTab` / `alarmAddRow` …）、
   报告字段与几何逐项不变；`m_dismissedError` 把错误串当身份的旧脾气也保留（同一错误在
   成功加载后再次出现仍不会重新提示）。这是已知边界，不在本候选里修。

## 考虑过的替代

- **一组小纯函数**（`alarmTabs()` / `alarmContent()` / `alarmRows()` / `alarmRingView()`）：
  每个函数更小，但页面要自己串 4 个调用，「当前页是谁」仍可能散在调用方；测试也要跨 4 道
  窄 seam。选一个值函数，让规则与「当前页回落」只在一处。
- **有状态的 `AlarmPageModel`**（`setSnapshot()` + 一堆 getter）：接近 MVC，但 mutable state +
  多 getter 让 interface 变宽，测试要先驱动状态。这个页面没有增量更新的需要，纯值更省。
- **直接返回 `ThemeColor` / `QColor`**：少一层映射，但把 `Theme.h` 或主题值耦合进纯 module；
  测试会认识主题词汇，换主题也要重算值。选语义 tone。
- **`.h/.cpp` 进 `jiwei_alarms` 或新建 `page_models` 库**：前者把页面呈现塞进「到点判定与
  调度」那个库，后者为当前唯一一个 module 提前造 seam。选纯头文件，跟 `Alarms.h` /
  `GoalStatusSlots.h` 同一档。

## 后果

- 页面变薄：`m_viewPageId`、`tabsSignature()` 与 6 个方法里的散装规则消失；页面只保留
  控件、行池、滚动、响铃进度表与对话框编排。
- 第一次有**无需窗口的 test surface**：`AlarmPageViewTest` 用 `QTEST_APPLESS_MAIN`，
  只链 `jiwei_alarms`（Qt Core），不拉 QWidget / 数据门面。
- `AlarmRing` 的值类型从 controller 头里独立出来，`AlarmPageView`、测试与 controller 的
  依赖方向变成「都依赖值头」，不再「view 依赖 controller」。
- 既有 `AlarmModelTest` / `AlarmRepositoryTest` / `AlarmDecisionTest` / `AlarmSchedulerTest` /
  `AlarmRingTest` 与全部闹钟探针保持原样；探针对象名与报告字段不动。
- 不解决：写流程的中文串分类（候选 02）、响铃卡的生命周期（候选 03）、
  `AlarmRepository` 一次动作多次读盘（候选 04）。

## 验证

- 新增 `AlarmPageViewTest`（目标只链 `jiwei_alarms`）覆盖：
  1. 选中页存在 / 缺失 → `currentPageId` 与页签 checked；
  2. 无页 → 空页副标题、页总开关 checked + disabled；
  3. 空页 / 所有页都空 → 两种副标题；
  4. 页总开关关 → off-hint 文案与条数、页签 ` ·` 后缀、行 tone 弱化；
  5. 8 页 / 20 条 → `+` 与「添加闹钟」禁用及 tooltip；
  6. 空文本 / 空时间 / 非法时间 → `未命名闹钟` / `--:--` / Error tone + 「时间无效」+
     单条开关禁用；页关闭时开关仍可用；
  7. 行顺序照抄 snapshot，不在 view 里二次排序；
  8. 坏文件横幅：`loadError` 与 `dismissedError` 相同隐藏、不同显示；
  9. 响铃卡：Idle 隐藏；响铃标题 `页名 · N 个闹钟`、逐条 `HH:mm · 文本`、
     空文本回落、提示音关闭行；
  10. `ringProgressPermille` 的既有口径不复制、不重算。
- 回归：
  `cargo test`、`ctest --preset win-release -R "Alarm|HomeMode"`、全量 `ctest`、
  `jiwei-ffi-check`；`--probe-alarms` / `--debug-alarm-edit` / `--debug-alarm-tick` /
  `--debug-alarm-catchup` / `--debug-alarm-ring` / `--debug-alarm-data-path` /
  `--debug-alarm-geometry` / `--page home --alarm --grab-page`。
- 几何与截图：800×600 / 960×620、浅 / 暗，逐项对照 `docs/verification/alarms.md` §3。

## 涉及文件

```text
app/src/pages/AlarmPageView.h             新增：输入 / 结果值 / Tone / 纯函数
app/src/alarms/AlarmRing.h                新增：从 AlarmRingController.h 搬来的值类型与纯口径
app/src/alarms/AlarmRingController.h/.cpp 改为 include 值头；行为不变
app/src/pages/AlarmPage.h/.cpp            接线；删 m_viewPageId / tabsSignature / 3 个 debug 入口
app/tests/AlarmPageViewTest.cpp           新增：纯 module 测试
app/CMakeLists.txt                        新测试目标（只链 jiwei_alarms）
docs/adr/0137-...                         本 ADR
```
