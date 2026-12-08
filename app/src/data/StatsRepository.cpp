#include "data/StatsRepository.h"

#include "appcontext.h"
#include "core/CoreError.h"
#include "core/Guard.h"

namespace jiwei
{

namespace
{
/// 统计一族的三类句柄（stats / report 各两族）都走统一守卫，这里只写释放函数名。
using StatsHandle = HandleGuard<jiwei_stats_free>;

/// 今日活动行：一次批次调用取回整批（先问总数再取数，与扁平行同一形状）。
QVector<const jiwei_stats_activity_row_t *> activityRows(jiwei_stats_handle *handle)
{
    QVector<const jiwei_stats_activity_row_t *> rows;
    const int total = jiwei_stats_activity_rows(handle, nullptr, 0);
    if (total <= 0) {
        return rows;
    }
    rows.resize(total);
    const int written = jiwei_stats_activity_rows(handle, rows.data(), total);
    if (written != total) {
        rows.resize(qMax(0, written));
    }
    return rows;
}

QVector<const jiwei_stats_heat_row_t *> heatRows(jiwei_stats_handle *handle)
{
    QVector<const jiwei_stats_heat_row_t *> rows;
    const int total = jiwei_stats_heat_rows(handle, nullptr, 0);
    if (total <= 0) {
        return rows;
    }
    rows.resize(total);
    const int written = jiwei_stats_heat_rows(handle, rows.data(), total);
    if (written != total) {
        rows.resize(qMax(0, written));
    }
    return rows;
}

QVector<const jiwei_report_goal_row_t *> reportGoalRows(jiwei_report_handle *handle)
{
    QVector<const jiwei_report_goal_row_t *> rows;
    const int total = jiwei_report_goal_rows(handle, nullptr, 0);
    if (total <= 0) {
        return rows;
    }
    rows.resize(total);
    const int written = jiwei_report_goal_rows(handle, rows.data(), total);
    if (written != total) {
        rows.resize(qMax(0, written));
    }
    return rows;
}

/// 借用指针 → QString（行里的字符串指向句柄内部，随句柄存活，不释放）。
QString borrowed(const char *text)
{
    return text != nullptr ? QString::fromUtf8(text) : QString();
}
} // namespace

StatsRepository::StatsRepository(const AppContext *context) : m_context(context) {}

void StatsRepository::ensureBound() const
{
    if (m_bound || m_context == nullptr || m_context->watcher == nullptr) {
        return;
    }
    m_bound = true;
    QObject::connect(m_context->watcher, &Watcher::dataChangedPaths, this,
                     &StatsRepository::onWatchedPathsChanged);
}

void StatsRepository::onWatchedPathsChanged(const QVector<QString> &paths)
{
    // 只读 sessions + goals（ADR-0074）：settings.json 变了不该让统计缓存作废。
    if (!anyPathChanged(paths, {m_context->sessionsPath, m_context->goalsPath})) {
        return;
    }
    onDataChanged();
}

void StatsRepository::onDataChanged()
{
    // 失效只有一个出口：这里只推进数据代，报表缓存由下一次 `report()` 自己清理。
    // 统计页的读操作不再顺手踢掉打开着的报表窗的缓存。
    ++m_generation;
    emit changed();
}

StatsSnapshot StatsRepository::stats() const
{
    ensureBound();

    StatsSnapshot snapshot;
    if (m_context == nullptr) {
        return snapshot;
    }

    // 读路径不写盘：孤立会话清理在启动写会话里（`main.cpp` 的
    // `GoalRepository::Edit::removeOrphanedSessions`），那里用已打开的目标句柄，
    // 不在这里重复解析 goals.json（ADR-0086）。
    //
    // goals 走与目标页同一个读快照（ADR-0151）：启动时统计预热与目标预热的 goals.json
    // 只解析一次。sessions 每次照常读（它没有 parse 缓存，1 MB 级成本可接受）。
    StatsHandle handle(jiwei_stats_load_stamped(
        m_context->sessionsPath.toUtf8().constData(),
        m_context->goalsPath.toUtf8().constData(),
        m_context->goalsStamp.constData()));
    if (handle.isNull()) {
        // 核心把"文件读不出来"和"读出来是空的"都表达成空快照，原因只在错误通道里。
        // 打一条日志：统计页整体空白时，这里是唯一的线索。
        qWarning("jiwei_stats_load 失败：sessions=%s goals=%s 原因=%s",
                 qPrintable(m_context->sessionsPath), qPrintable(m_context->goalsPath),
                 qPrintable(coreerror::last()));
        return snapshot;
    }
    jiwei_stats_handle *stats = handle.get();

    snapshot.todayFocusSessions = jiwei_stats_today_focus_sessions(stats);
    snapshot.todayFocusSeconds = jiwei_stats_today_focus_seconds(stats);
    snapshot.todayFragmentSessions = jiwei_stats_today_fragment_sessions(stats);
    snapshot.todayFragmentSeconds = jiwei_stats_today_fragment_seconds(stats);
    snapshot.yesterdayFocusSessions = jiwei_stats_yesterday_focus_sessions(stats);
    snapshot.yesterdayFocusSeconds = jiwei_stats_yesterday_focus_seconds(stats);
    snapshot.yesterdayFragmentSessions = jiwei_stats_yesterday_fragment_sessions(stats);
    snapshot.yesterdayFragmentSeconds = jiwei_stats_yesterday_fragment_seconds(stats);

    snapshot.monthFocusSeconds = jiwei_stats_month_focus_seconds(stats);
    snapshot.monthFragmentSeconds = jiwei_stats_month_fragment_seconds(stats);
    snapshot.totalFocusSessions = jiwei_stats_total_focus_sessions(stats);
    snapshot.totalFocusSeconds = jiwei_stats_total_focus_seconds(stats);
    snapshot.totalFragmentSessions = jiwei_stats_total_fragment_sessions(stats);
    snapshot.totalFragmentSeconds = jiwei_stats_total_fragment_seconds(stats);

    snapshot.streakDays = jiwei_stats_streak_days(stats);
    snapshot.activeDays = jiwei_stats_active_days(stats);

    for (const jiwei_stats_activity_row_t *row : activityRows(stats)) {
        if (row == nullptr) {
            continue;
        }
        StatsActivity activity;
        activity.goalTitle = borrowed(row->goal_title);
        activity.pomodoroCount = row->pomodoro_count;
        activity.fragmentCount = row->fragment_count;
        snapshot.activities.append(activity);
    }

    for (const jiwei_stats_heat_row_t *row : heatRows(stats)) {
        if (row == nullptr) {
            continue;
        }
        StatsHeatCell cell;
        // 核心给的是 Unix 纪元天数（与 `QDate(1970,1,1).addDays(n)` 对应）。
        cell.date = QDate(1970, 1, 1).addDays(row->epoch_day);
        cell.focusSessions = row->focus_sessions;
        cell.focusSeconds = row->focus_seconds;
        cell.fragmentSessions = row->fragment_sessions;
        cell.fragmentSeconds = row->fragment_seconds;
        cell.completedGoals = row->completed_goals;
        snapshot.heatCells.append(cell);
    }

    for (int day = 0; day < 7; ++day) {
        StatsWeeklyBar bar;
        bar.focusSeconds = jiwei_stats_week_focus_seconds(stats, day);
        bar.fragmentSeconds = jiwei_stats_week_fragment_seconds(stats, day);
        snapshot.weeklyBars.append(bar);
    }

    return snapshot;
}

std::optional<ReportSnapshot> StatsRepository::report(const ReportQuery &query)
{
    ensureBound();
    if (m_context == nullptr || !query.isValid()) {
        return std::nullopt;
    }

    // 数据代前进过：缓存整体作废一次（惰性，只有真正来取报表时才付这笔）。
    if (m_reportCacheGeneration != m_generation) {
        m_reportCache.clear();
        m_reportCacheGeneration = m_generation;
    }

    const auto cached = m_reportCache.constFind(query);
    if (cached != m_reportCache.constEnd()) {
        return cached.value(); // 同 query（含往返切类型）直接复用，不重新解析数据文件
    }

    const QByteArray sessionsPath = m_context->sessionsPath.toUtf8();
    const QByteArray goalsPath = m_context->goalsPath.toUtf8();
    // goals 与统计页/目标页共用读快照（ADR-0151）：同一代内容只解析一次。报表缓存
    // （上面的 m_reportCache）仍按 query 命中；只有数据文件变化后重新取数才走到这里。
    HandleGuard<jiwei_report_free> report(jiwei_report_load_stamped(
        sessionsPath.constData(), goalsPath.constData(), query.start.year(),
        query.start.month(), query.start.day(), query.end.year(), query.end.month(),
        query.end.day(), m_context->goalsStamp.constData()));
    if (report.isNull()) {
        return std::nullopt; // 失败：不写缓存，调用方据此保留原视图
    }
    jiwei_report_handle *handle = report.get();

    ReportSnapshot snapshot;
    snapshot.query = query;
    snapshot.generation = m_generation;

    snapshot.overview.pomodoroCount = jiwei_report_pomodoro_count(handle);
    snapshot.overview.pomodoroSeconds = jiwei_report_pomodoro_seconds(handle);
    snapshot.overview.fragmentCount = jiwei_report_fragment_count(handle);
    snapshot.overview.fragmentSeconds = jiwei_report_fragment_seconds(handle);
    snapshot.overview.totalSeconds = jiwei_report_total_seconds(handle);
    snapshot.overview.activeGoalCount = jiwei_report_active_goal_count(handle);
    snapshot.overview.completedGoalCount = jiwei_report_completed_goal_count(handle);

    for (const jiwei_report_goal_row_t *row : reportGoalRows(handle)) {
        if (row == nullptr) {
            continue;
        }
        ReportGoalRow goal;
        goal.title = borrowed(row->goal_title);
        goal.focusSessions = row->focus_sessions;
        goal.totalSeconds = row->total_seconds;
        goal.pomodoroFocusSeconds = row->pomodoro_focus_seconds;
        goal.pomodoroCount = row->pomodoro_count;
        goal.stopwatchSeconds = row->stopwatch_seconds;
        goal.countdownSeconds = row->countdown_seconds;
        goal.fragmentCount = row->fragment_count;
        goal.isCompleted = row->is_completed != 0;
        goal.isFailed = row->is_failed != 0;
        goal.isPending = row->is_pending != 0;
        goal.isRecurring = row->is_recurring != 0;
        goal.recurringCompletions = row->recurring_completions;
        snapshot.goalRows.append(goal);
    }

    // 容量上限与原先 ReportWindow 一致：界面上不会同时挂太多区间，防缓存无界增长。
    if (m_reportCache.size() >= 24) {
        m_reportCache.clear();
    }
    m_reportCache.insert(query, snapshot);
    return snapshot;
}

} // namespace jiwei
