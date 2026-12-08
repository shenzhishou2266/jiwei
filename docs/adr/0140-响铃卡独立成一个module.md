# 0140 响铃卡独立成一个 module

> 架构审查候选 03：把响铃卡的 5 个成员、3px 进度条、100ms 表与注入时钟从 `AlarmPage`
> 拆成 `AlarmRingCard`；页面只转发控制器的 ring 与「关闭」信号。
>
> **后续调整**：进度表从 100ms 调到 16ms（约 60fps），只在响铃可见的 10 秒内跑；结构不变。

## 背景

响铃卡是一张只活 10 秒的视图，但它的生命周期全挂在闹钟页上：

- 页面成员里有 `m_ringCard` / `m_ringTitle` / `m_ringItemsLayout` / `m_ringSoundOff` /
  `m_ringProgress` / `m_ringProgressTimer` / `m_ring` / `m_clock`；
- 页面方法里有 `buildRingCard()` / `setRinging()` / `applyRingView()` / `updateRingProgress()`；
- 页面的 `showEvent` 也要知道“ring 还在响就重算剩余”。

这使页面同时是列表页、写流程宿主和一张 10 秒卡片的视图控制器。卡片自己的显示状态
（标题 / 逐条 label / 提示音关闭行 / 进度）与页面的页签、行池、滚动没有关系。

## 决定

1. **新增 `app/src/pages/AlarmRingCard.h/.cpp`**（`QFrame`）：
   - `setRing(const AlarmRing &, const AlarmRingView &)`：Idle 收起并停表，否则填内容、
     `show()`、起 100ms 表；
   - `setClock(Clock)`：进度与控制器同一个时钟；
   - `refresh()`：切回页面时按当前 deadline 重算剩余；
   - `isRinging()`；signal `closeRequested()`。
2. **卡片自己持** `m_ring` / `m_view` / 标题 / 逐条 label / 提示音关闭行 / 3px 进度条 /
   `QTimer`。页面不再有 `m_ring`、`m_clock`、`m_ringProgressTimer` 或这些 label 成员。
3. **静态文案仍由 `AlarmPageView.ring` 产出**（ADR-0137）：`setRinging()` 用当前 ring 算一次
   view，把 `view.ring` 交给卡片；卡片不重新实现“标题 / 逐条 / 空文本回落”的规则。页面的
   `render()` 传 `AlarmRing{}`，因为列表重画不需要响铃内容。
4. **页面只做三件事**：构造时 `new AlarmRingCard(this)` 并接到 `ringingCloseRequested`；
   `setRinging()` 转发；`setClock()` 转发。`showEvent` 调 `m_ringCard->refresh()`。
5. **抽出 `pages/AlarmLabel.h`**：页面与卡片共用同一份“像素字号 + Medium + 主题色 + 透明底 +
   不吃鼠标”的 label 工厂，避免两处复制后字号 / 字重分家。
6. **行为逐项保留**：对象名（`alarmRingCard` / `alarmRingTitle` / `alarmRingItem` /
   `alarmRingSoundOff` / `alarmRingProgress` / `alarmRingClose`）、3px 进度、100ms 刷新、
   Idle 隐藏、切页回来重算剩余都不变。

## 考虑过的替代

- **卡片留在页面里**：页面继续同时管列表、写流程与一张 10 秒卡；候选 01 已经让页面变薄，
  这一块是剩下最独立的一坨。
- **卡片自己算标题 / 逐条文案**：会把 ADR-0137 的 ring 派生规则复制第二份；选“页面算 view、
  卡片只显示”。
- **把每条文案拆成多个参数传给卡片**：interface 变宽；传一个 `AlarmRingView` 值更稳。

## 后果

- `AlarmPage` 少 8 个成员与 3 个方法；响铃卡的生命周期（show / hide / 100ms 表）与视图同处
  一个 module。
- 卡片是独立 `QWidget`，以后若真要在别处复用只需拿 `setRing` / `setClock`；但当前只有闹钟页
  一个调用方，这仍是 **module 拆分**，不是被两个 adapter 证明过的 seam。
- 没有新增 widget 单测：卡片的装配由 `--debug-alarm-ring`（真实页面 + 假时钟）与
  `--debug-alarm-geometry` 覆盖；纯文案仍由 `AlarmPageViewTest` 钉住。
- 不改变控制器 / 音频 / 10 秒状态机；页面仍不持 10 秒表、不调 `AudioService`。

## 验证

- `--debug-alarm-ring`：`real_page_alarm_mode_card=1`、`real_page_pomodoro_card_hidden=1`、
  `real_page_back_card=1`、`real_page_idle_card_hidden=1`、`resolved=11 lastFired_writes=11`。
- `--debug-alarm-geometry`：`ring_card=702x99`、`ring_progress_h=3`、`ring_items=2`、
  `ring_sound_off_visible=1`；800×600 / 960×620 仍 `ok`。
- `ctest --preset win-release -R "Alarm|HomeMode"`；浅 / 暗截图对照。

## 涉及文件

```text
app/src/pages/AlarmRingCard.h/.cpp   新增：卡片自己的 ring / 100ms 表 / 进度
app/src/pages/AlarmLabel.h           新增：页面与卡片共用的 label 工厂
app/src/pages/AlarmPage.h/.cpp       删 ring 成员 / 方法；构造、setRinging、setClock、showEvent 转发
app/CMakeLists.txt                   新源文件（AUTOMOC 要看到 Q_OBJECT 头）
docs/adr/0140-...                    本 ADR
```
