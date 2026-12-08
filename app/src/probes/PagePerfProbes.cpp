#include "probes/PagePerfProbes.h"

#include "MainWindow.h"
#include "appcontext.h"
#include "dictation/ModelDownloader.h"
#include "dictation/Service.h"
#include "pages/SettingsPage.h"
#include "pages/StatsPage.h"
#include "probes/ProbeReport.h"
#include "theme/Theme.h"
#include "update/UpdateService.h"
#include "windows/ReportWindow.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>

#include <algorithm>
#include <cstdint>
#include <optional>

namespace jiwei
{
namespace probes
{
namespace
{

qint64 median(QVector<qint64> samples)
{
    if (samples.isEmpty()) {
        return -1;
    }
    std::sort(samples.begin(), samples.end());
    return samples.at(samples.size() / 2);
}

void settle(int milliseconds)
{
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

/// 报表快照的稳定摘要（FNV-1a 64）：把总览与每一行目标逐字段喂进去，用于比较
/// "改前 / 改后"的行集合与数值是否一致。不要用 `qHash`（带随机种子，跨进程不可比）。
quint64 reportDigest(const ReportSnapshot &snapshot)
{
    quint64 hash = 0xcbf29ce484222325ULL;
    const auto feed = [&hash](const void *data, int size) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (int i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 0x00000100000001b3ULL;
        }
    };
    const auto feedInt = [&feed](int value) { feed(&value, int(sizeof(value))); };
    const auto feedText = [&feed, &feedInt](const QString &text) {
        const QByteArray bytes = text.toUtf8();
        feedInt(int(bytes.size()));
        feed(bytes.constData(), int(bytes.size()));
    };

    feedInt(snapshot.overview.pomodoroCount);
    feedInt(snapshot.overview.pomodoroSeconds);
    feedInt(snapshot.overview.fragmentCount);
    feedInt(snapshot.overview.fragmentSeconds);
    feedInt(snapshot.overview.totalSeconds);
    feedInt(snapshot.overview.activeGoalCount);
    feedInt(snapshot.overview.completedGoalCount);
    feedInt(int(snapshot.goalRows.size()));
    for (const ReportGoalRow &row : snapshot.goalRows) {
        feedText(row.title);
        feedInt(row.focusSessions);
        feedInt(row.totalSeconds);
        feedInt(row.pomodoroFocusSeconds);
        feedInt(row.pomodoroCount);
        feedInt(row.stopwatchSeconds);
        feedInt(row.countdownSeconds);
        feedInt(row.fragmentCount);
        feedInt(row.isCompleted ? 1 : 0);
        feedInt(row.isFailed ? 1 : 0);
        feedInt(row.isPending ? 1 : 0);
        feedInt(row.isRecurring ? 1 : 0);
        feedInt(row.recurringCompletions);
    }
    return hash;
}

} // namespace

void PagePerfProbe::fillReportRows(ReportWindow &window, int count)
{
    window.m_goalRows.clear();
    window.m_goalRows.reserve(count);
    for (int i = 0; i < count; ++i) {
        ReportWindow::GoalRow row;
        row.title = QStringLiteral("目标 %1 · 季度复盘与下一步行动").arg(i + 1);
        row.focusSessions = (i * 37) % 400;
        row.totalSeconds = (i * 613) % 200000;
        row.pomodoroFocusSeconds = (i * 271) % 120000;
        row.pomodoroCount = (i * 17) % 300;
        row.stopwatchSeconds = (i * 53) % 60000;
        row.countdownSeconds = (i * 11) % 30000;
        row.fragmentCount = (i * 7) % 200;
        row.isCompleted = (i % 17) == 0;
        row.isFailed = (i % 23) == 0;
        row.isPending = (i % 29) == 0;
        row.isRecurring = (i % 31) == 0;
        row.recurringCompletions = i % 9;
        row.prepare();
        window.m_goalRows.append(row);
    }
}

void PagePerfProbe::setReportSearch(ReportWindow &window, const QString &text)
{
    window.m_searchText = text;
}

void PagePerfProbe::setReportSort(ReportWindow &window, int sortIndex)
{
    window.m_sortIndex = sortIndex;
}

void PagePerfProbe::rebuildReport(ReportWindow &window) { window.rebuildGoalList(); }

int PagePerfProbe::reportPoolSize(const ReportWindow &window)
{
    return int(window.m_itemPool.size());
}

int PagePerfProbe::reportShownCards(const ReportWindow &window)
{
    QWidget *goals = window.m_goalsLayout != nullptr ? window.m_goalsLayout->parentWidget() : nullptr;
    if (goals == nullptr) {
        return 0;
    }
    int shown = 0;
    const QList<QWidget *> children = goals->findChildren<QWidget *>(Qt::FindDirectChildrenOnly);
    for (QWidget *child : children) {
        // 探针窗口没有走完整的事件循环，`isVisible()` 可能因为祖先还没上屏而为假；
        // 这里看的是"这一张卡有没有被重建循环 hide 掉"（与池子口径一致）。
        if (!child->isHidden()) {
            ++shown;
        }
    }
    return shown;
}

int runReportPerfProbe(RunContext &ctx, const QString &report)
{
    if (ctx.context == nullptr) {
        return -1;
    }
    auto *lines = new QStringList;

    // 候选 15：报表取数的 goals 指纹。先清一次读快照，量"冷加载"；随后只推数据失效
    // （goals 内容没变）再量一次，第二次应命中 goals 读快照、不再整份解析。
    if (ctx.context->stats != nullptr) {
        const QDate end = QDate::currentDate();
        const QDate start = end.addYears(-3);
        ctx.context->stats->onDataChanged();
        jiwei_goals_snapshot_reset();
        uint64_t hits0 = 0;
        uint64_t misses0 = 0;
        uint64_t entries0 = 0;
        jiwei_goals_snapshot_stats(&hits0, &misses0, &entries0);

        QElapsedTimer timer;
        timer.start();
        const ReportQuery query{start, end, QDate::currentDate()};
        const std::optional<ReportSnapshot> cold = ctx.context->stats->report(query);
        const qint64 reportLoadUs = timer.nsecsElapsed() / 1000;
        uint64_t hits1 = 0;
        uint64_t misses1 = 0;
        uint64_t entries1 = 0;
        jiwei_goals_snapshot_stats(&hits1, &misses1, &entries1);

        ctx.context->stats->onDataChanged();
        timer.restart();
        const std::optional<ReportSnapshot> warm = ctx.context->stats->report(query);
        const qint64 reportReloadUs = timer.nsecsElapsed() / 1000;
        uint64_t hits2 = 0;
        uint64_t misses2 = 0;
        uint64_t entries2 = 0;
        jiwei_goals_snapshot_stats(&hits2, &misses2, &entries2);

        lines->append(
            QStringLiteral(
                "reportRange=%1..%2 reportLoadUs=%3 reportColdLoadUs=%4 "
                "reportGoalsHits=%5 reportGoalsMisses=%6 "
                "reportColdGoalsHits=%7 reportColdGoalsMisses=%8 "
                "reportGoalRows=%9 reportReloadRows=%10 reportDigest=%11 reportReloadDigest=%12")
                .arg(start.toString(Qt::ISODate))
                .arg(end.toString(Qt::ISODate))
                .arg(reportReloadUs) // 第二次（数据失效、goals 未变）：判据看这一条
                .arg(reportLoadUs)   // 第一次冷加载：含 goals 整份解析
                .arg(qulonglong(hits2 - hits1))
                .arg(qulonglong(misses2 - misses1))
                .arg(qulonglong(hits1 - hits0))
                .arg(qulonglong(misses1 - misses0))
                .arg(cold.has_value() ? cold->goalRows.size() : 0)
                .arg(warm.has_value() ? warm->goalRows.size() : 0)
                .arg(qulonglong(cold.has_value() ? reportDigest(*cold) : 0), 0, 16)
                .arg(qulonglong(warm.has_value() ? reportDigest(*warm) : 0), 0, 16));
    }

    const QVector<int> sizes = {313, 2000};
    const QStringList searches = {
        QStringLiteral("目标"), QStringLiteral("目标 1"), QStringLiteral("目标 12"),
        QStringLiteral("季度复盘"), QStringLiteral("不存在的词")};

    for (int count : sizes) {
        auto *window = new ReportWindow(*ctx.context->reportReader);
        window->resize(900, 900);
        window->show();
        settle(60);

        PagePerfProbe::fillReportRows(*window, count);
        QElapsedTimer timer;
        timer.start();
        PagePerfProbe::rebuildReport(*window);
        const qint64 firstBuildUs = timer.nsecsElapsed() / 1000;
        const int pool = PagePerfProbe::reportPoolSize(*window);

        QVector<qint64> searchSamples;
        for (int round = 0; round < 5; ++round) {
            for (const QString &term : searches) {
                PagePerfProbe::setReportSearch(*window, term);
                timer.restart();
                PagePerfProbe::rebuildReport(*window);
                searchSamples.append(timer.nsecsElapsed() / 1000);
            }
        }

        QVector<qint64> sortSamples;
        PagePerfProbe::setReportSearch(*window, QString());
        for (int round = 0; round < 5; ++round) {
            for (int sortIndex = 0; sortIndex < 6; ++sortIndex) {
                PagePerfProbe::setReportSort(*window, sortIndex);
                timer.restart();
                PagePerfProbe::rebuildReport(*window);
                sortSamples.append(timer.nsecsElapsed() / 1000);
            }
        }

        // 同一搜索词再来一次：UI 的去抖会挡住同一个词，但排序/数据变化路径仍会重刷。
        PagePerfProbe::setReportSearch(*window, QStringLiteral("目标 1"));
        PagePerfProbe::rebuildReport(*window);
        timer.restart();
        PagePerfProbe::rebuildReport(*window);
        const qint64 sameSearchUs = timer.nsecsElapsed() / 1000;

        PagePerfProbe::setReportSearch(*window, QString());
        PagePerfProbe::rebuildReport(*window);
        QVector<qint64> paintSamples;
        for (int round = 0; round < 3; ++round) {
            timer.restart();
            const QPixmap shot = window->grab();
            paintSamples.append(timer.nsecsElapsed() / 1000);
            Q_UNUSED(shot);
        }

        lines->append(QStringLiteral(
                          "rows=%1 pool=%2 shown=%3 firstBuildUs=%4 searchMedianUs=%5 "
                          "sortMedianUs=%6 sameSearchUs=%7 paintMedianUs=%8")
                          .arg(count)
                          .arg(pool)
                          .arg(PagePerfProbe::reportShownCards(*window))
                          .arg(firstBuildUs)
                          .arg(median(searchSamples))
                          .arg(median(sortSamples))
                          .arg(sameSearchUs)
                          .arg(median(paintSamples)));

        window->close();
        delete window;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    writeProbeReport(report, *lines);
    QCoreApplication::exit(0);
    return 0;
}

int runSettingsRefreshProbe(RunContext &ctx, const QString &report, int iterations)
{
    MainWindow &window = ctx.window;
    SettingsPage *page = window.settingsPage();
    if (page == nullptr) {
        return -1;
    }
    // 四个分类都建出来：后台刷新量的是"建好但不可见"的那一档。
    page->debugNavReport();
    QCoreApplication::processEvents();

    auto *updates = window.updateService();
    dictation::ModelDownloader *downloader = dictation::Service::downloader();
    auto *lines = new QStringList;
    lines->append(QStringLiteral("iterations=%1 settingsVisible=%2 currentTab=%3")
                      .arg(iterations)
                      .arg(page->isVisible() ? 1 : 0)
                      .arg(page->currentTab()));

    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < iterations; ++i) {
        updates->stateChanged();
    }
    const qint64 updateUs = timer.nsecsElapsed() / 1000;

    timer.restart();
    for (int i = 0; i < iterations; ++i) {
        downloader->stageChanged(dictation::ModelDownloader::Stage::Idle);
    }
    const qint64 stageUs = timer.nsecsElapsed() / 1000;

    timer.restart();
    for (int i = 0; i < iterations; ++i) {
        downloader->progress(i, iterations * 2);
    }
    const qint64 progressUs = timer.nsecsElapsed() / 1000;

    lines->append(QStringLiteral("hiddenUpdateStateUs=%1 hiddenDownloaderStageUs=%2 "
                                 "hiddenDownloaderProgressUs=%3")
                      .arg(updateUs)
                      .arg(stageUs)
                      .arg(progressUs));

    // 隐藏期间来一条"取消"结果：只该记脏，切过去时消息还在。
    downloader->cancelled();

    // 设置没变时反复显示 / 隐藏：showEvent 里的 loadFromSettings 还重写不重写全部控件。
    QVector<qint64> showLoads;
    for (int i = 0; i < 5; ++i) {
        QMetaObject::invokeMethod(&window, "showPage", Qt::DirectConnection, Q_ARG(int, 3));
        QCoreApplication::processEvents();
        showLoads.append(page->lastShowLoadMicros());
        QMetaObject::invokeMethod(&window, "showPage", Qt::DirectConnection, Q_ARG(int, 0));
        QCoreApplication::processEvents();
    }
    lines->append(QStringLiteral("shownLoadMedianUs=%1").arg(median(showLoads)));

    // 主题切换是否整页重建：控件数不变即没有重建（颜色/重绘由 Theme::apply 负责）。
    const bool wasDark = Theme::isDark();
    const int widgetsBefore = page->findChildren<QWidget *>().size();
    Theme::apply(!wasDark);
    const int widgetsAfter = page->findChildren<QWidget *>().size();
    Theme::apply(wasDark);
    lines->append(QStringLiteral("themeWidgetsBefore=%1 themeWidgetsAfter=%2")
                      .arg(widgetsBefore)
                      .arg(widgetsAfter));

    // 真的切到设置页，再点「关于」/「通用」：隐藏期间记下的脏必须在这一拍补上。
    QMetaObject::invokeMethod(&window, "showPage", Qt::DirectConnection, Q_ARG(int, 3));
    QCoreApplication::processEvents();
    auto *aboutButton = page->findChild<QPushButton *>(QStringLiteral("settingsNavButton3"));
    if (aboutButton != nullptr) {
        aboutButton->click();
        QCoreApplication::processEvents();
    }
    auto *aboutState = page->findChild<QLabel *>(QStringLiteral("aboutStateLabel"));
    lines->append(QStringLiteral("shownAboutState=%1")
                      .arg(aboutState != nullptr ? aboutState->text() : QString()));

    auto *generalButton = page->findChild<QPushButton *>(QStringLiteral("settingsNavButton2"));
    if (generalButton != nullptr) {
        generalButton->click();
        QCoreApplication::processEvents();
    }
    auto *dictationStatus =
        page->findChild<QLabel *>(QStringLiteral("dictationModelStatus_")
                                  + dictation::Service::spec().id);
    lines->append(QStringLiteral("shownDictationStatus=%1")
                      .arg(dictationStatus != nullptr ? dictationStatus->text() : QString()));
    auto *dictationMessage =
        page->findChild<QLabel *>(QStringLiteral("dictationMessageLabel"));
    lines->append(QStringLiteral("shownDictationMessage=%1")
                      .arg(dictationMessage != nullptr ? dictationMessage->text() : QString()));

    writeProbeReport(report, *lines);
    QCoreApplication::exit(0);
    return 0;
}

namespace
{
void sendHeatmapMove(HeatmapWidget *heatmap, const QPoint &local)
{
    const QPointF pos(local);
    QMouseEvent event(QEvent::MouseMove, pos, QPointF(heatmap->mapToGlobal(local)), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(heatmap, &event);
}

void sendBarMove(WeeklyBarsWidget *bars, const QPoint &local)
{
    const QPointF pos(local);
    QMouseEvent event(QEvent::MouseMove, pos, QPointF(bars->mapToGlobal(local)), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(bars, &event);
}

/// 一轮同格 100 次 mouseMove：进入这一格的那一次算 1 次构建，其余都是同格内移动。
/// 返回这一轮真的构建了几次 tooltip 文案；`us` 是这 100 次事件的墙钟耗时。
int runSameCellRound(HeatmapWidget *heatmap, int index, qint64 *us)
{
    const QPoint outside(1, 1);
    const QPoint center = heatmap->cellCenter(index);
    sendHeatmapMove(heatmap, outside);
    const int buildsBefore = heatmap->tooltipTextBuilds();
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 100; ++i) {
        sendHeatmapMove(heatmap, center);
    }
    *us = timer.nsecsElapsed() / 1000;
    return heatmap->tooltipTextBuilds() - buildsBefore;
}

int runCrossCellRound(HeatmapWidget *heatmap, const QVector<int> &indices, qint64 *us)
{
    const QPoint outside(1, 1);
    sendHeatmapMove(heatmap, outside);
    const int buildsBefore = heatmap->tooltipTextBuilds();
    QElapsedTimer timer;
    timer.start();
    for (int index : indices) {
        sendHeatmapMove(heatmap, heatmap->cellCenter(index));
    }
    *us = timer.nsecsElapsed() / 1000;
    return heatmap->tooltipTextBuilds() - buildsBefore;
}

int runSameBarRound(WeeklyBarsWidget *bars, int index, qint64 *us)
{
    const QPoint outside(1, 1);
    const QPoint center = bars->barCenter(index);
    sendBarMove(bars, outside);
    const int buildsBefore = bars->tooltipTextBuilds();
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 100; ++i) {
        sendBarMove(bars, center);
    }
    *us = timer.nsecsElapsed() / 1000;
    return bars->tooltipTextBuilds() - buildsBefore;
}

int runCrossBarRound(WeeklyBarsWidget *bars, const QVector<int> &indices, qint64 *us)
{
    const QPoint outside(1, 1);
    sendBarMove(bars, outside);
    const int buildsBefore = bars->tooltipTextBuilds();
    QElapsedTimer timer;
    timer.start();
    for (int index : indices) {
        sendBarMove(bars, bars->barCenter(index));
    }
    *us = timer.nsecsElapsed() / 1000;
    return bars->tooltipTextBuilds() - buildsBefore;
}
} // namespace

int runStatsHoverProbe(RunContext &ctx, const QString &report)
{
    // 真实页面走同一条 showEvent/loadData 路径；随后用同一份合成 84 格 / 7 柱夹具
    // 覆盖数据，确保改前改后量的是同一条悬停路径（与用户数据无关）。
    QMetaObject::invokeMethod(&ctx.window, "showPage", Qt::DirectConnection, Q_ARG(int, 1));
    QCoreApplication::processEvents();
    auto *page = ctx.window.findChild<StatsPage *>();
    if (page == nullptr) {
        return -1;
    }
    HeatmapWidget *heatmap = page->debugHeatmap();
    WeeklyBarsWidget *bars = page->debugWeeklyBars();
    if (heatmap == nullptr || bars == nullptr) {
        return -1;
    }

    QVector<HeatmapWidget::Cell> cells;
    cells.reserve(84);
    for (int i = 0; i < 84; ++i) {
        HeatmapWidget::Cell cell;
        cell.date = QDate(2026, 1, 1).addDays(i);
        cell.focusSessions = (i % 4) + 1;
        cell.focusSeconds = ((i * 137) % 7200) + 60;
        cell.fragmentSessions = (i % 3) + 1;
        cell.fragmentSeconds = ((i * 91) % 5400) + 30;
        cell.completedGoals = (i % 5) + 1;
        cells.append(cell);
    }
    heatmap->setCells(cells);

    QVector<WeeklyBarsWidget::DayBar> dayBars;
    dayBars.reserve(7);
    for (int i = 0; i < 7; ++i) {
        WeeklyBarsWidget::DayBar bar;
        bar.pomSeconds = 1200 + i * 300;
        bar.fragmentSeconds = 600 + i * 120;
        dayBars.append(bar);
    }
    bars->setBars(dayBars);

    constexpr int kRounds = 30;
    constexpr int kSameCellIndex = 42;
    const QVector<int> crossCells = {35, 36, 37, 38, 39};
    constexpr int kSameBarIndex = 2;
    const QVector<int> crossBars = {0, 1, 2, 3, 4};

    QVector<qint64> sameCellUs;
    QVector<qint64> crossCellUs;
    QVector<qint64> sameBarUs;
    QVector<qint64> crossBarUs;
    int sameCellBuilds = -1;
    int crossCellBuilds = -1;
    int sameBarBuilds = -1;
    int crossBarBuilds = -1;
    bool stable = true;
    const auto noteBuilds = [&stable](int measured, int *expected) {
        if (*expected < 0) {
            *expected = measured;
        } else if (*expected != measured) {
            stable = false;
        }
    };

    for (int round = 0; round < kRounds; ++round) {
        qint64 us = 0;
        noteBuilds(runSameCellRound(heatmap, kSameCellIndex, &us), &sameCellBuilds);
        sameCellUs.append(us);

        noteBuilds(runCrossCellRound(heatmap, crossCells, &us), &crossCellBuilds);
        crossCellUs.append(us);

        noteBuilds(runSameBarRound(bars, kSameBarIndex, &us), &sameBarBuilds);
        sameBarUs.append(us);

        noteBuilds(runCrossBarRound(bars, crossBars, &us), &crossBarBuilds);
        crossBarUs.append(us);
    }

    auto *lines = new QStringList;
    lines->append(QStringLiteral("rounds=%1 sameCellMoves=100 crossCells=5 stable=%2")
                      .arg(kRounds)
                      .arg(stable ? 1 : 0));

    // 数据换代：同一格也要重拼一次，否则悬停提示会停在旧文案（同格早退的前提是
    // 文案只取决于 index；setCells/setBars 已经换了内容）。
    const int heatBeforeRefresh = heatmap->tooltipTextBuilds();
    sendHeatmapMove(heatmap, QPoint(1, 1));
    sendHeatmapMove(heatmap, heatmap->cellCenter(kSameCellIndex));
    heatmap->setCells(cells);
    sendHeatmapMove(heatmap, heatmap->cellCenter(kSameCellIndex));
    const int heatRefreshBuilds = heatmap->tooltipTextBuilds() - heatBeforeRefresh - 1;

    const int barBeforeRefresh = bars->tooltipTextBuilds();
    sendBarMove(bars, QPoint(1, 1));
    sendBarMove(bars, bars->barCenter(kSameBarIndex));
    bars->setBars(dayBars);
    sendBarMove(bars, bars->barCenter(kSameBarIndex));
    const int barRefreshBuilds = bars->tooltipTextBuilds() - barBeforeRefresh - 1;

    lines->append(QStringLiteral("heatmap sameCellBuilds=%1 sameCellMedianUs=%2 "
                                 "crossBuilds=%3 crossMedianUs=%4 refreshBuilds=%5")
                      .arg(sameCellBuilds)
                      .arg(median(sameCellUs))
                      .arg(crossCellBuilds)
                      .arg(median(crossCellUs))
                      .arg(heatRefreshBuilds));
    lines->append(QStringLiteral("weekly sameCellBuilds=%1 sameCellMedianUs=%2 "
                                 "crossBuilds=%3 crossMedianUs=%4 refreshBuilds=%5")
                      .arg(sameBarBuilds)
                      .arg(median(sameBarUs))
                      .arg(crossBarBuilds)
                      .arg(median(crossBarUs))
                      .arg(barRefreshBuilds));
    writeProbeReport(report, *lines);
    QCoreApplication::exit(0);
    return 0;
}

} // namespace probes
} // namespace jiwei
