// 统计与报表的读门面：与 `GoalRepository` 同一形状（一次加载 → 值对象快照 → 句柄在实现里归还）。
//
// 此前这一族**没有任何门面**，仪式全在页面里：
//   - `StatsPage::loadData()` 是一个 138 行的函数，里面 29 次 FFI 调用 + 手工 `jiwei_stats_free`，
//     而且**混着一处写操作**（`jiwei_sessions_cleanup_orphaned`，清理引用已删除目标的孤立会话）；
//   - `ReportWindow` 自己维护 `std::unordered_map<qint64, ReportHandle>` 区间缓存、容量上限、
//     失效标记与裸指针身份比较（`m_loadedHandle`），"必须走 FFI 的 free"这条约束靠注释传达。
//
// 现在读侧只有两个入口：`stats()` 与 `report(range)`，都返回**值对象快照**（句柄在函数返回前
// 已归还）。缓存与失效也在实现里：
//   - 统计快照与区间报表快照各自一份；`AppContext` 已把 `Watcher` 接到 `onDataChanged()` 上，
//     数据文件一变就整体作废（对应 ADR-0008 的令牌接缝，本模块不再自己记时间戳）；
//   - 区间报表按 `ReportQuery`（起始日 + 结束日 + 加载日）缓存，容量上限 24（与原先
//     ReportWindow 一致）；数据变化由 `generation` 推进，缓存只在 `report()` 里统一清理。
//
// 三条约束：
//   1. 快照是**值**：调用方持有它不牵涉任何 C 句柄，也不再需要"守卫"这类概念。
//   2. 行里的字符串已转成 QString；核心那些"借用指针、不要释放"的约定止步于本模块。
//   3. 本模块**只读**。孤立会话清理（启动加载时的清理）是写，已移到启动写会话
//      （`main.cpp` 的 `GoalRepository::Edit::removeOrphanedSessions`）：读路径不再写盘，
//      清理也直接用那个写会话已打开的目标句柄（ADR-0086），不再重解析 goals.json。
#pragma once

#include <QDate>

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include <optional>

#include "data/ReportQuery.h"
#include "durationtext.h" // secondsToHours：秒 → 小时的唯一换算处

namespace jiwei
{

struct AppContext;
class Watcher;

/// 今日目标活动一行（对应 `jiwei_stats_activity_row_t`，标题已是 QString）。
struct StatsActivity
{
    QString goalTitle;
    int pomodoroCount = 0;
    int fragmentCount = 0;
};

/// 热力图一格（对应 `jiwei_stats_heat_row_t`；日期由 `epochDay` 换算）。
struct StatsHeatCell
{
    QDate date;
    int focusSessions = 0;
    int focusSeconds = 0;
    int fragmentSessions = 0;
    int fragmentSeconds = 0;
    int completedGoals = 0;
};

/// 本周一天的柱（0=周日）。
struct StatsWeeklyBar
{
    int focusSeconds = 0;
    int fragmentSeconds = 0;
};

/// 统计页一次加载的全部数据（今日/昨日/本周/本月/累计 + 两个列表）。
struct StatsSnapshot
{
    int todayFocusSessions = 0;
    int todayFocusSeconds = 0;
    int todayFragmentSessions = 0;
    int todayFragmentSeconds = 0;
    int yesterdayFocusSessions = 0;
    int yesterdayFocusSeconds = 0;
    int yesterdayFragmentSessions = 0;
    int yesterdayFragmentSeconds = 0;

    int monthFocusSeconds = 0;
    int monthFragmentSeconds = 0;
    int totalFocusSessions = 0;
    int totalFocusSeconds = 0;
    int totalFragmentSessions = 0;
    int totalFragmentSeconds = 0;

    int streakDays = 0;
    int activeDays = 0;

    QVector<StatsActivity> activities;
    QVector<StatsHeatCell> heatCells;  // 84 格，日期升序，从最早一周的周日开始
    QVector<StatsWeeklyBar> weeklyBars; // 7 天，0=周日
};

/// 报表里的一行目标统计（对应 `jiwei_report_goal_row_t`，标题已是 QString）。
struct ReportGoalRow
{
    QString title;
    int focusSessions = 0;
    int totalSeconds = 0;
    int pomodoroFocusSeconds = 0;
    int pomodoroCount = 0;
    int stopwatchSeconds = 0;
    int countdownSeconds = 0;
    int fragmentCount = 0;
    bool isCompleted = false;
    bool isFailed = false;
    bool isPending = false;
    bool isRecurring = false;
    int recurringCompletions = 0;
};

/// 报表总览 8 指标（汇总）。
struct ReportOverview
{
    int pomodoroCount = 0;
    int pomodoroSeconds = 0;
    int fragmentCount = 0;
    int fragmentSeconds = 0;
    int totalSeconds = 0;
    int activeGoalCount = 0;
    int completedGoalCount = 0;

    /// 每个进行中目标的平均时长（小时）——总时长 / 进行目标数，没有目标时为 0。
    /// 是渲染时反复要用的派生值，所以跟着快照一起给。
    double averageHoursPerGoal() const
    {
        // 秒 → 小时走 `secondsToHours`（与页面的小时文案同一处换算，别再写 / 3600.0）
        return activeGoalCount > 0 ? secondsToHours(totalSeconds) / activeGoalCount : 0.0;
    }

    /// 专注会话数 = 番茄钟 + 碎片（报表的两个分类都属专注）。
    /// 测试拿它确认"分类之和与总数自洽"；界面上这一格显示的是番茄钟那一列。
    int focusSessionsOfGoals() const { return pomodoroCount + fragmentCount; }
};

/// 一次报表加载的结果：总览 + 目标行 + 这次取数的身份。
///
/// 身份就是 `query`（区间 + 加载日，见 `ReportQuery`）与仓库的 `generation`：
/// 两者都没变即同一份数据，窗口可以直接跳过重渲染。失败不再用"键为 0"表达，
/// 而是 `StatsRepository::report()` 返回 `std::optional` 的空值。
struct ReportSnapshot
{
    ReportOverview overview;
    QVector<ReportGoalRow> goalRows;
    ReportQuery query;
    /// 取数时仓库的数据代。数据文件一变就前进，报表缓存与渲染身份都以它为准。
    quint64 generation = 0;
};

class StatsRepository : public QObject
{
    Q_OBJECT

public:
    explicit StatsRepository(const AppContext *context);

    /// 统计页一次加载（**只读**；孤立会话清理在启动写会话里，不在这里）。
    /// 加载失败时返回的判空依据是 `heatCells` 为空——核心把失败也表达成空快照。
    StatsSnapshot stats() const;

    /// 按查询取报表快照；同一 query 直接复用（不重新解析数据文件）。
    /// 取不到时返回空 optional，且不碰缓存（调用方据此保留原视图）。
    std::optional<ReportSnapshot> report(const ReportQuery &query);

    /// 数据文件变了：推进数据代（由 `AppContext::watcher` 触发）。
    /// 报表缓存只在 `report()` 发现自己的代落后时才清理——失效只有一个明确出口。
    void onDataChanged();

signals:
    /// 数据文件变了：读侧缓存已作废，下一次 `stats()` / `report()` 会重新取数。
    ///
    /// 统计页接这个而不是直接接 `Watcher`：页面不必知道本模块有没有缓存、什么时候作废；
    /// 本模块也不再有自己的写盘回声需要过滤（清理已移到启动写会话）。**只对 sessions.json /
    /// goals.json 的变化发**（ADR-0074）——settings.json 与本模块读的东西无关。
    void changed();

private:
    /// 惰性绑定监视器：`AppContext::load()` 先建 goals/stats，再建 watcher，最后接信号。
    void ensureBound() const;

    /// 变化清单 → 只把"我读的那两份"转成一次缓存作废。
    void onWatchedPathsChanged(const QVector<QString> &paths);

    const AppContext *m_context;
    /// 是否已经绑好监视器（避免每次调用都重复 connect）。
    mutable bool m_bound = false;

    /// 数据代：`onDataChanged()` 每次 +1。快照记下取数时的代，窗口据此判断能否跳过重绘。
    quint64 m_generation = 1;

    /// 区间报表缓存：键 = `ReportQuery`，容量上限 24。
    mutable QHash<ReportQuery, ReportSnapshot> m_reportCache;
    /// 缓存内容对应的数据代；与 `m_generation` 不同时在下一次 `report()` 里清空。
    mutable quint64 m_reportCacheGeneration = 0;
};

} // namespace jiwei
