# 0063 — 时间线视图先做只读 model/view spike，达标才迁移

> 本轮**只写 ADR 与设计，不改生产代码**。数字来自 P1-7 的 20k 滚动拆分（release、同一台机器、
> 跳 1/4 条时间线），见 内部性能记录 与
> [ADR-0062](0062-卡片热路径不再逐控件重刷样式.md)。相关口径：
> [ADR-0055](0055-估高分两档位置用便宜估计可见行才精确.md)（便宜估高 / 稳定总高）、
> [ADR-0058](0058-滚动用前缀和找窗口.md)（O(log N) 找窗口）、
> [ADR-0046](0046-只建屏幕上的行.md) / [ADR-0053](0053-行池有界窗口外的行不建也不留.md)
> （只建窗口内、池子有界）。

## 背景：现在到底贵在哪

时间线今天的行是**真实控件树**，不是画出来的：

```
行 QWidget
├─ TimelineRail（时间轴圆点 + 竖线）
└─ HoverCardFrame（卡片阴影 / 悬停上浮）
   └─ QVBoxLayout
      ├─ 时间戳 QLabel
      ├─ CardText（自绘正文，最多 4 行 + 「展开全文」）
      └─ 附件区 QWidget
         ├─ ImageStrip + FlowLayout
         │  └─ 每张 EntryImageThumb / VideoThumb（各自是 QWidget）
         ├─ 行区 QWidget
         │  └─ VoicePlayerRow（QWidget + 按钮 + 时间标签 + SeekSlider）
         │     或 AttachmentFileRow（QWidget + 图标 + 三个 QLabel）
         └─ LinkRow（「展开更多」）
```

编辑卡还会再加 `TimelineTextEdit`、按钮行、可删缩略图排、录音条等。也就是说，**一张纯文本卡
至少 5 个 QWidget，挂几张缩略图 + 一条附件行就是十几个到二十几个**；每个都要构造、polish、进入
布局、首次 `show()` 时算几何。

窗口虚拟化已经把"建多少行"压到一屏：`RowPlan` 定计划，`m_rowTops` 前缀和 + 二分找
`first..last`（[ADR-0058](0058-滚动用前缀和找窗口.md)），窗口外由上下两个 spacer 占位，
`m_rowPlanStableHeight` 保证总高不跳（[ADR-0055](0055-估高分两档位置用便宜估计可见行才精确.md)）。
所以**今天的问题不是"找窗口"，而是"每张新进入窗口的卡都要新建一棵控件树"**。

P1-7 的 20k 跳 1/4（release，各步）：

| 这一拍 | rowUpdate | claim | build（建卡） | retire | show（上屏/首次布局） | mount | estimate |
| --- | --- | --- | --- | --- | --- | --- | --- |
| at1 | 8.8 ms | 8.4 ms | 2.6 ms | 1.4 ms | 4.4 ms | 0.02 ms | 0.38 ms |
| at2 | 11.6 ms | 11.1 ms | 3.0 ms | 2.1 ms | 5.8 ms | 0.02 ms | 0.51 ms |
| at3 | 12.2 ms | 11.6 ms | 3.3 ms | 2.2 ms | 6.1 ms | 0.02 ms | 0.52 ms |
| at4 | 7.6 ms | 7.2 ms | 1.7 ms | 2.1 ms | 3.3 ms | 0.03 ms | 0.42 ms |

[ADR-0062](0062-卡片热路径不再逐控件重刷样式.md) 之后：`rowUpdate` **8.1~11.1 ms**、
`build` **1.4~2.5 ms**、`show` 仍 **3.6~5.8 ms**、`retire` **1.4~2.3 ms**；`mount` 仍是
**0.02 ms** 量级。`show`/`build`/`retire` 合起来占 `rowUpdate` 的**约九成**（逐拍 93~95%）。

同一轮试过并回退的三项低风险试验（冻结重绘、批量退役、建完统一 `show()`）都没有可测改善；
时间戳从 `setStyleSheet` 改 palette + font 也只省了 build 的一小段，且要另接换主题重刷路径，
已退回。结论不是"再批处理一下"，而是：**钱在每张卡的 QWidget 创建 / polish / 布局上**。
[ADR-0062](0062-卡片热路径不再逐控件重刷样式.md) 也把下一步写成两条路：

1. 继续减每张卡的子控件数；
2. 换 `QAbstractItemView` + delegate 的 model/view。

这一条 ADR 回答"要不要走第 2 条、怎么走、走到哪一步算数"。

---

## 1. 作用：model/view 在这个项目里替代哪一层

### 1.1 先划清：它替代的是"渲染层"，不是数据层

model/view 在这里**不**替代 `m_rows` 快照、不替代 `visibleTimelineRows()` 的筛排、不替代
`timelineRowKey()` 的身份、不替代 `RowHeight` 的行高口径、也不替代 `RowWindow` 的前缀和 /
上下空档。它替代的是：

- `TimelineWindow::buildEntryRow()` / `buildCardBody()` 建出来的**每行一棵 QWidget 树**；
- `RowHost` 在时间线这一处的**行池**（复用 / 隐藏 / 退役）；
- `QVBoxLayout` 给每行摆子控件、以及 `show()` 时的首次 polish / 布局；
- 上下两个 spacer 之外、可见行自己那一段的"控件即几何"。

一句话：**把"一行 = 一棵控件树"换成"一行 = 一份数据 + 一次绘制 + 一张命中表"**，
`m_rowTops` / 行窗口 / 空档 / 稳定总高的算术**原样保留**。

### 1.2 三层各自负责什么

| 层 | 建议的类 | 负责 | 明确不负责 |
| --- | --- | --- | --- |
| 数据 model | `TimelineListModel`（`QAbstractListModel`） | 持有**这一轮的计划快照**：筛/排后的行、`key`、时间戳、分类、正文、附件、便宜行高；把窗口上的正文/附件展开态、丢失指纹投影成 role；回答 `rowCount` / `data` / 自定义 role，并给自绘 view 一个 typed `rowAt(index)` | 不建控件、不读盘、不做精确排版；不持有播放/编辑/筛选/展开状态（状态仍在窗口）；不成为第二个状态源 |
| delegate | `TimelineRowDelegate`（`QAbstractItemDelegate` / 纯绘制器） | `paint()` 画卡片本体、rail、时间戳、正文、缩略图、附件行、展开行；`sizeHint()` / `exactHeight()` 给可见行高度；产出一份 `RowLayout`（每个可点区域的矩形） | 不持有跨行状态；不直接改数据；不常驻子控件；不把"画"和"命中"各写一套 |
| view | `TimelineRowView`（首选自绘的 `QAbstractScrollArea` 或 `QWidget` 视口；**不是**默认的 `QListView` 内建布局） | 视口、滚动条、`m_rowTops` 二分、上下空档、可见行精确高度、overlay 管理、鼠标/右键/悬停/拖放事件路由、滚动锚点 | 不重新筛/排；不解析业务；不让 delegate 的 `sizeHint` 变成位置模型 |

关系是：

```
m_rows（GoalRepository 的快照）
  └─ visibleTimelineRows()（纯筛排，已有测试）
       └─ TimelineListModel（计划 + role + 状态投影）
            └─ TimelineRowView（first..last / m_rowTops / 空档）
                 ├─ TimelineRowDelegate.paint(row, layout)   ← 不建 QWidget
                 └─ overlays：编辑卡 / 正在响或正在拖的语音条（只在需要时建）
```

**状态仍然只有一个出处**：筛选/排序条件、`m_expandedCards` / `m_expandedAttachments`、编辑态、
`VoicePlayback` 都留在窗口（或 view）上；model 只是把"这一轮该显示什么"投影出来。不要因为
有了 model 就把展开态、播放态复制一份进去——那会重新制造"两处状态不同步"的老问题
（[ADR-0013](0013-时间线逐行增量更新.md) §8.5.1、[ADR-0036](0036-语音内联播放的状态只有一个出处.md)）。

### 1.3 它凭什么减少 show / build

| 今天每张新卡要付的 | delegate 之后 |
| --- | --- |
| `new QWidget` + 子控件、`setStyleSheet` / 属性、style polish | 没有每行 QWidget；delegate 只在视口里 `QPainter` 画 |
| `QVBoxLayout` / `QHBoxLayout` / `FlowLayout` 逐个摆子控件 | `RowLayout` 一次算出矩形；paint / 命中 / `sizeHint` 共用 |
| `show()` 触发首次 polish + 布局（3.6~5.8 ms） | 视口一次 paint；文字走缓存的 `QTextLayout`，缩略图走既有 memo |
| `retireNow()` 的 hide / 脱父 / `deleteLater`（1.4~2.3 ms） | 丢掉下标即可；只有编辑/语音 overlay 需要销毁 |
| `buildEntryRow()` 的构造（1.4~2.5 ms） | 只读数据 + 生成 `RowLayout`；没有控件构造 |

`mount`（0.02 ms）**不会**因为 model/view 变好——它本来就不是瓶颈。model/view 的收益必须
从 `build` / `show` / `retire` 里来；如果只盯着 `mount` 或找窗口，方向就错了。

### 1.4 为什么不能直接把 `QListView` 塞进现在的页面

时间线今天只有**一个** `QScrollArea`：标题、添加面板、筛选/日期、列表**一起滚**
（`TimelineWindow.cpp` 的 `buildUi()`）。这也是 ADR-0013 §6
"内容高度只增不减"那条口径的载体。把 `QListView` 放进来只有三种形态：

| 形态 | 问题 | 结论 |
| --- | --- | --- |
| `QScrollArea` 里放一个可滚的 `QListView` | 嵌套滚动，滚轮/触控板不知道该滚谁；高度与视口关系另算 | 否 |
| `QListView` 撑满整列内容高度、外层继续滚 | 必须把**全部 N 行**都布局出来才知道高度；20k 行直接 O(N)，正是 ADR-0058 要避免的 | 否 |
| 拆页面：标题/筛选固定，列表独立 `QListView` | 改变"一起滚动"的既有版式；固定头/筛选的视觉与交互都要重做 | 只有产品明确接受才考虑 |
| **自绘 view**（自持视口 + 前缀和 + 可见行） | 要自己实现滚动、命中、overlay、无障碍；但能保留现有页面与 O(log N) | **推荐先用它做 spike** |

所以本文说的 "model/view" 是**职责划分**（model / delegate / view），不是"无脑换
`QListView`"。stock view 只在 spike 里做对照；它若不能在 20k 下证明"每次滚动只碰可见行"，
就不采用。

---

## 2. 必要性：现在真的需要吗

### 2.1 先看数：8~11 ms 是什么量级

- 屏幕只看得见 9~17 行（[ADR-0058](0058-滚动用前缀和找窗口.md)），跳 1/4 会一次性换掉这一屏，
  所以 8.1~11.1 ms 基本就是"新建 9~17 张卡"的成本，**与总行数无关**——20k 和 2k 的单次
  `rowUpdate` 应当在同一量级（前提是计划/宽度没变）。
- 60 Hz 的一帧是 16.7 ms。8~11 ms 的 `rowUpdate` 还没超，但只剩 5~8 ms 给 paint、事件处理
  和滚动条本身；滚动条拖动、`PageDown`、搜索/筛选切换连续来时，很容易叠出掉帧。
- 慢一档的机器（或高 DPI、更多缩略图）把这条成本乘 2，就是 16~22 ms/次，已经肉眼可见。
- 但 **20k 是合成夹具**。仓库里没有"真实用户时间线行数分布"的证据；如果绝大多数目标只有
  几十到几百行，现在的 8~11 ms 不会发生，做 model/view 就是为假想场景付迁移成本。

结论：**现在不是"必须迁移"，而是"已经到了值得用 spike 验证的边界"**。ADR 不直接承诺全面
迁移，只承诺先量。

### 2.2 目标阈值（go 的硬指标）

同一台机器、release、20k 夹具、跳 1/4，取 5 次的中位数 / p95：

| 指标 | 目标 | 为什么 |
| --- | --- | --- |
| `rowUpdate` 中位数 | **≤ 4.0 ms** | 60 Hz 下给 paint/事件留 12 ms；120 Hz 下 4 + paint 4 也还在 8.3 ms 内 |
| `rowUpdate` p95 | **≤ 6.0 ms** | 最坏常见 tick 仍要留出一帧余量 |
| 一屏 delegate `paint` p95 | **≤ 6.0 ms** | 与 rowUpdate 相加 p95 ≤ 12 ms，低于 16.7 ms |
| 一次滚动 tick 的 `sizeHint` / 布局调用 | **O(可见行)**，20k 与 2k 相同量级 | 不允许把 ADR-0058 的 O(log N) 换成每 tick O(N) |
| 每个新进入窗口的卡 | **≤ 0.25 ms** | 今天约 0.5~1.0 ms/行（8~11 ms 摊到 9~17 行），至少砍半 |
| 几何误差 | 与现有真值 **≤ 1 px** | `RowHeight` 的 93 / 221 / 630 / 1410 是像素级真值，差 1 px 就会让滚动位置漂 |
| 内存 | private / WS **不高于现状** | delegate 不应拿位图缓存换掉控件，又把内存吃回去 |

另外两条不是数字但同样是硬门槛：

- `containerH` 全程一个值、`backTo2` 与 `at2` 可见行相同（ADR-0046/0055 的既有判据）；
- 只读内容（正文截断/省略、缩略图、缺失附件）与今天逐项一致。

### 2.3 三个选项

| 选项 | 做法 | 预期收益 | 风险 / 代价 | 何时选 |
| --- | --- | --- | --- | --- |
| **A 保持现状** | 继续 QWidget 行 + 窗口虚拟化 + 行池 | 0；8~11 ms 维持 | 无新风险；但卡片功能一多，每卡成本继续涨 | 真实数据远小于 20k；或 spike 不达标 |
| **B 只减子控件** | 时间戳/rail/展开行合并进行自绘；附件区按需建；减少 QSS/polish | `build`/`show` 约 **10~25%**，到不了 2× | 低~中；仍保留每行 QWidget 与布局，天花板明显 | spike no-go 后的务实退路 |
| **C model/view** | 本文的 model + delegate + 自绘 view | 理论上可去掉 `build`/`show`/`retire` 的大头，目标 **2~3×** | 高；交互、探针、端到端、无障碍全要迁移 | **只在 spike 达到 2.2 的门槛后** |

`C` 不是"更高级所以要做"：它把"每张卡的控件成本"换成"绘制 + 命中 + overlay 的成本"。
如果绘制本身就要 6~8 ms，或者为了保住交互又给每行加回几个 overlay，收益会被吃光。**先量再承诺**
是这条 ADR 的核心。

### 2.4 不做的后果

- **不会坏数据、不会丢功能**：现状是正确性最稳的一档；不做 model/view 不是技术债，只是接受
  20k 滚动时的 8~11 ms。
- 代价是**体验上限**：在 20k、慢机器、连续滚动/翻页时可能掉帧；每加一种卡片内交互（更多按钮、
  更多附件形态），每张新卡的成本都会再加一笔，而窗口虚拟化只能保证"建得少"，不能保证"建得轻"。
- 真正危险的是**在压力下被迫迁移**：那时交互和探针已经又长了一层，迁移面比现在更大。现在做
  spike 的成本最低，且失败可以只丢一个原型。

建议再补一条"重开门槛"（与 [ADR-0054](0054-读快照量过了不重开ADR-0001.md) 的写法一致）：
真实数据里若常见时间线 ≥ 5k 行，或用户能稳定感知滚动/翻页卡顿，就重开这一条；否则选项 A 或 B 就够。

---

## 3. 关键风险（逐条）

### 3.1 变高行 + 20k：布局会不会又变成 O(N)，把 ADR-0058 的 O(log N) 丢掉

**风险**：今天的 O(log N) 是 `m_rowTops` 前缀和 + `row_window::computeFromTops()` 二分；
`QListView` / `QTableView` 的可变高行布局不是这个模型：

- `QListView` 在 `doItemsLayout()` / 模型 reset / 尺寸变化时，可能为**每个 index** 调
  `sizeHint()` 并重排全部 item；`dataChanged`（展开/收起、丢失指纹变化）也可能触发整表布局；
- `QTableView` 的行高住在 `QHeaderView` 的 section 里；宽度一变，所有行高都变，`resizeRows`
  一类的路径是 O(N)；
- 若为了让外层 `QScrollArea` 知道高度，把 `QListView` 撑到整列高，它会先布局全部 20k 行——
  一次就是几十毫秒，滚动时还会反复发生。

**缓解**：

1. **位置模型不交给 delegate**：`m_rowTops` / `m_rowPlanStableHeight` 继续是唯一位置来源；
   delegate 的 `sizeHint` 只服务"可见行的精确高度"，不参与"第 i 行在哪儿"。
2. **窗口外只算便宜高度**（ADR-0055），窗口内才精确；`ensureRowTops()` 只在计划/宽度/行高
   变化时重建，不在滚动 tick 里重建。
3. 如果采用自绘 view，保留 `computeFromTops()`；如果采用 stock view，必须加计数器证明
   **每次滚动 tick 的 `sizeHint` 调用数 = 可见行数**，而不是 N；reset/宽度变化的 O(N) 只允许
   发生一次，且要 ≤ 20 ms。
4. 展开/收起改变行高时，只更新该行之后的 tops（一次 O(N) 可接受）或用 Fenwick 树做 O(log N)；
   绝不能让它变成"每 tick 重算全表"。

**验收**：20k 与 2k 两种夹具，滚 5 个位置 + 回位；报告 `layoutMicros`、`sizeHintCalls`、
`visitedRows`。若 20k 的每 tick 调用数随 N 增长，直接 no-go。

### 3.2 图片 / 视频 / 语音播放条 / 编辑卡：delegate 里怎么落

不是所有东西都能"画完就算"。按元素分：

| 元素 | delegate 画什么 | 命中测试 | 真实控件 / overlay |
| --- | --- | --- | --- |
| rail / 时间戳 / 正文 / 展开行 | 全部自绘 | 正文的「展开全文」一个矩形 | 无 |
| 图片缩略图 | `QPainter::drawPixmap`；懒解仍走 `ImageThumbnailMemo` | 每项一个矩形（顺序与 `RowHeight` 同一份） | 无；点击开查看器 |
| 视频缩略图 | 帧 / 兜底图标 + 时长角标 | 每项一个矩形 | 无；点击开播放窗；首帧解码可能阻塞，见下 |
| 语音内联播放条 | 静态画按钮图标 + 时间 + 轨道 | 按钮、轨道、整行三个区域 | **正在响 / 正在拖的那一行**用 overlay（或 `indexWidget`）；状态仍在 `VoicePlayback` |
| 其它文件 / 丢失附件行 | 图标 + 文件名 + 大小 / 「文件找不到了」 | 每行一个矩形；右键菜单按行 | 无；菜单/打开/重定位由 view 路由到既有函数 |
| 编辑卡 | **不画** | 整行一个矩形 | **必须真实控件**：`QTextEdit`、按钮、可删缩略图、录音条；用 `setIndexWidget` 或自绘 view 的 overlay，复用现有 `buildEditCardBody()` |

几个要点：

- **缩略图的"懒解"不能退化**：今天收起时藏起来的、滚出视口的图片一张都不解（ADR-0044/0049）；
  delegate 的 paint 只在真正要画时才调 memo 的 `get()`，并且 `ImageStrip` 的尺寸来源仍是
  `sizeOf()`。不要把"为了 paint 方便"改成构建时全解。
- **语音不能把状态搬进 model**：`VoicePlayback` 是窗口级唯一状态源；delegate 只画它报的
  `presentationFor()`。overlay 订阅同一个模型，滚动时重新定位；行离开视口时 overlay 可以隐藏，
  但播放不能停（这是既有验收）。
- **编辑卡只允许一个 overlay**：编辑中的行本来就在 `m_alwaysBuildRows` 里（ADR-0058），
  即使不在窗口也要建。delegate 模式继续保留这条；编辑卡的父级/几何由 view 的 index rect 决定，
  不能让它参与行池复用。
- **视频首帧**：今天第一次绘制时同步抽帧（ADR-0033），delegate 也一样会阻塞在 paint 里。
  必须把首帧解码计入 `paint` p95；如果一帧解码就把 16.7 ms 打穿，需要"占位 + 异步补帧"，
  那是另一个决定，不能假装 model/view 自动解决。

**验收**：每种元素都有"画出来的矩形 = 命中矩形"的断言；缩略图/视频的真实绘制次数、语音的
播放状态、编辑卡的保存/取消路径都要能从探针读到。

### 3.3 右键、点击打开、悬停、展开/收起、拖拽、搜索高亮、无障碍/键盘焦点

先把**今天的事实**说清，避免把不存在的行为写进迁移验收：

- **卡片本体没有"单击打开"**。可点的是：缩略图（查看器/播放窗）、正文「展开全文」、附件
  「展开更多」、语音播放条、附件行（交给系统程序）。model/view 不应凭空新增"点卡片打开"。
- **搜索今天只筛行，没有逐字高亮**。`visibleTimelineRows()` 是内容/附件名子串、大小写不敏感；
  卡片上没有把命中词染色的实现。若产品要逐字高亮，delegate 画 span 确实比 QWidget 容易，
  但那是**新功能**，不要把它算成 model/view 的附带收益；要做就单独立口径（匹配区间与筛选
  必须同源）。
- **普通卡片今天不是拖放目标**。文件拖入只发生在添加面板与行内编辑卡（`AttachmentDropTarget`
  装在那两处）；行没有拖拽调序（规格明确不做）。迁移时 view 的 viewport 不能吞掉拖放事件，
  否则"拖进输入框/编辑卡"会退化；未来要行拖拽，另立 ADR。

逐项风险与做法：

| 交互 | 今天怎么走 | delegate 之后的风险 | 做法 |
| --- | --- | --- | --- |
| 卡片右键（编辑/删除整条） | `HoverCardFrame::customContextMenuRequested` → `showEntryMenu` | 没有子控件，事件落在 view 上；命中错行/错区域 | view 的 `contextMenuEvent` 先二分出行，再按 `RowLayout` 分区域；动作仍按**身份键**查当前行，不按下标（ADR-0013） |
| 缩略图点击打开 | `ImageStrip::setOnClick` → `openEntry` | 命中矩形与绘制矩形漂移；视频/图片路径形状 | `RowLayout` 同时给 paint 和 hit；打开仍走 `attachment_area_view::openEntry`，不复制路径解析 |
| 附件行左键 / 右键 | `AttachmentFileRow` 自己的 `mousePressEvent` / `contextMenuEvent` | 没有控件，系统打开/重定位/复制路径/移除都要重新接 | 命中后调用既有的 `attachment_actions_menu` 与 `attachment_row_chassis`；动作表不复制 |
| 悬停（卡片上浮 2px、阴影加深） | `HoverCardFrame` 的 0.2s 动画 | 每行一个动画对象；或每次 hover 重绘整屏 | view 只记 `hoveredIndex` + 进度；定时器只重绘该行；阴影复用九宫格贴图 |
| 正文/附件展开收起 | `CardText` / `LinkRow` 信号 → `layout_settle::withoutIntermediateFrame` | 高度变化触发整表布局；中间帧闪烁；滚动位置跳 | 命中展开矩形 → 改窗口上的展开态 → 只更新该行高度与后续 tops → 保住锚点；仍用"冻重绘 + 当场算完"那条口径 |
| 拖入文件 | 添加面板 / 编辑卡接住；普通卡片不接 | view 吞事件；或误把卡片变成 drop target | 普通卡片保持不接；view 的 viewport 不 accept 这些 drag；编辑卡 overlay 继续装 `AttachmentDropTarget` |
| 搜索高亮 | **今天没有** | 误以为迁移会自带 | 不做；要做另立 ADR，delegate 画 span，匹配区间复用 `visibleTimelineRows` 的口径 |
| 键盘焦点 / 无障碍 | 卡片本体不可聚焦；语音的 `QPushButton` / `SeekSlider` 可聚焦；附件行本身不可聚焦 | 纯绘制后，读屏只看到一个自定义 view，子元素的无障碍名/动作消失；语音按钮失去 tab 焦点 | 语音保留 overlay；附件行/卡片至少提供 `QAccessibleInterface`（名称、角色、动作）或"聚焦行 overlay"；**这是 enable by default 前的硬门槛，不能用"以后再说"带过** |

关于无障碍再强调一句：今天并不是"很完善"，但**语音按钮和进度条是真的可 tab 到的**。delegate
把它们画成像素之后，如果只保留鼠标命中，就是明确的退化。spike 阶段可以先不碰，但 phase 3/4
的 go 判据里必须有"键盘能完成播放/暂停/拖动、读屏能读出这一行是什么"。

### 3.4 行高精确值、下空档吸收、滚动位置稳定

这是最容易"看起来对了、实际上差 1px"的一类。今天的不变式是：

```
m_rowTops[i]                 = 前面所有行的便宜高度 + 行距（前缀和）
m_rowPlanStableHeight        = 整列的稳定总高（便宜估计，一次算好）
topSpacer                    = m_rowTops[first]
bottomSpacer                 = stableHeight - topSpacer
                               - Σ(可见行实际高度 + 行距)
containerH                   = 全程一个值
```

可见行实际比便宜估计高/矮的差额**由下空档吸收**，所以滚动范围不缩、容器高度不跳
（ADR-0055）。delegate 模式必须原样复刻，不能改成"让 delegate 的 sizeHint 决定总高"：

1. **位置只读 `m_rowTops`**；delegate 的 `sizeHint` 只给可见行精确高度。否则某一行精确化会
   让它后面的行整体挪位，滚回同一位置就看不到同一组行——这正是 ADR-0055 当初把"位置"和
   "精确值"拆开的原因。
2. **一份几何，三处共用**：`RowHeight` 的常量 + 新的 `RowLayout`（正文、缩略图、附件行、
   展开行的矩形）同时喂给 `paint()`、命中测试、`sizeHint()`。`RowHeight` 不能退化成"只给
   探针的算术"；delegate 也不能在 paint 里另算一套。
3. **展开/收起**：就地展开/收起时今天不重建计划，位置仍按计划建立时那份便宜估计；delegate 如果"顺手"
   把 tops 全量重算，会改变用户滚到的位置。要按现状量过再决定；若要让展开后的行参与位置模型，
   那是行为变更，需要单独论证（并补 `backTo2` 判据）。
4. **宽度 / 字体 / DPI / 主题变化**：所有行高都可能变；这是一次 O(N) 重算（今天也是），
   但要保证**只在变化时发生一次**，并保住锚点（见下）。缓存键必须含宽度、字体、DPI、
   展开态、附件几何指纹——少一项就是静默错位。
5. **滚动锚点**：delegate 自己管滚动时，不要依赖 `QListView` 的自动 scroll-to；建议显式记
   "第一个完整可见行的下标 + 它顶部的偏移"，高度变化后用 `m_rowTops` 重新算回同一个锚点。
   验收：`backTo2` 与 `at2` 可见行相同；展开/收起后锚点漂移 ≤ 2px；`containerH` 不变。

**验收**：`--card-attachments-probe` 的四组真值（93 / 221 / 630 / 1410）与 delegate 的
`RowLayout` 逐项对比，误差 > 1px 即 no-go；`containerH` 全程一个值；滚回同一位置同一组行。

### 3.5 与 RowHost / RowHeight / 探针 / 端到端脚本的迁移面

**RowHost**

- 时间线不再用 `RowHost` 管行池；但 `GoalsPage`、`ReportWindow` 仍在用，`RowHostTest`
  一条都不能删。`RowHost` 不是时间线专用的：它是几个宿主共用的机制（ADR-0011），
  时间线只是其中一个调用方。
- 编辑卡/语音 overlay 不需要行池；用 `QPointer` / view 自己管理生命周期即可。
- 迁移期间保留旧路径：`TimelineWindow` 有一个 `viewMode = widget | delegate` 的开关，
  phase 4 之前默认仍是 widget；开关只能整视图切换，**不允许同一屏一半 widget 一半 delegate**。

**RowHeight**

- 它仍然是行高常量的唯一出处；delegate 的 `RowLayout` 必须建立在它之上。
- 新增 `RowLayout` 的纯函数测试：同一组输入（正文、宽度、缩略图尺寸、附件行数、展开态）下，
  paint 用的矩形、命中用的矩形、`sizeHint` 用的高度三者一致；与 `RowHeightTest` 的
  93/221/630/1410 对齐。
- `RowHeight` 的常量是从 `--card-attachments-probe` 的**控件几何清单**量出来的；delegate
  之后这份清单要改成"画出来的矩形清单"，探针仍是真值的锚。**不能因为控件没了就把这份真值丢了。**

**探针**

`--timeline-window-probe` 现有字段里，`built` / `pooled` / `claimMicros` / `buildMicros` /
`retireMicros` / `showMicros` 都绑定在 RowHost + QWidget 上。delegate 模式需要新增/改造：

| 字段 | delegate 模式的含义 |
| --- | --- |
| `mode=delegate` | 这一轮走的是哪条路径（脚本据此分支，不猜） |
| `built` / `pooled` | 行控件恒为 0；`overlayCount` 另报（编辑卡 / 语音条） |
| `paintMicros` / `paintRows` | 一次 paint 画了几行、花了多久 |
| `layoutMicros` / `sizeHintCalls` | 这一轮布局/取高调用了几次、是不是 O(可见行) |
| `frameMicros` | 从 `setValue()` 到第一帧 paint 的端到端时间（不能只看 rowUpdate） |
| `geometryHash` / `rowRects` | 可见行/缩略图/展开行的矩形，供脚本对真值 |
| `hitTestMicros` | 命中测试成本（右键/点击路径） |

`--probe-list` 与 `ProbeCatalogTest` 要同步；新 flag 不能只存在于文档里。

**端到端脚本（会直接碰控件树的那些）**

| 脚本 | 现在依赖什么 | delegate 模式的迁移 |
| --- | --- | --- |
| `test-timeline-window.py` | `built` / `pooled` / `containerH` / 上下空档 / 可见键 | 保留 `containerH`/可见键；`built/pooled` 改断言 `built=0`、`overlayCount` 有界 |
| `test-card-attachments.py` | `EntryImageThumb` 等子控件的几何清单 | 改读 `rowRects` / `geometryHash`；四组真值一个不能少 |
| `test-card-text.py` / `test-card-toggle.py` | `CardText` 的 `shownText` / `naturalLines` / 点击 / 绘制帧数 | delegate 探针报"画出来的文本/行数/展开矩形"；点击走同一命中回调 |
| `test-image-thumb-lazy.py` | `imageSources`、收起时解码数 | 保留 memo 计数；paint 只对真正画到的项调 `get()` |
| `test-video-attachments.py` | `VideoThumb` 几何、`frame=1`、绘制次数 | delegate 报视频矩形/帧/绘制次数；首帧解码计入 paint |
| `test-file-attachments.py` | `AttachmentFileRow` 的图标/文件名/大小/绘制次数/动作 | delegate 报绘制文本 + 命中动作；动作表仍是 `attachment_actions_menu` |
| `test-missing-attachments.py` | 「文件找不到了」标签、重新定位动作 | delegate 报同一句文本与命中区域；写盘仍走原函数 |
| `test-voice-player.py` | `VoicePlayerRow` 的按钮/滑块/状态 | overlay 保留这一类控件；报告读同一个 `VoicePlayback` |
| `test-drag-attachments.py` | 拖到输入框 / 编辑卡 | 普通卡片不接；编辑卡 overlay 继续接；view 不吞事件 |
| `test-timeline-order/filter/search/reload` | 可见行的键/顺序 | view 必须提供同一个"可见键"报告；筛排仍是纯函数 |
| `test-timeline-mem.py` / `test-timeline-single-window.py` | widgets 数、private/WS | delegate 后 widgets 应下降；断言改成"delegate 不高于 widget 档" |
| `bench-timeline-scroll.py` | `rowUpdateMicros` / build/show/retire | 增加 `paintMicros`/`layoutMicros`/`sizeHintCalls`/`frameMicros`，仍打印旧字段（delegate 档为 0） |

**结论**：迁移面最大的不是绘制代码，而是**探针/端到端把控件树当成了 API**。必须先把
"delegate 的几何与命中"做成可读的探针面，再动测试；只改断言、不补新面，等于把真值锚丢了。

---

## 4. 建议的决策形态：先做只读静态行 spike

### 4.1 决策

**不直接全面迁移，也不现在删任何东西。先做一个"只读静态行"的 model/view spike，用同一把
20k 尺子量 delegate 的 paint/layout；达到下面的 go 判据才进入分阶段迁移，否则回到选项 B
（只减子控件），并把数据留在 内部性能记录。**

这是"可逆的决策"：spike 失败只丢一个原型；全面迁移失败会同时动到交互、探针和测试。

### 4.2 spike 的范围

- **只读静态行**：时间戳、rail、正文（收起 4 行 + 省略号，不做展开）、最多 N 张图片缩略图
  （真实图片，走 `ImageThumbnailMemo`）、一个「展开更多」占位；不接点击、右键、悬停动画、
  语音、视频解码、编辑卡。
- **数据**：用现有 20k 夹具（`bench-timeline-scroll.py` 的 `goals.json` 生成方式），
  同一份 `visibleTimelineRows()` 结果；不新造数据形状。
- **位置**：自绘 view 复用 `m_rowTops` / `computeFromTops()` / 上下空档 / 稳定总高；
  delegate 只画可见行。
- **代码边界**：独立分支或 `#ifdef` 原型，不接生产默认；不删 `RowHost`、`RowHeight`、
  旧探针；不改 `goals.json` / 写路径。
- **对照**：同一台机器、同一 release 配置，先跑一遍现状（A），再跑 spike（C）；各 5 次，
  报中位数 / p95，不报单次最好值。

### 4.3 go / no-go 判据

| # | 判据 | go | no-go |
| --- | --- | --- | --- |
| 1 | 20k 跳 1/4 的 `rowUpdate` | 中位数 ≤ 4.0 ms，p95 ≤ 6.0 ms | 中位数 > 6.5 ms，或改善 < 30%；4.0~6.5 ms 之间只允许再优化一轮，不得进入迁移 |
| 2 | 一屏 delegate `paint` | p95 ≤ 6.0 ms；`rowUpdate + paint` p95 ≤ 12 ms | paint p95 > 6.0 ms，或单帧 > 16.7 ms |
| 3 | 布局复杂度 | 每 tick `sizeHint`/布局调用 = O(可见行)；20k 与 2k 同量级；整表 reset ≤ 20 ms | 每 tick 随 N 增长，或 reset > 20 ms |
| 4 | 几何 | `containerH` 恒定；93/221/630/1410 ≤ 1 px；`backTo2` 同可见行；锚点漂移 ≤ 2 px | 任一 > 1 px / 可见行集合变了 |
| 5 | 内存 | private/WS 不高于现状；行 QWidget = 0；overlay 有界 | 内存更高，或缓存把收益吃回去 |
| 6 | 只读正确性 | 正文截断/省略、缩略图、缺失行与今天一致 | 任一项不一致 |

**任何一项硬失败 = no-go**，不要用"后面再优化"绕过第 1/3/4 条——那三条是这次迁移的立足点。

### 4.4 no-go 之后

- 走选项 B：合并时间戳/rail/展开行的绘制、减少附件区容器、按需建附件 chrome；预期
  10~25%，不承诺 2×。
- 把 spike 的数写进 内部性能记录，并保留"重开门槛"：真实数据 ≥ 5k 行、
  或用户能稳定感知卡顿、或卡片子控件数再明显增长时，重开。
- 不因为 no-go 就删掉 `RowHeight` / `RowWindow` 的既有测试；它们是现状的正确性锚。

---

## 5. 如果 go：分阶段迁移

原则：**每一阶段都能整视图回退；任何时候不允许"一半 widget 行、一半 delegate 行"混在同一屏**
（编辑卡/语音 overlay 是例外，它们不是"行"）。每阶段结束都跑同一把 20k 尺子；性能比上一阶段
回退超过 20% 就停。

| 阶段 | 范围 | 验收 | 回退点 |
| --- | --- | --- | --- |
| **0 spike** | 只读静态行，独立原型 | 第 4.3 的 6 条；报告写进 内部性能记录 | 删原型；生产零改动 |
| **1 只读卡片** | 时间戳/rail/正文/缩略图/展开更多（只画）；默认仍 widget | 20k 指标达标；几何真值 ≤1px；`test-timeline-window.py` 的容器/可见行判据；只读内容逐项一致 | `viewMode=widget`；旧 `buildEntryRow` 保留 |
| **2 点击 / 右键 / 悬停 / 展开** | 卡片右键（编辑/删除）、缩略图打开、正文/附件展开、hover 动画 | `test-card-text` / `test-card-toggle` / `test-timeline-order` / `test-timeline-filter-long` / `test-timeline-search`；`--card-attachments-probe` 几何对真值；右键动作按身份键 | 同上；整视图开关 |
| **3 附件行 / 语音 / 视频** | 其它文件/丢失附件行、打开/定位/复制/移除/重定位、语音 overlay、视频懒抽帧 | `test-file-attachments` / `test-missing-attachments` / `test-voice-player` / `test-video-attachments` / `test-image-thumb-lazy`；首次视频帧计入 paint；键盘/读屏能完成语音操作 | 同上；语音仍可退回 widget 行 |
| **4 编辑卡** | `setIndexWidget`/overlay 承载 `buildEditCardBody`；光标、输入法、粘贴/拖入、保存/取消、焦点恢复 | `--debug-timeline-edit-probe` 全档、`test-drag-attachments`、`test-quick-attachments`、`test-card-attachments`、`ctest --preset win-release` 全绿；编辑卡高度与 delegate `sizeHint` 对齐 | 整视图开关；旧路径保留一个 release |

补充约束：

- **阶段 1 不能发布**：只读卡片会丢交互，它只是性能/几何的验证档；默认仍是 widget。
- **阶段 2 结束也不默认开启**：附件行还是 widget 或未迁移时，不能给用户一个"半成品"。
- **阶段 4 完成后**才把 delegate 设为默认；旧 widget 路径至少留一个 release，且 CI 同时跑
  两套（至少跑几何/窗口/编辑/语音的关键脚本）。删旧路径是另一个决定，不在本 ADR 里。
- **探针先行**：每阶段开始前先把该阶段的 `rowRects` / 命中 / 绘制次数探针补上，再改实现；
  否则测试只能看到"没有崩"，看不到"画错了"。

---

## 6. 编号、文件与格式

- 编号：**0063**（0055/0058/0062 之后的下一步；不占用已有编号）。
- 文件名：`docs/adr/0063-时间线视图先做只读-model-view-spike.md`
  （中文标题 + ASCII 的 `model-view`，避免斜杠进路径；与既有 ADR 的"编号-动作"命名一致）。
- 标题：`# 0063 — 时间线视图先做只读 model/view spike，达标才迁移`
- 格式：沿用本仓 ADR 的写法——开头一段引用/背景，`##` 分节，关键数字用表格，代码/字段用
  反引号；引用同目录 ADR 用相对链接（如 `[ADR-0058](0058-滚动用前缀和找窗口.md)`），
  内部性能记录 用行内代码路径。
- 引用：ADR-0055 / 0058 / 0062（本文的直接前提）、ADR-0046 / 0053（窗口与池子）、
  ADR-0013（身份键与重建次序）、ADR-0041 / 0042（附件行与附件区组装）、
  ADR-0036（语音播放状态唯一）、ADR-0037 / 0039（编辑卡与写会话）；P1-7 数据见
  内部性能记录。
- 本文不写实现代码、不改生产路径、不提交 `git commit`；spike 的实测数字回填到
  内部性能记录 的后续条目，再决定是否把 ADR 的状态改为"已实施"。

---

## 后果（明确接受）

- **本轮不产生任何行为变化**：默认仍是 QWidget 行 + RowHost + 窗口虚拟化；20k 仍是 8~11 ms。
- **spike 可能失败**：失败不是浪费——它会把"model/view 到底能不能省下 build/show"从猜测变成
  数字；失败后走选项 B，不再反复做"批处理/冻结重绘"这类不改单卡成本的小改。
- **如果 go，迁移面很大**：交互、探针、端到端、无障碍都要迁；旧路径要留一个 release，
  测试要双跑。这是为了不在"半迁移"状态里同时维护两套行模型。
- **明确不接受的做法**：
  - 为了性能把编辑卡做成纯绘制（光标/输入法/拖放会坏）；
  - 把语音播放状态搬进 model（会出现第二个"谁在响"）；
  - 让 delegate 的 `sizeHint` 决定位置（会丢掉 ADR-0055/0058 的位置模型）；
  - 在普通卡片上偷偷新增"点击打开"或"拖放"（那是行为变更，不是渲染迁移）；
  - 用 stock `QListView` 撑满 20k 行内容高度（O(N) 布局，直接违背 ADR-0058）。
