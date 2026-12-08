// 时间线窗的**探针面**（实现）：定义从 `TimelineWindow.cpp` 里整册搬来，
// 只做了一层"成员/方法都要经 `m_window.`"的改写（见 `probes/TimelineProbes.h` 的文件头）。
#include "probes/TimelineProbes.h"

#include "controls/CalendarDatePicker.h"
#include "controls/CardText.h"
#include "controls/ImageStrip.h"
#include "controls/LinkRow.h"
#include "controls/MenuPanel.h"
#include "controls/VoiceRecordBar.h"
#include "probes/ProbeReport.h"
#include "probes/ProcessMemory.h"
#include "windows/AttachmentFileRow.h"
#include "windows/AttachmentPipeline.h"
#include "windows/VoicePlayerRow.h"
#include "windows/video_thumbs.h" // 验收：生产路径的进程内 Qt 解码数（qtDecodes）

#include <QApplication>
#include <QAudioDevice>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextStream>
#include <QThread>
#include <QTime>
#include <QTimer>

#include <algorithm>

namespace jiwei
{
namespace probes
{
namespace
{

// 五档筛选按钮的数量（与窗口那份同一个出处：`kFilterKindCount`）。
constexpr int kFilterButtonCount = kFilterKindCount;

/// 列表里**含有某个子控件的可见行**（按布局顺序）。
///
/// 视频与其它文件两条 dump 探针都用它："这一行有没有那种附件"的判据是子控件在不在，
/// 而屏幕外的行**一次都没画过**——所以调用方拿到之后要逐行 `grab()` 再报 `painted`
/// （票 05 的教训：不 grab 的话 `painted=0` 是假阴性）。
QVector<QWidget *> visibleRowsHaving(QLayout *listLayout, const QString &childObjectName)
{
    QVector<QWidget *> rows;
    if (listLayout == nullptr) {
        return rows;
    }
    for (int i = 0; i < listLayout->count(); ++i) {
        QWidget *rowWidget =
            listLayout->itemAt(i) != nullptr ? listLayout->itemAt(i)->widget() : nullptr;
        if (rowWidget == nullptr || rowWidget->isHidden()) {
            continue;
        }
        if (!rowWidget->findChildren<QWidget *>(childObjectName).isEmpty()) {
            rows.append(rowWidget);
        }
    }
    return rows;
}

/// 逐行 `grab()` 一遍并把快照另存成 `<report>.row<i>.png`（返回值与服务端报告里的行一一对应）。
QStringList grabRowSnapshots(const QVector<QWidget *> &rows, const QString &report, QPixmap *first)
{
    QStringList lines;
    for (int i = 0; i < rows.size(); ++i) {
        QElapsedTimer timer;
        timer.start();
        const QPixmap snapshot = rows.at(i)->grab();
        const qint64 grabMicros = timer.nsecsElapsed() / 1000;
        if (first != nullptr && i == 0) {
            *first = snapshot;
        }
        // 每一张卡片都留一张：肉眼要能核对"画的是帧还是图标""名字省略之后长什么样"
        const QString rowPng = QStringLiteral("%1.row%2.png").arg(report).arg(i);
        lines << QStringLiteral("rowShot=%1 saved=%2 size=%3x%4 grabMicros=%5")
                     .arg(rowPng)
                     .arg(snapshot.save(rowPng) ? 1 : 0)
                     .arg(snapshot.width())
                     .arg(snapshot.height())
                     .arg(grabMicros);
    }
    return lines;
}

} // namespace

TimelineProbes::TimelineProbes(TimelineWindow &window)
    : m_window(window)
{
    m_window.m_probes = this;
    // 窗重绘计数（原来住在 `TimelineWindow::paintEvent` 里）：装在窗口上数 `QEvent::Paint`。
    m_window.installEventFilter(this);
    // 视口重绘计数（原来住在 `TimelineWindow::eventFilter` 里）：装上并起一份属性基线。
    if (QWidget *viewport = m_window.m_scroll != nullptr ? m_window.m_scroll->viewport() : nullptr)
    {
        viewport->setProperty("jiweiViewportPaints", 0);
        viewport->installEventFilter(this);
    }
    // 已经建好的行补挂一遍（探针可能在窗口建完之后才到）：此后新行由 `noteRowBuilt` 挂。
    if (m_window.m_listLayout != nullptr)
    {
        for (int i = 0; i < m_window.m_listLayout->count(); ++i)
        {
            if (QLayoutItem *item = m_window.m_listLayout->itemAt(i))
            {
                if (QWidget *row = item->widget())
                {
                    attachRow(row);
                }
            }
        }
    }
}

TimelineProbes::~TimelineProbes()
{
    if (m_window.m_probes == this)
    {
        m_window.m_probes = nullptr;
    }
}

/// 罗盘：进程里每个窗口一个（探针流程会挂定时器、把 `this` 当连接上下文，
/// 对象必须活过函数返回；探针进程做完就退，故意不回收——与流程里那些 `new QStringList`
/// 同一条做法）。
TimelineProbes &forWindow(TimelineWindow &window)
{
    static QHash<TimelineWindow *, TimelineProbes *> instances;
    auto found = instances.find(&window);
    if (found == instances.end())
    {
        found = instances.insert(&window, new TimelineProbes(window));
    }
    return **found;
}

void TimelineProbes::attachRow(QWidget *row)
{
    row->setProperty("jiweiRowPaints", 0);
    row->installEventFilter(this);
    ensureRowFacts(row);
}

void TimelineProbes::ensureRowFacts(QWidget *row)
{
    // 架构审查候选 06：图片路径表 / 分类 / 整段正文这三样只有探针读，生产里不再挂
    // （`buildEntryRow()` 里只在 `m_probes != nullptr` 时写）。探针可能在窗口已经建过行
    // 之后才到，所以这里按控件上的行下标找回计划里的那一条，把同一份数据补挂上去——
    // 数据仍只有 `RowPlan` 那一份，属性只是探针的读面。
    if (row == nullptr || row->property("jiweiRowContent").isValid())
    {
        return;
    }
    const int rowIndex = row->property("jiweiRowIndex").toInt();
    const int planIndex = m_window.planIndexForRow(rowIndex);
    if (planIndex < 0 || planIndex >= m_window.m_rowPlan.size())
    {
        return;
    }
    const TimelineWindow::RowPlan &plan = m_window.m_rowPlan.at(planIndex);
    const TimelineRow &source = m_window.rowOf(plan);
    row->setProperty("jiweiRowImages", imagePathsOf(source.attachments));
    row->setProperty("jiweiRowType", source.type);
    row->setProperty("jiweiRowContent", source.content);
    // 生产里普通行不再挂身份键（候选 06）；探针的每一行都要能读，所以这里补齐。
    if (!row->property("jiweiRowKey").isValid())
    {
        row->setProperty("jiweiRowKey", plan.key);
    }
}

// ---- 生产代码的探针仪表挂载点（窗口里只调这几行，见 TimelineWindow.cpp）----

void TimelineProbes::noteWatcherReload() { ++m_watcherReloads; }
void TimelineProbes::noteReload() { ++m_reloadCount; }
void TimelineProbes::noteLoadRows() { ++m_loadRowsCount; }

void TimelineProbes::noteRebuildReentry() { ++m_rebuildReentries; }

void TimelineProbes::noteRebuildBegin()
{
    ++m_rebuildCount;
    m_minLayoutCount = INT_MAX;
}

void TimelineProbes::noteRowsToMount(const QVector<QWidget *> &rows)
{
    m_probeRowWidgets = rows;
    // 池里复用的行可能是在探针挂上之前建的：这一轮真正要上屏，顺手把只有探针读的那三样
    // 补齐（新建的行在 `buildEntryRow()` 里已经挂过，这里是一次幂等判断）。
    for (QWidget *row : rows)
    {
        ensureRowFacts(row);
    }
}

void TimelineProbes::noteLayoutSample(int visibleRows, int contentHeight)
{
    m_minLayoutCount = std::min(m_minLayoutCount, visibleRows);
    if (contentHeight >= 0)
    {
        m_minContentHeight = std::min(m_minContentHeight, contentHeight);
    }
}

void TimelineProbes::noteRowBuilt(QWidget *rowWidget)
{
    // 这一轮新建了几行（>0 = 没有复用）；顺手把重绘计数器装上（>0 的那些行才数得到）。
    ++m_buildRowCount;
    attachRow(rowWidget);
}

bool TimelineProbes::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Paint)
    {
        if (watched == &m_window)
        {
            ++m_renderCount; // 顶层窗自己的重绘（原来住在窗口的 paintEvent 里）
        }
        QVariant count = watched->property("jiweiRowPaints");
        if (count.isValid())
        {
            watched->setProperty("jiweiRowPaints", count.toInt() + 1);
        }
        count = watched->property("jiweiViewportPaints");
        if (count.isValid())
        {
            watched->setProperty("jiweiViewportPaints", count.toInt() + 1);
            ++m_viewportPaints;
            // 每次视口重绘在"切换之后"的时间轴上的位置（微秒）——一次切换里两次重绘的
            // 间隔因此看得出来。
            if (m_probeClock.isValid())
            {
                m_viewportPaintTimes.append(m_probeClock.nsecsElapsed() / 1000);
            }
        }
        // 卡片正文自己画了几次（`--card-toggle-paints` 装）：点一下「展开全文」若画了两次，
        // 中间那次就是"多出来的那几行挤在收起时那个矮盒子里"。
        count = watched->property("jiweiCardTextPaints");
        if (count.isValid())
        {
            watched->setProperty("jiweiCardTextPaints", count.toInt() + 1);
            if (auto *painted = qobject_cast<QWidget *>(watched))
            {
                QStringList trace = watched->property("jiweiCardTextPaintTrace").toStringList();
                trace << QStringLiteral("%1@%2us:updates%3")
                             .arg(painted->height())
                             .arg(m_probeClock.isValid() ? m_probeClock.nsecsElapsed() / 1000 : -1)
                             .arg(painted->updatesEnabled() ? 1 : 0);
                watched->setProperty("jiweiCardTextPaintTrace", trace);
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

// ===== debugPerfProbe =====
void TimelineProbes::debugPerfProbe(const QString &file)
{
    // 量"刷新一次列表"的成本。**先拆成三段**：取数、计划、摆窗口/建控件。
    //
    // 为什么还要再拆：行窗口（ADR-0046）落地后，`widgetsMicrosPerRound` 从第二轮起
    // `builtRows=0`，但它仍然随行数线性增长——那笔钱不在建控件，而在 `buildRows()` 的计划
    // （筛/排、身份键、附件尺寸）与 `updateRowWindow()` 的估高（每行两次 `QTextLayout`）。
    // 不拆开就会继续把"计划"记成"控件"。
    constexpr int kRounds = 5;
    QElapsedTimer timer;
    qint64 dataTotal = 0;
    qint64 widgetsTotal = 0;
    qint64 planTotal = 0;
    qint64 filterSortTotal = 0;
    qint64 keyTotal = 0;
    qint64 attachmentTotal = 0;
    qint64 planDigestTotal = 0;
    qint64 planIndexTotal = 0;
    qint64 estimateTotal = 0;
    qint64 cheapEstimateTotal = 0;
    int cheapHeightCacheHitsTotal = 0;
    qint64 windowTotal = 0;
    qint64 rowWindowTotal = 0;
    qint64 claimTotal = 0;
    qint64 retireTotal = 0;
    qint64 staleTotal = 0;
    qint64 buildTotal = 0;
    qint64 showTotal = 0;
    qint64 mountTotal = 0;
    qint64 previewTotal = 0;
    qint64 loadGoalsTotal = 0;
    qint64 timelineQueryTotal = 0;
    qint64 timelineRowsTotal = 0;
    qint64 qtRowsTotal = 0;
    int keyComputesTotal = 0;
    qint64 rowForKeyKeyComputesTotal = 0;
    int rowForKeyFallbacksTotal = 0;
    int rows = 0;

    for (int i = 0; i < kRounds; ++i) {
        // 取数也拆四段：这一轮先让 PerfTimer 生效，loadRows() 自己填。
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        timer.start();
        rows = m_window.loadRows();
        dataTotal += timer.nsecsElapsed();
        loadGoalsTotal += m_window.m_perf.loadGoalsNs;
        timelineQueryTotal += m_window.m_perf.timelineQueryNs;
        timelineRowsTotal += m_window.m_perf.timelineRowsNs;
        qtRowsTotal += m_window.m_perf.qtRowsNs;

        // 每一轮从零开始累加：报告要的是"一轮"的均值，不是五轮之和。
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        m_window.m_cheapHeightCacheHits = 0;
        timer.start();
        m_window.rebuildList();
        widgetsTotal += timer.nsecsElapsed();
        planTotal += m_window.m_perf.planNs;
        filterSortTotal += m_window.m_perf.filterSortNs;
        keyTotal += m_window.m_perf.keyNs;
        keyComputesTotal += m_window.m_perf.keyComputes;
        attachmentTotal += m_window.m_perf.attachmentNs;
        planDigestTotal += m_window.m_perf.planDigestNs;
        planIndexTotal += m_window.m_perf.planIndexNs;
        estimateTotal += m_window.m_perf.estimateNs;
        cheapEstimateTotal += m_window.m_perf.cheapEstimateNs;
        cheapHeightCacheHitsTotal += m_window.m_cheapHeightCacheHits;
        windowTotal += m_window.m_perf.windowNs;
        rowWindowTotal += m_window.m_perf.rowWindowNs;
        claimTotal += m_window.m_perf.claimNs;
        retireTotal += m_window.m_perf.retireNs;
        staleTotal += m_window.m_perf.staleNs;
        buildTotal += m_window.m_perf.buildNs;
        showTotal += m_window.m_perf.showNs;
        mountTotal += m_window.m_perf.mountNs;
        previewTotal += m_window.m_perf.previewNs;

        // 架构审查候选 05：合成一次**右键的定位**（`rowForKey(storedKey)`），数它为这一行
        // 重算了几把身份键。索引命中应当恒为 0；回退扫描时是 O(行数)——这个字段就是判据。
        // 放在重建之后、单独清零：重建过程里 `layoutHoldsEditCard()` 也会查一次，不算进这里。
        m_window.m_rowForKeyKeyComputes = 0;
        m_window.m_rowForKeyFallbacks = 0;
        // 只挑**这一轮真算过键**的行（可见行 / 编辑行）；窗口外的行这一轮本来就没有键，
        // 拿它去查会走回退扫描，量的就不是"右键一次"了。
        for (const TimelineWindow::RowPlan &plan : std::as_const(m_window.m_rowPlan)) {
            if (plan.keysReady) {
                m_window.rowForKey(plan.storedKey);
                break;
            }
        }
        rowForKeyKeyComputesTotal += m_window.m_rowForKeyKeyComputes;
        rowForKeyFallbacksTotal += m_window.m_rowForKeyFallbacks;
    }
    // 额外一拍：**不取数**，紧接上一轮再重建一次——搜索、切筛选、改排序走的正是这条。
    // 行内容没变时便宜估高的摘要应命中（`cachedDigestMicros=0`），计划也不再复制整行。
    qint64 cachedRebuildNs = 0;
    qint64 cachedPlanNs = 0;
    qint64 cachedDigestNs = 0;
    {
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        timer.start();
        m_window.rebuildList();
        cachedRebuildNs = timer.nsecsElapsed();
        cachedPlanNs = m_window.m_perf.planNs;
        cachedDigestNs = m_window.m_perf.planDigestNs;
    }
    m_window.m_perf.active = false;

    // ---- 候选 11：**展开一张卡之后**再走一轮搜索/重建 ----
    //
    // 改前：`ensureRowTops()` 只要看到任一展开态非空，就为整份计划（20k 行）各造一把
    // `timelineRowKey`（正文 + 附件路径），只为查"这一行展开没有"。改后展开集合是
    // `QSet<quint64>`（键 = `plan.cheapDigest`），这一轮应当只给窗口里的行算键。
    //
    // 搜索词优先取 `--timeline-search-text`（夹具可让所有行都含同一个词，于是计划仍是
    // 20k 行）；没给就从第一条非空正文里切一小段，至少保证展开的那一行还在结果里。
    int expandedSearchKeyComputes = -1;
    qint64 expandedSearchKeyNs = -1;
    qint64 expandedSearchPlanNs = -1;
    qint64 expandedSearchRebuildNs = -1;
    int expandedSearchSetHits = -1;
    int expandedSearchPlannedRows = -1;
    int expandedSearchBuiltRows = -1;
    int expandedSearchCardExpanded = -1;
    QString expandedSearchText;
    bool expandedSearchApplied = false;
    {
        // 前面那 5 轮沿用原来的口径（窗口没上屏时量计划；小列表照旧全建）。这一拍要真的
        // 展开一张卡，所以先上屏并让布局落定——否则窗口外一行都没建，找不到「展开全文」。
        m_window.show();
        // 等布局落定（showEvent 里的 resize 与滚动区几何不是同步生效的）。
        {
            QEventLoop loop;
            QTimer::singleShot(1000, &loop, &QEventLoop::quit);
            loop.exec();
        }
        // 上屏后按真实视口再摆一次窗口（构造期视口还是 0，窗口外的行没建）。
        m_window.rebuildList();
        QApplication::processEvents();
        const QList<CardText *> texts =
            m_window.m_listContainer->findChildren<CardText *>(QStringLiteral("jiweiCardContent"));
        CardText *text = nullptr;
        for (CardText *candidate : texts) {
            if (candidate->hasToggle()) {
                text = candidate;
                break;
            }
        }
        if (text != nullptr) {
            if (!text->isExpanded()) {
                text->debugClickToggle(); // 与用户点击同一条路
            }
            const QStringList cliArgs = QCoreApplication::arguments();
            const int searchArg = int(cliArgs.indexOf(QStringLiteral("--timeline-search-text")));
            if (searchArg >= 0 && searchArg + 1 < cliArgs.size()) {
                expandedSearchText = cliArgs.at(searchArg + 1);
            }
            if (expandedSearchText.isEmpty()) {
                for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
                    if (!row.content.isEmpty()) {
                        expandedSearchText = row.content.left(8);
                        break;
                    }
                }
            }
            if (!expandedSearchText.isEmpty()) {
                expandedSearchApplied = true;
                m_window.m_search = expandedSearchText;
                m_window.m_perf = TimelineWindow::PerfPhases{};
                m_window.m_perf.active = true;
                timer.start();
                m_window.rebuildList();
                expandedSearchRebuildNs = timer.nsecsElapsed();
                expandedSearchKeyNs = m_window.m_perf.keyNs;
                expandedSearchPlanNs = m_window.m_perf.planNs;
                expandedSearchKeyComputes = m_window.m_perf.keyComputes;
                expandedSearchSetHits = m_window.m_perf.expandedSetHits;
                expandedSearchPlannedRows = m_window.m_lastPlannedRowCount;
                expandedSearchBuiltRows = m_window.m_lastBuiltRowCount;
                const QList<CardText *> after = m_window.m_listContainer->findChildren<CardText *>(
                    QStringLiteral("jiweiCardContent"));
                expandedSearchCardExpanded = 0;
                for (CardText *candidate : after) {
                    if (candidate->isExpanded()) {
                        expandedSearchCardExpanded = 1;
                        break;
                    }
                }
                m_window.m_perf.active = false;
            }
        }
    }

    const auto perRound = [kRounds](qint64 total) {
        return double(total) / kRounds / 1000.0;
    };
    QStringList lines;
    lines << QStringLiteral("rows=%1 rounds=%2").arg(rows).arg(kRounds);
    // **只建屏幕上的行**（架构审查候选 2）：计划几行、真建几行。长列表上后者应当远小于前者
    // （而 `widgetsMicrosPerRound` 量不到这件事——它从第二轮起就只剩行复用了）。
    lines << QStringLiteral("plannedRows=%1 builtRows=%2")
                 .arg(m_window.m_lastPlannedRowCount)
                 .arg(m_window.m_lastBuiltRowCount);
    lines << QStringLiteral("loadMicrosPerRound=%1").arg(perRound(dataTotal), 0, 'f', 1);
    // 取数的四段：goals 解析 / 借用视图查询 / FFI 行批次 / Qt 值转换。
    lines << QStringLiteral("loadGoalsMicrosPerRound=%1")
                 .arg(perRound(loadGoalsTotal), 0, 'f', 1);
    lines << QStringLiteral("timelineQueryMicrosPerRound=%1")
                 .arg(perRound(timelineQueryTotal), 0, 'f', 1);
    lines << QStringLiteral("timelineRowsMicrosPerRound=%1")
                 .arg(perRound(timelineRowsTotal), 0, 'f', 1);
    lines << QStringLiteral("qtRowsMicrosPerRound=%1").arg(perRound(qtRowsTotal), 0, 'f', 1);
    // 历史字段名保留（脚本按它断言）：现在它等于"计划 + 摆窗口"的整轮重建。
    lines << QStringLiteral("widgetsMicrosPerRound=%1").arg(perRound(widgetsTotal), 0, 'f', 1);
    lines << QStringLiteral("totalMicrosPerRound=%1")
                 .arg(perRound(dataTotal + widgetsTotal), 0, 'f', 1);
    // ---- 下面这组是重建内部的分解（微秒/轮；同一轮里彼此不嵌套计数，窗口那一段是整段）----
    lines << QStringLiteral("planMicrosPerRound=%1").arg(perRound(planTotal), 0, 'f', 1);
    lines << QStringLiteral("filterSortMicrosPerRound=%1").arg(perRound(filterSortTotal), 0, 'f', 1);
    lines << QStringLiteral("keyMicrosPerRound=%1").arg(perRound(keyTotal), 0, 'f', 1);
    // 身份键算了几把（候选 05）：应当等于"行数 + 编辑行数"，而不是每行 3–5 把。
    lines << QStringLiteral("keyComputesPerRound=%1")
                 .arg(double(keyComputesTotal) / kRounds, 0, 'f', 1);
    // 一次右键的定位为这一行重算了几把键（0 = 命中 m_storedKeyIndex），有几次走到回退扫描。
    lines << QStringLiteral("rowForKeyKeyComputesPerRound=%1")
                 .arg(double(rowForKeyKeyComputesTotal) / kRounds, 0, 'f', 1);
    lines << QStringLiteral("rowForKeyFallbacksPerRound=%1")
                 .arg(double(rowForKeyFallbacksTotal) / kRounds, 0, 'f', 1);
    lines << QStringLiteral("attachmentMicrosPerRound=%1").arg(perRound(attachmentTotal), 0, 'f', 1);
    lines << QStringLiteral("planDigestMicrosPerRound=%1").arg(perRound(planDigestTotal), 0, 'f', 1);
    lines << QStringLiteral("planIndexMicrosPerRound=%1").arg(perRound(planIndexTotal), 0, 'f', 1);
    // 不取数的第二拍（搜索/切筛选/改排序）：重建、计划与摘要各多少微秒。
    lines << QStringLiteral("cachedRebuildMicros=%1").arg(cachedRebuildNs / 1000.0, 0, 'f', 1);
    lines << QStringLiteral("cachedPlanMicros=%1").arg(cachedPlanNs / 1000.0, 0, 'f', 1);
    lines << QStringLiteral("cachedDigestMicros=%1").arg(cachedDigestNs / 1000.0, 0, 'f', 1);
    lines << QStringLiteral("estimateMicrosPerRound=%1").arg(perRound(estimateTotal), 0, 'f', 1);
    lines << QStringLiteral("cheapEstimateMicrosPerRound=%1")
                 .arg(perRound(cheapEstimateTotal), 0, 'f', 1);
    // 便宜估高命中跨计划缓存的条数/轮（ADR-0149）：首轮 0，之后应接近窗口外的行数。
    lines << QStringLiteral("cheapHeightCacheHitsPerRound=%1")
                 .arg(double(cheapHeightCacheHitsTotal) / kRounds, 0, 'f', 1);
    lines << QStringLiteral("windowMicrosPerRound=%1").arg(perRound(windowTotal), 0, 'f', 1);
    lines << QStringLiteral("rowWindowMicrosPerRound=%1").arg(perRound(rowWindowTotal), 0, 'f', 1);
    lines << QStringLiteral("claimMicrosPerRound=%1").arg(perRound(claimTotal), 0, 'f', 1);
    // P1-7：claim 里三段可分的钱——旧行退役、形态/丢失指纹、真正建卡。
    lines << QStringLiteral("retireMicrosPerRound=%1").arg(perRound(retireTotal), 0, 'f', 1);
    lines << QStringLiteral("staleMicrosPerRound=%1").arg(perRound(staleTotal), 0, 'f', 1);
    lines << QStringLiteral("buildMicrosPerRound=%1").arg(perRound(buildTotal), 0, 'f', 1);
    lines << QStringLiteral("showMicrosPerRound=%1").arg(perRound(showTotal), 0, 'f', 1);
    lines << QStringLiteral("mountMicrosPerRound=%1").arg(perRound(mountTotal), 0, 'f', 1);
    lines << QStringLiteral("previewMicrosPerRound=%1").arg(perRound(previewTotal), 0, 'f', 1);
    // ---- 候选 11：展开一张卡后再搜索一轮（单轮，不是 5 轮均值）----
    // 改前这一轮的 `expandedSearchKeyComputes` 是整份计划（20k）；改后只应覆盖窗口里的行。
    lines << QStringLiteral("expandedSearchApplied=%1").arg(expandedSearchApplied ? 1 : 0);
    lines << QStringLiteral("expandedSearchText=\"%1\"").arg(expandedSearchText);
    lines << QStringLiteral("expandedSearchRebuildMicros=%1")
                 .arg(expandedSearchRebuildNs >= 0 ? expandedSearchRebuildNs / 1000.0 : -1, 0, 'f',
                      1);
    lines << QStringLiteral("expandedSearchKeyMicros=%1")
                 .arg(expandedSearchKeyNs >= 0 ? expandedSearchKeyNs / 1000.0 : -1, 0, 'f', 1);
    lines << QStringLiteral("expandedSearchPlanMicros=%1")
                 .arg(expandedSearchPlanNs >= 0 ? expandedSearchPlanNs / 1000.0 : -1, 0, 'f', 1);
    lines << QStringLiteral("expandedSearchKeyComputes=%1").arg(expandedSearchKeyComputes);
    lines << QStringLiteral("expandedSearchSetHits=%1").arg(expandedSearchSetHits);
    lines << QStringLiteral("expandedSearchPlannedRows=%1").arg(expandedSearchPlannedRows);
    lines << QStringLiteral("expandedSearchBuiltRows=%1").arg(expandedSearchBuiltRows);
    lines << QStringLiteral("expandedSearchCardExpanded=%1").arg(expandedSearchCardExpanded);
    QFile out(file);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
}


// ===== debugMemorySnapshot =====
QStringList TimelineProbes::debugMemorySnapshot(const QString &tag)
{
    // 进程内存：**Working Set 与 Private Usage 都报**。Windows 上堆释放后 WS 往往不立刻
    // 归还，只看 WS 会把"已经释放、只是没还给 OS"误读成泄漏。
    QStringList fields;
    fields << tag;
    fields += processMemoryFields(processMemorySnapshot());
    // 窗口内的缓存/池子：这些才是"时间线自己占的"那一部分。`imageSources` 与 `imageEntries`
    // 分开报：前者是"只读了文件头、还没解像素"的路径数（随附件数增长），后者才是位图。
    //
    // P1-5 再加两项：`thumbDeferred` 是计划里**还没解析**的缩略图项（窗口外应当占多数），
    // `thumbUnavailable` 是读不出几何、已按固定兜底处理的项（坏视频 / mkv / avi）。
    int thumbDeferred = 0;
    int thumbUnavailable = 0;
    for (const TimelineWindow::RowPlan &plan : std::as_const(m_window.m_rowPlan)) {
        for (const attachment_geometry::Item &item : plan.attachmentLayout.thumbnails) {
            if (item.state == attachment_geometry::State::Deferred) {
                ++thumbDeferred;
            }
        }
        // 坏图片进 `rows`（一条 44px 行）；坏视频仍在 `thumbnails` 里（`Unavailable`，
        // 固定 16:9 兜底）。`unreadable` 是"问过、文件在、但头读不出"的总数，字段名不变。
        thumbUnavailable += plan.attachmentLayout.unreadable;
    }
    fields << QStringLiteral("plannedRows=%1").arg(m_window.m_lastPlannedRowCount)
           << QStringLiteral("builtRows=%1").arg(m_window.m_lastBuiltRowCount)
           << QStringLiteral("pooled=%1").arg(m_window.m_rowHost.pooledCount())
           << QStringLiteral("estimateComputes=%1").arg(m_window.m_estimatedHeightComputes)
           << QStringLiteral("cheapHeightComputes=%1").arg(m_window.m_cheapHeightComputes)
           << QStringLiteral("heightCache=%1").arg(m_window.m_heightCache.size())
           << QStringLiteral("thumbDeferred=%1").arg(thumbDeferred)
           << QStringLiteral("thumbUnavailable=%1").arg(thumbUnavailable)
           << QStringLiteral("mediaCacheId=%1")
                  .arg(m_window.m_mediaCacheLease != nullptr ? m_window.m_mediaCacheLease->id : 0)
           // **一个总账**（ADR-0087）：三份备忘一共占了多少、上界是多少。既有字段一个不改，
           // 这两项是新增的可观察值。
           << QStringLiteral("mediaCacheBytes=%1")
                  .arg(m_window.m_mediaCacheLease != nullptr
                           ? qint64(m_window.m_mediaCacheLease->usedBytes())
                           : 0)
           << QStringLiteral("mediaCacheLimit=%1")
                  .arg(m_window.m_mediaCacheLease != nullptr
                           ? qint64(m_window.m_mediaCacheLease->maxBytes())
                           : 0)
           << QStringLiteral("previewRebuilds=%1")
                  .arg(m_window.m_inputPreview != nullptr ? m_window.m_inputPreview->previewRebuilds()
                                                          : -1)
           << QStringLiteral("fileExistsStats=%1").arg(m_window.m_fileExistsStats)
           << QStringLiteral("widgets=%1").arg(QApplication::allWidgets().size())
           << QStringLiteral("imageDecodes=%1").arg(m_window.m_imageThumbs.decodes())
           << QStringLiteral("imageEntries=%1").arg(m_window.m_imageThumbs.entryCount())
           << QStringLiteral("imageBytes=%1").arg(qint64(m_window.m_imageThumbs.usedBytes()))
           << QStringLiteral("imageSources=%1").arg(m_window.m_imageThumbs.sourceCount())
           << QStringLiteral("videoEntries=%1").arg(m_window.m_videoThumbs.entryCount())
           << QStringLiteral("videoBytes=%1").arg(qint64(m_window.m_videoThumbs.usedBytes()))
           << QStringLiteral("mediaEntries=%1").arg(m_window.m_mediaFacts.entryCount())
           << QStringLiteral("mediaReads=%1").arg(m_window.m_mediaFacts.reads())
           << QStringLiteral("mediaBytes=%1").arg(m_window.m_mediaFacts.bytesRead());
    return {fields.join(QLatin1Char(' '))};
}

QString TimelineProbes::debugPlayFirstVideoForMemory()
{
    // 第一条**文件还在**的视频附件：真的装上应用级播放模型（视频 → 占唯一解码名额）。
    // 时间线窗没有画面宿主，这里量的是"解码器算不算在窗口里"的那一半；宿主/浮层由
    // `--debug-board-media` 的 A 场景覆盖。
    if (m_window.m_context.playback == nullptr) {
        return QString();
    }
    for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
        for (const TimelineAttachment &attachment : row.attachments) {
            if (attachment.kind != AttachmentKind::kVideo
                || !m_window.attachmentFileExists(attachment)) {
                continue;
            }
            const QString path =
                attachment_store::attachmentFullPath(m_window.m_context.dataPath, attachment.path);
            if (path.isEmpty() || !QFileInfo::exists(path)) {
                continue;
            }
            m_window.playback().play(m_window.playbackOwner(), path, path,
                                     media_playback::MediaKind::Video);
            return path;
        }
    }
    return QString();
}

void TimelineProbes::debugStopPlaybackForMemory()
{
    if (m_window.m_context.playback != nullptr) {
        m_window.m_context.playback->stop();
    }
}

// ===== debugSearchDebounce =====
void TimelineProbes::debugSearchDebounce(const QString &file)
{
    // 快速连续输入（间隔 20ms，远小于 200ms 去抖窗口），然后等一拍。
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const int before = m_rebuildCount;
    QStringList steps = {QStringLiteral("第"), QStringLiteral("第一"),
                         QStringLiteral("第一 "), QStringLiteral("第一 条")};
    // 探针可选词：`--timeline-search-text <词>` 时只敲一次那个词，用来量**搜索重建**本身
    // （夹具里未必有"第一条"，用默认词会筛空，量到的就不是同一份计划）。
    const QStringList appArgs = QCoreApplication::arguments();
    const int textArg = int(appArgs.indexOf(QStringLiteral("--timeline-search-text")));
    if (textArg >= 0 && textArg + 1 < appArgs.size()) {
        steps = {appArgs.at(textArg + 1)};
    }
    // 只量这一轮搜索拍（去抖回落后真正发生的那一次重建）；启动/加载那几轮不在窗口里。
    timeline_search_probe::reset();
    m_window.m_perf = TimelineWindow::PerfPhases{};
    m_window.m_perf.active = true;
    for (const QString &step : steps) {
        m_window.m_searchEdit->setText(step);
        wait(20);
    }
    wait(450); // > 200ms 去抖 + 一拍重建
    m_window.m_perf.active = false;
    const timeline_search_probe::Snapshot coldSearch = timeline_search_probe::take();
    const TimelineWindow::PerfPhases coldPerf = m_window.m_perf;
    const int rebuilds = m_rebuildCount - before;

    // `--timeline-search-text` 模式再多量一拍**同一词的热搜索**：先加一个空格再删掉
    // （两次都是真的 textChanged，去抖只会在最后一次之后跑一拍），因此缓存已经建好，
    // 量到的就是候选 07 说的"稳定的第二拍"。默认四步输入不跑这一拍，老报告口径不变。
    timeline_search_probe::Snapshot warmSearch;
    bool hasWarm = false;
    if (textArg >= 0) {
        hasWarm = true;
        const QString text = steps.first();
        m_window.m_searchEdit->setText(text + QLatin1Char(' '));
        wait(20);
        timeline_search_probe::reset();
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        m_window.m_searchEdit->setText(text);
        wait(450);
        m_window.m_perf.active = false;
        warmSearch = timeline_search_probe::take();
    }

    QStringList lines = {
        QStringLiteral("typingSteps=%1 debounceMs=200 rebuilds=%2 search=\"%3\"")
            .arg(steps.size())
            .arg(rebuilds)
            .arg(m_window.m_search),
        QStringLiteral("rows=%1 plannedRows=%2 planMicros=%3 filterSortMicros=%4 "
                       "attachmentMicros=%5 windowMicros=%6")
            .arg(m_window.m_rows.size())
            .arg(m_window.m_lastPlannedRowCount)
            .arg(coldPerf.planNs / 1000.0, 0, 'f', 1)
            .arg(coldPerf.filterSortNs / 1000.0, 0, 'f', 1)
            .arg(coldPerf.attachmentNs / 1000.0, 0, 'f', 1)
            .arg(coldPerf.windowNs / 1000.0, 0, 'f', 1),
        // `searchMicros` 只覆盖逐行匹配循环（不含排序）：候选 07 的判据是这一格，
        // 以及 `searchHits` / `searchHitDigest` 改前改后逐项一致。
        QStringLiteral("searchMicros=%1 searchCalls=%2 searchScans=%3 searchHits=%4 "
                       "searchLowerBuilds=%5 searchHitDigest=%6")
            .arg(coldSearch.matchNs / 1000.0, 0, 'f', 1)
            .arg(coldSearch.calls)
            .arg(coldSearch.scans)
            .arg(coldSearch.hits)
            .arg(coldSearch.lowerBuilds)
            .arg(coldSearch.hitDigest, 16, 16, QLatin1Char('0'))};
    if (hasWarm) {
        lines << QStringLiteral("searchWarmMicros=%1 searchWarmCalls=%2 searchWarmHits=%3 "
                                "searchWarmLowerBuilds=%4 searchWarmHitDigest=%5")
                     .arg(warmSearch.matchNs / 1000.0, 0, 'f', 1)
                     .arg(warmSearch.calls)
                     .arg(warmSearch.hits)
                     .arg(warmSearch.lowerBuilds)
                     .arg(warmSearch.hitDigest, 16, 16, QLatin1Char('0'));
    }
    writeProbeReport(file, lines);
}

// ===== debugFilterProbe =====
void TimelineProbes::debugFilterProbe(const QString &file)
{
    // **必须让事件循环真的跑起来**：只在同一个调用里点按钮、记数字是量不出"闪"的
    // （绘制发生在事件循环里，同步代码根本不会画）。所以每一步都排到定时器上。
    //
    // 记三类东西：
    //   rebuiltRows         —— 这一轮新建了几行控件（>0 = 行被销毁重建）
    //   rendersDuringSwitch —— 点按钮那一刻**同步**发生的重绘（中间状态被画出来的次数，应为 0）
    //   contentH/range      —— 内容控件高度与滚动范围（一变画面就抖）
    //   paintsAtNms         —— 切换之后 30/60/120/240ms 各采样一次重绘计数：应当只涨一次
    //                          （涨两次以上说明"中间状态也画了一帧"）
    const QString shotsDir = QFileInfo(file).absolutePath(); // 不要自己切字符串：切错过一次
    auto *lines = new QStringList;
    auto *index = new int(0);
    auto *shotErrors = new QStringList;

    const auto capture = [this, shotsDir, shotErrors](int step) {
        if (shotsDir.isEmpty()) {
            return;
        }
        const QPixmap frame = m_window.grab();
        const QString path = QStringLiteral("%1/timeline-filter-%2.png").arg(shotsDir).arg(step);
        if (frame.isNull() || !frame.save(path)) {
            *shotErrors << QStringLiteral("%1(%2x%3)").arg(path).arg(frame.width()).arg(frame.height());
        }
    };
    m_minLayoutCount = INT_MAX;
    capture(0);

    // 按 **A→B→A** 的顺序走：用户报的是"从想法切到全部会闪、反过来不会"——单向走一遍
    // （全部→记录→思考→…）永远测不到"展开回去"那一步，而那一步才是要复现的。
    // 序号：0=全部 1=记录 2=思考 3=决策 4=系统
    //
    // 走**很多轮**：用户说的是"多切几次才有一次闪"，只走一轮测不出来。
    // 步数×间隔要留在进程存活时间内（调用方 60s 就退），所以间隔取 350ms。
    //
    // 五档都要覆盖到：只切前两档的话，"决策/系统"这两类的配色与筛选根本没被走过。
    const QVector<QVector<int>> sequences = {{0, 1, 0}, {0, 3, 0}, {0, 4, 0}, {1, 0, 1}, {2, 0, 2}};
    auto *steps = new QVector<int>;
    for (int round = 0; round < 10; ++round) {
        for (const QVector<int> &sequence : sequences) {
            steps->append(sequence);
        }
    }
    const int stepCount = steps->size();

    auto *timer = new QTimer(this);
    timer->setInterval(350);
    connect(timer, &QTimer::timeout, this, [this, timer, lines, index, file, capture, steps,
                                            stepCount, shotErrors]() {
        const int i = *index;
        if (i >= stepCount) {
            timer->stop();
            if (!shotErrors->isEmpty()) {
                lines->append(QStringLiteral("shotErrors=%1").arg(shotErrors->join(QLatin1Char(' '))));
            }
            QFile out(file);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                out.write(lines->join(QLatin1Char('\n')).toUtf8());
                out.write("\n");
            }
            QCoreApplication::exit(0); // 这条探针自己收尾（调用方不替它退，否则定时器跑不完）
            return;
        }
        m_minLayoutCount = INT_MAX;
        m_minContentHeight = m_window.m_scroll->widget() != nullptr ? m_window.m_scroll->widget()->height() : INT_MAX;
        m_viewportPaintTimes.clear();
        m_probeClock.start();
        auto *bar = m_window.m_scroll->verticalScrollBar();
        if (bar->maximum() > 0) {
            bar->setValue(bar->maximum() / 2);
        }
        const int savedScroll = bar->value();

        // **先把积压的重绘排空并同步画一帧**，再取基线：否则"上一轮残留的那次绘制"会被算到
        // 这一次头上，读出来永远是 1——那样就分不清"只画了最终一帧"和"多画了一帧"。
        QApplication::processEvents();
        m_window.repaint();
        const int buildsBefore = m_buildRowCount;
        const int rendersBefore = m_renderCount;
        const int rowPaintsBefore = sumRowPaints();
        const int rowsPaintedBefore = countPaintedRows();
        const int worstRowBefore = maxRowPaintsSince();
        const int watcherBefore = m_watcherReloads;
        const int reloadsBefore = m_reloadCount;

        m_window.m_filterButtons[steps->at(i)]->click();
        // click() 是同步的：这一行执行完，重建已经结束，而绘制还没发生
        const int rebuildMicros = int(m_probeClock.nsecsElapsed() / 1000);
        const int viewportPaintsBefore = m_viewportPaints;
        *lines << QStringLiteral("step[%1] %2→%3 rebuiltRows=%4 viewportPaintsDuringSwitch=%5 "
                                 "watchedPaintsDuringSwitch=%6 scrollAfterSwitch=%7 "
                                 "minLayoutCount=%8 rebuildMicros=%9")
                      .arg(i)
                      .arg(i > 0 ? m_window.m_filterButtons[steps->at(i - 1)]->text() : QStringLiteral("-"))
                      .arg(m_window.m_filterButtons[steps->at(i)]->text())
                      .arg(m_buildRowCount - buildsBefore)
                      .arg(m_viewportPaints - viewportPaintsBefore)
                      .arg(m_renderCount - rendersBefore)
                      .arg(bar->value())
                      .arg(m_minLayoutCount == INT_MAX ? -1 : m_minLayoutCount)
                      .arg(rebuildMicros);

        capture(i + 1);
        // 切换后分四个时间点采样：**视口重绘了几次**（这才是"画了几帧"——重画的是视口，
        // 不是顶层窗口，也不是没变化的行）以及每次发生在切换后多少微秒。
        const QString first = lines->last();
        for (int delayMs : {30, 60, 120, 240}) {
            QTimer::singleShot(delayMs, this, [this, lines, first, rendersBefore, delayMs,
                                               savedScroll, rowPaintsBefore, rowsPaintedBefore,
                                               worstRowBefore, viewportPaintsBefore]() {
                lines->last() = QStringLiteral("%1 viewportPaintsAt%2ms=%3 watchedPaintsAt=%4")
                                    .arg(first)
                                    .arg(delayMs)
                                    .arg(m_viewportPaints - viewportPaintsBefore)
                                    .arg(m_renderCount - rendersBefore);
                if (delayMs == 240) {
                    QWidget *content = m_window.m_scroll->widget();
                    QString times;
                    for (qint64 at : std::as_const(m_viewportPaintTimes)) {
                        times += QStringLiteral("%1,").arg(at);
                    }
                    lines->last() += QStringLiteral(" contentH=%1 minContentH=%2 range=%3 "
                                                    "savedScroll=%4 rowPaints=%5 rowsPainted=%6 "
                                                    "worstRowPaintsDelta=%7 paintTimesUs=%8")
                                         .arg(content != nullptr ? content->height() : -1)
                                         .arg(m_minContentHeight)
                                         .arg(m_window.m_scroll->verticalScrollBar()->maximum())
                                         .arg(savedScroll)
                                         .arg(sumRowPaints() - rowPaintsBefore)
                                         .arg(countPaintedRows() - rowsPaintedBefore)
                                         .arg(maxRowPaintsSince() - worstRowBefore)
                                         .arg(times);
                }
            });
        }
        ++(*index);
    });
    timer->start();
}


// ===== sumRowPaints =====
int TimelineProbes::sumRowPaints() const
{
    int total = 0;
    for (QWidget *rowWidget : m_window.m_listContainer->findChildren<QWidget *>(
             QString(), Qt::FindDirectChildrenOnly)) {
        const QVariant count = rowWidget->property("jiweiRowPaints");
        if (count.isValid()) {
            total += count.toInt();
        }
    }
    return total;
}


// ===== countPaintedRows =====
int TimelineProbes::countPaintedRows() const
{
    int painted = 0;
    for (QWidget *rowWidget : m_window.m_listContainer->findChildren<QWidget *>(
             QString(), Qt::FindDirectChildrenOnly)) {
        const QVariant count = rowWidget->property("jiweiRowPaints");
        if (count.isValid() && count.toInt() > 0) {
            ++painted;
        }
    }
    return painted;
}


// ===== maxRowPaintsSince =====
int TimelineProbes::maxRowPaintsSince() const
{
    // 只用来给调试报告加一个"最多画了几次"的上界：>1 说明这一行真的被重复画过。
    int worst = 0;
    for (QWidget *rowWidget : m_window.m_listContainer->findChildren<QWidget *>(
             QString(), Qt::FindDirectChildrenOnly)) {
        const QVariant count = rowWidget->property("jiweiRowPaints");
        if (count.isValid()) {
            worst = std::max(worst, count.toInt());
        }
    }
    return worst;
}


// ===== visibleVoicePlayerRows =====
QVector<VoicePlayerRow *> TimelineProbes::visibleVoicePlayerRows() const
{
    // 布局里那些播放条（按布局顺序）。**一处收出来**：三个探针（`--debug-voice-player`、
    // `--debug-timeline-files`、`--debug-timeline-drop` 的报告）都读它——各写一遍遍历就会出现
    // "一个探针说两行、另一个说三行"（本仓反复踩过的分家）。
    QVector<VoicePlayerRow *> rows;
    for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
        QWidget *rowWidget =
            m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
        if (rowWidget == nullptr || rowWidget->isHidden()) {
            continue; // 被筛选滤掉的行不算（与"这一轮会显示什么"同一条判据）
        }
        rows += rowWidget->findChildren<VoicePlayerRow *>(QStringLiteral("jiweiVoicePlayerRow"));
    }
    return rows;
}


// ===== setSuppressModals =====
void TimelineProbes::setSuppressModals(bool suppress)
{
    // 两面旗子一起摆：窗口自己那面管"有些文件没能挂上"与"重新定位没写成"，会话那面管
    // "录音失败"——它们本来就是在同一条探针路径上一起被打开的（离屏探针点不了模态框）。
    m_window.m_suppressModals = suppress;
    m_window.m_voice.setSuppressModals(suppress);
}


// ===== debugOpenInputPanel =====
void TimelineProbes::debugOpenInputPanel()
{
    if (m_window.m_inputPanel->isHidden()) {
        m_window.toggleInputPanel();
    }
}


// ===== debugSelectFilter =====
void TimelineProbes::debugSelectFilter(int index)
{
    if (index < 0 || index >= kFilterButtonCount) {
        return;
    }
    // 走与用户点击完全相同的那条路径（button->click()），不是直接改成员——
    // 否则"选中色对不对"这件事就没被验到。
    m_window.m_filterButtons[index]->click();
}


// ===== debugAddPendingImage =====
void TimelineProbes::debugAddPendingImage(int count)
{
    // 做几张"好认"的占位图（条纹 + 每张不同色相），尺寸超过预览上限以便核对等比缩小。
    // **可以一次加多张**：预览是流式排布，"一行放得下几个、换行之后会不会被裁掉"只有
    // 真塞进去几张才看得出来（用户报过"最多只预览两张"，那正是这条探针要问的事）。
    for (int index = 0; index < qMax(1, count); ++index) {
        QImage image(300, 200, QImage::Format_ARGB32);
        const int hue = (index * 47) % 360;
        image.fill(QColor::fromHsv(hue, 90, 245));
        QPainter painter(&image);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor::fromHsv(hue, 200, 200));
        for (int x = 0; x < image.width(); x += 40) {
            painter.drawRect(x, 0, 20, image.height());
        }
        painter.end();
        m_window.m_pendingAttachments.append(pendingImage(image));
    }
    m_window.rebuildList();
}


// ===== debugAddPendingVideo =====
void TimelineProbes::debugAddPendingVideo(const QString &absolutePath)
{
    // 与"挑一个视频"走同一条后半段（共用的待存管道：归类 → 入待存列表 → 预览）。
    // 文件对话框本身点不了（阻塞模态），所以探针从这里进。
    //
    // **票 03 的判据在这里量**：添加这一步（归类 + 重建 + 预览第一次绘制）不该在 UI 线程上
    // 等解码器，也不该出现秒级阻塞。抽帧在另一条线程上，第一次绘制只发请求、画占位。
    m_videoAddPath = absolutePath;
    m_videoAddPendingMicros = -1;
    m_videoAddRebuildMicros = -1;
    m_videoAddFirstPaintMicros = -1;
    m_videoAddPlaceholderGeom.clear();
    m_videoAddPlaceholderBadge.clear();
    m_videoAddPlaceholderSync = false;
    m_videoAddPlaceholderHadFrame = false;
    m_videoAddPlaceholderCount = 0;

    QElapsedTimer timer;
    timer.start();
    const attachment_pipeline::PickedFiles picked =
        attachment_pipeline::pendingFromFiles({absolutePath});
    m_videoAddPendingMicros = timer.nsecsElapsed() / 1000;
    if (picked.pending.isEmpty()) {
        return;
    }
    m_window.m_pendingAttachments.append(picked.pending);
    timer.restart();
    m_window.rebuildList();
    m_videoAddRebuildMicros = timer.nsecsElapsed() / 1000;

    // 预览的第一次绘制：只发取帧请求 + 画占位。量它，是为了证明"帧在路上"不挡这一下。
    if (auto *strip = m_window.m_inputPreview->thumbnailStrip()) {
        timer.restart();
        strip->grab();
        m_videoAddFirstPaintMicros = timer.nsecsElapsed() / 1000;
        const QList<QWidget *> thumbs =
            strip->findChildren<QWidget *>(QStringLiteral("jiweiVideoThumb"));
        m_videoAddPlaceholderCount = thumbs.size();
        for (QWidget *thumb : thumbs) {
            if (thumb->property("jiweiAttachmentPath").toString() != absolutePath) {
                continue;
            }
            m_videoAddPlaceholderGeom =
                QStringLiteral("%1x%2").arg(thumb->width()).arg(thumb->height());
            m_videoAddPlaceholderBadge = thumb->property("jiweiVideoBadge").toString();
            m_videoAddPlaceholderSync = thumb->property("jiweiVideoSync").toBool();
            m_videoAddPlaceholderHadFrame = thumb->property("jiweiVideoFrameOk").toBool();
            break;
        }
    }
}


// ===== debugAddPendingFile =====
void TimelineProbes::debugAddPendingFile(const QString &absolutePath)
{
    // 与"挑一个文件"走同一条后半段（共用的待存管道：归类 → 入待存列表 ——>
    // 卡片/预览上出现"图标 + 文件名 + 大小"那一行）。文件对话框本身点不了（阻塞模态），
    // 所以探针从这里进。
    const attachment_pipeline::PickedFiles picked =
        attachment_pipeline::pendingFromFiles({absolutePath});
    if (picked.pending.isEmpty()) {
        return;
    }
    m_window.m_pendingAttachments.append(picked.pending);
    m_window.rebuildList();
}


// ===== debugDropFiles =====
void TimelineProbes::debugDropFiles(const QStringList &files, const QString &file, bool onCard)
{
    // 票 07 的探针：把一批**真实文件真的拖进输入框**。
    //
    // 为什么合成 QDropEvent 而不是直接调 `pendingFromFiles`：这一票要验的恰恰是"拖"这条入口
    // 本身——输入框接不接得住文件、接住之后有没有被当成文本插进正文、归类与拦截走没走到。
    // 文件对话框是阻塞模态（探针点不了），所以"拖"是唯一能在离屏探针里走真的那条入口。
    // 粘贴那一段同理：`QTextEdit::paste()` 与用户按 Ctrl+V 是同一条路（`insertFromMimeData`）。
    //
    // **落点是"正在编辑的那个输入框"**：窗口在行内编辑态时拖进编辑卡（那条记录的待存列表），
    // 否则拖进"添加"面板。两个入口都接得住文件，而"与今天拖图片的手感一致"正是这一条。
    if (m_window.m_inputEdit == nullptr) {
        return;
    }
    const bool editing = m_window.m_editTextEdit != nullptr;
    if (!editing) {
        debugOpenInputPanel(); // 面板没开着就拖不进去（用户也拖不到一个隐藏的输入框上）
    }
    setSuppressModals(true); // 模态框在离屏探针里点不了；判定与文案照跑

    QStringList lines;
    const int before = editing ? m_window.m_edit.pendingAttachments().size()
                               : m_window.m_pendingAttachments.size();
    lines << QStringLiteral("target=%1 dropped=%2 attachmentsBefore=%3")
                 .arg(editing ? QStringLiteral("edit") : QStringLiteral("input"))
                 .arg(files.size())
                 .arg(before);
    for (int i = 0; i < files.size(); ++i) {
        lines << QStringLiteral("  input[%1]=%2").arg(i).arg(files.at(i));
    }

    // 真的拖一次：带本地文件 URL 的 MIME，先 DragEnter 再 Drop。
    //
    // 落点有两种（`onCard`）：**文本框的视口**（`QTextEdit::dropEvent` 最终走 `insertFromMimeData`，
    // 老路）或**整张卡**（票 07 的接收面扩张：预览区、按钮行、留白也算——那条路走的是
    // `controls/AttachmentDropTarget.h` 那个事件过滤器）。两条路必须落进同一份待存列表。
    QMimeData mime;
    QList<QUrl> urls;
    urls.reserve(files.size());
    for (const QString &path : files) {
        urls.append(QUrl::fromLocalFile(path));
    }
    mime.setUrls(urls);
    const auto sendDrag = [&mime, onCard, editing](TimelineTextEdit *target) {
        QWidget *surface = target->viewport();
        if (onCard) {
            const QString cardName = editing ? QStringLiteral("jiweiEditCard")
                                             : QStringLiteral("timelineInputCard");
            if (QWidget *card = target->window()->findChild<QWidget *>(cardName)) {
                surface = card;
            }
        }
        const QPointF at(surface->width() / 2.0, surface->height() / 2.0);
        QDragEnterEvent enter(at.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &enter);
        QDropEvent drop(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(surface, &drop);
        // `accepted` 是"真的接住了这一拖"的判据（事件默认是 ignore 的，接了才 accept）
        return QPair<bool, bool>(enter.isAccepted(), drop.isAccepted());
    };
    TimelineTextEdit *target = editing ? m_window.m_editTextEdit : m_window.m_inputEdit;
    // 编辑态：把光标放到**末尾**（模拟"用户正在这条记录末尾打字"）。拖完之后它要还在那里——
    // 附件进了行的身份，编辑卡会换成新的一张，光标与焦点不会自己跟过去（`attachToList` 负责交还）。
    if (editing && target != nullptr) {
        target->moveCursor(QTextCursor::End);
    }
    // 候选 05 的判据：这一拖**同步**走了重建与预览重装，所以计时包住 sendEvent 就量到了它。
    const int dropPreviewRebuildsBefore =
        m_window.m_inputPreview != nullptr ? m_window.m_inputPreview->previewRebuilds() : -1;
    const int dropImageDecodesBefore = m_window.m_imageThumbs.decodes();
    const int dropImageLoadsBefore = attachment_store::imageLoads();
    const int dropPendingScalesBefore = pending_preview::scales();
    const int dropOriginalUsesBefore = pending_preview::originalUses();
    const int dropThumbnailUsesBefore = pending_preview::thumbnailUses();
    QElapsedTimer dropTimer;
    dropTimer.start();
    const QPair<bool, bool> accepted = sendDrag(target);
    const qint64 dropMicros = dropTimer.nsecsElapsed() / 1000;
    // 等一拍再读画面：附件是刚挂上来的，布局还排着队（名字会省略成 "…"、行一次都还没画过）。
    // 与 `--debug-timeline-edit-probe` 同一条约定（那里也等两拍才读）。
    const auto settle = []() {
        QEventLoop loop;
        QTimer::singleShot(250, &loop, &QEventLoop::quit);
        loop.exec();
    };
    settle();
    // 磁盘图片的小图在后台解（批量入口不再同步解码）：探针要报的是"解完之后"的预览，
    // 所以等这一批在途任务结束；上限只是防呆（离线/坏文件不该把探针挂死）。
    if (m_window.m_imageLoader != nullptr) {
        QElapsedTimer previewWait;
        previewWait.start();
        while (m_window.m_imageLoader->isBusy() && previewWait.elapsed() < 10000) {
            QEventLoop loop;
            QTimer::singleShot(10, &loop, &QEventLoop::quit);
            loop.exec();
        }
    }
    // 这一拍里编辑卡可能已经换了一张（附件进了行的身份）：目标要重新取，
    // 旧那个走的是 `deleteLater`——粘到一个已经退役的编辑器上就白测了。
    if (editing && m_window.m_editTextEdit != nullptr) {
        target = m_window.m_editTextEdit;
    }
    lines << QStringLiteral("dragEnter accepted=%1 drop accepted=%2 surface=%3")
                 .arg(accepted.first ? 1 : 0)
                 .arg(accepted.second ? 1 : 0)
                 .arg(onCard ? (editing ? QStringLiteral("editCard") : QStringLiteral("inputCard"))
                             : QStringLiteral("editViewport"));
    // 候选 05：这一拖的耗时与它触发的重建/解码/缩放（同一台机器、同一夹具可对比改前改后）。
    const int dropPreviewRebuildsAfter =
        m_window.m_inputPreview != nullptr ? m_window.m_inputPreview->previewRebuilds() : -1;
    lines << QStringLiteral("dropCost micros=%1 previewRebuilds=%2 imageDecodes=%3 imageLoads=%4 "
                            "pendingScales=%5 previewOriginalUses=%6 previewThumbnailUses=%7 "
                            "imageDecodesTotal=%8 imageLoadsTotal=%9")
                 .arg(dropMicros)
                 .arg(dropPreviewRebuildsAfter - dropPreviewRebuildsBefore)
                 .arg(m_window.m_imageThumbs.decodes() - dropImageDecodesBefore)
                 .arg(attachment_store::imageLoads() - dropImageLoadsBefore)
                 .arg(pending_preview::scales() - dropPendingScalesBefore)
                 .arg(pending_preview::originalUses() - dropOriginalUsesBefore)
                 .arg(pending_preview::thumbnailUses() - dropThumbnailUsesBefore)
                 .arg(m_window.m_imageThumbs.decodes())
                 .arg(attachment_store::imageLoads());
    // 拖进来的路径**不该被写进正文**（从前拖一个 docx 会在输入框里留一行路径）
    lines << QStringLiteral("inputText=%1")
                 .arg(target->toPlainText().isEmpty() ? QStringLiteral("<empty>")
                                                      : target->toPlainText());
    if (editing) {
        // 光标还在不在末尾（编辑卡换了一张新的编辑器，光标得跟过去，否则接着打字会打到空处）
        lines << QStringLiteral("editCaret=%1 textLength=%2")
                     .arg(target->textCursor().position())
                     .arg(target->toPlainText().size());
    }

    // 收下的待存附件：类别 + 名字 + 位图/小图尺寸（磁盘图片的小图由后台补，报告在等待之后取）
    const QList<PendingAttachment> &pendingList =
        editing ? m_window.m_edit.pendingAttachments() : m_window.m_pendingAttachments;
    int index = 0;
    for (const PendingAttachment &pending : std::as_const(pendingList)) {
        lines << QStringLiteral("pending[%1] kind=%2 name=%3 bitmap=%4x%5 preview=%6x%7 "
                                "previewReady=%8 path=%9")
                     .arg(index++)
                     .arg(QLatin1String(attachment_kinds::kindName(pending.kind)))
                     .arg(attachment_display::attachmentDisplayName(pending.path))
                     .arg(pending.image.width())
                     .arg(pending.image.height())
                     .arg(pending.preview.width())
                     .arg(pending.preview.height())
                     .arg(pending.previewReady ? 1 : 0)
                     .arg(pending.path);
    }
    lines << QStringLiteral("attachmentsAfter=%1").arg(pendingList.size());

    // 被拒的：逐条报"哪个文件、哪一档、为什么"（这些一个字节都不进条目，但用户必须看得见）
    lines << QStringLiteral("rejected=%1").arg(m_window.m_lastRejected.size());
    index = 0;
    for (const attachment_drop::RejectedFile &rejected : std::as_const(m_window.m_lastRejected)) {
        lines << QStringLiteral("  rejected[%1] verdict=%2 reason=%3 path=%4")
                     .arg(index++)
                     .arg(QString::fromLatin1(attachment_drop::verdictName(rejected.verdict)))
                     .arg(attachment_drop::reasonText(rejected.verdict))
                     .arg(rejected.path);
    }
    // **会弹出来的那段话**（模态框被抑制了，"屏幕上会写什么"靠这一行作证）
    lines << QStringLiteral("feedback=%1")
                 .arg(m_window.m_lastRejectionText.isEmpty()
                          ? QStringLiteral("<none>")
                          : QString(m_window.m_lastRejectionText).replace(QLatin1Char('\n'),
                                                                 QStringLiteral(" / ")));
    lines << QStringLiteral("suppressedModals=1");

    // 粘贴不退化（清单最后一条）：往剪贴板塞一张图，再按一次粘贴。
    // 拖完之后**重新取一次目标**：附件进了行的身份，编辑卡会当场换一张新的编辑器
    // （旧的走 `deleteLater`），粘到旧那张上就白测了。
    if (editing) {
        target = m_window.m_editTextEdit;
    }
    // "粘贴不退化"只能真的走一次粘贴，所以这一小段要**动系统剪贴板**：先把它原来那份留下来，
    // 跑完放回去——探针不该顺手把开发者剪贴板里的东西弄丢。
    const QMimeData *originalClipboard = QGuiApplication::clipboard()->mimeData();
    QMimeData *clipboardBackup = nullptr;
    if (originalClipboard != nullptr) {
        clipboardBackup = new QMimeData;
        for (const QString &format : originalClipboard->formats()) {
            clipboardBackup->setData(format, originalClipboard->data(format));
        }
    }
    QImage pasted(48, 32, QImage::Format_ARGB32);
    pasted.fill(QColor(0x10, 0xB9, 0x81));
    QGuiApplication::clipboard()->setImage(pasted);
    if (target == nullptr) {
        lines << QStringLiteral("paste skipped=1"); // 编辑卡没了（这一拍里数据被别处改过）
    } else {
        const QList<PendingAttachment> &pasteList =
            editing ? m_window.m_edit.pendingAttachments() : m_window.m_pendingAttachments;
        const int beforePaste = pasteList.size();
        const int pastePreviewRebuildsBefore =
            m_window.m_inputPreview != nullptr ? m_window.m_inputPreview->previewRebuilds() : -1;
        const int pasteImageDecodesBefore = m_window.m_imageThumbs.decodes();
        const int pasteImageLoadsBefore = attachment_store::imageLoads();
        const int pastePendingScalesBefore = pending_preview::scales();
        const int pasteOriginalUsesBefore = pending_preview::originalUses();
        const int pasteThumbnailUsesBefore = pending_preview::thumbnailUses();
        QElapsedTimer pasteTimer;
        pasteTimer.start();
        target->paste();
        const qint64 pasteMicros = pasteTimer.nsecsElapsed() / 1000;
        settle();
        const QList<PendingAttachment> &afterList =
            editing ? m_window.m_edit.pendingAttachments() : m_window.m_pendingAttachments;
        const bool pastedIsBitmap = !afterList.isEmpty()
                                    && afterList.last().kind == AttachmentKind::kImage
                                    && !afterList.last().image.isNull();
        lines << QStringLiteral("paste before=%1 after=%2 delta=%3 lastIsBitmap=%4")
                     .arg(beforePaste)
                     .arg(afterList.size())
                     .arg(afterList.size() - beforePaste)
                     .arg(pastedIsBitmap ? 1 : 0);
        const int pastePreviewRebuildsAfter =
            m_window.m_inputPreview != nullptr ? m_window.m_inputPreview->previewRebuilds() : -1;
        lines << QStringLiteral("pasteCost micros=%1 previewRebuilds=%2 imageDecodes=%3 imageLoads=%4 "
                                "pendingScales=%5 previewOriginalUses=%6 previewThumbnailUses=%7 "
                                "imageDecodesTotal=%8 imageLoadsTotal=%9")
                     .arg(pasteMicros)
                     .arg(pastePreviewRebuildsAfter - pastePreviewRebuildsBefore)
                     .arg(m_window.m_imageThumbs.decodes() - pasteImageDecodesBefore)
                     .arg(attachment_store::imageLoads() - pasteImageLoadsBefore)
                     .arg(pending_preview::scales() - pastePendingScalesBefore)
                     .arg(pending_preview::originalUses() - pasteOriginalUsesBefore)
                     .arg(pending_preview::thumbnailUses() - pasteThumbnailUsesBefore)
                     .arg(m_window.m_imageThumbs.decodes())
                     .arg(attachment_store::imageLoads());
    }
    if (clipboardBackup != nullptr) {
        QGuiApplication::clipboard()->setMimeData(clipboardBackup); // 所有权交给剪贴板
    }

    // 预览区真的画出来了没有：缩略图排 + 其它文件那几行（几何 + 行数）。
    // 先 `grab()` 一遍：屏幕外的行一次都没画过，`painted=0` 说明不了任何问题
    // （票 05/06 的探针都踩过这一条）。
    const auto reportRows = [&lines](const char *tag, QWidget *area) {
        if (area == nullptr) {
            return;
        }
        const QList<attachment_file_row::AttachmentFileRow *> rows =
            area->findChildren<attachment_file_row::AttachmentFileRow *>(
                QStringLiteral("jiweiFileRow"));
        // 语音那一族（票 10）也在这一区里，但它是**播放条**不是文件行：分开报，
        // 免得"语音成播放条之后 fileRows 少了一条"被读成"附件没画出来"。
        const QList<VoicePlayerRow *> voiceRows =
            area->findChildren<VoicePlayerRow *>(QStringLiteral("jiweiVoicePlayerRow"));
        lines << QStringLiteral("%1 fileRows=%2 voiceRows=%3 geom=%4x%5")
                     .arg(QString::fromLatin1(tag))
                     .arg(rows.size())
                     .arg(voiceRows.size())
                     .arg(area->width())
                     .arg(area->height());
        int rowIndex = 0;
        for (attachment_file_row::AttachmentFileRow *row : rows) {
            // 逐行 `grab()`：屏幕外的行一次都没画过，`painted=0` 说明不了任何问题
            // （票 05/06 的探针都踩过这一条——它们也是这么逼出一次真实绘制的）。
            row->grab();
            // 与卡片那一族的报告**同一份格式**（`describeFileRowLine`）
            lines << describeFileRowLine(
                QStringLiteral("  %1Row[%2]").arg(QString::fromLatin1(tag)).arg(rowIndex++), row,
                area);
        }
        for (VoicePlayerRow *row : voiceRows) {
            row->grab(); // 同上：屏幕外的行要逼出一次真实绘制
            lines << QStringLiteral("  %1VoiceRow[%2] %3 id=%4")
                         .arg(QString::fromLatin1(tag))
                         .arg(rowIndex++)
                         .arg(row->debugSummary())
                         .arg(row->voiceId());
        }
    };
    if (editing) {
        // 编辑卡里那两处：缩略图排（`jiweiEditImageArea`）与其它文件那几行（`jiweiEditFileArea`）
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QWidget *rowWidget =
                m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
            if (rowWidget == nullptr || !rowWidget->property("jiweiRowEditing").toBool()) {
                continue;
            }
            if (auto *area = rowWidget->findChild<ImageStrip *>(QStringLiteral("jiweiEditImageArea"))) {
                area->grab();
                lines << QStringLiteral("editThumbs count=%1 geom=%2x%3")
                             .arg(area->thumbnailCount())
                             .arg(area->width())
                             .arg(area->height());
            }
            if (auto *area = rowWidget->findChild<QWidget *>(QStringLiteral("jiweiEditFileArea"))) {
                area->grab();
                reportRows("edit", area);
            }
            break;
        }
    } else {
        // 预览区（**与快速记录窗同一个控件**）：缩略图排 + 行那一块，两处都逼出一次真实绘制
        m_window.m_inputPreview->grab();
        m_window.m_inputPreview->thumbnailStrip()->grab();
        m_window.m_inputPreview->fileArea()->grab();
        lines << QStringLiteral("previewRow visible=%1")
                     .arg(m_window.m_inputPreview->isVisible() ? 1 : 0);
        lines << QStringLiteral("thumbnails count=%1 geom=%2x%3")
                     .arg(m_window.m_inputPreview->thumbnailStrip()->thumbnailCount())
                     .arg(m_window.m_inputPreview->thumbnailStrip()->width())
                     .arg(m_window.m_inputPreview->thumbnailStrip()->height());
        // "最多 3 行、超出的在预览区里自己滚"（用户点名）：滚动区多高、要不要滚、
        // 内容本身多高——三个数一起报，判据才是"真的滚起来了"而不是"看着像"。
        if (QScrollArea *scroll = m_window.m_inputPreview->thumbnailScroll()) {
            lines << QStringLiteral("thumbsScroll height=%1 contentHeight=%2 scrollRange=%3 "
                                    "scrollbar=%4")
                         .arg(scroll->height())
                         .arg(m_window.m_inputPreview->thumbnailStrip()->height())
                         .arg(scroll->verticalScrollBar() != nullptr
                                  ? scroll->verticalScrollBar()->maximum()
                                  : 0)
                         .arg(scroll->verticalScrollBar() != nullptr
                                      && scroll->verticalScrollBar()->isVisible()
                                  ? 1
                                  : 0);
        }
        reportRows("input", m_window.m_inputPreview->fileArea());
    }

    // 行内编辑态时再点一次**保存**（走的就是编辑卡上那颗按钮）：拖进来的附件必须真的存得下来，
    // 而且图片照旧复制进数据目录、引用型（视频/其它文件）**不复制**（规格第 3/5 条 / ADR-0032）。
    // 添加面板那一路不写盘（那里的落盘在"保存"按钮上，由别的探针验），所以这一条只在编辑态跑。
    if (editing) {
        if (m_window.m_editSaveButton != nullptr) {
            m_window.m_editSaveButton->click();
            settle();
            lines << QStringLiteral("saved=1 editingRow=%1").arg(m_window.m_edit.index());
        } else {
            lines << QStringLiteral("saved=0（没有编辑卡可保存）");
        }
        lines << QStringLiteral("storedRows=%1").arg(m_window.m_rows.size());
        int rowIndex = 0;
        for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
            lines << QStringLiteral("  row[%1] content=%2 attachments=%3")
                         .arg(rowIndex++)
                         .arg(QString(row.content).replace(QLatin1Char('\n'), QLatin1Char('/')))
                         .arg(row.attachments.size());
            int attachmentIndex = 0;
            for (const TimelineAttachment &attachment : row.attachments) {
                lines << QStringLiteral("    attachment[%1] kind=%2 path=%3")
                             .arg(attachmentIndex++)
                             .arg(QLatin1String(attachment_kinds::kindName(attachment.kind)))
                             .arg(attachment.path);
            }
        }
    }

    writeProbeReport(file, lines);
}


// ===== debugPendingPreview =====
void TimelineProbes::debugPendingPreview(const QString &file, int count)
{
    if (m_window.m_inputEdit == nullptr) {
        writeProbeReport(file, {QStringLiteral("missing inputEdit")});
        QCoreApplication::exit(0);
        return;
    }
    debugOpenInputPanel();
    {
        // 面板刚展开：等布局量一次（与 `--timeline-images` 那条探针 800ms 的约定同义）。
        QEventLoop loop;
        QTimer::singleShot(200, &loop, &QEventLoop::quit);
        loop.exec();
    }

    QStringList lines;
    lines << QStringLiteral("added=%1 image=1280x720").arg(count);
    const int rebuildsStart = m_window.m_inputPreview->previewRebuilds();
    const int decodesStart = m_window.m_imageThumbs.decodes();
    const int loadsStart = attachment_store::imageLoads();
    const int scalesStart = pending_preview::scales();
    const int originalUsesStart = pending_preview::originalUses();
    const int thumbUsesStart = pending_preview::thumbnailUses();
    const int thumbWidgetsCreatedStart = image_strip_probe::created();
    const int thumbWidgetsRemovedStart = image_strip_probe::removed();
    int lastThumbWidgetsCreated = thumbWidgetsCreatedStart;
    int lastThumbWidgetsRemoved = thumbWidgetsRemovedStart;

    const QMimeData *originalClipboard = QGuiApplication::clipboard()->mimeData();
    QMimeData *clipboardBackup = nullptr;
    if (originalClipboard != nullptr) {
        clipboardBackup = new QMimeData;
        for (const QString &format : originalClipboard->formats()) {
            clipboardBackup->setData(format, originalClipboard->data(format));
        }
    }

    qint64 totalMicros = 0;
    for (int index = 0; index < count; ++index) {
        // 造图在计时之外：要量的是"收下一张 + 预览重装"这一段（与用户按下粘贴同一条路）。
        QImage image(1280, 720, QImage::Format_ARGB32);
        image.fill(QColor::fromHsv((index * 53) % 360, 110, 240));
        QGuiApplication::clipboard()->setImage(image);
        QElapsedTimer timer;
        timer.start();
        m_window.m_inputEdit->paste();
        const qint64 micros = timer.nsecsElapsed() / 1000;
        totalMicros += micros;
        const int createdNow = image_strip_probe::created();
        const int removedNow = image_strip_probe::removed();
        lines << QStringLiteral("add[%1] micros=%2 previewRebuilds=%3 pendingScales=%4 "
                                "previewOriginalUses=%5 previewThumbnailUses=%6 "
                                "thumbWidgetsCreated=%7 thumbWidgetsRemoved=%8")
                     .arg(index)
                     .arg(micros)
                     .arg(m_window.m_inputPreview->previewRebuilds() - rebuildsStart)
                     .arg(pending_preview::scales() - scalesStart)
                     .arg(pending_preview::originalUses() - originalUsesStart)
                     .arg(pending_preview::thumbnailUses() - thumbUsesStart)
                     .arg(createdNow - lastThumbWidgetsCreated)
                     .arg(removedNow - lastThumbWidgetsRemoved);
        lastThumbWidgetsCreated = createdNow;
        lastThumbWidgetsRemoved = removedNow;
    }
    // 删一项：走与缩略图右上角 × 相同的入口（改前是"改列表 + setPending 整排重装"）。
    // 判据：改后只拆 1 个缩略图控件；改前会拆掉并重建其余 N-1 个。
    if (count >= 2 && !m_window.m_pendingAttachments.isEmpty()) {
        const QString removeKey = pendingAttachmentKey(m_window.m_pendingAttachments.first());
        const int createdBeforeRemove = image_strip_probe::created();
        const int removedBeforeRemove = image_strip_probe::removed();
        const int rebuildsBeforeRemove = m_window.m_inputPreview->previewRebuilds();
        const int removesBeforeRemove = m_window.m_inputPreview->previewRemoves();
        const bool removed = m_window.removePendingFromPanel(removeKey);
        lines << QStringLiteral("remove[0] removed=%1 thumbWidgetsCreated=%2 thumbWidgetsRemoved=%3 "
                                "previewRebuilds=%4 previewRemoves=%5 thumbs=%6")
                     .arg(removed ? 1 : 0)
                     .arg(image_strip_probe::created() - createdBeforeRemove)
                     .arg(image_strip_probe::removed() - removedBeforeRemove)
                     .arg(m_window.m_inputPreview->previewRebuilds() - rebuildsBeforeRemove)
                     .arg(m_window.m_inputPreview->previewRemoves() - removesBeforeRemove)
                     .arg(m_window.m_inputPreview->thumbnailStrip()->thumbnailCount());
    }

    if (clipboardBackup != nullptr) {
        QGuiApplication::clipboard()->setMimeData(clipboardBackup);
    }

    lines << QStringLiteral("total micros=%1 previewRebuilds=%2 imageDecodes=%3 imageLoads=%4 "
                            "pendingScales=%5 previewOriginalUses=%6 previewThumbnailUses=%7 "
                            "thumbWidgetsCreated=%8 thumbWidgetsRemoved=%9 previewInserts=%10 "
                            "previewRemoves=%11")
                 .arg(totalMicros)
                 .arg(m_window.m_inputPreview->previewRebuilds() - rebuildsStart)
                 .arg(m_window.m_imageThumbs.decodes() - decodesStart)
                 .arg(attachment_store::imageLoads() - loadsStart)
                 .arg(pending_preview::scales() - scalesStart)
                 .arg(pending_preview::originalUses() - originalUsesStart)
                 .arg(pending_preview::thumbnailUses() - thumbUsesStart)
                 .arg(image_strip_probe::created() - thumbWidgetsCreatedStart)
                 .arg(image_strip_probe::removed() - thumbWidgetsRemovedStart)
                 .arg(m_window.m_inputPreview->previewInserts())
                 .arg(m_window.m_inputPreview->previewRemoves());
    writeProbeReport(file, lines);
    QCoreApplication::exit(0);
}


// ===== debugStartEdit =====
void TimelineProbes::debugStartEdit()
{
    // 走右键菜单"编辑"的同一条路径（截图核对"编辑卡片真的画出来"）。
    //
    // 优先挑**本来没有附件缩略图**的第一条可见记录：用户报的两个场景里，"无附件 → 插入一项"
    // 是最容易暴露"缩略图区没重建/没显示"的那一个（有附件的那条即使新区是空的，也还有旧图
    // 撑着看不出来）。找不到那样的记录时才退回第一条可见记录。
    if (!m_window.m_rows.isEmpty() && !m_window.m_edit.active()) {
        TimelineFilter filter;
        filter.search = m_window.m_search;
        filter.type = m_window.m_filterType;
        filter.startDate = m_window.m_startDate;
        filter.endDate = m_window.m_endDate;
        filter.descending = m_window.m_descending;
        const QList<TimelineRow> visible = visibleTimelineRows(m_window.m_rows, filter);
        int chosen = visible.isEmpty() ? m_window.m_rows.first().index : visible.first().index;
        for (const TimelineRow &row : visible) {
            if (thumbnailAttachments(row.attachments).isEmpty()) {
                chosen = row.index;
                break;
            }
        }
        m_window.startEdit(chosen);
    }
}


// ===== debugEditProbe =====
void TimelineProbes::debugEditProbe(const QString &action, const QString &file, const QString &pngFile,
                                    const QString &videoPath, const QString &filePath)
{
    // 一条"用户点取消/保存"的完整回放：进编辑态（右键菜单"编辑"的同一条路径）→
    // 点真实按钮 → **让事件循环跑过两拍** → 把内容列的控件树写出来。
    //
    // 为什么要写成树而不是只看第一行几何：退出编辑走的是"退役旧行 → 重建新行"，出问题时
    // 肉眼看到的"堆叠/列表不见"至少有三种成因，证据各不同——
    //   A. 布局项数**与在册行数不符**（替代行没被挂上：实测布局项 0 个、内容列高度 0）；
    //   B. 布局里真有两行（同一主键出现两次，或某行没被隐藏）；
    //   C. 旧行被 `setParent(nullptr)` 甩成了游离的顶层小窗（`topLevelRows` > 0）。
    // 只报第一行几何的 `--debug-dump-timeline` 这三种都看不出来。
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);

    // 一行的全部可读状态：主键、几何、隐藏、布局下标、以及卡片里所有 QLabel 的文本
    //（文本是"这一行到底是改前还是改后"的唯一判据——只看主键分不清"没更新"与"是另一张卡"）。
    const auto dumpRows = [this, &stream](const QString &tag) {
        const QList<QWidget *> children =
            m_window.m_listContainer->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
        stream << QStringLiteral("[%1] layoutItems=%2 mountedRows=%3 pool=%4 "
                                 "containerChildren=%5 containerH=%6 contentH=%7 range=%8 "
                                 "scrollValue=%9 editingRow=%10")
                      .arg(tag)
                      .arg(m_window.m_listLayout->count())
                      .arg(m_window.visibleRowCount())
                      .arg(m_window.m_rowHost.pooledCount())
                      .arg(children.size())
                      .arg(m_window.m_listContainer->height())
                      .arg(m_window.m_scroll->widget() != nullptr ? m_window.m_scroll->widget()->height() : -1)
                      .arg(m_window.m_scroll->verticalScrollBar()->maximum())
                      .arg(m_window.m_scroll->verticalScrollBar()->value())
                      .arg(m_window.m_edit.index())
               << "\n";
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QLayoutItem *item = m_window.m_listLayout->itemAt(i);
            QWidget *widget = item != nullptr ? item->widget() : nullptr;
            if (widget == nullptr) {
                continue;
            }
            const QPoint topLeft = widget->mapTo(m_window.m_listContainer, QPoint(0, 0));
            QStringList labels;
            for (QLabel *label : widget->findChildren<QLabel *>()) {
                if (!label->text().isEmpty()) {
                    labels << label->text();
                }
            }
            stream << QStringLiteral("[%1] layout[%2] ptr=%3 key=%4 at=%5,%6 %7x%8 hidden=%9 "
                                     "editShape=%10")
                          .arg(tag)
                          .arg(i)
                          .arg((quintptr)widget)
                          .arg(widget->property("jiweiRowKey")
                                   .toString()
                                   .replace(QLatin1Char('\n'), QLatin1Char('/')))
                          .arg(topLeft.x())
                          .arg(topLeft.y())
                          .arg(widget->width())
                          .arg(widget->height())
                          .arg(widget->isHidden() ? 1 : 0)
                          .arg(widget->property("jiweiRowEditing").toBool() ? 1 : 0)
                   << "\n";
        }
        // 容器子控件里"没进布局"的那些（退役中/幽灵）：它们若还可见，就是"叠在一起"的直接证据
        for (QWidget *child : children) {
            if (m_window.m_listLayout->indexOf(child) >= 0) {
                continue;
            }
            const QPoint topLeft = child->mapTo(m_window.m_listContainer, QPoint(0, 0));
            stream << QStringLiteral("[%1] orphan key=%2 at=%3,%4 %5x%6 hidden=%7 visible=%8 "
                                     "parentOk=%9 editText=%10")
                          .arg(tag)
                          .arg(child->property("jiweiRowKey")
                                   .toString()
                                   .replace(QLatin1Char('\n'), QLatin1Char('/')))
                          .arg(topLeft.x())
                          .arg(topLeft.y())
                          .arg(child->width())
                          .arg(child->height())
                          .arg(child->isHidden() ? 1 : 0)
                          .arg(child->isVisible() ? 1 : 0)
                          .arg(child->parentWidget() == m_window.m_listContainer ? 1 : 0)
                          .arg(child->findChildren<QTextEdit *>().isEmpty() ? 0 : 1)
                   << "\n";
        }
        stream.flush();
    };

    // `-verify`：点击之后先记一份界面状态，再强制整份 `reload()`，两份逐字比较。
    // 判据是"写完只补一行"与"整份重读"必须等价（行身份/顺序/总高/滚动位置/池子）。
    // 它只用于验收（会额外读一次盘），普通跑法不加这个后缀。
    const auto stateSignature = [this]() {
        quint64 digest = kTimelineDigestSeed;
        for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
            digest = timelineEntryDigest(digest, row.index, row.timestamp, row.type, row.content,
                                         row.attachments);
        }
        QStringList visible;
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QLayoutItem *item = m_window.m_listLayout->itemAt(i);
            QWidget *widget = item != nullptr ? item->widget() : nullptr;
            if (widget == nullptr || widget->isHidden()) {
                continue;
            }
            const QPoint topLeft = widget->mapTo(m_window.m_listContainer, QPoint(0, 0));
            visible << QStringLiteral("%1@%2,%3+%4")
                           .arg(widget->property("jiweiRowKey").toString().replace(QLatin1Char('\n'), QLatin1Char('/')))
                           .arg(topLeft.x())
                           .arg(topLeft.y())
                           .arg(widget->height());
        }
        return QStringLiteral("rows=%1 digest=%2 plan=%3 planTotal=%4 containerH=%5 contentH=%6 "
                              "range=%7 scroll=%8 pool=%9 visible=%10")
            .arg(m_window.m_rows.size())
            .arg(digest)
            .arg(m_window.m_rowPlan.size())
            .arg(m_window.m_rowPlanTotalHeight)
            .arg(m_window.m_listContainer->height())
            .arg(m_window.m_scroll->widget() != nullptr ? m_window.m_scroll->widget()->height() : -1)
            .arg(m_window.m_scroll->verticalScrollBar()->maximum())
            .arg(m_window.m_scroll->verticalScrollBar()->value())
            .arg(m_window.m_rowHost.pooledCount())
            .arg(visible.join(QLatin1Char('|')));
    };

    stream << "action=" << action << "\n";
    stream << "rowsBefore=" << m_window.m_rows.size()
           << " editingRowBefore=" << m_window.m_edit.index()
           << " inputPanelVisible=" << (m_window.m_inputPanel->isVisible() ? 1 : 0)
           << " geometryReady=" << (m_window.m_listContainer->height() > 1 ? 1 : 0) << "\n";
    // 这一下点击（保存 / 取消槽）前后各取一次仪表：架构审查候选 03 的判据是
    // **取消不读盘、不整份重排**（loadRowsDelta=0、rebuildDelta=0），保存只补一行。
    // 基线要在**进编辑态之后**取：`startEdit()` 自己那次 `rebuildList()` 不算点击的账。
    int reloadsBeforeClick = 0;
    int loadRowsBeforeClick = 0;
    int rebuildsBeforeClick = 0;
    qint64 actionMicros = -1;
    QElapsedTimer actionTimer;
    // 自写之后对齐监视器基线的那一下（架构审查候选 10）：save 成功走
    // `rebase(goalsPath, savedStamp)`，应当只 stat、不读内容。判据是 `rebaseReads=0`
    // 与 `rebaseMicros` 从"整份 readAll + FNV"降到"一次 QFileInfo"。
    qint64 rebaseMicros = -1;
    int rebaseReads = -1;
    int rebaseStamps = -1;
    const auto captureRebase = [this, &rebaseMicros, &rebaseReads, &rebaseStamps]() {
        const Watcher *watcher = m_window.m_context.watcher;
        if (watcher == nullptr) {
            return;
        }
        rebaseMicros = watcher->lastRebaseMicros();
        rebaseReads = watcher->lastRebaseReads();
        rebaseStamps = watcher->lastRebaseStamps();
    };

    debugStartEdit(); // 进编辑态（两颗按钮这时才有指向）；已经在编辑态时它是空操作
    // 改内容再保存：这样才能判定"保存到底写没写进去"（不改内容的话，写与不写都有同样的
    // 时间戳/内容，报告上分不出来）。`<action>` 写成 `save-edit` 就打开这个分支。
    const bool renameFirst = action.startsWith(QStringLiteral("save-edit"));
    if (renameFirst && m_window.m_editTextEdit != nullptr) {
        m_window.m_editTextEdit->setPlainText(QStringLiteral("探针改写的内容 %1").arg(QDateTime::currentMSecsSinceEpoch()));
        stream << "renamedTo=" << m_window.m_editTextEdit->toPlainText() << "\n";
    }
    // `...-video`：把"用户挑了一个视频之后"那一段跑一遍（归类 → 入队 → 预览 → 落盘）。
    // 路径由 `--video-file` 给；走的正是"点添加附件"那条回调的后半段（`pendingFromFiles`），
    // 所以它验的是**视频真的能挂上、能存下来、而且不复制进数据目录**。票 03 起添加入队
    // **不在 UI 线程抽帧**：这里量"添加入队 + 重建"那一段（帧由预览的异步档去取）。
    if (action.contains(QStringLiteral("-video")) && !videoPath.isEmpty()) {
        QElapsedTimer addTimer;
        addTimer.start();
        const attachment_pipeline::PickedFiles picked =
            attachment_pipeline::pendingFromFiles({videoPath});
        m_window.m_edit.mutablePendingAttachments().append(picked.pending);
        stream << "injectedVideos=" << picked.pending.size() << " videoPath=" << videoPath << "\n";
        m_window.rebuildList();
        stream << "injectVideoMicros=" << (addTimer.nsecsElapsed() / 1000) << "\n";
    }
    // `...-file`：同上，但加的是一个**其它文件**（路径由 `--file-attachment` 给）。
    // 它验的是票 06 那条验收的**数据那一半**："挂上一个 docx / FreeMind 导图存得下来，
    // 而且不复制进数据目录（引用型）"——界面那一半见卡片上的文件行。
    if (action.contains(QStringLiteral("-file")) && !filePath.isEmpty()) {
        const attachment_pipeline::PickedFiles picked =
            attachment_pipeline::pendingFromFiles({filePath});
        m_window.m_edit.mutablePendingAttachments().append(picked.pending);
        stream << "injectedFiles=" << picked.pending.size() << " filePath=" << filePath << "\n";
        m_window.rebuildList();
    }
    // `...-image`：把"用户选完图片之后"那一段跑一遍（入队 → 预览 → 保存落盘）。
    // 文件对话框是阻塞模态、探针点不了，所以这一段单独驱动；入队用的就是"点添加附件"那条
    // 回调里的那两句（`m_edit.mutablePendingAttachments().append` + `rebuildList()`），不另写一份。
    if (action.contains(QStringLiteral("-image"))) {
        QImage probe(240, 160, QImage::Format_ARGB32);
        probe.fill(QColor(0x3B, 0x82, 0xF6));
        {
            QPainter painter(&probe);
            painter.fillRect(0, 0, 60, 60, QColor(0xEF, 0x44, 0x44));
            painter.end();
        }
        m_window.m_edit.mutablePendingAttachments().append(pendingImage(probe));
        stream << "injectedImages=" << m_window.m_edit.pendingAttachments().size() << "\n";
        // `-remove`：紧接插入再走一次"删掉"，一轮里同时验"加得上"与"删得掉"——这是唯一能
        // 自动化验图片交互的手段（文件对话框点不了）。
        //
        // 注意它**直接改那两个列表**，不走缩略图 × 的回调：那条路现在会弹"确认移除"（自产附件
        // 会连带删文件，规格第 7 条），而模态框在离屏探针里点不了。这里验的是预览与身份那一段。
        if (action.contains(QStringLiteral("-remove"))) {
            if (!m_window.m_edit.pendingAttachments().isEmpty()) {
                m_window.m_edit.mutablePendingAttachments().removeLast();
            }
            if (!m_window.m_edit.keptAttachments().isEmpty()) {
                m_window.m_edit.mutableKeptAttachments().removeLast();
            }
            stream << "afterRemove new=" << m_window.m_edit.pendingAttachments().size()
                   << " kept=" << m_window.m_edit.keptAttachments().size() << "\n";
            m_window.rebuildList();
        }
        m_window.rebuildList();
        stream << "editTextAfterImage=" << (m_window.m_editTextEdit != nullptr ? m_window.m_editTextEdit->toPlainText() : QStringLiteral("<null>")) << "\n";
    }
    // 视频帧是异步抽的（实现票 03）：先让编辑卡的缩略图排各画一次（第一次绘制只发请求）、
    // 等抽帧线程把帧送回来，再读 `frame=`；否则读到的是"还在路上"的假阴性。顺带记下帧回来
    // **之前 / 之后**的几何与同步标记：几何必须一字不变（只换这一格、不重排）。
    if (action.contains(QStringLiteral("-video"))) {
        const auto describeThumb = [](QWidget *thumb) {
            return QStringLiteral("%1x%2 frame=%3 sync=%4")
                .arg(thumb->width())
                .arg(thumb->height())
                .arg(thumb->property("jiweiVideoFrameOk").toBool() ? 1 : 0)
                .arg(thumb->property("jiweiVideoSync").toBool() ? 1 : 0);
        };
        QStringList before;
        QStringList after;
        QList<QWidget *> videos;
        for (QWidget *rowWidget : std::as_const(m_probeRowWidgets)) {
            if (!rowWidget->property("jiweiRowEditing").toBool()) {
                continue;
            }
            if (auto *area = rowWidget->findChild<ImageStrip *>(QStringLiteral("jiweiEditImageArea"))) {
                area->grab(); // 第一次绘制：只发请求、画占位
                videos = area->findChildren<QWidget *>(QStringLiteral("jiweiVideoThumb"));
                for (QWidget *thumb : std::as_const(videos)) {
                    before << describeThumb(thumb);
                }
            }
        }
        QElapsedTimer frameTimer;
        frameTimer.start();
        while (m_window.m_videoThumbs.busy() && frameTimer.elapsed() < 15000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(2);
        }
        for (QWidget *thumb : std::as_const(videos)) {
            after << describeThumb(thumb);
        }
        stream << QStringLiteral("editVideoAsync before=[%1] after=[%2] waitMs=%3 pending=%4")
                      .arg(before.join(QStringLiteral(" | ")))
                      .arg(after.join(QStringLiteral(" | ")))
                      .arg(frameTimer.elapsed())
                      .arg(m_window.m_videoThumbs.busy() ? 1 : 0)
               << "\n";
    }
    // 编辑卡里缩略图区的几何：判据是"真的画出来了"——控件在、`ImageStrip` 的缩略图数量与
    // 手上的附件一致、缩略图区高度 >= 缩略图高度（被裁掉时这几个数字立刻露馅）。
    // `-image` 与 `-video` 都走这一段（两种附件的"预览当场出现"是同一条判据）。
    if (action.contains(QStringLiteral("-image")) || action.contains(QStringLiteral("-video"))
        || action.contains(QStringLiteral("-file"))) {
        for (QWidget *rowWidget : std::as_const(m_probeRowWidgets)) {
            if (!rowWidget->property("jiweiRowEditing").toBool()) {
                continue;
            }
            const QPoint rowAt = rowWidget->mapTo(m_window.m_listContainer, QPoint(0, 0));
            stream << QStringLiteral("editRow at=%1,%2 %3x%4")
                          .arg(rowAt.x())
                          .arg(rowAt.y())
                          .arg(rowWidget->width())
                          .arg(rowWidget->height())
                   << "\n";
            if (auto *area = rowWidget->findChild<ImageStrip *>(QStringLiteral("jiweiEditImageArea"))) {
                stream << QStringLiteral("  imageArea geom=%1x%2 minHint=%3x%4 thumbs=%5 "
                                         "kept=%6 new=%7")
                              .arg(area->width())
                              .arg(area->height())
                              .arg(area->minimumSizeHint().width())
                              .arg(area->minimumSizeHint().height())
                              .arg(area->thumbnailCount())
                              .arg(m_window.m_edit.keptAttachments().size())
                              .arg(m_window.m_edit.pendingAttachments().size())
                       << "\n";
                QStringList thumbGeom;
                for (QWidget *t : area->findChildren<QWidget *>()) {
                    if (t->parentWidget() == area) {
                        thumbGeom << QStringLiteral("%1x%2@%3,%4")
                                         .arg(t->width())
                                         .arg(t->height())
                                         .arg(t->x())
                                         .arg(t->y());
                    }
                }
                stream << "  thumbs geom=" << thumbGeom.join(QStringLiteral(" ")) << "\n";
                // 视频那几张的时长角标（与卡片上同一套判定：探针要能说"0:06 真的画出来了"）
                for (QWidget *thumb : area->findChildren<QWidget *>(
                         QStringLiteral("jiweiVideoThumb"))) {
                    stream << QStringLiteral("  editVideoThumb frame=%1 badge=%2 sync=%3 path=%4")
                                  .arg(thumb->property("jiweiVideoFrameOk").toBool() ? 1 : 0)
                                  .arg(thumb->property("jiweiVideoBadge").toString())
                                  .arg(thumb->property("jiweiVideoSync").toBool() ? 1 : 0)
                                  .arg(thumb->property("jiweiAttachmentPath").toString())
                           << "\n";
                }
            }
            // 编辑卡里"其它文件"那几行（票 06）：判据是"真的画出来了 + 名字与大小对得上"。
            if (auto *fileArea =
                    rowWidget->findChild<QWidget *>(QStringLiteral("jiweiEditFileArea"))) {
                const QList<QWidget *> rows =
                    fileArea->findChildren<QWidget *>(QStringLiteral("jiweiFileRow"));
                stream << QStringLiteral("  fileArea geom=%1x%2 rows=%3")
                              .arg(fileArea->width())
                              .arg(fileArea->height())
                              .arg(rows.size())
                       << "\n";
                for (QWidget *fileRow : rows) {
                    const auto *nameLabel =
                        fileRow->findChild<QLabel *>(QStringLiteral("jiweiFileName"));
                    const auto *sizeLabel =
                        fileRow->findChild<QLabel *>(QStringLiteral("jiweiFileSize"));
                    stream << QStringLiteral("  editFileRow geom=%1x%2 icon=%3 role=%4 name=%5 size=%6 "
                                             "path=%7 painted=%8")
                                  .arg(fileRow->width())
                                  .arg(fileRow->height())
                                  .arg(fileRow->property("jiweiFileRowIcon").toString())
                                  .arg(fileRow->property("jiweiFileRowRole").toString())
                                  .arg(nameLabel != nullptr ? nameLabel->text() : QString())
                                  .arg(sizeLabel != nullptr ? sizeLabel->text() : QString())
                                  .arg(fileRow->property("jiweiFileRowPath").toString())
                                  .arg(fileRowPaints(fileRow))
                           << "\n";
                }
            }
        }
    }
    QPushButton *button = action.startsWith(QStringLiteral("save")) ? m_window.m_editSaveButton
                                                                   : m_window.m_editCancelButton;
    stream << "buttonFound=" << (button != nullptr ? 1 : 0) << "\n";
    stream << "editingRow=" << m_window.m_edit.index() << "\n";
    dumpRows(QStringLiteral("in-edit"));

    const auto grabTo = [this](const QString &path) {
        if (!path.isEmpty()) {
            m_window.grab().save(path);
        }
    };
    // `<png>` 是"退出编辑之后"，`-before` 兄弟文件是"还在编辑态"（两张图对着看最直观）
    const auto siblingName = [](const QString &path, const QString &suffix) {
        const int dot = path.lastIndexOf(QLatin1Char('.'));
        const int slash = path.lastIndexOf(QLatin1Char('/'));
        if (dot <= slash) {
            return path + suffix + QStringLiteral(".png");
        }
        return path.left(dot) + suffix + path.mid(dot);
    };
    grabTo(siblingName(pngFile, QStringLiteral("-before")));

    // 保存的附件准备在后台：等"写记录"那一拍回来再抓基线（actionMicros 仍只量点击本身）。
    const auto waitForSave = [this]() {
        QElapsedTimer timer;
        timer.start();
        while (m_window.isSavingAttachments() && timer.elapsed() < 15000) {
            QEventLoop loop;
            QTimer::singleShot(10, &loop, &QEventLoop::quit);
            loop.exec();
        }
    };
    reloadsBeforeClick = m_reloadCount;
    loadRowsBeforeClick = m_loadRowsCount;
    rebuildsBeforeClick = m_rebuildCount;
    if (button != nullptr) {
        actionTimer.start();
        button->click(); // 与用户点击同一条信号路径（取消 = cancelEdit，保存 = saveEdit）
        actionMicros = actionTimer.nsecsElapsed() / 1000;
        waitForSave();
        captureRebase(); // 基线对齐发生在槽里：等待之后就是这一次的数字
    } else {
        // 编辑态那一行可能还没画出来（`--timeline-edit` 的时序：窗口刚上屏、布局还没跑）。
        // 等一拍再进一次，别把"没进编辑态"误当成"保存没反应"。
        {
            QEventLoop settle;
            QTimer::singleShot(300, &settle, &QEventLoop::quit);
            settle.exec();
        }
        debugStartEdit();
        button = action == QStringLiteral("save") ? m_window.m_editSaveButton : m_window.m_editCancelButton;
        stream << "buttonFoundAfterSettle=" << (button != nullptr ? 1 : 0) << "\n";
        if (button != nullptr) {
            reloadsBeforeClick = m_reloadCount;
            loadRowsBeforeClick = m_loadRowsCount;
            rebuildsBeforeClick = m_rebuildCount;
            actionTimer.start();
            button->click();
            actionMicros = actionTimer.nsecsElapsed() / 1000;
            waitForSave();
            captureRebase();
        }
    }
    stream << "actionMicros=" << actionMicros
           << " reloadDelta=" << (m_reloadCount - reloadsBeforeClick)
           << " loadRowsDelta=" << (m_loadRowsCount - loadRowsBeforeClick)
           << " rebuildDelta=" << (m_rebuildCount - rebuildsBeforeClick) << "\n";
    // 候选 10 的判据：保存成功后监视器只对齐 goals.json 一份，且**不读内容**。
    // `rebaseReads=1` = 还在走旧的 `rebase(path)`（readAll + FNV）；`0` = 已知指纹那条。
    stream << "rebaseMicros=" << rebaseMicros << " rebaseReads=" << rebaseReads
           << " rebaseStamps=" << rebaseStamps << "\n";
    // 第一拍：按钮的槽（单行补丁 → updateRowWindow，或回落 reload → rebuildList）
    {
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
    }
    dumpRows(QStringLiteral("after-click"));

    if (action.contains(QStringLiteral("-verify"))) {
        // 验收：单行补丁之后的状态 vs 一次完整 reload 之后的状态，逐字相同才算等价。
        const QString patchedState = stateSignature();
        m_window.reload();
        {
            QEventLoop settle;
            QTimer::singleShot(300, &settle, &QEventLoop::quit);
            settle.exec();
        }
        dumpRows(QStringLiteral("after-verify-reload"));
        const QString reloadedState = stateSignature();
        stream << "equivalence=" << (patchedState == reloadedState ? 1 : 0) << "\n";
        if (patchedState != reloadedState) {
            stream << "  patched=" << patchedState << "\n";
            stream << "  reloaded=" << reloadedState << "\n";
        }
    }

    // 第二拍：数据变更监视器 tick 触发的那次 reload（写的盘 1s 内被发现）。**退出编辑后的
    // 画面往往只在这一拍才定型**——只量第一拍正是上一轮判断失误的地方。
    {
        QEventLoop settle;
        QTimer::singleShot(1300, &settle, &QEventLoop::quit);
        settle.exec();
    }
    dumpRows(QStringLiteral("after-watcher"));
    grabTo(pngFile);

    // 游离的顶层小窗（退役走 hide + setParent(nullptr) + deleteLater）：若这里冒出一个
    // 行控件，就是"闪出小窗"那类缺陷——它与"布局里堆了两行"是不同的修法。
    int topLevelRows = 0;
    const QList<QWidget *> topLevels = QApplication::topLevelWidgets();
    for (QWidget *top : topLevels) {
        if (top == &m_window) {
            continue;
        }
        stream << QStringLiteral("topLevel class=%1 title=%2 visible=%3 size=%4x%5 hasRowKey=%6")
                      .arg(QString::fromLatin1(top->metaObject()->className()))
                      .arg(top->windowTitle())
                      .arg(top->isVisible() ? 1 : 0)
                      .arg(top->width())
                      .arg(top->height())
                      .arg(top->property("jiweiRowKey").isValid() ? 1 : 0)
               << "\n";
        if (top->property("jiweiRowKey").isValid()) {
            ++topLevelRows;
        }
    }
    stream << "topLevelRows=" << topLevelRows << "\n";
    stream << "buildRowCount=" << m_buildRowCount << " rebuildCount=" << m_rebuildCount
           << " reloadCount=" << m_reloadCount << " loadRowsCount=" << m_loadRowsCount
           << " watcherReloads=" << m_watcherReloads
           << " rebuildReentries=" << m_rebuildReentries
           << " poolKeys=" << m_window.m_rowHost.pooledKeys().size() << "\n";
    stream.flush();
}


// ===== debugGrowInput =====
void TimelineProbes::debugGrowInput(int lineCount, const QString &file)
{
    // 复现"连着输入时视角一直停在前面"：展开添加面板，往输入框里逐字符投递按键
    // （与真实输入同一时机），记录输入框/内容列高度与外层滚动位置。
    // 期望：输入框随内容长高，且光标行跑出视口时滚动条跟着走（caretInViewport=1）。
    debugOpenInputPanel();
    const int viewportH = m_window.m_scroll->viewport()->height();
    auto caretBottomInViewport = [this]() {
        const QRect caret = m_window.m_inputEdit->cursorRect();
        return m_window.m_inputEdit->viewport()
            ->mapTo(m_window.m_scroll->viewport(), caret.bottomLeft())
            .y();
    };

    QStringList lines;
    lines << QStringLiteral("window=%1x%2 viewportH=%3").arg(m_window.width()).arg(m_window.height()).arg(viewportH);
    lines << QStringLiteral("startEditH=%1 startContentH=%2 startRange=%3 startValue=%4")
                 .arg(m_window.m_inputEdit->height())
                 .arg(m_window.m_scroll->widget() != nullptr ? m_window.m_scroll->widget()->height() : 0)
                 .arg(m_window.m_scroll->verticalScrollBar()->maximum()
                      - m_window.m_scroll->verticalScrollBar()->minimum())
                 .arg(m_window.m_scroll->verticalScrollBar()->value());

    m_window.m_inputEdit->setFocus();
    for (int i = 0; i < lineCount; ++i) {
        const QString chunk =
            QStringLiteral("第%1行：核对时间线添加面板输入框长高之后，光标是否被外层滚动条带进视野。\n")
                .arg(i + 1);
        for (const QChar &ch : chunk) {
            const bool newline = ch == QLatin1Char('\n');
            QKeyEvent press(QEvent::KeyPress, newline ? Qt::Key_Return : 0, Qt::NoModifier,
                            QString(ch));
            QApplication::sendEvent(m_window.m_inputEdit, &press);
        }
        QApplication::processEvents();
        QApplication::processEvents();
    }
    // 布局是逐级冒泡的，让事件循环真正跑一会儿再量终值
    QEventLoop settle;
    QTimer::singleShot(200, &settle, &QEventLoop::quit);
    settle.exec();

    const int caretBottom = caretBottomInViewport();
    const int range = m_window.m_scroll->verticalScrollBar()->maximum()
                      - m_window.m_scroll->verticalScrollBar()->minimum();
    const int value = m_window.m_scroll->verticalScrollBar()->value();
    lines << QStringLiteral("endEditH=%1 endContentH=%2 endRange=%3 endValue=%4 endCaretBottom=%5")
                 .arg(m_window.m_inputEdit->height())
                 .arg(m_window.m_scroll->widget() != nullptr ? m_window.m_scroll->widget()->height() : 0)
                 .arg(range)
                 .arg(value)
                 .arg(caretBottom);
    lines << QStringLiteral("grew=%1").arg(m_window.m_inputEdit->height() > 48 ? 1 : 0);
    lines << QStringLiteral("scrollFollowed=%1").arg(value > 0 ? 1 : 0);
    lines << QStringLiteral("caretInViewport=%1")
                 .arg(caretBottom >= 0 && caretBottom <= viewportH ? 1 : 0);
    QFile out(file);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
}


// ===== debugDumpKindTabs =====
void TimelineProbes::debugDumpKindTabs(const QString &file)
{
    // 这一步把"当前选中档 + 这一档筛出来的行"写下来。判据不是"我点了按钮"，而是
    // **筛出来的分类是否只有这一档那一类**——点对了但筛错了，正是要查的那类缺陷。
    const auto dumpStep = [this](QStringList *lines, const QString &name) {
        // 判据是 `isHidden()`——**控件自己的隐藏位**，正是 `RowHost` 每轮 `setVisible()` 设的那个。
        //
        // 为什么不是另外两种写法（都踩过）：
        //   `isVisibleTo(容器)`：**不看控件自己的隐藏位**，被剪枝 `hide()` 的行也算"可见"，
        //                       于是五档都报"全部 4 行"（第一版）；
        //   `isVisible()`：要求整条祖先链都可见，而探针这条路窗口没有真正上屏，
        //                  于是五档都报 0 行（第二版）。
        // 而 `isHidden()` 只读那一个标志位，与窗口上没上屏无关。
        //
        // 被剪枝的行**留在布局里**（ADR-0013：切筛选不销毁只隐藏），所以不能拿"在不在布局里"
        // 当判据——那样每一档都会看到全部的行。
        QStringList rows;
        QSet<int> kinds;
        int mismatched = 0;
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QWidget *rowWidget = m_window.m_listLayout->itemAt(i)->widget();
            if (rowWidget == nullptr || rowWidget->isHidden()) {
                continue;
            }
            // 分类与内容直接读行控件上的属性：身份键现在**还含附件**，从键里切出这两段
            // 已经不可靠了（键的格式是口径自己的事，探针不该再实现一遍）。
            const QVariant kindValue = rowWidget->property("jiweiRowType");
            const int kind = kindValue.isValid() ? kindValue.toInt() : -999;
            kinds.insert(kind);
            const bool belongs = m_window.m_filterType == kAllKinds || kind == m_window.m_filterType;
            if (!belongs) {
                ++mismatched;
            }
            rows << QStringLiteral("    kind=%1 belongs=%2 content=%3")
                        .arg(kind)
                        .arg(belongs ? 1 : 0)
                        .arg(QString(rowWidget->property("jiweiRowContent").toString())
                                 .replace(QLatin1Char('\n'), QLatin1Char('/')));
        }
        QStringList kindList;
        for (int k : kinds) {
            kindList << QString::number(k);
        }
        std::sort(kindList.begin(), kindList.end());
        *lines << QStringLiteral("[%1] filter=%2 shownRows=%3 mismatched=%4 kinds={%5}")
                      .arg(name)
                      .arg(m_window.m_filterType)
                      .arg(rows.size())
                      .arg(mismatched)
                      .arg(kindList.join(QLatin1Char(',')));
        lines->append(rows);
    };

    auto *lines = new QStringList;
    auto *index = new int(0);
    auto *timer = new QTimer(this);
    timer->setInterval(300);
    connect(timer, &QTimer::timeout, this, [this, timer, lines, index, file, dumpStep]() {
        if (*index >= kFilterButtonCount) {
            timer->stop();
            QFile out(file);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                out.write(lines->join(QLatin1Char('\n')).toUtf8());
                out.write("\n");
            }
            QCoreApplication::exit(0);
            return;
        }
        const int i = *index;
        m_window.m_filterButtons[i]->click(); // 与用户点击同一条路径
        // 档位名字直接读按钮自己的文字——探针报的必须是"界面上那一档"，
        // 而不是探针另抄一份的名单（抄一份就可能与界面不一致）。
        dumpStep(lines, m_window.m_filterButtons[i]->text());
        ++(*index);
    });
    timer->start();
}


// ===== debugDumpRowOrder =====
void TimelineProbes::debugDumpRowOrder(const QString &file)
{
    QStringList lines;
    lines << QStringLiteral("descending=%1").arg(m_window.m_descending ? 1 : 0);
    lines << QStringLiteral("dataRows=%1").arg(m_window.m_rows.size());

    // 期望顺序（纯函数）与控件实际顺序各写一份，两者不一致就是挂载/复用的问题
    TimelineFilter filter;
    filter.search = m_window.m_search;
    filter.type = m_window.m_filterType;
    filter.startDate = m_window.m_startDate;
    filter.endDate = m_window.m_endDate;
    filter.descending = m_window.m_descending;
    const QList<TimelineRow> expected = visibleTimelineRows(m_window.m_rows, filter);
    for (int i = 0; i < expected.size(); ++i) {
        lines << QStringLiteral("expect[%1]=%2 ts=%3")
                     .arg(i)
                     .arg(expected.at(i).content)
                     .arg(expected.at(i).timestamp);
    }

    // 控件顺序 = 布局里 QWidget 项的出现顺序
    int slot = 0;
    for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
        QWidget *rowWidget = m_window.m_listLayout->itemAt(i)->widget();
        if (rowWidget == nullptr) {
            continue;
        }
        const QStringList images = rowWidget->property("jiweiRowImages").toStringList();
        // `content=` 单独报一段：身份键现在**还含附件**，"内容"不能再靠切键得到
        // （换行照旧换成 `/`，让一条记录不跨行）。
        lines << QStringLiteral("mounted[%1]=%2 images=%3 content=%4")
                     .arg(slot)
                     .arg(rowWidget->property("jiweiRowKey").toString().replace(QLatin1Char('\n'),
                                                                               QLatin1Char('/')))
                     .arg(images.size())
                     .arg(QString(rowWidget->property("jiweiRowContent").toString())
                              .replace(QLatin1Char('\n'), QLatin1Char('/')));
        ++slot;
    }
    lines << QStringLiteral("mountedCount=%1").arg(slot);

    QFile out(file);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
}


// ===== debugResetProbe =====
void TimelineProbes::debugResetProbe(const QString &file){    // 复现"点重置一闪而过的小窗"：先让两个选择器都有值（重置才会真的走完整条路径），
    // 再点重置并按 2ms 连拍 100ms，看月历弹窗有没有被拉起。
    m_window.m_startPicker->setSelectedDate(QDate(2026, 10, 5));
    m_window.m_endPicker->setSelectedDate(QDate(2026, 10, 6));
    m_window.m_startDate = m_window.m_startPicker->selectedDate();
    m_window.m_endDate = m_window.m_endPicker->selectedDate();
    m_window.rebuildList();

    const auto popupList = [this]() {
        QStringList names;
        for (QWidget *widget : QApplication::topLevelWidgets()) {
            if (widget->isVisible() && widget->windowType() != Qt::ToolTip
                && widget->windowType() != Qt::Tool) {
                names << QStringLiteral("%1[%2]%3x%4@%5,%6")
                             .arg(QString::fromLatin1(widget->metaObject()->className()))
                             .arg(widget->windowTitle().isEmpty() ? QStringLiteral("-")
                                                                  : widget->windowTitle())
                             .arg(widget->width())
                             .arg(widget->height())
                             .arg(widget->x())
                             .arg(widget->y());
            }
        }
        return names;
    };
    const auto popupVisibleCount = [&popupList]() { return popupList().size(); };

    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    const int before = popupVisibleCount();
    stream << "beforePopups=" << before << " " << popupList().join(QStringLiteral(" | ")) << "\n";
    stream << "startDate=" << m_window.m_startPicker->selectedDate().toString(Qt::ISODate)
           << " endDate=" << m_window.m_endPicker->selectedDate().toString(Qt::ISODate) << "\n";

    m_window.m_resetButton->click(); // 触发 clicked，走与真实点击完全相同的槽

    int maxPopups = before;
    QStringList samples;
    QStringList firstExtra;
    for (int i = 0; i < 100; ++i) { // 100 次 * 2ms = 200ms
        const QStringList now = popupList();
        maxPopups = qMax(maxPopups, int(now.size()));
        samples << QString::number(now.size());
        if (firstExtra.isEmpty() && now.size() > before) {
            firstExtra = now;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
    }
    stream << "maxPopups=" << maxPopups << "\n";
    stream << "firstExtra=" << firstExtra.join(QStringLiteral(" | ")) << "\n";
    stream << "samples=" << samples.join(QLatin1Char(',')) << "\n";
    stream << "afterStartDate=" << m_window.m_startPicker->selectedDate().toString(Qt::ISODate)
           << " afterEndDate=" << m_window.m_endPicker->selectedDate().toString(Qt::ISODate) << "\n";
    stream.flush();
    out.close();
    QCoreApplication::exit(0);
}


// ===== debugDumpCalendar =====
void TimelineProbes::debugDumpCalendar(const QString &pngFile, const QString &textFile, QDate month)
{
    m_window.m_startPicker->debugDumpCalendar(pngFile, textFile, month);
    QCoreApplication::exit(0);
}


// ===== debugSetStartDate =====
void TimelineProbes::debugSetStartDate(const QDate &date)
{
    m_window.m_startPicker->setSelectedDate(date);
    m_window.m_startDate = date;
    m_window.rebuildList();
}


// ===== missingRowsInLayout =====
QVector<TimelineProbes::LayoutMissingRow> TimelineProbes::missingRowsInLayout() const
{
    QVector<LayoutMissingRow> found;
    for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
        QWidget *card =
            m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
        if (card == nullptr || card->isHidden()) {
            continue;
        }
        LayoutMissingRow marked;
        marked.card = card;
        const QList<attachment_file_row::AttachmentFileRow *> rows =
            card->findChildren<attachment_file_row::AttachmentFileRow *>(
                QStringLiteral("jiweiFileRow"));
        for (attachment_file_row::AttachmentFileRow *row : rows) {
            if (!row->property("jiweiFileRowExists").toBool()) {
                marked.rows.append(row);
            }
        }
        if (!marked.rows.isEmpty()) {
            found.append(marked);
        }
    }
    return found;
}


// ===== visibleFileRowCount =====
int TimelineProbes::visibleFileRowCount() const
{
    int count = 0;
    for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
        QWidget *card =
            m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
        if (card != nullptr && !card->isHidden()) {
            count += int(card->findChildren<QWidget *>(QStringLiteral("jiweiFileRow")).size());
        }
    }
    return count;
}


// ===== debugVoiceRecording =====
void TimelineProbes::debugVoiceRecording(const QString &file)
{
    // 票 09 的探针：把"按下录音 → 录音中 → 取消 / 停止"在**真机上**走一遍真的——点的是与用户
    // 同一批按钮（`recordButton()` / `cancelButton()` 就是屏幕上那两颗），不是另写一套动作。
    //
    // 六样判据，每一样错了都是静默的：
    //   1. **录音中三样一起**：按钮上的字变"停止"、已录时长可见**而且在走**、取消可见且可点；
    //   2. **取消不留文件**：`recordings/` 里一个文件都不多。这条尤其要真机验——后端收尾之前
    //      那个文件还锁着，`QFile::remove` 会**静默失败**（实测：stop() 那一刻文件只有 44 字节
    //      且删不掉），所以"删了"这句话只能靠数目录里的文件来证明；
    //   3. **停止 → 待存项**：那一项语音附件当场出现在待存列表里（类别 = 语音、相对路径
    //      `recordings/<id>.m4a`、**文件真的在、而且真的有 AAC 音轨**——见下面 `ftyp`+`mp4a`
    //      那两手），预览里那一行也真的画出来了（图标 + 文件名 + 大小，**exists=1**）；
    //   4. **保存 → 成为这条记录的语音附件**：回读数据里的附件（类别、路径、文件在不在），
    //      而且那一段的文件**不能**被删掉（它是自产、仍被引用）；
    //   5. **从行上移除**（自产要问一句，探针按"点了确认"走）之后，那个文件真的没了、待存
    //      列表里也没了；**取消这一条**（收起面板 / 编辑卡取消）之后，**没人引用的**那一段被丢掉、
    //      已被引用的那一段留着；
    //   6. **两个入口各一颗按钮**（需求第 6 条）：编辑卡里那一轮同样录得成、取消同样不留文件。
    //
    // 另走一遍"没有麦克风"那一档：注入一个**空设备**（唯一碰系统设备的那一步留的口子），
    // 报告里落那句话，并核对"没有产生坏附件"。
    //
    // 时序用**局部事件循环**等（与 `--debug-timeline-drop` / `--debug-timeline-edit-probe`
    // 同一条约定）：录音的开始与收尾各在一个信号上，阻塞 sleep 会把它们全挡在门外。
    QStringList lines;
    setSuppressModals(true); // 失败那一档照样判定与记录文案，只是不弹模态框（离屏探针点不了）

    // 屏幕上真的那颗按钮（会话里登记着；窗口不另存一份）。探针点它 = 与用户点击同一条路径。
    // **只取添加面板那一栏**：行内编辑卡那一栏要到"进了编辑态"才存在（每次建卡重新登记）。
    VoiceRecordBar *const inputBar = m_window.m_voice.bar(voice_recording::EntryPoint::Input);
    if (inputBar == nullptr) {
        writeProbeReport(file, QStringList{QStringLiteral("inputBar=<null>（添加面板没建起来）")});
        QCoreApplication::exit(0);
        return;
    }

    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto filesInRecordings = [this]() {
        return QDir(voice_recording::recordingsPath(m_window.m_context.dataPath)).entryList(QDir::Files).size();
    };
    // 这一段音频**真的是 m4a（而且音轨是 AAC）吗**：
    //   - MP4 家族的文件在第 4~8 字节写着 `ftyp` 这个 box（"扩展名是 .m4a"只说明我们给它起了
    //     这个名字，这一手才是内容层面的证据）；
    //   - AAC 音轨在 `moov` 里的 sample entry 叫 **`mp4a`**（需求第 6 条点名的是 m4a **AAC**，
    //     而这个后端理论上也支持 MP3/ALAC 之类）。ffmpeg 的 mp4 封装默认把 `moov` 写在**文件
    //     末尾**，所以这一手搜的是尾巴那一段（长录音不该整份读进来）。
    const auto isM4aAacFile = [this](const QString &relativePath) {
        QFile audio(attachment_store::dataFileFullPath(m_window.m_context.dataPath, relativePath));
        if (!audio.open(QIODevice::ReadOnly)) {
            return false;
        }
        const QByteArray head = audio.read(4096);
        if (head.size() < 8 || head.mid(4, 4) != QByteArrayLiteral("ftyp")) {
            return false;
        }
        constexpr qint64 kTailBytes = 512 * 1024;
        const qint64 size = audio.size();
        audio.seek(qMax(qint64(0), size - kTailBytes));
        return audio.read(kTailBytes).contains(QByteArrayLiteral("mp4a"));
    };
    // 只要容器那一半（`ftyp`）：报告里分开写，于是"录出了 mp4 但没有 AAC 音轨"这种情形看得见。
    const auto isM4aFile = [&isM4aAacFile, this](const QString &relativePath) {
        QFile audio(attachment_store::dataFileFullPath(m_window.m_context.dataPath, relativePath));
        if (!audio.open(QIODevice::ReadOnly)) {
            return false;
        }
        const QByteArray head = audio.read(12);
        return head.size() >= 8 && head.mid(4, 4) == QByteArrayLiteral("ftyp");
    };
    const auto describeBar = [&lines, this, &filesInRecordings](const QString &tag,
                                                               VoiceRecordBar *bar) {
        if (bar == nullptr) {
            lines << QStringLiteral("%1 bar=<null>").arg(tag);
            return;
        }
        lines << QStringLiteral("%1 target=%2 icon=%3 alert=%4 label=%5 recordEnabled=%6 files=%7")
                     .arg(tag)
                     .arg(bar->property("jiweiVoiceTarget").toString())
                     // 屏幕上画的是那个麦克风（**不换图标**）；"录音"/"停止"退到无障碍名里
                     .arg(QString::fromLatin1(bar->recordIconName()))
                     // 红色 = 正在录（这是这一版唯一的"在录"信号：没有时长、没有取消按钮）
                     .arg(bar->recordIconAlerts() ? 1 : 0)
                     .arg(bar->recordButton()->accessibleName())
                     .arg(bar->recordButton()->isEnabled() ? 1 : 0)
                     .arg(filesInRecordings());
    };
    // 待存列表里那些语音项：几项、路径、文件在不在、多大、**是不是真的 m4a（AAC）**。
    const auto describePending = [&lines, this, &isM4aFile, &isM4aAacFile, &filesInRecordings](
                                     const QString &tag, const QList<PendingAttachment> &list) {
        int voices = 0;
        int bad = 0;
        int m4a = 0;
        int aac = 0;
        qint64 bytes = 0;
        QStringList paths;
        for (const PendingAttachment &item : list) {
            if (item.kind != AttachmentKind::kVoice) {
                continue;
            }
            ++voices;
            paths << item.path;
            const QFileInfo info(attachment_store::dataFileFullPath(m_window.m_context.dataPath, item.path));
            if (!info.exists() || info.size() <= 0) {
                ++bad;
            } else {
                bytes += info.size();
            }
            if (isM4aFile(item.path)) {
                ++m4a;
            }
            if (isM4aAacFile(item.path)) {
                ++aac;
            }
        }
        lines << QStringLiteral("%1 voices=%2 badFiles=%3 m4aFiles=%4 aacFiles=%5 bytes=%6 files=%7 "
                                "paths=%8")
                     .arg(tag)
                     .arg(voices)
                     .arg(bad)
                     .arg(m4a)
                     .arg(aac)
                     .arg(bytes)
                     .arg(filesInRecordings())
                     .arg(paths.join(QLatin1Char(';')));
    };

    // ---- 第 1 轮：添加面板（按下录音 → 录音中：**图标变红**、不换图标不显示时长）----
    debugOpenInputPanel();
    wait(300);
    lines << QStringLiteral("dataPath=%1").arg(m_window.m_context.dataPath);
    lines << QStringLiteral("recordingsBefore=%1").arg(filesInRecordings());
    describeBar(QStringLiteral("idle"), inputBar);

    inputBar->recordButton()->click();
    wait(700);
    describeBar(QStringLiteral("recordingA"), inputBar);
    // 录音中那一屏的样子另存一张（"图标变红"这种观感只有图说得清）
    {
        const QString shot = file + QStringLiteral(".recording.png");
        lines << QStringLiteral("recordingShot=%1 saved=%2").arg(shot).arg(m_window.grab().save(shot) ? 1 : 0);
    }
    wait(500);
    describeBar(QStringLiteral("recordingB"), inputBar);

    // 取消这一段 = **取消整条记录**（界面上没有那颗"取消"按钮了：收起面板 / 取消编辑 / 关窗
    // 三条路都走会话的 `cancel()`）。这里走收起面板那条路，与用户点"取消"是同一个槽。
    m_window.toggleInputPanel();
    wait(900); // 收尾是异步的：删文件发生在后端把这一段收完之后
    lines << QStringLiteral("filesAfterCancel=%1").arg(filesInRecordings());
    debugOpenInputPanel();
    wait(300);
    describeBar(QStringLiteral("afterCancel"), inputBar);

    // ---- 第 2 轮：再录一段 → 停止 → 待存项出现（含预览里那一行）----
    inputBar->recordButton()->click();
    wait(700);
    inputBar->recordButton()->click(); // 同一颗按钮：此刻它是"停止"
    wait(900);
    describeBar(QStringLiteral("afterStop"), inputBar);
    // 录音失败时那句话（探针里不弹框，只记下来）：**"停止之后什么都没有"要先能看出是哪一档**，
    // 否则只能靠猜（这条诊断抓过一个真缺陷：刚录好的文件被当成孤儿删掉了）。
    lines << QStringLiteral("lastRecordingFailure=%1")
                 .arg(m_window.m_voice.lastFailure().isEmpty() ? QStringLiteral("<none>")
                                                      : m_window.m_voice.lastFailure());
    lines << QStringLiteral("lastBackendError=%1|%2")
                 .arg(m_window.m_voice.recorder().lastErrorCode())
                 .arg(m_window.m_voice.recorder().lastBackendMessage());
    describePending(QStringLiteral("pendingAfterStop"), m_window.m_pendingAttachments);
    // 票 10 起语音在待存区里是一条**内联播放条**（`VoicePlayerRow`，与卡片上同一种形态，
    // 保存之前就能听一遍），不再是"图标 + 文件名"那一行——所以这里按播放条那一族报。
    const QList<VoicePlayerRow *> inputVoiceRows =
        m_window.m_inputPreview->fileArea()->findChildren<VoicePlayerRow *>(
            QStringLiteral("jiweiVoicePlayerRow"));
    lines << QStringLiteral("inputVoiceRows=%1").arg(inputVoiceRows.size());
    for (VoicePlayerRow *row : inputVoiceRows) {
        row->grab(); // 屏幕外的行要逼出一次真实绘制
        lines << QStringLiteral("  inputVoiceRow %1 id=%2").arg(row->debugSummary()).arg(row->voiceId());
    }
    // 待存预览那一条**真的能播**：点它那颗播放按钮，等一拍看模型与行上报的状态。
    // （用户报过"预览里没有时长、也点不响，保存后才正常"——根因是待存录音的相对路径
    // 没拼数据目录；这两行是那条的回归判据。）
    if (!inputVoiceRows.isEmpty()) {
        VoicePlayerRow *row = inputVoiceRows.first();
        lines << QStringLiteral("pendingVoiceDurationMs=%1").arg(row->fileDurationMs());
        row->debugClickPlayPause();
        wait(500);
        lines << QStringLiteral("pendingPlay %1").arg(row->debugSummary());
        lines << QStringLiteral("pendingPlayState=%1")
                     .arg(QLatin1String(media_playback::stateName(m_window.playback().state())));
        row->debugClickPlayPause(); // 停回去，保存那一步不受影响
        wait(150);
    }

    // ---- 第 3 轮：保存 → 那一段成为**这条记录的一个语音附件**（回读数据里的附件）----
    if (m_window.m_inputEdit != nullptr) {
        m_window.m_inputEdit->setPlainText(QStringLiteral("录了一段语音（探针）"));
    }
    m_window.saveNewEntry(); // 与添加面板那颗"保存"同一个槽（按钮不在成员里，槽才是那条路径本身）
    {
        // 保存的附件准备在后台：先等写记录那一拍回来，再看盘上的结果（上限只是防呆）。
        QElapsedTimer timer;
        timer.start();
        while (m_window.isSavingAttachments() && timer.elapsed() < 15000) {
            wait(20);
        }
    }
    wait(1300);     // 写盘 + 数据变更监视器那一拍 reload
    describeBar(QStringLiteral("afterSave"), inputBar);
    const auto describeEntryVoices = [&lines, this, &isM4aFile, &isM4aAacFile]() {
        int voices = 0;
        int missing = 0;
        int m4a = 0;
        int aac = 0;
        QStringList paths;
        for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
            for (const TimelineAttachment &attachment : row.attachments) {
                if (attachment.kind != AttachmentKind::kVoice) {
                    continue;
                }
                ++voices;
                paths << attachment.path;
                const QFileInfo info(
                    attachment_store::dataFileFullPath(m_window.m_context.dataPath, attachment.path));
                if (!info.exists() || info.size() <= 0) {
                    ++missing;
                }
                if (isM4aFile(attachment.path)) {
                    ++m4a;
                }
                if (isM4aAacFile(attachment.path)) {
                    ++aac;
                }
            }
        }
        lines << QStringLiteral("entryVoices=%1 missingFiles=%2 m4aFiles=%3 aacFiles=%4 paths=%5")
                     .arg(voices)
                     .arg(missing)
                     .arg(m4a)
                     .arg(aac)
                     .arg(paths.join(QLatin1Char(';')));
    };
    describeEntryVoices();
    lines << QStringLiteral("filesAfterSave=%1").arg(filesInRecordings());

    // ---- 第 4 轮：从**行上**把刚录的那一段移除（自产要问一句；探针抑制模态框=按确认走）----
    // 这一轮盯的是"移除一项自产附件**先问一句**，然后那个文件真的没了、待存列表里也没了"——
    // 与已存附件那条规矩（`keptAttachmentsAfterRemoval`）同源，只是落点是待存项。
    debugOpenInputPanel();
    wait(300);
    inputBar->recordButton()->click();
    wait(700);
    inputBar->recordButton()->click(); // 停止
    wait(900);
    describePending(QStringLiteral("pendingBeforeRowRemove"), m_window.m_pendingAttachments);
    {
        // 走的是行控件右键菜单里**同一批 QAction**（与 `--debug-file-actions` 同一条路）：
        // "从条目移除"那一项的稳定名字是 `remove`。
        // 那一项语音在待存区里是**播放条**（票 10），所以"从条目移除"要走它自己那份右键菜单
        // （与卡片上那一族同一个 `attachmentActions` 判据、同一批 `QAction`）。
        const QList<VoicePlayerRow *> rows =
            m_window.m_inputPreview->fileArea()->findChildren<VoicePlayerRow *>(
                QStringLiteral("jiweiVoicePlayerRow"));
        lines << QStringLiteral("rowRemove candidates=%1").arg(rows.size());
        if (!rows.isEmpty()) {
            VoicePlayerRow *row = rows.first();
            row->debugRemoveFromMenu(); // 走的是播放条右键菜单里"从条目移除"那一条
        }
    }
    wait(600);
    describePending(QStringLiteral("pendingAfterRowRemove"), m_window.m_pendingAttachments);
    lines << QStringLiteral("filesAfterRowRemove=%1").arg(filesInRecordings());

    // ---- 第 5 轮：再录一段、收起面板（取消这一条）→ 只有**没人引用的**那段被丢掉 ----
    // 先确认面板真的开着：保存那一步会把它收起来，而对着一个收起来的面板"点录音"再"收起"，
    // 走的是**打开**（`toggleInputPanel` 是个开关）——那一条支线就被绕过去了（实测踩过）。
    debugOpenInputPanel();
    wait(300);
    inputBar->recordButton()->click();
    wait(700);
    inputBar->recordButton()->click(); // 停止
    wait(900);
    describePending(QStringLiteral("pendingBeforePanelClose"), m_window.m_pendingAttachments);
    m_window.toggleInputPanel();
    wait(900);
    lines << QStringLiteral("filesAfterPanelClose=%1").arg(filesInRecordings());

    // ---- 第 6 轮：行内编辑卡（两个入口**各有**一颗录音按钮）----
    debugStartEdit();
    wait(500);
    VoiceRecordBar *const editBar = m_window.m_voice.bar(voice_recording::EntryPoint::Edit);
    describeBar(QStringLiteral("editIdle"), editBar);
    if (editBar != nullptr) {
        editBar->recordButton()->click();
        wait(700);
        describeBar(QStringLiteral("editRecording"), editBar);
        editBar->recordButton()->click(); // 停止
        wait(900);
        lines << QStringLiteral("editLastRecordingFailure=%1")
                     .arg(m_window.m_voice.lastFailure().isEmpty() ? QStringLiteral("<none>")
                                                          : m_window.m_voice.lastFailure());
        describePending(QStringLiteral("editPendingAfterStop"),
                        m_window.m_edit.pendingAttachments());
        if (m_window.m_editCancelButton != nullptr) {
            m_window.m_editCancelButton->click(); // 取消这一条：那一段录音的文件也要丢掉
        }
        wait(900);
    }
    lines << QStringLiteral("filesAfterEditCancel=%1").arg(filesInRecordings());

    // ---- 第 7 轮：「没有麦克风」那一档（注入一个空设备，不进系统设置动用户的麦克风）----
    m_window.m_voice.recorder().setInputDeviceProvider([]() { return QAudioDevice(); });
    debugOpenInputPanel();
    wait(300);
    const int filesBeforeNoDevice = filesInRecordings();
    const int pendingBeforeNoDevice = m_window.m_pendingAttachments.size();
    inputBar->recordButton()->click();
    wait(400);
    describeBar(QStringLiteral("noDevice"), inputBar);
    lines << QStringLiteral("noDeviceFailure=%1").arg(m_window.m_voice.lastFailure());
    lines << QStringLiteral("noDeviceFilesAdded=%1").arg(filesInRecordings() - filesBeforeNoDevice);
    lines << QStringLiteral("noDevicePendingAdded=%1")
                 .arg(m_window.m_pendingAttachments.size() - pendingBeforeNoDevice);
    lines << QStringLiteral("noDeviceBackendError=%1|%2")
                 .arg(m_window.m_voice.recorder().lastErrorCode())
                 .arg(m_window.m_voice.recorder().lastBackendMessage());
    m_window.m_voice.recorder().setInputDeviceProvider({});

    writeProbeReport(file, lines);
    // 这条探针自己收尾（调用方不替它退：否则上面那几轮局部事件循环之外的定时器跑不完）
    QCoreApplication::exit(0);
}


// ===== debugDumpVideoRows =====
void TimelineProbes::debugDumpVideoRows(const QString &file)
{
    // "卡片上视频缩略图真的画出来了"的判据（票 05）：几何 + 抽帧结果 + **真实绘制次数**。
    //
    // 为什么三样都要：
    //   - 只有几何 → "控件在那儿"但可能一次都没画（父级没上屏、被裁掉、被 hide 了）；
    //   - 只有绘制次数 → 画了，但可能画的是一张空白帧（抽帧失败却当成成功）；
    //   - 所以顺带把第一张有视频的卡片 `grab()` 成 PNG：`grab()` 会真的走一遍绘制
    //     （`painted` 因此至少 +1），存下来的图能肉眼核对"是帧还是图标兜底"。
    QStringList lines;
    lines << QStringLiteral("dataRows=%1").arg(m_window.m_rows.size());

    // 先收集"有视频的行"。**每一行都主动 grab 一次**：视口只画看得见的那几行，行数一多，
    // 屏幕外的缩略图一次都没画过——那时 `painted=0` 说明不了任何问题。`grab()` 强制这一行
    // 真的走一遍绘制，于是 `painted>=1` 成为"这一张确实画得出来"的判据（而不是"恰好上屏了"）。
    QVector<QWidget *> videoRows =
        visibleRowsHaving(m_window.m_listLayout, QStringLiteral("jiweiVideoThumb"));
    // 视频帧现在是**异步**抽的（ADR-0084）：先把每一行各画一遍（只发请求、画占位），记下
    // "首次绘制要多久"；等抽帧线程把帧都送回来，再重新 grab 存快照。否则截图里只会是占位，
    // 而 `frame=0` 也会是假阴性（帧还在路上）。
    QStringList firstPaintMicros;
    firstPaintMicros.reserve(videoRows.size());
    for (QWidget *rowWidget : std::as_const(videoRows)) {
        QElapsedTimer timer;
        timer.start();
        rowWidget->grab();
        firstPaintMicros << QString::number(timer.nsecsElapsed() / 1000);
    }
    QElapsedTimer waitTimer;
    waitTimer.start();
    const auto memoryBase = processMemorySnapshot();
    quint64 memoryPeak = memoryBase.privateBytes;
    while (m_window.m_videoThumbs.busy() && waitTimer.elapsed() < 15000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
        memoryPeak = std::max(memoryPeak, processMemorySnapshot().privateBytes);
    }
    lines << QStringLiteral("videoFirstPaintMicros=%1 videoFrameWaitMs=%2 videoPending=%3")
                 .arg(firstPaintMicros.join(QLatin1Char(',')))
                 .arg(waitTimer.elapsed())
                 .arg(m_window.m_videoThumbs.busy() ? 1 : 0);
    // 票 07：这条探针也要能回答"这一次抽帧涨了多少、有没有在解码名额上等过"。
    // `peakPrivateMB` 是等待窗口内 20ms 采样的峰值（与外部脚本的 50ms 采样互相校验）。
    lines << QStringLiteral(
                 "videoPeak basePrivateMB=%1 peakPrivateMB=%2 decodeGateWaits=%3 gateWaitMs=%4 "
                 "qtDecodes=%5")
                 .arg(double(memoryBase.privateBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                 .arg(double(memoryPeak) / (1024.0 * 1024.0), 0, 'f', 1)
                 .arg(m_window.m_context.decodeGate != nullptr
                          ? m_window.m_context.decodeGate->waitCount()
                          : 0)
                 .arg(m_window.m_context.decodeGate != nullptr
                          ? m_window.m_context.decodeGate->waitMillis()
                          : 0.0,
                      0, 'f', 1)
                 // 生产路径必须一直是 0（08 修订 / 实现票 13）：Shell 失败也不退回 Qt。
                 .arg(video_thumbs::qtDecoderCallCount());

    // 等待期间跑过事件循环：数据变更 tick 可能已经把行重建掉，所以重新取一遍（不用旧指针）。
    videoRows = visibleRowsHaving(m_window.m_listLayout, QStringLiteral("jiweiVideoThumb"));
    QPixmap firstSnapshot;
    const QStringList rowShots = grabRowSnapshots(videoRows, file, &firstSnapshot);

    QWidget *grabTarget = videoRows.isEmpty() ? nullptr : videoRows.first();
    int rowsWithVideo = 0;
    int totalThumbs = 0;
    for (QWidget *rowWidget : std::as_const(videoRows)) {
        const QList<QWidget *> thumbs =
            rowWidget->findChildren<QWidget *>(QStringLiteral("jiweiVideoThumb"));
        ++rowsWithVideo;
        const int rowIndex = m_window.m_listLayout->indexOf(rowWidget);
        lines << QStringLiteral("[%1] key=%2 content=%3 videos=%4")
                     .arg(rowIndex)
                     .arg(rowWidget->property("jiweiRowKey")
                              .toString()
                              .replace(QLatin1Char('\n'), QLatin1Char('/')))
                     .arg(QString(rowWidget->property("jiweiRowContent").toString())
                              .replace(QLatin1Char('\n'), QLatin1Char('/')))
                     .arg(thumbs.size());
        int index = 0;
        for (QWidget *thumb : thumbs) {
            const QPoint at = thumb->mapTo(m_window.m_listContainer, QPoint(0, 0));
            // 容器头问了几次（架构审查候选 3 的判据）：那个视频的绝对位置进备忘，只该是 1。
            const QString videoPath = thumb->property("jiweiAttachmentPath").toString();
            const QString fullPath =
                attachment_store::attachmentFullPath(m_window.m_context.dataPath, videoPath);
            lines << QStringLiteral("  video[%1] geom=%2x%3@%4,%5 frame=%6 durationMs=%7 badge=%8 "
                                    "painted=%9 mediaReads=%10 skipReason=%11 sync=%12 path=%13")
                         .arg(index++)
                         .arg(thumb->width())
                         .arg(thumb->height())
                         .arg(at.x())
                         .arg(at.y())
                         .arg(thumb->property("jiweiVideoFrameOk").toBool() ? 1 : 0)
                         .arg(thumb->property("jiweiVideoDurationMs").toLongLong())
                         .arg(thumb->property("jiweiVideoBadge").toString())
                         .arg(videoThumbPaints(thumb))
                         .arg(m_window.m_mediaFacts.readsOf(fullPath))
                         .arg(thumb->property("jiweiVideoSkipReason").toString())
                         .arg(thumb->property("jiweiVideoSync").toBool() ? 1 : 0)
                         .arg(videoPath);
            ++totalThumbs;
        }
    }
    lines << QStringLiteral("rowsWithVideo=%1 totalVideoThumbs=%2").arg(rowsWithVideo).arg(totalThumbs);
    lines << rowShots;

    // 票 03：添加面板那一拍的耗时与占位（`debugAddPendingVideo` 记下的）。
    // 判据：三段都远小于 100ms；占位是 **16:9 盒 + 容器头时长**，且 `sync=0`（没有在 UI 线程抽帧）。
    if (m_videoAddPendingMicros >= 0) {
        lines << QStringLiteral(
            "inputPanelAdd path=%1 pendingMicros=%2 rebuildMicros=%3 firstPaintMicros=%4 "
            "placeholderGeom=%5 placeholderFrame=%6 placeholderBadge=%7 placeholderSync=%8 "
            "placeholderVideos=%9")
                     .arg(m_videoAddPath)
                     .arg(m_videoAddPendingMicros)
                     .arg(m_videoAddRebuildMicros)
                     .arg(m_videoAddFirstPaintMicros)
                     .arg(m_videoAddPlaceholderGeom)
                     .arg(m_videoAddPlaceholderHadFrame ? 1 : 0)
                     .arg(m_videoAddPlaceholderBadge)
                     .arg(m_videoAddPlaceholderSync ? 1 : 0)
                     .arg(m_videoAddPlaceholderCount);
    }

    // 添加/编辑面板里的视频缩略图（同一套排布，但不属于任何"行"）：`--timeline-video` 那条
    // 探针就是靠这一段核对"预览里真的出现了视频"。帧是异步抽的（票 03）：先让它画一次
    // （第一次绘制只发请求），等抽帧线程送回来再报 `frame=`——否则读到的是"还在路上"。
    if (auto *strip = m_window.m_inputPreview->thumbnailStrip();
        strip != nullptr && !strip->isHidden()) {
        QElapsedTimer previewTimer;
        previewTimer.start();
        strip->grab();
        while (m_window.m_videoThumbs.busy() && previewTimer.elapsed() < 15000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(2);
        }
        lines << QStringLiteral("inputPanelFrameWaitMs=%1 pending=%2")
                     .arg(previewTimer.elapsed())
                     .arg(m_window.m_videoThumbs.busy() ? 1 : 0);
    }

    const auto reportArea = [this, &lines](const char *name, QWidget *area) {
        if (area == nullptr || area->isHidden()) {
            return;
        }
        const QList<QWidget *> thumbs = area->findChildren<QWidget *>(QStringLiteral("jiweiVideoThumb"));
        lines << QStringLiteral("%1 videos=%2").arg(QString::fromLatin1(name)).arg(thumbs.size());
        for (QWidget *thumb : thumbs) {
            lines << QStringLiteral(
                         "  %1thumb geom=%2x%3 frame=%4 badge=%5 skipReason=%6 sync=%7 path=%8")
                         .arg(QString::fromLatin1(name))
                         .arg(thumb->width())
                         .arg(thumb->height())
                         .arg(thumb->property("jiweiVideoFrameOk").toBool() ? 1 : 0)
                         .arg(thumb->property("jiweiVideoBadge").toString())
                         .arg(thumb->property("jiweiVideoSkipReason").toString())
                         .arg(thumb->property("jiweiVideoSync").toBool() ? 1 : 0)
                         .arg(thumb->property("jiweiAttachmentPath").toString());
        }
    };
    reportArea("inputPanel", m_window.m_inputPreview->thumbnailStrip());

    if (grabTarget != nullptr) {
        // 第一张有视频的卡片留一张 PNG：上图是"这一张画的是什么"的实证（帧还是图标兜底）。
        const QString png = file + QStringLiteral(".png");
        lines << QStringLiteral("grab=%1 saved=%2 size=%3x%4")
                     .arg(png)
                     .arg(firstSnapshot.save(png) ? 1 : 0)
                     .arg(firstSnapshot.width())
                     .arg(firstSnapshot.height());
    }

    // 判据（架构审查候选 3）：**重建一次列表不该重读任何视频的容器头**——几何与时长走会话内
    // 备忘。两次读这里分得清：一次在重建之前、一次在之后（差 0 才算数）。此前 `buildRows()`
    // 直接 `probeFacts`，这一重建就会把每个视频的头/尾各重读一遍（各 64 KB）。
    lines << QStringLiteral("mediaFactsBeforeRebuild reads=%1 bytesRead=%2")
                 .arg(m_window.m_mediaFacts.reads())
                 .arg(m_window.m_mediaFacts.bytesRead());
    m_window.rebuildList();
    lines << QStringLiteral("mediaFactsAfterRebuild reads=%1 bytesRead=%2")
                 .arg(m_window.m_mediaFacts.reads())
                 .arg(m_window.m_mediaFacts.bytesRead());

    writeProbeReport(file, lines);
}


// ===== debugDumpFileRows =====
void TimelineProbes::debugDumpFileRows(const QString &file)
{
    // "卡片上其它文件那一行真的画出来了"的判据（票 06），与 `debugDumpVideoRows` 同源：
    // 几何 + 图标（哪一个、哪个角色）+ **真的画出来的文件名与大小** + 真实绘制次数。
    //
    // 名字与大小读的是那两个 `QLabel` 的**文本**（不是属性里的副本）：屏幕上写的就是它，
    // 中间省略有没有生效、大小文案对不对，只有它说得清。
    QStringList lines;
    lines << QStringLiteral("dataRows=%1").arg(m_window.m_rows.size());

    // **附件行不再绕开"一轮只量一次"**（架构审查候选 05）：先把计数器归零、重建一轮，
    // 再读它。这一轮里每一条附件只该被量一次盘，**包括建行**——从前 `AttachmentFileRow`
    // 的构造函数会自己再 stat 一次（大小那一半还不进计数器），所以这个数会多出"文件还在的
    // 附件行"那么多。判据：`fileFactsMeasured` == 这一轮显示的附件项数（夹具里 5 项 = 5）。
    m_window.m_fileExistsStats = 0;
    m_window.rebuildList();
    lines << QStringLiteral("fileFactsMeasured=%1").arg(m_window.m_fileExistsStats);

    const auto describeRow = [&lines](const QString &tag, QWidget *fileRow, const QWidget *origin) {
        lines << describeFileRowLine(tag, fileRow, origin);
    };

    // 先收集"有其它文件行的卡片"。**每一行都主动 grab 一次**：视口只画看得见的那几行，
    // 屏幕外的行一次都没画过（那时 `painted=0` 说明不了任何问题）——与视频探针同一段机制。
    const QVector<QWidget *> rowsWithFileRows =
        visibleRowsHaving(m_window.m_listLayout, QStringLiteral("jiweiFileRow"));
    // 语音那一族（票 10 起是**播放条**）：它可能住在**没有文件行**的卡片上（只挂了一段语音的
    // 那一条），所以它按整张列表收（`visibleVoicePlayerRows()`），而不是搭在"有文件行的卡片"上
    // ——否则"这一段语音真的画出来了吗"就没人问了（实测：夹具里那条只有语音的记录进不了报告）。
    const QVector<VoicePlayerRow *> voiceRows = visibleVoicePlayerRows();
    QPixmap firstSnapshot;
    QStringList rowShots =
        grabRowSnapshots(rowsWithFileRows, file, &firstSnapshot);
    // 只有语音、没有文件行的卡片也要留一张图（上面那一份按"有文件行"收，收不到它们）
    const QVector<QWidget *> voiceOnlyCards = [&, this]() {
        QVector<QWidget *> cards;
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QWidget *rowWidget =
                m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
            if (rowWidget == nullptr || rowWidget->isHidden()) {
                continue;
            }
            if (rowWidget->findChildren<QWidget *>(QStringLiteral("jiweiFileRow")).isEmpty()
                && !rowWidget->findChildren<VoicePlayerRow *>(QStringLiteral("jiweiVoicePlayerRow"))
                        .isEmpty()) {
                cards.append(rowWidget);
            }
        }
        return cards;
    }();
    if (!voiceOnlyCards.isEmpty()) {
        const QString voiceShot = QStringLiteral("%1.voice.png").arg(file);
        const QPixmap snapshot = voiceOnlyCards.first()->grab();
        rowShots << QStringLiteral("voiceRowShot=%1 saved=%2 size=%3x%4")
                        .arg(voiceShot)
                        .arg(snapshot.save(voiceShot) ? 1 : 0)
                        .arg(snapshot.width())
                        .arg(snapshot.height());
    }

    int rowsWithFiles = 0;
    int totalRows = 0;
    int totalVoiceRows = 0;
    for (QWidget *rowWidget : std::as_const(rowsWithFileRows)) {
        const QList<QWidget *> rows =
            rowWidget->findChildren<QWidget *>(QStringLiteral("jiweiFileRow"));
        ++rowsWithFiles;
        const int rowIndex = m_window.m_listLayout->indexOf(rowWidget);
        lines << QStringLiteral("[%1] key=%2 content=%3 files=%4")
                     .arg(rowIndex)
                     .arg(rowWidget->property("jiweiRowKey")
                              .toString()
                              .replace(QLatin1Char('\n'), QLatin1Char('/')))
                     .arg(QString(rowWidget->property("jiweiRowContent").toString())
                              .replace(QLatin1Char('\n'), QLatin1Char('/')))
                     .arg(rows.size());
        int index = 0;
        for (QWidget *fileRow : rows) {
            describeRow(QStringLiteral("  file[%1]").arg(index++), fileRow, m_window.m_listContainer);
            ++totalRows;
        }
    }
    int voiceIndex = 0;
    for (VoicePlayerRow *voiceRow : std::as_const(voiceRows)) {
        voiceRow->grab(); // 与文件行同一条理由：屏幕外的行要逼出一次真实绘制
        const QPoint at = voiceRow->mapTo(m_window.m_listContainer, QPoint(0, 0));
        lines << QStringLiteral("  voice[%1] geom=%2x%3@%4,%5 id=%6 %7")
                     .arg(voiceIndex++)
                     .arg(voiceRow->width())
                     .arg(voiceRow->height())
                     .arg(at.x())
                     .arg(at.y())
                     .arg(voiceRow->voiceId())
                     .arg(voiceRow->debugSummary());
        ++totalVoiceRows;
    }
    lines << QStringLiteral("rowsWithFiles=%1 totalFileRows=%2 totalVoiceRows=%3")
                 .arg(rowsWithFiles)
                 .arg(totalRows)
                 .arg(totalVoiceRows);
    lines << rowShots;

    // 添加面板与编辑卡里那两处（同一个控件类，挂在不同的容器上）：`--timeline-file` 与
    // `--debug-timeline-edit-probe ...-file` 就是靠这两段核对"预览/编辑卡里真的出现了它"。
    const auto reportArea = [&lines, &describeRow](const char *name, QWidget *area) {
        if (area == nullptr || area->isHidden()) {
            return;
        }
        const QList<QWidget *> rows = area->findChildren<QWidget *>(QStringLiteral("jiweiFileRow"));
        lines << QStringLiteral("%1 files=%2 geom=%3x%4")
                     .arg(QString::fromLatin1(name))
                     .arg(rows.size())
                     .arg(area->width())
                     .arg(area->height());
        int index = 0;
        for (QWidget *row : rows) {
            describeRow(QStringLiteral("  %1File[%2]").arg(QString::fromLatin1(name)).arg(index++),
                        row, area);
        }
    };
    reportArea("inputPanel", m_window.m_inputPreview->fileArea());
    for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
        QWidget *rowWidget =
            m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
        if (rowWidget != nullptr && rowWidget->property("jiweiRowEditing").toBool()) {
            reportArea("editCard",
                       rowWidget->findChild<QWidget *>(QStringLiteral("jiweiEditFileArea")));
            break;
        }
    }

    if (!firstSnapshot.isNull()) {
        const QString png = file + QStringLiteral(".png");
        lines << QStringLiteral("grab=%1 saved=%2 size=%3x%4")
                     .arg(png)
                     .arg(firstSnapshot.save(png) ? 1 : 0)
                     .arg(firstSnapshot.width())
                     .arg(firstSnapshot.height());
    }

    writeProbeReport(file, lines);
}


// ===== debugDumpMissingAttachments =====
void TimelineProbes::debugDumpMissingAttachments(const QString &file, const QString &relocateTo,
                                                 const QString &switchDataPath)
{
    // "卡片上真的标出了'文件找不到了'"的判据（票 08）。与视频/其它文件那两条探针同源
    // （几何 + 图标 + **屏幕上真的写着的字** + 真实绘制次数 + 一张 PNG），另加两样这一票特有的：
    //
    //   - **两个数必须相等**：数据里"文件不在了"的附件有几项（`dataMissing`）与卡片上被标成
    //     丢失的有几行（`missingFileRows`）。少了就是"静默不显示"——那正是这一票要消灭的东西，
    //     而它不会报错，只能靠这条对比；
    //   - **切换数据目录前/后同一份报告**：旧目录里的自产图片当场变成丢失，绝对路径的引用型
    //     附件照常可用（那两条是这一票的验收里最容易只说不做的一对）。
    //
    // 采集用**同一个 lambda**：切换前、切换后、重定位前后采的都是它，所以几份报告不可能各说一套。
    QStringList lines;

    // 探针不弹模态框：重新定位万一没写成，这里照样**判定与文案照跑**、只是不弹出来
    // （离屏探针点不了模态框，弹出来会把进程挂住）。
    setSuppressModals(true);

    const auto exists = m_window.fileExistsFact();

    const auto collect = [this, &exists](const QString &tag, QVector<QWidget *> *markedRowsOut) {
        QStringList out;
        // 与 `buildRows()` **同一个筛选口径**：`dataMissing` 只数**这一轮会显示出来的那些行**，
        // 所以它与布局里数出来的 `missingFileRows` 是同一件事的两个数（一个说"该标"，一个说
        // "真的标出来了"）——筛选开着时也不会对不上。`dataMissingAll` 另报整个数据里的项数，
        // 用来看"取数有没有把丢了的附件摘掉"（它不该随界面筛选变）。
        TimelineFilter filter;
        filter.search = m_window.m_search;
        filter.type = m_window.m_filterType;
        filter.startDate = m_window.m_startDate;
        filter.endDate = m_window.m_endDate;
        filter.descending = m_window.m_descending;
        const QList<TimelineRow> visible = visibleTimelineRows(m_window.m_rows, filter);
        int dataMissing = 0;
        int dataMissingAll = 0;
        for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
            dataMissingAll += int(missing_attachment::missingAttachments(row.attachments, exists).size());
        }
        for (const TimelineRow &row : visible) {
            dataMissing += int(missing_attachment::missingAttachments(row.attachments, exists).size());
        }
        out << QStringLiteral("%1.dataRows=%2").arg(tag).arg(m_window.m_rows.size());
        out << QStringLiteral("%1.visibleRows=%2").arg(tag).arg(visible.size());
        out << QStringLiteral("%1.dataMissing=%2").arg(tag).arg(dataMissing);
        out << QStringLiteral("%1.dataMissingAll=%2").arg(tag).arg(dataMissingAll);

        // 布局里"被标成丢失"的那些行（一处取出来，下面几段共用）。
        const QVector<LayoutMissingRow> marked = missingRowsInLayout();
        int missingFileRows = 0;
        for (const LayoutMissingRow &row : marked) {
            missingFileRows += row.rows.size();
            if (markedRowsOut != nullptr) {
                markedRowsOut->append(row.card);
            }
        }
        for (const LayoutMissingRow &markedRow : marked) {
            QWidget *card = markedRow.card;
            // "这一行被标成丢失了"的判据是**控件属性**（`jiweiRowMissing`，`buildRows()` 复用/换卡
            // 用的就是它）：它非空 = 这一行知道自己有附件丢了。与逐行数出来的 `rows` 互为佐证
            // ——一个说"该重建"，一个说"真的画出来了"。
            out << QStringLiteral("%1[%2] key=%3 content=%4 shape=%5 missing=%6")
                       .arg(tag)
                       .arg(m_window.m_listLayout->indexOf(card))
                       .arg(QString(card->property("jiweiRowKey").toString())
                                .replace(QLatin1Char('\n'), QLatin1Char('/')))
                       .arg(QString(card->property("jiweiRowContent").toString())
                                .replace(QLatin1Char('\n'), QLatin1Char('/')))
                       .arg(QString(card->property("jiweiRowMissing").toString())
                                .replace(QLatin1Char('\n'), QLatin1Char('/')))
                       .arg(markedRow.rows.size());
            int index = 0;
            for (attachment_file_row::AttachmentFileRow *row : std::as_const(markedRow.rows)) {
                out << describeFileRowLine(QStringLiteral("  %1missing[%2]").arg(tag).arg(index++),
                                           row, m_window.m_listContainer);
            }
            // 右键给哪些动作：丢了的才多一项"重新定位"（判据在 `missing_attachment`）。
            // 用**稳定名字**报（中文文案会随界面改，脚本不该跟着改）。
            MenuPanel *menu = markedRow.rows.first()->buildContextMenu();
            QStringList names;
            QStringList labels;
            for (QAction *action : menu->actions()) {
                if (action->isSeparator()) {
                    continue;
                }
                names << action->objectName();
                labels << action->text();
            }
            delete menu;
            out << QStringLiteral("  %1actions=%2").arg(tag).arg(names.join(QLatin1Char('|')));
            out << QStringLiteral("  %1labels=%2").arg(tag).arg(labels.join(QLatin1Char('|')));
        }
        out << QStringLiteral("%1.markedRows=%2").arg(tag).arg(marked.size());
        out << QStringLiteral("%1.fileRows=%2").arg(tag).arg(visibleFileRowCount());
        out << QStringLiteral("%1.missingFileRows=%2").arg(tag).arg(missingFileRows);
        return out;
    };

    QVector<QWidget *> markedRows;
    lines << collect(QStringLiteral("before"), &markedRows);
    QPixmap firstSnapshot;
    lines << grabRowSnapshots(markedRows, file, &firstSnapshot);
    if (!firstSnapshot.isNull()) {
        const QString png = file + QStringLiteral(".png");
        lines << QStringLiteral("grab=%1 saved=%2 size=%3x%4")
                     .arg(png)
                     .arg(firstSnapshot.save(png) ? 1 : 0)
                     .arg(firstSnapshot.width())
                     .arg(firstSnapshot.height());
    }

    // [2] 切换数据目录（与设置页那一步**同一条调用**，只是不写 settings.json）：
    //     旧目录里的自产附件（相对路径）当场成了丢失，绝对路径的引用型附件不受影响。
    if (!switchDataPath.isEmpty()) {
        m_window.m_context.applyDataPath(
            switchDataPath, AppContext::DataPathPersistence::ContextOnly);
        // P0-3 起数据变更重载去抖 150ms（`m_reloadTimer`）：不等它跑完就采，采到的还是旧目录
        // 的行控件（`jiweiRowMissing` 与文件行路径都是旧的），这一段的判据会整段误报。
        {
            QEventLoop loop;
            QTimer::singleShot(400, &loop, &QEventLoop::quit);
            loop.exec();
        }
        lines << QStringLiteral("switchedTo=%1").arg(m_window.m_context.dataPath);
        lines << collect(QStringLiteral("afterSwitch"), nullptr);
    }

    // [3] 重新定位：走**右键那一项的同一条槽**（`buildContextMenu()` 交出来的 `QAction`），
    //     只是不弹文件对话框（阻塞模态在离屏探针里点不了）。判据是"重定位之后：那一条记录上的
    //     附件一项不少、路径换成了新的、卡片上不再标丢失"。
    if (!relocateTo.isEmpty()) {
        // 挑布局里第一行被标成丢失的附件（与上面那份报告同一处取出来）。
        const QVector<LayoutMissingRow> marked = missingRowsInLayout();
        attachment_file_row::AttachmentFileRow *target =
            marked.isEmpty() ? nullptr : marked.first().rows.first();
        QWidget *targetRow = marked.isEmpty() ? nullptr : marked.first().card;
        if (target == nullptr || targetRow == nullptr) {
            lines << QStringLiteral("relocate=noMissingRow");
        } else {
            // 那一条记录的**身份减去附件**（时间戳 + 分类 + 内容）：重定位只换附件的路径，
            // 这三样不变，所以重定位之后按它们找回来（附件进了主键，旧键已经找不到了）。
            const TimelineRow before = m_window.rowForKey(targetRow->property("jiweiRowKey").toString());
            const QString pathBefore = target->property("jiweiFileRowPath").toString();
            lines << QStringLiteral("relocateTo=%1").arg(relocateTo);
            lines << QStringLiteral("relocatePathBefore=%1").arg(pathBefore);
            lines << QStringLiteral("relocateAttachmentsBefore=%1").arg(before.attachments.size());
            m_window.m_probeRelocatePath = relocateTo; // 不弹对话框（模态在离屏探针里点不了）
            MenuPanel *menu = target->buildContextMenu();
            for (QAction *action : menu->actions()) {
                if (action->objectName() == QLatin1String("relocate")) {
                    action->trigger(); // 与用户右键点"重新定位"完全同一条槽
                    break;
                }
            }
            delete menu;
            // `reload()` 是同步的，所以这里读到的就是重定位之后的新状态。
            lines << collect(QStringLiteral("afterRelocate"), nullptr);
            bool stillOnEntry = false;
            int attachmentsAfter = -1;
            for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
                for (const TimelineAttachment &attachment : row.attachments) {
                    if (attachment.path != relocateTo) {
                        continue;
                    }
                    attachmentsAfter = row.attachments.size();
                    stillOnEntry = row.timestamp == before.timestamp && row.type == before.type
                                   && row.content == before.content;
                }
            }
            lines << QStringLiteral("relocatePathAfter=%1 attachmentsAfter=%2 stillOnEntry=%3")
                         .arg(relocateTo)
                         .arg(attachmentsAfter)
                         .arg(stillOnEntry ? 1 : 0);
        }
    }

    writeProbeReport(file, lines);
}


// ===== debugExerciseFileActions =====
void TimelineProbes::debugExerciseFileActions(const QString &file)
{
    // 把那一行右键里的**几项逐个真的触发一遍**（需求第 4 条的四项 + 票 08 的"重新定位"）。
    // 触发的是 `buildContextMenu()` 交出来的同一批 `QAction`——右键走的就是它们，
    // 所以探针验的是真的那一份，而不是另写一套"探针动作"。
    //
    // 抑制了"真的拉起系统程序"与模态框（离屏探针里点不了模态框，会把进程挂住）：判定本身照跑
    // （`openFeedbackFor` 的结果照样落在报告里）。
    QStringList lines;
    QWidget *entryRow = nullptr;
    attachment_file_row::AttachmentFileRow *fileRow = nullptr;
    QVector<attachment_file_row::AttachmentFileRow *> allFileRows;
    for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
        QWidget *rowWidget =
            m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
        if (rowWidget == nullptr || rowWidget->isHidden()) {
            continue;
        }
        const QList<attachment_file_row::AttachmentFileRow *> rows =
            rowWidget->findChildren<attachment_file_row::AttachmentFileRow *>(
                QStringLiteral("jiweiFileRow"));
        if (!rows.isEmpty() && fileRow == nullptr) {
            fileRow = rows.first(); // 右键那四项在这**第一行**上走一遍
            entryRow = rowWidget;
        }
        allFileRows += rows;
    }
    const auto writeOut = [&lines, &file]() { writeProbeReport(file, lines); };
    if (fileRow == nullptr || entryRow == nullptr) {
        lines << QStringLiteral("noFileRow=1");
        writeOut();
        return;
    }

    // 那一条记录的身份（回读"移除之后盘上还有没有它"要靠它）
    const QString entryKey = entryRow->property("jiweiRowKey").toString();
    const QString path = fileRow->property("jiweiFileRowPath").toString();
    // 全部行里"其它文件"附件的**总数**：不依赖任何一行还叫不叫原来那个键——移除一条就该少一条。
    const auto totalFileAttachments = [this]() {
        int total = 0;
        for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
            total += int(otherFileAttachments(row.attachments).size());
        }
        return total;
    };
    lines << QStringLiteral("path=%1 exists=%2 entryKey=%3")
                 .arg(path)
                 .arg(QFileInfo::exists(path) ? 1 : 0)
                 .arg(QString(entryKey).replace(QLatin1Char('\n'), QLatin1Char('/')));
    const int filesBefore = totalFileAttachments();
    lines << QStringLiteral("totalFilesBefore=%1").arg(filesBefore);
    lines << QStringLiteral("suppressed=1"); // 探针没真的拉起系统程序、也没弹模态框
    // 这一条记录是在**卡片**上还是在**编辑卡**里：两者的"从条目移除"落点不同
    // （卡片上当场写盘；编辑卡里只改手上那份列表，落盘在"保存"那一步），判据也不同。
    lines << QStringLiteral("mode=%1")
                 .arg(entryRow->property("jiweiRowEditing").toBool() ? "edit" : "card");
    const auto countLayoutFileRows = [this]() {
        int count = 0;
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QWidget *rowWidget =
                m_window.m_listLayout->itemAt(i) != nullptr ? m_window.m_listLayout->itemAt(i)->widget() : nullptr;
            if (rowWidget != nullptr && !rowWidget->isHidden()) {
                count += int(rowWidget->findChildren<QWidget *>(QStringLiteral("jiweiFileRow"))
                                 .size());
            }
        }
        return count;
    };
    // 诊断：布局里现在有哪些行（键的前 8 位 + 藏没藏）。"少了一行"要能一眼看出是"没建"、
    // "建了没挂"、还是"挂了但藏着"——三种原因完全不同。
    const auto layoutShape = [this]() {
        QStringList shape;
        for (int i = 0; i < m_window.m_listLayout->count(); ++i) {
            QWidget *widget = m_window.m_listLayout->itemAt(i) != nullptr
                                  ? m_window.m_listLayout->itemAt(i)->widget()
                                  : nullptr;
            if (widget == nullptr) {
                shape << QStringLiteral("<spacer>");
                continue;
            }
            shape << QStringLiteral("%1%2")
                         .arg(widget->property("jiweiRowKey").toString().left(10))
                         .arg(widget->isHidden() ? QStringLiteral("(hidden)") : QString());
        }
        return shape.join(QLatin1Char(','));
    };
    const int fileRowsBefore = countLayoutFileRows();
    lines << QStringLiteral("fileRowsBefore=%1").arg(fileRowsBefore);
    lines << QStringLiteral("layoutBefore=%1").arg(layoutShape());

    // [1] 菜单项与顺序（需求第 4 条：首项是"打开"）
    MenuPanel *menu = fileRow->buildContextMenu();
    QStringList actionNames;
    for (QAction *action : menu->actions()) {
        if (!action->isSeparator()) {
            actionNames << action->text();
        }
    }
    lines << QStringLiteral("actions=%1").arg(actionNames.join(QStringLiteral("|")));

    // [2] "点一下"（左键那条路）→ 反馈判定。**每一行都点一次**：报告里因此同时出现两档——
    //     `fileMissing`（夹具里那个文件不在，这一档是**真判定**）与 `noAssociatedProgram`
    //     （文件在，但探针抑制了拉起系统程序，所以 `accepted` 一定是 0）。
    //     `accepted=0` 要跟着一起报出来：只写 `feedback=` 会让"抑制造成的"被读成
    //     "系统真的没有关联程序"（那句话的判定本身由 `AttachmentDisplayTest` 钉住）。
    for (attachment_file_row::AttachmentFileRow *row : std::as_const(allFileRows)) {
        row->debugSetSuppressSystemActions(true);
        row->debugTriggerOpen();
        lines << QStringLiteral("openFeedback path=%1 exists=%2 accepted=%3 calls=%4 feedback=%5")
                     .arg(row->property("jiweiFileRowPath").toString())
                     .arg(row->property("jiweiFileRowExists").toBool() ? 1 : 0)
                     // 抑制时这一项恒为 0：**它是"没真的去拉起程序"，不是系统的回答**
                     .arg(row->property("jiweiFileRowAccepted").toBool() ? 1 : 0)
                     .arg(row->property("jiweiFileRowOpenCalls").toInt())
                     .arg(row->property("jiweiFileRowFeedback").toString());
    }

    // [3] 逐个触发（与右键完全同一条槽）。"从条目移除"在菜单最后：它会当场重建列表。
    int index = 0;
    for (QAction *action : menu->actions()) {
        if (action->isSeparator()) {
            continue;
        }
        const QString name = action->text();
        action->trigger();
        // 判据：复制路径看剪贴板里是不是就是那条路径；"从条目移除"看最后那两行计数；
        // 另两项看这一行记下的动作（这一行自己不写"从条目移除"，那件事的结果在记录里）
        QString effect = fileRow->property("jiweiFileRowLastAction").toString();
        if (name == QStringLiteral("复制路径")) {
            effect = QGuiApplication::clipboard()->text();
        } else if (name == QStringLiteral("从条目移除")) {
            effect = QStringLiteral("removed");
        }
        lines << QStringLiteral("action[%1]=%2 effect=%3").arg(index++).arg(name).arg(effect);
    }
    delete menu;

    // [4] "从条目移除"到底生效了没：数一遍全部行里的"其它文件"附件，以及布局里还剩几行
    //（`reload()` 是同步的，所以这里读到的就是移除之后的新状态）。**两种形态分开看**：
    // 卡片上是"盘上那条记录里真的没了"（`m_rows` 少一条），编辑卡里只是"手上那份列表少一项"。
    lines << QStringLiteral("totalFilesAfter=%1 fileRowsAfter=%2")
                 .arg(totalFileAttachments())
                 .arg(countLayoutFileRows());
    lines << QStringLiteral("layoutAfter=%1").arg(layoutShape());

    // [5] 第三个调用点：**添加面板**里那一行（这一票的新代码一共三处用它）。
    // 它删的是"待存项"（还没落盘），所以判据是"布局里少一行 + 待存列表少一项"。
    const auto inputRowCount = [this]() {
        return m_window.m_inputPreview->fileArea()
            ->findChildren<attachment_file_row::AttachmentFileRow *>(QStringLiteral("jiweiFileRow"))
            .size();
    };
    if (inputRowCount() > 0) {
        const int pendingBefore = m_window.m_pendingAttachments.size();
        lines << QStringLiteral("inputPanelRowsBefore=%1 pendingBefore=%2")
                     .arg(inputRowCount())
                     .arg(pendingBefore);
        if (auto *pendingRow = m_window.m_inputPreview->fileArea()
                                   ->findChild<attachment_file_row::AttachmentFileRow *>(
                                       QStringLiteral("jiweiFileRow"))) {
            MenuPanel *pendingMenu = pendingRow->buildContextMenu();
            for (QAction *action : pendingMenu->actions()) {
                if (action->text() == QStringLiteral("从条目移除")) {
                    action->trigger(); // 只触发这一项：另三项在上面那张卡片上已经走过一遍
                }
            }
            delete pendingMenu;
        }
        lines << QStringLiteral("inputPanelRowsAfter=%1 pendingAfter=%2")
                     .arg(inputRowCount())
                     .arg(m_window.m_pendingAttachments.size());
    }
    writeOut();
}


// ===== debugVoicePlayer =====
void TimelineProbes::debugVoicePlayer(const QString &file)
{
    // 票 10 的探针：**真的开一次解码器**，把那一票的几条验收走一遍（点的是卡片上真的那颗按钮、
    // 拖的是真的那个滑块，读的是**解码器报的位置**而不是我们自己写进去的数）。
    //
    // 为什么非要真机跑：这一票的判定散在两件我们控不住的东西之间——解码器什么时候量出时长、
    // `setPosition` 之后状态会不会被推到暂停（实测会，所以 `seek` 之后要补一次 `play`）。
    // 假后端那条单测验的是判定，验不到这两件事。
    //
    // 报告里的判据（每一样错了都是静默的）：
    //   - `rows`：卡片上出现了几条播放条（有语音的地方就该有它，且**只是**那几处）；
    //   - `playingId / currentId`：**模型**说的"在响的是谁"——与每一行控件自己报的对齐
    //     （"只有一处持有"这条验收就是靠这两个数比出来的）；
    //   - `durationMs / time`：时长量出来了没有、文案对不对（含超过一分钟的那一段）；
    //   - `seekTarget / positionAfterSeek`：拖到哪就从哪播（位置由解码器给）；
    //   - `afterRebuild*`：`rebuildList()`（与切筛选/数据变更同一件事）之后播放不中断；
    //   - `mediaFacts*`：**同一段音频读了几次容器头**（架构审查候选 4 的判据）——建行时读一次，
    //     点播放**不该**再读第二次（`playedFileReads=1`）；`*Bytes` 证明读入量与文件大小无关
    //     （见 windows/MediaFactsMemo.h）。
    QStringList lines;
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };

    // 卡片上那些播放条（按布局顺序；屏幕外的行也在里面——卡片是**建好挂在布局里**的）。
    // 遍历只有一处（`visibleVoicePlayerRows()`，三个探针共用）。
    const auto voiceRows = [this]() { return visibleVoicePlayerRows(); };
    const auto filesInRecordings = [this]() {
        return QDir(voice_recording::recordingsPath(m_window.m_context.dataPath)).entryList(QDir::Files).size();
    };
    // 这一段语音在数据目录里的位置与大小（夹具核对用：探针只读，不写盘）
    const auto describeVoiceFile = [this, &lines](const QString &tag, const QString &absolutePath) {
        const QFileInfo info(absolutePath);
        lines << QStringLiteral("%1 exists=%2 bytes=%3 name=%4")
                     .arg(tag)
                     .arg(info.exists() ? 1 : 0)
                     .arg(info.size())
                     .arg(info.fileName());
    };

    QVector<VoicePlayerRow *> rows = voiceRows();
    lines << QStringLiteral("dataPath=%1").arg(m_window.m_context.dataPath);
    lines << QStringLiteral("recordingsFiles=%1").arg(filesInRecordings());
    lines << QStringLiteral("dataVoiceAttachments=%1")
                 .arg([this]() {
                     int count = 0;
                     for (const TimelineRow &row : std::as_const(m_window.m_rows)) {
                         for (const TimelineAttachment &attachment : row.attachments) {
                             if (isVoicePlaybackKind(attachment.kind) && m_window.attachmentFileExists(attachment)) {
                                 ++count;
                             }
                         }
                     }
                     return count;
                 }());
    lines << QStringLiteral("rows=%1").arg(rows.size());
    // 候选 4 的判据起点：**建完行之后**，这一层真读了几次盘、读了多少字节（语音那一行的时长
    // 是建它时问的——见 `windows/VoicePlayerRow.h`）。点播放之后再报一次，看它有没有涨。
    lines << QStringLiteral("mediaFactsBeforePlay reads=%1 bytesRead=%2")
                 .arg(m_window.m_mediaFacts.reads())
                 .arg(m_window.m_mediaFacts.bytesRead());
    lines << QStringLiteral("modelBefore currentId=%1 state=%2")
                 .arg(m_window.playback().currentId().isEmpty() ? QStringLiteral("<none>")
                                                            : m_window.playback().currentId())
                 .arg(QLatin1String(media_playback::stateName(m_window.playback().state())));
    lines << processMemoryLine(QStringLiteral("memBeforePlay"));
    for (int i = 0; i < rows.size(); ++i) {
        rows.at(i)->grab(); // 屏幕外的行一次都没画过——逼出一次真实绘制
        lines << QStringLiteral("row[%1] %2").arg(i).arg(rows.at(i)->debugSummary());
        lines << QStringLiteral("row[%1] id=%2").arg(i).arg(rows.at(i)->voiceId());
        // 这一条自己的文件被读了几次、多少字节（判据"同一段音频只被读了 1 次"）。
        lines << QStringLiteral("row[%1] mediaReads=%2 bytesRead=%3")
                     .arg(i)
                     .arg(m_window.m_mediaFacts.readsOf(rows.at(i)->voicePath()))
                     .arg(m_window.m_mediaFacts.bytesReadOf(rows.at(i)->voicePath()));
        if (i == 0) {
            describeVoiceFile(QStringLiteral("row[0].file"), rows.at(i)->voicePath());
        }
    }

    if (rows.isEmpty()) {
        lines << QStringLiteral("verdict=没有可放的语音附件（夹具不对）");
        writeProbeReport(file, lines);
        return;
    }

    // ---- [1] 卡片上就地播放（点真的那颗按钮）----
    VoicePlayerRow *first = rows.at(0);
    const QString firstId = first->voiceId();
    first->debugClickPlayPause();
    // 等解码器把时长量出来（这一步在真机上要几十到几百毫秒）
    wait(1500);
    lines << QStringLiteral("afterPlay model currentId=%1 state=%2 durationMs=%3 positionMs=%4")
                 .arg(m_window.playback().currentId())
                 .arg(QLatin1String(media_playback::stateName(m_window.playback().state())))
                 .arg(m_window.playback().duration())
                 .arg(m_window.playback().position());
    lines << QStringLiteral("afterPlay row0 %1").arg(first->debugSummary());
    if (rows.size() >= 2) {
        lines << QStringLiteral("afterPlay row1 %1").arg(rows.at(1)->debugSummary());
    }
    // 候选 01 的判据：播放 1.5 秒里，**非当前行**只该有构造时那一次呈现；
    // 若跟着位置回调重画，这里会随拍数增长（2 行夹具上约十几次）。
    int nonCurrentRenders = 0;
    for (int i = 1; i < rows.size(); ++i) {
        nonCurrentRenders += rows.at(i)->debugRenderCount();
    }
    lines << QStringLiteral("afterPlay nonCurrentRenders=%1").arg(nonCurrentRenders);
    lines << QStringLiteral("afterPlay playingOnlyOnce=%1")
                 .arg(m_window.playback().state() == media_playback::MediaPlaybackState::Playing
                          && m_window.playback().currentId() == firstId
                      ? 1
                      : 0);
    // 候选 4 的判据落点：点到同一条之后，**那一段音频一共被读了几次**——建行时读了一次，
    // 点播放（`MediaPlayback::resetFor` 先从容器头量时长）**不该**再读第二次。
    lines << QStringLiteral("afterPlay mediaFacts reads=%1 playedFileReads=%2 playedFileBytes=%3")
                 .arg(m_window.m_mediaFacts.reads())
                 .arg(m_window.m_mediaFacts.readsOf(first->voicePath()))
                 .arg(m_window.m_mediaFacts.bytesReadOf(first->voicePath()));
    {
        const QString shot = file + QStringLiteral(".playing.png");
        lines << QStringLiteral("playingShot=%1 saved=%2").arg(shot).arg(m_window.grab().save(shot) ? 1 : 0);
    }

    // 位置真的在走（"就地播放"不是只把状态改成 playing）
    const qint64 positionA = m_window.playback().position();
    wait(700);
    const qint64 positionB = m_window.playback().position();
    lines << QStringLiteral("positionAdvanced=%1 positionA=%2 positionB=%3")
                 .arg(positionB > positionA ? 1 : 0)
                 .arg(positionA)
                 .arg(positionB);
    lines << processMemoryLine(QStringLiteral("memPlaying"));

    // ---- [2] 进度可以拖，拖到哪就从哪播 ----
    const qint64 duration = m_window.playback().duration();
    if (duration > 1000) {
        const qint64 target = duration / 2;
        first->debugSeekTo(target);
        wait(500);
        lines << QStringLiteral("seekTarget=%1 positionAfterSeek=%2 slider=%3 range=%4..%5")
                     .arg(target)
                     .arg(m_window.playback().position())
                     .arg(first->progressSlider()->value())
                     .arg(first->progressSlider()->minimum())
                     .arg(first->progressSlider()->maximum());
        // 拖完之后**还在放**（`QMediaPlayer::setPosition` 会把状态推到暂停，模型要补回来）
        lines << QStringLiteral("seekKeptPlaying=%1")
                     .arg(m_window.playback().state() == media_playback::MediaPlaybackState::Playing
                          ? 1
                          : 0);
    } else {
        lines << QStringLiteral("seekSkipped=1 durationMs=%1").arg(duration);
    }

    // ---- [3] 暂停 / 接着放 ----
    first->debugClickPlayPause();
    wait(300);
    lines << QStringLiteral("afterPause playing=%1 row0 %2")
                 .arg(m_window.playback().state() == media_playback::MediaPlaybackState::Playing ? 1 : 0)
                 .arg(first->debugSummary());
    first->debugClickPlayPause();
    wait(300);
    lines << QStringLiteral("afterResume playing=%1 row0 %2")
                 .arg(m_window.playback().state() == media_playback::MediaPlaybackState::Playing ? 1 : 0)
                 .arg(first->debugSummary());

    // ---- [4] 点另一条：前一条自动停 ----
    if (rows.size() >= 2) {
        VoicePlayerRow *second = rows.at(1);
        const QString secondId = second->voiceId();
        second->debugClickPlayPause();
        wait(1200);
        lines << QStringLiteral("afterSwitch model currentId=%1 state=%2")
                     .arg(m_window.playback().currentId())
                     .arg(QLatin1String(media_playback::stateName(m_window.playback().state())));
        lines << QStringLiteral("afterSwitch row0 %1").arg(first->debugSummary());
        lines << QStringLiteral("afterSwitch row1 %1").arg(second->debugSummary());
        lines << QStringLiteral("afterSwitch onlyOnePlaying=%1 switched=%2")
                     .arg(m_window.playback().state() == media_playback::MediaPlaybackState::Playing
                              && m_window.playback().currentId() == secondId
                          ? 1
                          : 0)
                     .arg(m_window.playback().currentId() == secondId ? 1 : 0);
    } else {
        lines << QStringLiteral("switchSkipped=1（夹具里只有一条语音）");
    }

    // ---- [5] 列表被整批重建之后：播放不中断、新控件知道自己那一条在响 ----
    const QString playingId = m_window.playback().currentId();
    const qint64 beforeRebuildPosition = m_window.playback().position();
    m_window.rebuildList(); // 与切筛选 / 数据变更 tick 走的是**同一个函数**
    wait(700);
    {
        const QVector<VoicePlayerRow *> rebuilt = voiceRows();
        lines << QStringLiteral("afterRebuild rows=%1 currentId=%2 state=%3 playingIdKept=%4 "
                                "positionAdvanced=%5")
                     .arg(rebuilt.size())
                     .arg(m_window.playback().currentId())
                     .arg(QLatin1String(media_playback::stateName(m_window.playback().state())))
                     .arg(m_window.playback().currentId() == playingId ? 1 : 0)
                     .arg(m_window.playback().position() > beforeRebuildPosition ? 1 : 0);
        int aware = 0;
        for (VoicePlayerRow *row : rebuilt) {
            row->grab();
            // "它知道自己在放吗"问的是**呈现口径**（按钮上已经不写字了，读 text 会得到
            // "一行都不知道"的假结论——那正是这一条探针存在的理由）
            if (row->voiceId() == playingId && row->debugShowsPlaying()) {
                ++aware;
            }
            lines << QStringLiteral("afterRebuild row id=%1 %2")
                         .arg(row->voiceId())
                         .arg(row->debugSummary());
        }
        lines << QStringLiteral("afterRebuild rowsShowingItPlays=%1").arg(aware);
        // 整批重建（每个播放条都是**新控件**，各自又要一次时长）之后，那一段音频**还是只被读过
        // 一次**——"缓存住了"这件事在这里被看见（`reads` 不涨、`playedFileReads` 仍是 1）。
        lines << QStringLiteral("afterRebuild mediaFacts reads=%1 playingFileReads=%2")
                     .arg(m_window.m_mediaFacts.reads())
                     .arg(m_window.m_mediaFacts.readsOf(playingId));
    }

    // ---- [6] 收尾：停下之后模型回到"没有在响的那一条" ----
    m_window.playback().stop();
    wait(200);
    lines << QStringLiteral("afterStop currentId=%1 state=%2")
                 .arg(m_window.playback().currentId().isEmpty() ? QStringLiteral("<none>")
                                                            : m_window.playback().currentId())
                 .arg(QLatin1String(media_playback::stateName(m_window.playback().state())));
    {
        const auto memory = processMemorySnapshot();
        lines << QStringLiteral("afterStop stopPrivateMB=%1 stopWsMB=%2 sourceCleared=%3")
                     .arg(double(memory.privateBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                     .arg(double(memory.workingSetBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                     .arg(m_window.playback().sourceCleared() ? 1 : 0);
    }
    lines << processMemoryLine(QStringLiteral("memAfterStop"));
    {
        const QVector<VoicePlayerRow *> rebuilt = voiceRows();
        int playingButtons = 0;
        for (VoicePlayerRow *row : rebuilt) {
            if (row->debugShowsPlaying()) {
                ++playingButtons;
            }
        }
        lines << QStringLiteral("afterStop playingButtons=%1").arg(playingButtons);
    }

    writeProbeReport(file, lines);
}


// ===== debugCardText =====
void TimelineProbes::debugCardText(const QString &file)
{
    // 卡片正文那条规矩（用户点名）：**任意位置换行**（超长英文词也断）、**最多 4 行**、
    // 多出来的以 `…` 收尾并给一行「展开全文 / 收起」。这里走真的：报一遍 → 点一次开关 →
    // 重建之后再报一遍 → 再点一次回到收起。
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto firstCardText = [this]() -> CardText * {
        const QList<CardText *> texts = m_window.m_listContainer->findChildren<CardText *>(
            QStringLiteral("jiweiCardContent"));
        return texts.isEmpty() ? nullptr : texts.first();
    };
    const auto describe = [&firstCardText](QStringList &lines, const QString &tag) {
        CardText *text = firstCardText();
        if (text == nullptr) {
            lines << QStringLiteral("%1 <null>").arg(tag);
            return;
        }
        lines << QStringLiteral("%1 naturalLines=%2 shownLines=%3 truncated=%4 expanded=%5 "
                                "toggle=%6 geom=%7x%8 shownChars=%9 shownTail=%10")
                     .arg(tag)
                     .arg(text->naturalLines())
                     .arg(text->shownLines())
                     .arg(text->isTruncated() ? 1 : 0)
                     .arg(text->isExpanded() ? 1 : 0)
                     .arg(text->hasToggle() ? 1 : 0)
                     .arg(text->width())
                     .arg(text->height())
                     .arg(text->shownText().length())
                     .arg(text->shownText().right(1));
    };

    QStringList lines;
    lines << QStringLiteral("viewportWidth=%1").arg(m_window.m_scroll->viewport()->width());
    describe(lines, QStringLiteral("collapsed"));
    wait(200);

    CardText *text = firstCardText();
    if (text != nullptr && text->hasToggle()) {
        text->debugClickToggle(); // 与用户点击同一个信号
        wait(400);                // 重建是这一拍之后的（列表整批重建）
        describe(lines, QStringLiteral("expanded"));
        CardText *again = firstCardText();
        if (again != nullptr && again->hasToggle()) {
            again->debugClickToggle();
            wait(400);
            describe(lines, QStringLiteral("collapsedAgain"));
        }
    }

    // ---- [4] 排版缓存：1–2k 字正文的重复重绘 / 展开 / 收起 / 改宽 ----
    //
    // 判据（`build/tools/test-card-text.py` 断言）：
    //   - `perfPaint2` 的 `fitBuilds` / `paintLayoutBuilds` 都是 0（输入没变，第二次 repaint
    //     不该再碰整段排版）；
    //   - `perfExpand` / `perfCollapse` / `perfResize` 各恰好建 1 次整段排版（fitBuilds=1）；
    //   - 收起态画的是截断后的短文本，所以 `perfCollapse` 会多一次 `paintLayoutBuilds=1`
    //     （这是**短文本**布局，不是整段重排）。
    //
    // 夹具就在探针里造：把第一条卡片正文换成约 1500 字，宽度、字体、DPI 与真卡片一致。
    CardText *perf = firstCardText();
    if (perf == nullptr) {
        lines << QStringLiteral("perf <null>");
    } else {
        QString longText;
        while (longText.size() < 1500) {
            longText += QStringLiteral("这是一条用来量卡片正文排版的、很长很长的记录内容。");
        }
        perf->setExpanded(false);
        perf->setMaxLines(4);
        perf->setText(longText);
        QApplication::processEvents();
        wait(150); // 让卡片/行按新正文落位（之后只量布局，不再量布局系统）

        const auto counters = []() {
            const CardText::CacheCounters value = CardText::debugCacheCounters();
            return QStringLiteral("fitBuilds=%1 paintLayoutBuilds=%2 cacheHits=%3")
                .arg(value.fitBuilds)
                .arg(value.paintLayoutBuilds)
                .arg(value.cacheHits);
        };

        // setText 的失效面：换一段文本必须真的重建一次。
        CardText::debugResetCacheCounters();
        perf->setText(longText + QStringLiteral("尾"));
        lines << QStringLiteral("perfAfterSetText %1").arg(counters());

        // 同一张卡连续两帧：第一帧允许付一次（这里 setText 已经付过，所以是命中），
        // 第二帧必须是 0 / 0。
        CardText::debugResetCacheCounters();
        perf->repaint();
        lines << QStringLiteral("perfPaint1 %1").arg(counters());
        CardText::debugResetCacheCounters();
        perf->repaint();
        lines << QStringLiteral("perfPaint2 %1").arg(counters());

        // 同屏连续 10 帧（输入不变）：耗时与构建次数一起报，改前/改后同一把尺子。
        CardText::debugResetCacheCounters();
        QElapsedTimer paintClock;
        paintClock.start();
        constexpr int kPaintRounds = 10;
        for (int i = 0; i < kPaintRounds; ++i) {
            perf->repaint();
        }
        const qint64 paintUs = paintClock.nsecsElapsed() / 1000;
        lines << QStringLiteral("perfPaintBurst rounds=%1 totalUs=%2 avgUs=%3 %4")
                     .arg(kPaintRounds)
                     .arg(paintUs)
                     .arg(double(paintUs) / kPaintRounds, 0, 'f', 3)
                     .arg(counters());

        // 展开：与真实路径一样，setExpanded 之后布局会问一次 heightForWidth，再 repaint。
        CardText::debugResetCacheCounters();
        perf->setExpanded(true);
        perf->debugHeightForWidth(perf->width());
        perf->repaint();
        lines << QStringLiteral("perfExpand %1").arg(counters());

        // 收起：截断态要另建一份**短文本**布局给 draw（不是整段重排）。
        CardText::debugResetCacheCounters();
        perf->setExpanded(false);
        perf->debugHeightForWidth(perf->width());
        perf->repaint();
        lines << QStringLiteral("perfCollapse %1").arg(counters());

        // 改宽：resize → layout 问 heightForWidth → repaint，整段只该重建一次。
        const int oldWidth = perf->width();
        const int newWidth = qMax(120, oldWidth - 37);
        CardText::debugResetCacheCounters();
        perf->setFixedWidth(newWidth);
        perf->debugHeightForWidth(perf->width());
        perf->repaint();
        lines << QStringLiteral("perfResize width=%1->%2 %3")
                     .arg(oldWidth)
                     .arg(newWidth)
                     .arg(counters());
    }

    writeProbeReport(file, lines);
    QCoreApplication::exit(0);
}


// ===== debugCardTogglePaints =====
void TimelineProbes::debugCardTogglePaints(const QString &file)
{
    // 点一次「展开全文」（与用户点击同一个信号），把这一下**画了几帧**报出来。
    //
    // 判据：正文这个自绘控件一次开关只该在**最终高度**上画。它若在收起时那个矮盒子里先画了
    // 一次（多出来的那几行被裁掉、底下那一行「收起」还没出现），那一帧就是用户看到的"闪一下"。
    // 采样点同时报这一行与内容控件的高度：高度若分了三级，中间那一级就是被画出去的那一帧
    // （与绘制轨迹互为佐证，免得只信一个计数）。展开与收起**各报一拍**：两个方向都是同一个
    // 毛病（先标脏、后落位），只测一个方向会漏掉另一半。
    struct Snapshot
    {
        int viewport = 0;
        int rowPaints = 0;
        int worstRow = 0;
        int scroll = 0;
    };
    auto *lines = new QStringList;
    const auto firstCardText = [this]() -> CardText * {
        const QList<CardText *> texts =
            m_window.m_listContainer->findChildren<CardText *>(QStringLiteral("jiweiCardContent"));
        return texts.isEmpty() ? nullptr : texts.first();
    };
    const auto take = [this]() {
        Snapshot snapshot;
        snapshot.viewport = m_viewportPaints;
        snapshot.rowPaints = sumRowPaints();
        snapshot.worstRow = maxRowPaintsSince();
        snapshot.scroll = m_window.m_scroll->verticalScrollBar()->value();
        return snapshot;
    };
    // 采样行：**绝对值**（相对值读报告的人还得自己加，且"分了几级"要靠绝对值才看得出来）
    const auto sample = [this](const QString &tag, const Snapshot &before) {
        const QList<CardText *> texts =
            m_window.m_listContainer->findChildren<CardText *>(QStringLiteral("jiweiCardContent"));
        CardText *text = texts.isEmpty() ? nullptr : texts.first();
        QWidget *card = text != nullptr ? text->parentWidget() : nullptr;
        QWidget *row = card != nullptr ? card->parentWidget() : nullptr;
        QWidget *content = m_window.m_scroll->widget();
        return QStringLiteral(
                   "%1 t=%2us shownLines=%3 viewportPaints=%4 rowPaints=%5 worstRowPaints=%6 "
                   "textPaints=%7 textH=%8 cardH=%9 rowH=%10 listH=%11 contentH=%12 "
                   "viewportH=%13 scroll=%14 range=%15")
            .arg(tag)
            .arg(m_probeClock.isValid() ? m_probeClock.nsecsElapsed() / 1000 : -1)
            .arg(text != nullptr ? text->shownLines() : -1)
            .arg(m_viewportPaints - before.viewport)
            .arg(sumRowPaints() - before.rowPaints)
            .arg(maxRowPaintsSince() - before.worstRow)
            .arg(text != nullptr ? text->property("jiweiCardTextPaints").toInt() : -1)
            .arg(text != nullptr ? text->height() : -1)
            .arg(card != nullptr ? card->height() : -1)
            .arg(row != nullptr ? row->height() : -1)
            .arg(m_window.m_listContainer->height())
            .arg(content != nullptr ? content->height() : -1)
            .arg(m_window.m_scroll->viewport()->height())
            .arg(m_window.m_scroll->verticalScrollBar()->value() - before.scroll)
            .arg(m_window.m_scroll->verticalScrollBar()->maximum());
    };
    const auto clickLine = [this](const QString &tag, const CardText *text) {
        return QStringLiteral("%1=%2us textH=%3")
            .arg(tag)
            .arg(m_probeClock.nsecsElapsed() / 1000)
            .arg(text != nullptr ? text->height() : -1);
    };
    const auto traceLine = [](const QString &tag, const CardText *text) {
        return QStringLiteral("%1=%2")
            .arg(tag)
            .arg(text != nullptr
                     ? text->property("jiweiCardTextPaintTrace").toStringList().join(QLatin1Char(','))
                     : QString());
    };
    const auto resetTrace = [](CardText *text) {
        text->setProperty("jiweiCardTextPaints", 0);
        text->setProperty("jiweiCardTextPaintTrace", QStringList{});
    };

    // 先把积压的重绘排空再取基线：否则上一拍残留的那一次会被算到这一次头上（读出来恒为 1，
    // 就分不清"只画了最终一帧"与"多画了一帧"——与 `--debug-timeline-filter` 同一条理由）。
    QApplication::processEvents();
    m_window.repaint();
    QApplication::processEvents();

    CardText *text = firstCardText();
    if (text == nullptr || !text->hasToggle()) {
        lines->append(QStringLiteral("noToggle cardText=%1 hasToggle=%2")
                          .arg(text == nullptr ? 0 : 1)
                          .arg(text != nullptr && text->hasToggle() ? 1 : 0));
        writeProbeReport(file, *lines);
        QCoreApplication::exit(0);
        return;
    }

    // 正文自绘控件自己画了几次（它不在行/视口那两个计数里）：中间那一帧最可能就出在它身上
    // ——多出来的那几行挤在收起时那个矮盒子里。
    resetTrace(text);
    text->installEventFilter(this);
    m_probeClock.start(); // 采样行与绘制轨迹共用一个时钟（"先画还是先落位"靠它看）

    const Snapshot expandBefore = take();
    lines->append(sample(QStringLiteral("expandBaseline"), expandBefore));
    // 那一行开关在本窗**客户区**里的位置（逻辑像素）：屏幕连拍那条工具（`burst.ps1` 那一类）
    // 要拿它去点，才能拍到"用户真的点下去"的那几帧，而不是从探针的同步调用里推。
    const QRect toggle = text->debugToggleRect();
    const QPoint toggleAt = text->mapTo(&m_window, toggle.center());
    lines->append(QStringLiteral("toggleAt=%1,%2 toggleRect=%3x%4@%5,%6")
                      .arg(toggleAt.x())
                      .arg(toggleAt.y())
                      .arg(toggle.width())
                      .arg(toggle.height())
                      .arg(toggle.x())
                      .arg(toggle.y()));

    text->debugClickToggle(); // 与用户点击同一条路
    lines->append(clickLine(QStringLiteral("expandClickAt"), text));
    for (int delayMs : {0, 10, 30, 60, 120, 240, 600}) {
        QTimer::singleShot(delayMs, this, [this, lines, sample, expandBefore, delayMs]() {
            lines->append(sample(QStringLiteral("expandAt%1ms").arg(delayMs), expandBefore));
        });
    }
    // 第二拍：收起（等第一拍的采样都报完）。同一个探针里两个方向都走一遍，避免"只测展开"。
    QTimer::singleShot(800, this, [this, lines, sample, take, clickLine, traceLine, resetTrace,
                                   firstCardText]() {
        CardText *text = firstCardText();
        lines->append(traceLine(QStringLiteral("expandPaintTrace"), text));
        if (text == nullptr || !text->hasToggle()) {
            return; // 展开后这一条没得收（不该发生）：这一拍的采样照样报出来
        }
        resetTrace(text);
        const Snapshot collapseBefore = take();
        lines->append(sample(QStringLiteral("collapseBaseline"), collapseBefore));
        text->debugClickToggle();
        lines->append(clickLine(QStringLiteral("collapseClickAt"), text));
        for (int delayMs : {0, 10, 30, 60, 120, 240, 600}) {
            QTimer::singleShot(delayMs, this, [this, lines, sample, collapseBefore, delayMs]() {
                lines->append(sample(QStringLiteral("collapseAt%1ms").arg(delayMs), collapseBefore));
            });
        }
    });
    QTimer::singleShot(1600, this, [this, lines, file, firstCardText, traceLine]() {
        lines->append(traceLine(QStringLiteral("collapsePaintTrace"), firstCardText()));
        writeProbeReport(file, *lines);
        QCoreApplication::exit(0);
    });
}


// ===== debugRowWindow =====
void TimelineProbes::debugRowWindow(const QString &file)
{
    // 见头文件：滚到几个位置各报一遍。判据由 `build/tools/test-timeline-window.py` 断言。
    auto *lines = new QStringList;
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto sample = [this](QStringList &out, const QString &tag, qint64 updateMicros = -1,
                               qint64 rowUpdateMicros = -1) {
        QStringList visibleKeys;
        QString firstVisibleKey;
        // 第一张可见行的 y：脚本用它和 `topSpacer` 对账。空档**插错位置**时两者不相等
        // （实测：下档排在最前，`topSpacer=0` 而第一行在 y=3661——长列表首次打开整屏空白）。
        int firstRowTop = -1;
        for (QWidget *rowWidget : m_window.m_listContainer->findChildren<QWidget *>(
                 QString(), Qt::FindDirectChildrenOnly)) {
            if (!rowWidget->isHidden()) {
                const QString rowKey = rowWidget->property("jiweiRowKey").toString();
                if (firstVisibleKey.isEmpty()) {
                    firstVisibleKey = rowKey;
                }
                // 键里含正文（可能有换行）：**换成 '|'** 再进报告——否则报告一行会被折成好几行，
                // 读它的脚本就得去猜哪儿是断的（这一条踩过）。
                visibleKeys << rowKey.left(12).replace(QLatin1Char('\n'), QLatin1Char('|'));
                firstRowTop = firstRowTop < 0 ? rowWidget->y() : qMin(firstRowTop, rowWidget->y());
            }
        }
        // 候选 05：对**这一屏上真的一行**走一次右键的定位（`rowForKey(当前键)`），数它为这一行
        // 重算了几把身份键。索引命中恒为 0；回退扫描时会等于 `m_rows` 的行数——脚本按这个断言
        // "一次右键不随行数增长"。
        int menuKeyComputes = -1;
        int menuFallbacks = -1;
        if (!firstVisibleKey.isEmpty()) {
            m_window.m_rowForKeyKeyComputes = 0;
            m_window.m_rowForKeyFallbacks = 0;
            m_window.rowForKey(firstVisibleKey);
            menuKeyComputes = m_window.m_rowForKeyKeyComputes;
            menuFallbacks = m_window.m_rowForKeyFallbacks;
        }
        // P1-5：窗口外还有多少项没解析（证明"进入窗口才读文件头/容器头"）与多少项落成
        // "不可用"；`imageSources` / `mediaReads` 是这一层真读了几次盘。
        int thumbDeferred = 0;
        int thumbUnavailable = 0;
        for (const TimelineWindow::RowPlan &plan : std::as_const(m_window.m_rowPlan)) {
            for (const attachment_geometry::Item &item : plan.attachmentLayout.thumbnails) {
                if (item.state == attachment_geometry::State::Deferred) {
                    ++thumbDeferred;
                }
            }
            thumbUnavailable += plan.attachmentLayout.unreadable;
        }
        out << QStringLiteral("%1 planned=%2 built=%3 containerH=%4 topSpacer=%5 bottomSpacer=%6 "
                              "estimateComputes=%7 cheapHeightComputes=%8 heightCache=%9 "
                              "previewRebuilds=%10 fileExistsStats=%11 pooled=%12 visible=%13 "
                              "updateMicros=%14 rowUpdateMicros=%15 thumbDeferred=%16 "
                              "thumbUnavailable=%17 imageSources=%18 mediaReads=%19 "
                              "claimMicros=%20 buildMicros=%21 mountMicros=%22 "
                              "estimateMicros=%23 cheapEstimateMicros=%24 "
                              "retireMicros=%25 staleMicros=%26 showMicros=%27 "
                              "firstRowTop=%28 menuKeyComputes=%29 menuFallbacks=%30 "
                              "windowUpdates=%31")
                   .arg(tag)
                   .arg(m_window.m_lastPlannedRowCount)
                   .arg(m_window.m_lastBuiltRowCount)
                   .arg(m_window.m_listContainer->height())
                   .arg(m_window.m_topSpacer != nullptr ? m_window.m_topSpacer->sizeHint().height()
                                                        : 0)
                   .arg(m_window.m_bottomSpacer != nullptr
                            ? m_window.m_bottomSpacer->sizeHint().height()
                            : 0)
                   .arg(m_window.m_estimatedHeightComputes)
                   .arg(m_window.m_cheapHeightComputes)
                   .arg(m_window.m_heightCache.size())
                   .arg(m_window.m_inputPreview != nullptr
                            ? m_window.m_inputPreview->previewRebuilds()
                            : -1)
                   .arg(m_window.m_fileExistsStats)
                   .arg(m_window.m_rowHost.pooledCount())
                   .arg(visibleKeys.join(QLatin1Char('+')))
                   .arg(updateMicros)
                   .arg(rowUpdateMicros)
                   .arg(thumbDeferred)
                   .arg(thumbUnavailable)
                   .arg(m_window.m_imageThumbs.sourceCount())
                   .arg(m_window.m_mediaFacts.reads())
                   .arg(m_window.m_perf.claimNs / 1000)
                   .arg(m_window.m_perf.buildNs / 1000)
                   .arg(m_window.m_perf.mountNs / 1000)
                   .arg(m_window.m_perf.estimateNs / 1000)
                   .arg(m_window.m_perf.cheapEstimateNs / 1000)
                   .arg(m_window.m_perf.retireNs / 1000)
                   .arg(m_window.m_perf.staleNs / 1000)
                   .arg(m_window.m_perf.showNs / 1000)
                   .arg(firstRowTop)
                   .arg(menuKeyComputes)
                   .arg(menuFallbacks)
                   .arg(m_window.m_rowWindowUpdates);
    };

    QScrollBar *bar = m_window.m_scroll->verticalScrollBar();
    lines->append(QStringLiteral("contentH=%1 viewportH=%2 scrollMax=%3 plannedTotal=%4 rows=%5")
                      .arg(m_window.m_scroll->widget() != nullptr
                               ? m_window.m_scroll->widget()->height()
                               : -1)
                      .arg(m_window.m_scroll->viewport()->height())
                      .arg(bar->maximum())
                      .arg(m_window.m_rowPlanTotalHeight)
                      .arg(m_window.m_lastPlannedRowCount));
    // **记下每一步用的绝对滚动值**：`maximum()` 会随会话变（内容高度只增不减那条口径），
    // 照着它现算"回到第 2 步"会落到另一个位置上——那测不到"同一位置同一组行"。
    QVector<int> visitValues;
    for (int step = 0; step <= 4; ++step) {
        const int value = bar->maximum() * step / 4;
        visitValues.append(value);
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        QElapsedTimer timer;
        timer.start();
        bar->setValue(value);
        // 滚动合并（ADR-0079）：`setValue` 只启 16ms 合并表，真正的重算在定时器里；探针
        // 不能干等一帧再量，所以**当场落定**——量到的仍是"这个位置的一次完整重算"。
        m_window.flushScrollUpdate();
        const qint64 updateMicros = timer.nsecsElapsed() / 1000;
        const qint64 rowUpdateMicros = m_window.m_perf.windowNs / 1000;
        m_window.m_perf.active = false;
        wait(150);
        sample(*lines, QStringLiteral("at%1").arg(step), updateMicros, rowUpdateMicros);
    }
    // 滚回第二步**同一个绝对位置**（同一个位置应当得到同一组可见行——窗口是"位置的函数"）
    {
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        QElapsedTimer timer;
        timer.start();
        bar->setValue(visitValues.at(2));
        m_window.flushScrollUpdate();
        const qint64 updateMicros = timer.nsecsElapsed() / 1000;
        const qint64 rowUpdateMicros = m_window.m_perf.windowNs / 1000;
        m_window.m_perf.active = false;
        wait(150);
        sample(*lines, QStringLiteral("backTo2"), updateMicros, rowUpdateMicros);
    }
    // **滚动合并的判据**（ADR-0079）：真实拖动是一串 `valueChanged`。这里连续改 8 个位置、
    // 中间不跑事件循环（与拖动时同一拍抵达的事件等价），落定时只该有**一次**重算——
    // 改前每一下都会同步跑一遍（8 次），那正是"滚动条不跟手"的来源。
    {
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        QElapsedTimer timer;
        timer.start();
        const int before = m_window.m_rowWindowUpdates;
        const int maximum = bar->maximum();
        // 终点取 8/9（与前面几拍的 0 / 1/4 / 1/2 / 3/4 / 1 都不同）：这一遍真要建一屏新卡，
        // 量到的才是"8 个位置合成一次完整重算"，而不是"位置没变、只挪了空档"。
        for (int i = 0; i < 8; ++i) {
            bar->setValue(maximum * (i + 1) / 9);
        }
        m_window.flushScrollUpdate();
        const qint64 updateMicros = timer.nsecsElapsed() / 1000;
        const qint64 rowUpdateMicros = m_window.m_perf.windowNs / 1000;
        m_window.m_perf.active = false;
        const int burstUpdates = m_window.m_rowWindowUpdates - before;
        wait(150);
        sample(*lines, QStringLiteral("burst8"), updateMicros, rowUpdateMicros);
        lines->last() += QStringLiteral(" burstUpdates=%1").arg(burstUpdates);
    }
    // 同一件事走**生产路径**（不 flush）：8 个位置之后让事件循环跑一拍，16ms 的合并表应当
    // 自己落定**一次**。上一步证明"待办只落一次"，这一步证明"定时器真的会来跑"——两件都成立，
    // 用户拖动时的行为才是"滚动条立刻动、内容一帧后到"。
    {
        m_window.m_perf = TimelineWindow::PerfPhases{};
        m_window.m_perf.active = true;
        QElapsedTimer timer;
        timer.start();
        const int before = m_window.m_rowWindowUpdates;
        const int maximum = bar->maximum();
        for (int i = 0; i < 8; ++i) {
            bar->setValue(maximum * (i + 1) / 11); // 终点 8/11，同样与前面几拍不同
        }
        wait(80); // 不 flush：给 16ms 合并表（+ 一轮事件循环）留时间
        const qint64 updateMicros = timer.nsecsElapsed() / 1000;
        const qint64 rowUpdateMicros = m_window.m_perf.windowNs / 1000;
        m_window.m_perf.active = false;
        const int timerBurstUpdates = m_window.m_rowWindowUpdates - before;
        sample(*lines, QStringLiteral("timerBurst8"), updateMicros, rowUpdateMicros);
        lines->last() += QStringLiteral(" timerBurstUpdates=%1").arg(timerBurstUpdates);
    }
    writeProbeReport(file, *lines);
    QCoreApplication::exit(0);
}

// ===== debugCardAttachments =====

namespace
{
/// **几何清单**（只给探针看）：把一条行控件的子树按"缩进 + 类名 + 高"打出来，深度 4 层。
///
/// 为什么要它：立"这一行多高"的口径（架构审查候选 2 第 1 步）必须拿**真值**去对，而不是
/// 读代码推——卡片里那几层（卡片自己的内边距/阴影余量、正文控件、附件区、流式布局的行距）
/// 任何一处推错，代价是将来 windowing 的滚动位置偏掉，而那是静默的。
void dumpRowGeometry(QStringList &out, QWidget *root)
{
    out << QStringLiteral("geometry root=%1 h=%2")
               .arg(QString::fromLatin1(root->metaObject()->className()))
               .arg(root->height());
    const std::function<void(QWidget *, int)> walk = [&](QWidget *widget, int depth) {
        if (widget == nullptr || depth > 3) {
            return;
        }
        QLayout *layout = widget->layout();
        if (layout == nullptr) {
            return;
        }
        for (int i = 0; i < layout->count(); ++i) {
            QLayoutItem *item = layout->itemAt(i);
            if (item == nullptr) {
                continue;
            }
            const QString indent(depth + 1, QLatin1Char(' '));
            if (QWidget *child = item->widget()) {
                QString name = QString::fromLatin1(child->metaObject()->className());
                if (!child->objectName().isEmpty()) {
                    name += QLatin1Char('#') + child->objectName();
                }
                out << QStringLiteral("geometry%1%2 h=%3").arg(indent).arg(name).arg(child->height());
                walk(child, depth + 1);
            } else if (item->spacerItem() != nullptr) {
                out << QStringLiteral("geometry%1<spacer h=%2>")
                           .arg(indent)
                           .arg(item->sizeHint().height());
            }
        }
    };
    walk(root, 0);
}
} // namespace

void TimelineProbes::debugCardAttachments(const QString &file)
{
    // 附件很多的那一条（`build/tools/test-card-attachments.py` 造的夹具）：卡片**收起时**
    // 缩略图区与行区各最多 3 行，末尾一行「展开更多（还有 N 项）」；点一次全显出来、
    // 再点一次收回去。这里走真的：数出**可见/隐藏**的项数、报开关那一行的字与卡片高度。
    auto *lines = new QStringList;
    const auto wait = [](int ms) {
        QEventLoop loop;
        QTimer::singleShot(ms, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const auto describe = [this](QStringList &out, const QString &tag) {
        // 逐行报（**按行控件**数，不是整个列表）：夹具里第一条挂 12 张图、第二条只挂 2 张，
        // 后者不该有「展开更多」那一行——"该有的有、不该有的没有"要能分开看。
        bool dumpedParts = false;
        for (QWidget *rowWidget : m_window.m_listContainer->findChildren<QWidget *>(
                 QString(), Qt::FindDirectChildrenOnly)) {
            if (rowWidget->isHidden()) {
                continue;
            }
            // **几何清单**（只报第一条，够用且报告不至于爆）：行 → 卡片 → 卡片里的每一项，
            // 各是多少高。立"这一行多高"的口径（架构审查候选 2 第 1 步）要用它的**真值**，
            // 不能靠读代码推。
            if (!dumpedParts) {
                dumpedParts = true;
                dumpRowGeometry(out, rowWidget);
            }
            int thumbsShown = 0;
            int thumbsHidden = 0;
            for (const QString &name :
                 {QStringLiteral("jiweiEntryImageThumb"), QStringLiteral("jiweiVideoThumb")}) {
                for (QWidget *thumb : rowWidget->findChildren<QWidget *>(name)) {
                    (thumb->isHidden() ? thumbsHidden : thumbsShown)++;
                }
            }
            int rowsShown = 0;
            int rowsHidden = 0;
            for (const QString &name :
                 {QStringLiteral("jiweiFileRow"), QStringLiteral("jiweiVoicePlayerRow")}) {
                for (QWidget *attachmentRow : rowWidget->findChildren<QWidget *>(name)) {
                    (attachmentRow->isHidden() ? rowsHidden : rowsShown)++;
                }
            }
            auto *more = rowWidget->findChild<LinkRow *>(QStringLiteral("jiweiAttachmentMore"));
            out << QStringLiteral("%1 thumbsShown=%2 thumbsHidden=%3 rowsShown=%4 "
                                  "rowsHidden=%5 moreText=%6 rowH=%7")
                       .arg(tag)
                       .arg(thumbsShown)
                       .arg(thumbsHidden)
                       .arg(rowsShown)
                       .arg(rowsHidden)
                       .arg(more != nullptr ? more->text() : QStringLiteral("<none>"))
                       .arg(rowWidget->height());
        }
    };

    QStringList result;
    result << QStringLiteral("viewportWidth=%1 listWidth=%2 collapsedThumbLimit=%3")
                  .arg(m_window.m_scroll->viewport()->width())
                  .arg(m_window.m_listContainer->width())
                  .arg(TimelineWindow::collapsedThumbnailLimit(m_window.m_listContainer));
    // **只建屏幕上的行**（架构审查候选 2）的三条判据：计划里几行 / 真建了几行 / 列表容器多高
    // （后者必须等于"整列都建出来"时的总高——空档算错时它一眼就露）。小列表（少于阈值）时
    // `builtRows == plannedRows`、空档都是 0，与从前逐字相同。
    result << QStringLiteral("plannedRows=%1 builtRows=%2 containerH=%3 topSpacer=%4 bottomSpacer=%5")
                  .arg(m_window.m_lastPlannedRowCount)
                  .arg(m_window.m_lastBuiltRowCount)
                  .arg(m_window.m_listContainer->height())
                  .arg(m_window.m_topSpacer != nullptr ? m_window.m_topSpacer->sizeHint().height() : 0)
                  .arg(m_window.m_bottomSpacer != nullptr
                           ? m_window.m_bottomSpacer->sizeHint().height()
                           : 0);
    describe(result, QStringLiteral("collapsed"));
    wait(200);
    // **收起态这一拍之后，这一层真解了几张**（架构审查候选 1 的判据）：应当约等于**可见张数**，
    // 而不是"这一条挂了几个附件"。必须在这里取——下面的"展开"会把每一项都解出来
    // （那是必要的：它们真的上屏了），之后就分不出"藏起来的那些有没有被解"了。
    result << QStringLiteral("imageDecodesWhileCollapsed=%1").arg(m_window.m_imageThumbs.decodes());

    // 点**第一条**卡片上的那一行「展开更多」（与用户点它同一条路：装上去的那个 handler）
    const auto firstMoreRow = [this]() -> LinkRow * {
        for (QWidget *rowWidget : m_window.m_listContainer->findChildren<QWidget *>(
                 QString(), Qt::FindDirectChildrenOnly)) {
            if (rowWidget->isHidden()) {
                continue;
            }
            if (auto *more = rowWidget->findChild<LinkRow *>(QStringLiteral("jiweiAttachmentMore"))) {
                return more;
            }
        }
        return nullptr;
    };
    LinkRow *more = firstMoreRow();
    if (more == nullptr) {
        result << QStringLiteral("noMoreRow");
        writeProbeReport(file, result);
        QCoreApplication::exit(0);
        return;
    }
    more->debugClick();
    wait(400);
    describe(result, QStringLiteral("expanded"));

    // 展开着**把卡全部换一遍**（`clear()` 之后再重建 = "这一批行的控件全部从零来过"那条路）：
    // 新卡必须照样认得"这一条是展开着的"，否则它建出来就是一堆全显示的附件、**没有**那一行
    // 「收起」，用户再也收不回去。
    m_window.m_rowHost.clear();
    m_window.rebuildList();
    wait(400);
    describe(result, QStringLiteral("expandedAfterRebuild"));

    LinkRow *afterRebuild = firstMoreRow();
    if (afterRebuild == nullptr) {
        result << QStringLiteral("noMoreRowAfterRebuild");
        writeProbeReport(file, result);
        QCoreApplication::exit(0);
        return;
    }
    afterRebuild->debugClick(); // 同一行（此刻它的字是「收起 ▴」）
    wait(400);
    describe(result, QStringLiteral("collapsedAgain"));
    writeProbeReport(file, result);
    QCoreApplication::exit(0);
}


// ===== dumpGeometry =====
void TimelineProbes::dumpGeometry(const QString &file) const
{
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    stream << "window=" << m_window.width() << "x" << m_window.height() << " frame="
           << m_window.frameGeometry().width() << "x"
           << m_window.frameGeometry().height() << "\n";
    const auto report = [&stream](const char *name, const QWidget *widget, const QWidget *origin) {
        if (widget == nullptr) {
            return;
        }
        const QPoint topLeft = widget->mapTo(origin, QPoint(0, 0));
        stream << name << "=" << topLeft.x() << "," << topLeft.y() << " " << widget->width() << "x"
               << widget->height() << "\n";
    };
    report("title", m_window.m_titleLabel, &m_window);
    report("sortButton", m_window.m_sortButton, &m_window);
    report("addButton", m_window.m_addButton, &m_window);
    report("inputPanel", m_window.m_inputPanel, &m_window);
    report("searchEdit", m_window.m_searchEdit, &m_window);
    // 五档全报：几何核对要能看出"五颗胶囊有没有把搜索框顶出内容列"。
    // 名字要带上分类（filter0=Record … ），否则光看下标对不上是哪一档。
    for (int i = 1; i < kFilterButtonCount; ++i) {
        if (m_window.m_filterButtons[i] != nullptr) {
            const QPoint topLeft = m_window.m_filterButtons[i]->mapTo(&m_window, QPoint(0, 0));
            stream << "filter" << i << "(" << m_window.m_filterButtons[i]->text() << ")=" << topLeft.x() << ","
                   << topLeft.y() << " " << m_window.m_filterButtons[i]->width() << "x"
                   << m_window.m_filterButtons[i]->height() << "\n";
        }
    }
    report("startPicker", m_window.m_startPicker, &m_window);
    report("endPicker", m_window.m_endPicker, &m_window);
    if (m_window.m_resetButton != nullptr) {
        report("resetButton", m_window.m_resetButton, &m_window);
    }
    report("scroll", m_window.m_scroll, &m_window);
    report("listContainer", m_window.m_listContainer, &m_window);
    if (m_window.m_inputEdit != nullptr) {
        report("inputEdit", m_window.m_inputEdit, &m_window);
    }
    // 第一张卡片的行/本体（本体 = 行控件内缩阴影余量）
    const QList<QWidget *> rows = m_window.m_listContainer->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
    // 最靠上的那张**可见**行：`rows.first()` 是"最先建的那个"（创建顺序），计划/数据量
    // 换过之后它未必还在第一位。要判"首屏有没有被空档推到后面"得看位置。
    QWidget *firstVisibleRow = nullptr;
    for (QWidget *candidate : rows) {
        if (!candidate->isHidden()
            && (firstVisibleRow == nullptr || candidate->y() < firstVisibleRow->y())) {
            firstVisibleRow = candidate;
        }
    }
    if (firstVisibleRow != nullptr) {
        report("firstVisibleRow", firstVisibleRow, &m_window);
    }
    if (!rows.isEmpty()) {
        QWidget *row = rows.first();
        report("firstRow", row, &m_window);
        const QList<HoverCardFrame *> cards = row->findChildren<HoverCardFrame *>();
        if (!cards.isEmpty()) {
            HoverCardFrame *card = cards.first();
            const QPoint topLeft = card->mapTo(&m_window, QPoint(0, 0));
            stream << "firstCardWidget=" << topLeft.x() << "," << topLeft.y() << " " << card->width()
                   << "x" << card->height() << "\n";
            // 阴影余量从卡片自己问（HoverCardFrame::shadowMargin()）：探针的"本体"
            // 与生产画的同一份，不另抄一个常量。
            const int shadow = card->shadowMargin();
            stream << "firstCardBody=" << (topLeft.x() + shadow) << ","
                   << (topLeft.y() + shadow) << " " << (card->width() - 2 * shadow)
                   << "x" << (card->height() - 2 * shadow) << "\n";
        }
    }
    // 数据变更的判据（`test-timeline-reload.py` 用）：只有 goals.json 变化才会让这两个数涨。
    stream << "reloadCount=" << m_reloadCount << " watcherReloads=" << m_watcherReloads
           << " rebuildCount=" << m_rebuildCount << "\n";
    stream << "watcherRunning=" << (m_window.m_context.watcher != nullptr
                                           && m_window.m_context.watcher->isRunning()
                                       ? 1
                                       : 0)
           << " goalsPath=" << m_window.m_context.goalsPath
           << " watched=" << (m_window.m_context.watcher != nullptr
                                  ? m_window.m_context.watcher->paths().join(QLatin1Char('|'))
                                  : QString())
           << "\n";
    stream.flush();
}


} // namespace probes
} // namespace jiwei
