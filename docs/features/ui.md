# 界面与版式

> 本文记录应用当前的界面口径、共用控件与可复核的几何判据。实现细节以源码为准；
> 相关决定见文中 ADR 链接。

## 计时界面的共用口径

`TimerPage` / `PomodoroPage` / `WidgetWindow` 三个计时界面共用图标与白噪音按钮的呈现规则：

- `controls/SessionIcons.h` 提供 10 条矢量 Path Data；图案只在这里改一次。
- `controls/WhiteNoiseButton.h` 的 `whiteNoisePresentation(enabled, playing, inactiveColor)`
  统一回答"按钮是否出现、提示文案与颜色是什么"。

有意保留的两处差异：

- 小组件的暂停图标是两条粗竖条，不并入共用表；
- 白噪音未播放色：两页用主题次要文字色，小组件用固定 `#6B7280`，由调用方作为参数传入。

验证以逐像素为准：改动前后在浅色 / 暗色两套主题下抓取六个界面组合，结构不变时要求
0 个不同像素。

## 列表刷新与滚动

### 先隐藏再脱离父级

时间线、闹钟页等列表重建时，旧控件的退役顺序固定为
`hide() → setParent(nullptr) → deleteLater()`。先隐藏是必须的：如果直接脱离父级，
控件会在 `deleteLater()` 生效前短暂变成顶层窗口，屏幕上闪出"小窗"。

`--debug-reset-probe <file>` 会以 2ms 间隔连拍 200ms，记录可见顶层窗的数量与身份。
修复后应恒为主窗 + 目标窗（或对应列表窗），不会出现条目行尺寸的额外顶层窗。

### 闹钟列表按 id 复用

- 空页卡 / 列表卡常驻，只切换可见性；
- 行按闹钟 id 复用，`updateAlarm()` 只改文本、颜色与开关；
- 内容与上一轮相同的行直接跳过，不重设样式表、不标脏；
- 布局里只移动位置真的变了的行；
- 页签只在页集合、页名、启用态或选中页变化时重建；
- 列表滚动条用 `ThinScrollBar` + `ScrollBarAlwaysOn`，滚动条出现 / 消失不改变内容宽度；
- 真正退役时走上面的"先隐藏再脱离父级"，且不在控件自己的 `clicked` / `toggled`
  槽里当场 `delete`。

### 中间帧与布局冻结

行高变化只在页面已经可见时冻结滚动视口，并当场抽干 `LayoutRequest`
（`layout_settle::withoutIntermediateFrame`），放开时只画最终一帧。

`showEvent` 里补跑渲染时页面可能尚未真正可见，此时不要冻结布局：`settleNow` 抽走挂起的
`LayoutRequest` 后不会补发，内容会停在旧尺寸。冻结条件因此是 `isVisible()` 且不是补渲染。

### `QScrollArea` 内容控件的底色

`QScrollArea::setWidget()` 会给内容控件打开 `autoFillBackground`。运行中切换主题时，
内容控件可能仍按旧窗口底色填充，表现为页签旁边出现一条白带。内容控件应二选一：

- 用 `ScrollSurface` 画整块主题色（需要滚动性能的列表）；
- 用 `Theme::setTransparentBackground()` 标成透明（页签这类小滚动区）。

## 日期选择器

`controls/CalendarDatePicker` 用于时间线起止日期与报表自定义区间：

- 闭合态不画下拉箭头。时间线选择器只有 120 宽，箭头与间距会挤占日期文本；
  去掉后文字可以完整居中。
- 按钮高度为 36（`kDatePickerHeight`），与同一行的筛选按钮 / 搜索框 / 重置（32）
  只差 4，日期行整体高度也保持 36。
- 月历卡片按当月实际行数收缩，最少 5 行、最多 6 行；"今天"始终贴卡片底部居中。

核对入口：

```powershell
build/win-release/app/Release/jiwei.exe --show timeline `
  --calendar-shot build/shots/calendar.png build/shots/calendar.txt
```

文本里给出 `popup=` 卡片尺寸、`daysRows=` 实际行数、`button=今天 x,y` 落点与
"日期末行到今天"的间距。

## 确认框与提示框

确认框 / 提示框共用 `controls/ConfirmDialog.h` 的一套版式：380 宽、内容驱动高度。

- 标题 14px DemiBold `TextPrimary`；正文 12px `TextSecondary`，可换行（内容宽 336）。
- 标题左对齐，正文水平居中，两者之间 12px；正文下 20px 直接到按钮行，不画分隔线。
- 按钮 32 高、圆角 8、12px，右下对齐：
  - 取消：`CardBackground` 底 + `BorderColor` 描边；
  - 普通确认：`AccentColor` 白字；
  - 删除 / 清空 / 移除：`StatusRed` 白字（`ConfirmDialog::askDestructive`）；
  - 提示框单按钮：`AccentColor` 白字。
- 标题栏走系统边框，默认居中于父窗。

单行输入框（重命名区域 / 设置区域大小，`controls/TextInputDialog.h`）复用同一套标题、
说明与 32px 按钮，中间换成 36px 输入框。

应用内不再出现平台样式的 `QMessageBox`：计时器 / 番茄钟互斥提示、小组件提示、
目标标题为空校验、图片查看器的复制成功 / 目录不存在 / 文件不存在都走这套控件。

调用点返回码由 `--debug-dialog ... --dialog-click <文字>` 核对：确认 → `accepted`，
取消或 ESC → `rejected`，提示框确定 → `accepted`。

## 图片查看窗

`--show viewer` 可复核当前布局：

- 窗口是两行骨架：图片区 `*`、底栏 68（16 + 36 + 16）；
- 操作按钮在底部控件条，"缩放: NN%"读数并进同一条；
- 不设窗内"关闭"按钮，使用系统标题栏 ✕；
- "复制 / 打开目录"与"放大 / 缩小 / 重置"之间有一条 1x20 竖分隔线。

缩放链路：初始 80%（适配窗口且不放大）→ 点 5 次 180% → 上限 500%；
向下限 20%；步进 0.2。

窗口尺寸按客户区计算：`showEvent` 里用 `SM_CXSIZEFRAME + SM_CXPADDEDBORDER` /
`SM_CYCAPTION` 折算，默认客户区 774x529；必须用 `resize` 而不是 `setFixedSize`，
否则最大化失效。

带父窗创建时必须显式 `setWindowFlags(Qt::Window)`，父窗只作 owner（用于居中），
否则 Qt 会把窗口当成父窗里的子控件。`--viewer-probe <file>` 打印
`viewerVisible / viewerGeometry / viewerIsWindow / parentVisible`。

`resizeEvent` / `changeEvent(WindowStateChange)` 里会重绘整视口，避免最大化后新暴露区域
残留上一层窗口的像素。

## 桌面小组件

`--show widget --debug-dump-widget <txt> [--widget-collapse]` 可核对几何与展开 / 收起。

### 尺寸与布局

- 展开 430x110 无边框，收起 430↔220；`Border Padding 16,8`，三列（`* | 20 | 200`）。
- 左栏三行 Auto、整组垂直居中：会话标签 11px `#6B7280`（下距 4）→ 计时 40px Bold
  `TextPrimary`（下距 6）→ 目标按钮 120x20 圆角 10、字号 10、`#F3F4F6` 底、
  文字 12 字截断（悬停 `#E5E7EB`）。
- 无目标时目标按钮文字为空，不显示"选择目标"占位。
- 目标菜单第一项固定是"无目标"（清空到 `global-goal`），随后一条分隔线，再是进行中的
  目标树；清空语义与当前模式的页面一致：计时器页停表并复位，番茄钟页只换目标。
- 展开按钮 20x80，两条 `#D1D5DB`、线宽 1.5 的竖线。
- 右栏 200 宽：模式按钮番茄钟 / 计时器各 MinWidth 50、高 22、圆角 10 + 1px
  `#E5E7EB` 描边；激活 `#9CA3AF` 白字，未激活 `#F3F4F6` `#4B5563` 字，
  悬停 `#D1D5DB`；控制行 5 颗 36x36 透明按钮，间距 6。
- 图标使用统一矢量 Path Data（重置 / 播放暂停 / 停止 / 时钟 / 白噪音）；白噪音图标
  按播放状态在 `#6B7280` 与翠绿之间切换。
- 展开 / 收起是 `QVariantAnimation` 200ms 宽度动画，不能改用 `setFixedSize`。

### 主题与悬停

| 主题 | 常态 | 悬停 |
| --- | --- | --- |
| 浅色 | 底 `#F3F4F6` / 字 `#374151` | 底 `#E5E7EB` / 字 `#4B5563` |
| 暗色 | 底 `#3A3A3C` / 字 `#FFFFFF` | 底 `#4A4A4D` / 字 `#FFFFFF` |

底色与文字色、悬停色必须成对定义；只换 background 会在暗色下出现"白字 + 浅灰底"。

### 计时同步

`SessionRegistry` 是全应用唯一的计时时钟与广播源（[ADR-0016](../adr/0016-会话编排收进注册表.md)、
[ADR-0077](../adr/0077-计时时钟只在有活的计时器时走.md)）。页面与小组件只订阅
`ticked(kind)` / `stateChanged(kind)`，不各自持推进表。

- 小组件与主页同拍渲染，不靠轮询；
- 主页面 `updateDisplay()` 末尾发 `stateChanged`，小组件用 `Qt::QueuedConnection`
  接收，同一轮多次 emit 会合并成一次刷新；
- 小组件换目标时补发 `goalChanged(TimerKind)`，让页面同一拍更新目标名与累计读数；
- 计时器页与页面自己点"选择目标"一样播数字滚动，小组件触发的重置 / 停止 / 切换模式
  同样走 `updateDisplay(true)`。

核对入口：`--debug-widget-sync`（显示与核心状态偏差应为 0）、
`--debug-widget-reset-sync`（双向重置）、`--debug-widget-goal-sync`（换目标后的目标名）、
`--debug-widget-timer-seed`（累计读数与模式切换）。

### 收起后的居中

收起时右栏必须真的不占宽度。`setVisible(false)` 的控件仍占布局空间，而右栏是
`setFixedWidth(200)`，左栏会被挤偏。收起时右栏宽度、列间距与展开钮的车道一起归零；
列间距从 `addSpacing(20)` 改成可改尺寸的 `QSpacerItem`。

展开按钮是 20x80 浮层，不在任何布局里；布局只留一条 20 宽的车道 spacer
（`m_toggleLane`）。落点由 `positionToggleButton()` 按两个稳定态计算，宽度动画期间按
进度线性过渡。

| 状态 | 车道 / 间隙 | toggleButton | 含义 |
| --- | --- | --- | --- |
| 展开 430（mm:ss） | 10 \| **20** \| 10 | `184,15` | 居中于两栏之间 |
| 收起 220（mm:ss） | 0 \| **0** \| 0 | `185,15` | 居中于内容右侧空隙 |
| 展开 444（hh:mm:ss） | 10 \| **20** \| 10 | `198,15` | 读数 172 顶到 444 |
| 收起 220（hh:mm:ss） | 0 \| **0** \| 0 | `198,15` | 距读数右缘与窗口右缘各 11 |

展开态必须取右栏实际位置推算按钮 x，并保证按钮不压住读数可见右缘（至少留 6px）。
窗口宽度也随内容走：`expandedTargetWidth()` 至少 430，读数变宽时按
`16 + 内容 + 10|20|10 + 200 + 16` 增大。

收放动画不能只给窗口宽度做动画：右栏宽度、两侧间隙、车道与窗口宽度都按同一个
展开进度（`applyExpandProgress`，0 = 收起 / 1 = 展开）一起变，曲线用 **InOutCubic**。
右栏外套一层固定 200 宽的排版层（`m_rightInner`），外层只改可见宽度，中间帧控件保持
原排版只被裁掉。每帧先 `setMinimumWidth(0)` 再 resize，随后 `layout()->activate()`。

动画开始前置 start/end 时用 `QSignalBlocker` 挡住 `QVariantAnimation` 的终值补发；
真正的第一帧由 `start()` 给出。

收起后（窗口 220，mm:ss）几何：左栏三行都是 `16..204`（宽 188，中心 = 窗口中心 = 110），
`goalButton=50,83 120x20`（中心 110）。

收起态按钮平时不画，鼠标在卡片内才淡入（`updateToggleHover`，130ms 不透明度动画）。
鼠标进入子控件时父窗可能收到 Leave，因此给卡片所有子控件装同一个事件过滤器，每次用
`QCursor::pos()` 重新判断。隐形时按钮置 `WA_TransparentForMouseEvents`，那片区域用于
拖动窗口。收起态按钮可见期间另有一只 180ms 看门狗复核光标，离开即隐藏。

### 圆角

小组件自绘 16px 圆角（`WA_TranslucentBackground` + `paintEvent` 的 `drawRoundedRect`），
比 Windows 默认窗口圆角更圆。

### 图标放大

控制行图标只放大图标本身，按钮尺寸与版式不动：

| 位置 | 原 | 现 |
| --- | --- | --- |
| 番茄钟 / 计时器页控制行（44x44 圆形按钮） | 20px | **24px** |
| 番茄钟 / 计时器页目标操作行（32x32 按钮） | 16px | **20px** |
| 桌面小组件控制行（36x36 按钮） | 16px | **20px** |

图标是矢量渲染，放大不糊。给页面加"对外可调用"的方法时，声明不要落在 `signals:` 段里，
否则 moc 会生成同名实现并与 `.cpp` 定义冲突（LNK2005）。

核对入口：`--show widget --debug-dump-widget <txt>`、`--widget-pick-goal`、
`--widget-goal-menu`、`--debug-widget-pick-menu [--pick-no-goal]`、
`--debug-widget-mode-sync`、`--debug-widget-pick-twice a,b`、`--debug-widget-trace`、
`--debug-widget-sync`、`--tray-menu-shot <png>`。

## 快速记录窗与时间线"添加"面板

两处共用同一套控件与版式，改动只需改一边：

- `controls/CustomComboBox.h`：类型下拉 + 两窗共有的版式常量（`kPad16` /
  `kRowSpacing` / `kActionButtonWidth`-`Height` / `kActionRadius` / `kButtonFontSize` /
  预览图上限 `kQuickPreview*` 与 `kTimelinePreview*` / `kPreviewItemMargin`）。
- "添加附件"图标读 `controls/SessionIcons.h` 的 `kFolderIcon`，与视频播放窗"打开所在目录"
  同一张。
- 图片预览版式：行边距上下 8、左右 `kPreviewInset`（24）；`FlowLayout` 自身间距 0，
  由 `RemovableThumb` 的 `itemMargin` 负责右下边距。
- 底部按钮：取消 / 保存走 `kActionButtonWidth/Height/Radius` + `kButtonFontSize`（14）。
- 预览缩略图上限两窗同档 120x80；卡片内宽 409，120+8 可一行三张。
- 卡片正文由 `controls/CardText.h` 自绘：`WrapAtWordBoundaryOrAnywhere`，`sizeHint()`
  不诉求宽度；收起时最多 4 行，最后一行以 `…` 收尾，底下给「展开全文 / 收起」。
- 编辑时三块区域各有上限：文字区到达上限后内部滚动（添加面板 200 / 编辑卡 160 /
  快速记录窗 220）；图片区与附件行区各最多 3 行，超出的在各自那块里滚
  （`controls/CappedScrollArea.h`）。
- 缩略图排高度按视口真实宽度算（`ImageStrip::pinHeightForWidth`），并按"有 / 无滚动条"
  两种宽度取较高者，避免滚动条出现时抖动。
- 附件区共用 `controls/AttachmentPreviewArea.h`：同一个控件，两窗只给不同的 `Spec`
  （缩略图上限、底色、间隙）。归类 / 拦截 / 落盘 / 空条目判定 / 移除一项在
  `windows/AttachmentPipeline.h`（纯口径，有单测），录音在 `windows/VoiceRecordSession.h`。
- 拖放接收面是 `controls/AttachmentDropTarget.h`：文本框那一行与整张输入卡都接得住，
  快速记录窗整个窗都算；判定与落点只有一份，不画高亮。

快速记录窗默认 500x280 无边框半透明，卡片 498x278（圆角 12 + 1px `BorderColor` 描边）。
标题行 40（Padding 16,8："快速记录" 14px SemiBold + 24x24 ✕）；输入框吃满剩余高度
（MinHeight 60、Padding 16,0、14px、无滚动条）；底部行 55+16。附件会让窗口从最小 280
继续长高，语音是播放条、其它文件是行，都不能被裁掉。

**描边要落在整像素上**：1px `drawRoundedRect` 的路径落在像素中心线
（`adjusted(1.5, 1.5, -1.5, -1.5)`，DPR 2 下盖满 2 个设备像素），否则抗锯齿会把
`#E5E7EB` 摊成约 `#EFF1F3`。

类型下拉由 `controls/CustomComboBox.h` 自绘，弹出列表复用 `MenuPanel`。两处只有框内字号
不同——快速记录窗 14、时间线 12——字号要在构造前设到父控件上。

## 添加目标窗

`--show addgoal` 可核对版式。目标页"＋ 添加目标"、子目标、计时器 / 番茄钟页的
"添加目标"三个入口共用这个对话框：480x440、居中于父窗，内容区 Grid Margin 24，
里面是 `ScrollViewer`（细滚动条）+ `StackPanel Margin=0,0,16,0`。

| 元素 | 几何（`--debug-dump-addgoal`） |
| --- | --- |
| 窗口 | `dialog 480x440` |
| 内容区 | `scroll x=24 y=24 w=432 h=392` |
| 标题行 | `titleRow y=24 h=28`，`typeSelector x=121 w=168 h=28` |
| 类型标签 | 长远 / 短期 / 重复，复用 `GoalTypeSelector` |
| 标题输入卡 | `titleCard y=60 h=60`，`titleEdit h=48` |
| 描述小标题 | `descriptionHeader y=140 h=19` |
| 描述输入卡 | `descriptionCard y=169 h=112`，`descriptionEdit h=100` |
| 按钮行 | `cancel x=232`、`add x=336`，两者 `y=311 h=40` |

输入卡复用详情窗的 `createInputCard` / `wrapInInputCard`（圆角 12 + 1px 描边 + 投影，
悬停上浮），按钮是 `DialogButton` + `applyPillButtonStyle`。行为：标题框默认拿焦点、
回车等价于点"添加"、空标题弹提示而不关窗。

```powershell
build/win-release/app/Release/jiwei.exe --show addgoal --grab-page build/shots/addgoal.png
build/win-release/app/Release/jiwei.exe --show addgoal --debug-dump-addgoal build/shots/addgoal.txt
build/win-release/app/Release/jiwei.exe --show addgoal --debug-addgoal-grow 20 build/shots/addgoal-grow.txt
```

## 自增高输入框与外层滚动

目标详情 / 添加目标 / 时间线添加面板 / 行内编辑 / 快速记录窗的输入框都会随内容长高。
"框长高时把外层 `QScrollArea` 跟着光标滚"这件事收在
`controls/AutoGrowTextEdit.h` 的 `ensureCaretVisibleInScrollArea`：

- 先 `layout()->activate()`，再按内容控件坐标系算位置；
- 计算时包含光标行自身高度；
- 没有外层滚动区时直接返回（快速记录窗由 `QTextEdit` 自己滚）。

时间线实测（`--debug-timeline-grow 15`，视口 591）：修复前输入框 590、内容列 864、
滚动位置 0、光标底边 655（在视口外）；修复后滚动位置 71、光标底边 584。

> 探针里不要用 `dialog.exec()`：`QApplication::quit()` 只退最内层事件循环，外层会一直
> 停在对话框里。用 `show()` + 单个主循环，抓图 / 落盘 / 灌文本都由定时器负责 quit。

## 窗口图标

桌面快捷方式、资源管理器、任务栏、所有 Qt 窗口标题栏与托盘使用同一张图：

- `app/resources/icon/jiwei.ico` 有 10 档（16/20/24/32/40/48/64/96/128/256）；
- 各档由 `scripts/make-icon.py` 直接按几何绘制，小档位做笔画吸附；
- `main.cpp` 的 `appWindowIcon()` 逐帧 `addPixmap`，让 Qt 按尺寸取到正确那一档；
- `QApplication::setWindowIcon` 取 exe 图标里的帧，托盘读同一个 `.ico`。

核对：`--diagnose <file>` 里的 `windowIconSizes=`（应列出 10 档）、
`python scripts/make-icon.py --check`，以及 `build/tools/check-window-icons.ps1`。

资源管理器图标缓存不会立刻刷新，核对时以 `ExtractIconEx` 读 exe 为准。

## 文字渲染与提示

### 占位文字

控件样式表里写 `color` 会让 `QStyleSheetStyle` 改写 `QPalette::PlaceholderText`，
占位文字被画成"正文色 50%"。QSS 没有设置占位色的语法，改调色板也无效。修法是那些输入框
的 QSS 不写 `color`，正文色由 `QPalette::Text`（= textPrimary）提供。

### 按钮与小标签的字形

- `HoverScaleButton::paintEvent` 静止态用全局 `PreferFullHinting`，只在悬停放大时切
  "无提示"；"关亚像素抗锯齿"保留，避免实色底上出现红蓝彩边。
- 目标页 tab、时间线筛选 / 重置走 `Theme.h` 的 `chipLabelFont` / `chipLabelStyleSheet`：
  12px + Medium + `PreferNoHinting`，字色 `TextSecondary`。
- 字号 / 字重只能走 `QFont`。QSS 里写 `font-size` / `font-weight` 会重新解析控件字体，
  把 `hintingPreference` 丢掉。

统计页"较昨天…"副标题也走 `QFont`：`loadData()` 不能整体替换样式表，否则 QSS 里的
`font-size: 11px` 会一并丢失。

### 悬停提示

`QToolTip` 会把被悬停控件自己的样式表当作父级；附件行的文件名标签写着
`background: transparent; border: none;`，提示泡会继承成透明底。修法收在
`controls/TooltipStyle.h`：应用级事件过滤器接住 `QEvent::ToolTip`，按 Qt 原本的
"就近第一个非空 tooltip"取文案，然后不传控件弹 `QToolTip::showText(pos, text, nullptr)`。
`Theme::apply` 同时设置提示泡调色板，切暗色后不会停在启动前那份浅色快照。

## 设置写入与时长生效时机

### 单字段合并写

设置页持有 settings.json 快照，而小组件也会写同一文件。每个 setter 不能把整包快照写回，
否则"拖好小组件位置 → 去设置页改任意一项"会把位置回退成旧值。

FFI 层 `SettingsHandle::update` 统一处理：先把改动应用到内存快照，再把同一个改动重放到
磁盘上的最新内容上写回；只影响本次真正改到的字段。

### 时长类设置

`update_settings` / `update_countdown_settings` 的语义：

- 值没变直接返回，不碰计时器；
- 有时长变更且会话进行中（进行或暂停）：本段继续用旧时长，新值挂起，等本段结束
  （重置 / 切换 / 自然完成）后对下一段生效；
- 空闲：立即套用并刷新显示。

### 数据存储路径

`SettingsPage::applyStoragePath` 的顺序：路径是文件 → 提示并回退输入框；目录不存在 →
询问是否创建；目录存在但不可写（真写临时文件探测，`isWritable()` 在 Windows 上看不出 ACL）
或落盘失败 → 提示原因并回退。不默认创建、不静默失败。

时间线"添加"面板与快速记录窗保存时检查 `jiwei_timeline_add` 返回值：失败保留输入与图片、
弹提示（带 `jiwei_last_error()` 的原因），不会静默清空或关窗。

## 逐像素比对截图

卡片常态 4% / 悬停 8% 阴影 + 本体上浮 2px（`HoverCardFrame`）。鼠标停在卡片上时，
阴影与位置都会变，两张截图会差约 0.5%。逐像素核对前先把鼠标移到窗口外。

## 屏幕抓图与 DPI

本机可能是 3200x2000 @200%。用 PowerShell 从屏幕抓图前必须先
`SetProcessDPIAware()`，否则 `CopyFromScreen` 只拿到左上角 1600x1000 再被系统拉伸，
坐标、颜色、尺寸都不可信。离屏 `--grab-page`（`QWidget::grab()`）不受影响，
抓的是 DPR 2 的真实像素。
