# 0088 — 首帧不等 emoji 字体回退：页面内容推迟挂载 + 空闲字形预热

> 架构审查候选 1（2026-10-23 合并后复核那一轮）。它接着 ADR-0070（四页保留启动构造）
> 与 ADR-0072（首帧后一步一让地预热）往下走：页面仍然在启动时构造，但**内容列不在一
> 构造时就挂进滚动区**，第一次 emoji 的字体回退因此从启动路径挪到首帧之后。

## 背景

启动到主窗第一次 `showEvent` 原本是 **381–639 ms**（release，同一台机器）。其中
`GoalsPage` 构造 **220–258 ms**、`SettingsPage` 构造约 **30 ms**；真正属于页面自己的
控件只有十几毫秒，剩下的时间落在 `QScrollArea::setWidget(content)` / 子页
`setVisible(true)` 这一步。

一次临时插桩构建（已还原）把问题拆成了两半：

- GoalsPage 的两个 emoji（`📝` / `🔍`）拆掉后，`setWidget` 从 **258 ms → 4 ms**，
  构造从 **278 ms → 22 ms**；那 250–285 ms 原样出现在 SettingsPage（289 ms）。
- 把页面里的彩色 emoji 全部拆掉、或先在其他地方画一次 emoji，启动总耗时不变——它只是
  从页面构造挪到了别处。

结论：这是**进程里第一次真正排版彩色 emoji** 时 Windows 的字体回退初始化，约
**250–285 ms**，只能付一次，而且只能在 GUI 线程付。四个页面都在启动时构造，所以无论
emoji 放在哪一页，总有一页要替它付；把它从 GoalsPage 挪到 SettingsPage 只是换个人付。

## 决定

1. **页面构造期不挂内容**（`GoalsPage` / `SettingsPage`）：
   - 内容列（`ScrollSurface` / 设置页的 `m_content`）先构造、**没有父级**，不挂进
     `QScrollArea`，也不挂进页面树；这样 `QScrollArea::setWidget()` 的 `show()` 与主窗的
     `grab()` / 样式 polish 都不会在启动期碰到内容里的 emoji。
   - 首次 `showEvent`、或启动预热 `prewarm()` 时，才由 `ensureContentAttached()` 调
     `setWidget`，把内容交给 viewport。
   - 设置页的**初始分类**也不在构造期 `click()`：那一步会把子页 `setVisible(true)`，同样
     会触发字体回退。改为内容挂上之后再应用（`m_initialTabApplied`）。
2. **首帧之后、空闲预热队列的第一步画一次 emoji**：`controls/GlyphWarmup.h` 的
   `glyph_warmup::warmEmoji()` 在离屏 `QPixmap` 上用 `QPainter::drawText` 画页面里实际
   出现的那组 emoji（幂等）。`MainWindow::prewarmStartupPages()`（ADR-0072 的队列，首帧
   后 200 ms 起跑）把它排在统计/目标/设置预热之前。
3. **预热顺序**：emoji 字形 → 统计取数 → 目标取数/建池 → 设置页挂内容。后三步都在
   字形预热之后，所以挂内容/建子页时不会再付字体回退。
4. **用户比预热更早打开页面**：`showEvent` 兜底挂载并当场付这一次回退；行为正确，只是
   这次启动优化不再生效。
5. **可观察值**：`--debug-page-timing` 新增 `prewarm.emojiUs` 与 `prewarm.settingsUs`，
   既有字段一个不改。

## 实测

release，同一台机器；`--debug-page-timing`（夹具 B = `build/m6-data`，夹具 A =
`build/r13-appdata-scale`；A 只影响页面里的数据量，不影响这段构造）：

| 量 | 改前 | 改后 |
| --- | --- | --- |
| 启动到主窗第一次 `showEvent` | **381–639 ms** | **118–154 ms** |
| `build.goalsUs`（GoalsPage 构造） | 220–258 ms | **0.9–1.1 ms** |
| `build.settingsUs`（SettingsPage 构造） | 25–32 ms | **25–28 ms**（不再替 emoji 付） |
| `prewarm.emojiUs`（正常启动，无探针 `grab()`） | — | **约 287 ms**（首帧后的一次性空闲步） |
| `prewarm.goalsUs` / `prewarm.settingsUs`（A） | — | **33.7 ms / 6.2 ms** |

注意：`--debug-page-timing` 的 `startupPaintedMs` 是**离屏 `grab()` 的上界**，它会在预热
之前强制 polish 一遍，因此会把 emoji 成本算进那一拍；**它不是用户看到首帧的时间**。
用户可见的时间看 `startupVisibleMs`（主窗 `showEvent`）与正常启动时 `prewarm.emojiUs`。

## 不改变的东西

- **外观**：emoji 全部保留（用户点名保留视觉）；没有改成图标，也没有删字。
- **ADR-0070**：四页仍在启动时构造；只是内容列的 `setWidget` 不在构造期做。
- **ADR-0072**：仍是首帧后一步一让的队列；emoji 预热只是新增的第一步。
- **滚动/布局/筛选**：`GoalsPage::refresh()` 先兜底挂载；`SettingsPage::showEvent` 先挂载
  再 `loadFromSettings()`。卡片池、滚动位置、初始分类的行为不变。

## 风险与边界

- 首帧后约 200 ms 处有一次约 **287 ms** 的 GUI 占用（一次性）。这是"不在首帧等"与
  "第一次打开页面不等"之间的取舍；若用户恰好在这一拍操作，会感到一次停顿。
- 如果首帧本身晚于 200 ms（极慢机器），预热可能抢在首帧前；届时需要把预热挂到
  `QWindow::frameSwapped` 之后再起表，而不是固定 200 ms。当前机器上首帧在 200 ms 内。
- 不解决"首帧为何要约 400 ms"的其他部分（`grab()`/样式 polish/首帧绘制）；这一条只把
  emoji 字体回退从启动路径拿掉。

## 判据

- `--debug-page-timing`：`build.goalsUs` / `build.settingsUs` 不再含那 250–285 ms；
  `startupVisibleMs` 落到 150 ms 量级；`prewarm.emojiUs` 在正常启动约 287 ms。
- `ctest --preset win-release` **45/45**；`test-goals-write.py` / `test-goals-noop-save.py` /
  `test-settings-live.py` 全 PASS；`--debug-goals-tab`（A）`poolSize` 与各 tab 的
  `visibleCards` 与改前一致（2 / 2 / 1 …），`contentH=551` 不变。
- 截图核对：`--page goals` / `--page settings --settings-tab 1` 的卡片与 emoji 都正常
  显示；`--switch-theme` 后设置页仍完整。
