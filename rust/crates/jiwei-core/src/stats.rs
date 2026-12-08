//! 统计聚合：按日/周/月/总维度汇总会话记录，报表按日期区间汇总到目标。
//! 口径按当前设计：
//! - 全局目标（global-goal）的会话不参与任何统计；
//! - 番茄专注 → 专注，秒表/倒计时 → 碎片，番茄休息 → 休息；
//! - 日期归属按会话 EndTime 的本地日历日；
//! - 周起始为周日（Sunday = 0）。

use std::collections::{BTreeMap, HashMap};

use chrono::{Datelike, NaiveDate};

use crate::model::{Goal, GoalStatus, GoalType, SessionRecord, SessionType, TimerSessionType};
use crate::GLOBAL_GOAL_ID;

/// 单日统计（completed_goals 仅在 detail/report 场景填充）。
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct DayStats
{
    pub date: NaiveDate,
    pub focus_sessions: i32,
    pub total_focus_seconds: i32,
    pub fragment_sessions: i32,
    pub total_fragment_seconds: i32,
    pub break_sessions: i32,
    pub total_break_seconds: i32,
    pub completed_goals: i32,
}

impl DayStats
{
    fn new(date: NaiveDate) -> Self
    {
        Self {
            date,
            ..Default::default()
        }
    }

    /// 按口径把一条会话计入（统计服务：专注/碎片/休息各归各位）。
    /// `include_breaks=false` 对应 DayDetailStats 语义（休息会话不参与，见 detail_range）。
    /// 全部五个统计入口的 classify-accumulate 都走这里——口径只在此声明。
    fn absorb(&mut self, session: &SessionRecord, include_breaks: bool)
    {
        self.absorb_kind(classify(session), session, include_breaks);
    }

    /// 已经分好类的那一档：一次遍历要同时喂给多个日桶时用它，避免每桶再 classify 一遍。
    fn absorb_kind(&mut self, kind: Option<SessionKind>, session: &SessionRecord, include_breaks: bool)
    {
        match kind {
            Some(SessionKind::Pomodoro) => {
                self.focus_sessions += 1;
                self.total_focus_seconds += session.duration_seconds;
            }
            Some(SessionKind::Fragment) => {
                self.fragment_sessions += 1;
                self.total_fragment_seconds += session.duration_seconds;
            }
            Some(SessionKind::Break) if include_breaks => {
                self.break_sessions += 1;
                self.total_break_seconds += session.duration_seconds;
            }
            _ => {}
        }
    }
}

/// 会话归类：全局目标会话排除在外。
#[derive(Clone, Copy)]
enum SessionKind
{
    Pomodoro,
    Fragment,
    Break,
}

fn classify(session: &SessionRecord) -> Option<SessionKind>
{
    if session.goal_id.as_deref() == Some(GLOBAL_GOAL_ID) {
        return None;
    }
    match (session.session_type, session.timer_type) {
        (SessionType::Focus, TimerSessionType::PomodoroFocus) => Some(SessionKind::Pomodoro),
        (SessionType::Focus, TimerSessionType::Stopwatch | TimerSessionType::Countdown) => {
            Some(SessionKind::Fragment)
        }
        (SessionType::Break, _) => Some(SessionKind::Break),
        _ => None,
    }
}

/// 单日统计（对应 GetDailyStatsAsync；completed_goals 恒为 0）。
pub fn daily_stats(sessions: &[SessionRecord], date: NaiveDate) -> DayStats
{
    let mut stats = DayStats::new(date);
    for session in sessions {
        if session.end_time.date_naive() != date {
            continue;
        }
        stats.absorb(session, true);
    }
    stats
}

/// 本周日起点（周日，按 DayOfWeek 归零）。
pub fn week_start(today: NaiveDate) -> NaiveDate
{
    today - chrono::Duration::days(today.weekday().num_days_from_sunday() as i64)
}

/// 批量区间日统计（含完成目标数，对应 GetDayDetailStatsRangeAsync）。
pub fn detail_range(
    sessions: &[SessionRecord],
    goals: &[Goal],
    start: NaiveDate,
    end: NaiveDate,
) -> BTreeMap<NaiveDate, DayStats>
{
    let mut result: BTreeMap<NaiveDate, DayStats> = BTreeMap::new();
    let mut date = start;
    while date <= end {
        result.insert(date, DayStats::new(date));
        date += chrono::Duration::days(1);
    }

    for session in sessions {
        // DayDetailStats 只统计专注/碎片，休息会话不参与（absorb 的 include_breaks=false）
        let Some(stats) = result.get_mut(&session.end_time.date_naive()) else {
            continue;
        };
        stats.absorb(session, false);
    }

    let completed = |date: NaiveDate| -> i32 {
        goals
            .iter()
            .filter(|g| {
                g.id != GLOBAL_GOAL_ID
                    && g.completed_at.is_some_and(|t| t.date_naive() == date)
            })
            .count() as i32
    };
    for stats in result.values_mut() {
        stats.completed_goals = completed(stats.date);
    }
    result
}

/// 本周 7 天统计（对应 GetWeeklyStatsAsync）。
pub fn weekly_stats(sessions: &[SessionRecord], today: NaiveDate) -> Vec<DayStats>
{
    let start = week_start(today);
    (0..7)
        .map(|i| daily_stats(sessions, start + chrono::Duration::days(i)))
        .collect()
}

/// 本月统计汇总（对应 GetMonthlyStatsAsync）。
pub fn monthly_stats(sessions: &[SessionRecord], year: i32, month: u32) -> DayStats
{
    let mut stats = DayStats::new(NaiveDate::from_ymd_opt(year, month, 1).expect("合法日期"));
    for session in sessions {
        let end = session.end_time.date_naive();
        if end.year() != year || end.month() != month {
            continue;
        }
        stats.absorb(session, true);
    }
    stats
}

/// 全部历史统计（对应 GetTotalStatsAsync）。
pub fn total_stats(sessions: &[SessionRecord]) -> DayStats
{
    let mut stats = DayStats::new(NaiveDate::default());
    for session in sessions {
        stats.absorb(session, true);
    }
    stats
}

/// 连续专注天数（对应 GetStreakDaysAsync：从今天往前数，遇到断档即停）。
pub fn streak_days(sessions: &[SessionRecord], today: NaiveDate) -> i32
{
    let mut focus_dates: Vec<NaiveDate> = sessions
        .iter()
        .filter(|s| s.session_type == SessionType::Focus && s.goal_id.as_deref() != Some(GLOBAL_GOAL_ID))
        .map(|s| s.end_time.date_naive())
        .collect();
    focus_dates.sort_unstable();
    focus_dates.dedup();
    focus_dates.reverse(); // 降序

    let mut streak = 0i32;
    for date in focus_dates {
        let expected = today - chrono::Duration::days(streak as i64);
        if date == expected {
            streak += 1;
        } else if date < expected {
            break;
        }
    }
    streak
}

/// 总活跃天数（有专注会话的distinct天数，对应 GetActiveDaysAsync）。
pub fn active_days(sessions: &[SessionRecord]) -> i32
{
    let mut dates: Vec<NaiveDate> = sessions
        .iter()
        .filter(|s| s.session_type == SessionType::Focus && s.goal_id.as_deref() != Some(GLOBAL_GOAL_ID))
        .map(|s| s.end_time.date_naive())
        .collect();
    dates.sort_unstable();
    dates.dedup();
    dates.len() as i32
}

/// 今日目标活动摘要（对应 GoalActivitySummary）。
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GoalActivity
{
    pub goal_title: String,
    pub pomodoro_count: i32,
    pub fragment_count: i32,
}

/// 今日各目标活动（按总次数降序，对应 GetTodayGoalActivityAsync）。
pub fn today_goal_activity(sessions: &[SessionRecord], today: NaiveDate) -> Vec<GoalActivity>
{
    let mut order: Vec<String> = Vec::new();
    let mut grouped: std::collections::HashMap<String, (i32, i32)> = std::collections::HashMap::new();
    for session in sessions {
        let kind = match classify(session) {
            Some(SessionKind::Pomodoro) => 0,
            Some(SessionKind::Fragment) => 1,
            _ => continue,
        };
        if session.end_time.date_naive() != today {
            continue;
        }
        let Some(title) = session.goal_title.as_deref().filter(|t| !t.is_empty()) else {
            continue;
        };
        let entry = grouped
            .entry(title.to_string())
            .or_insert_with(|| {
                order.push(title.to_string());
                (0, 0)
            });
        if kind == 0 {
            entry.0 += 1;
        } else {
            entry.1 += 1;
        }
    }
    let mut result: Vec<GoalActivity> = order
        .into_iter()
        .map(|title| {
            let (pomodoro_count, fragment_count) = grouped[&title];
            GoalActivity {
                goal_title: title,
                pomodoro_count,
                fragment_count,
            }
        })
        .collect();
    // 稳定排序：总次数降序
    result.sort_by(|a, b| {
        (b.pomodoro_count + b.fragment_count).cmp(&(a.pomodoro_count + a.fragment_count))
    });
    result
}

/// 统计页一次要的全部聚合（`jiwei_stats_load` 的源结构）。
///
/// 过去它是九次独立调用的组合：每次调用都从第一条会话重新扫到尾，于是同一个 sessions.json
/// 被扫了十五遍，goals 还被热力图的每个日期各扫一遍。这里把它们收成**一次会话遍历 + 一次
/// 目标遍历**；各字段仍走 `DayStats` 的同一套归类口径，结果与那八次调用逐项相同。
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DashboardStats
{
    pub today: DayStats,
    pub yesterday: DayStats,
    /// 周日开始，7 项。
    pub weekly: Vec<DayStats>,
    pub monthly: DayStats,
    pub total: DayStats,
    pub streak_days: i32,
    pub active_days: i32,
    pub activity: Vec<GoalActivity>,
    /// 热力图的 84 格（12 周，日期升序）。
    pub heatmap: Vec<DayStats>,
}

/// 统计页的全部聚合：**一次会话遍历 + 一次目标遍历**。
///
/// `today` 是调用方按本地日历取的那一天（与 `jiwei_stats_load` 原先的 `Local::now()` 一致）。
/// 各聚合的取舍（是否含休息、是否排除全局目标、日期归属）全部沿用 `daily_stats` /
/// `weekly_stats` / `monthly_stats` / `total_stats` / `streak_days` / `active_days` /
/// `today_goal_activity` / `detail_range` 的既有口径；本函数只是把它们合并到一趟里。
pub fn dashboard(sessions: &[SessionRecord], goals: &[Goal], today: NaiveDate) -> DashboardStats
{
    let yesterday = today - chrono::Duration::days(1);
    let week_start = week_start(today);
    let week_end = week_start + chrono::Duration::days(6);
    let heat_start = week_start - chrono::Duration::days(77);
    let year = today.year();
    let month = today.month();

    let mut today_stats = DayStats::new(today);
    let mut yesterday_stats = DayStats::new(yesterday);
    let mut weekly: Vec<DayStats> = (0..7)
        .map(|offset| DayStats::new(week_start + chrono::Duration::days(offset)))
        .collect();
    let mut monthly = DayStats::new(NaiveDate::from_ymd_opt(year, month, 1).expect("合法日期"));
    let mut total = DayStats::new(NaiveDate::default());

    // 热力图的 84 格：区间是连续的，下标 = 距 heat_start 的日历天数，不需要哈希表。
    let mut heatmap: Vec<DayStats> = Vec::with_capacity(84);
    let mut date = heat_start;
    while date <= week_end {
        heatmap.push(DayStats::new(date));
        date += chrono::Duration::days(1);
    }

    // 连击 / 活跃共用一份日期集合；今日活动按首次出现顺序保留标题。
    let mut focus_dates: std::collections::HashSet<NaiveDate> = std::collections::HashSet::new();
    let mut activity_order: Vec<&str> = Vec::new();
    let mut activity: std::collections::HashMap<&str, (i32, i32)> =
        std::collections::HashMap::new();

    for session in sessions {
        let date = session.end_time.date_naive();
        let kind = classify(session);

        if date == today {
            today_stats.absorb_kind(kind, session, true);

            // 今日活动只认专注/碎片（不认休息与全局目标），按首次出现顺序保留标题。
            let slot = match kind {
                Some(SessionKind::Pomodoro) => Some(0),
                Some(SessionKind::Fragment) => Some(1),
                _ => None,
            };
            if let Some(slot) = slot {
                if let Some(title) = session.goal_title.as_deref().filter(|t| !t.is_empty()) {
                    let entry = activity.entry(title).or_insert_with(|| {
                        activity_order.push(title);
                        (0, 0)
                    });
                    if slot == 0 {
                        entry.0 += 1;
                    } else {
                        entry.1 += 1;
                    }
                }
            }
        }
        if date == yesterday {
            yesterday_stats.absorb_kind(kind, session, true);
        }
        if date >= week_start && date <= week_end {
            let index = date.signed_duration_since(week_start).num_days() as usize;
            weekly[index].absorb_kind(kind, session, true);
        }
        if date.year() == year && date.month() == month {
            monthly.absorb_kind(kind, session, true);
        }
        total.absorb_kind(kind, session, true);
        let heat_offset = date.signed_duration_since(heat_start).num_days();
        if (0..heatmap.len() as i64).contains(&heat_offset) {
            heatmap[heat_offset as usize].absorb_kind(kind, session, false);
        }

        if session.session_type == SessionType::Focus
            && session.goal_id.as_deref() != Some(GLOBAL_GOAL_ID)
        {
            focus_dates.insert(date);
        }
    }

    // 热力图的完成数：与 detail_range 同一条口径——**不看层级**（子目标的 completed_at
    // 也计），只排除全局目标；区间外的完成不计。
    for goal in goals {
        if goal.id == GLOBAL_GOAL_ID {
            continue;
        }
        if let Some(completed_at) = goal.completed_at {
            let heat_offset = completed_at
                .date_naive()
                .signed_duration_since(heat_start)
                .num_days();
            if (0..heatmap.len() as i64).contains(&heat_offset) {
                heatmap[heat_offset as usize].completed_goals += 1;
            }
        }
    }

    let active_days = focus_dates.len() as i32;
    // 连击不需要把全部日期排序：从今天往前逐日问集合，遇到第一个断档就停。
    let mut streak_days = 0i32;
    loop {
        let expected = today - chrono::Duration::days(streak_days as i64);
        if !focus_dates.contains(&expected) {
            break;
        }
        streak_days += 1;
    }

    let mut activity: Vec<GoalActivity> = activity_order
        .into_iter()
        .map(|title| {
            let (pomodoro_count, fragment_count) = activity[title];
            GoalActivity {
                goal_title: title.to_string(),
                pomodoro_count,
                fragment_count,
            }
        })
        .collect();
    // 稳定排序：总次数降序（与 today_goal_activity 同一行）。
    activity.sort_by(|a, b| {
        (b.pomodoro_count + b.fragment_count).cmp(&(a.pomodoro_count + a.fragment_count))
    });

    DashboardStats {
        today: today_stats,
        yesterday: yesterday_stats,
        weekly,
        monthly,
        total,
        streak_days,
        active_days,
        activity,
        heatmap,
    }
}

// ---- 报表 ----

/// 报表中的单目标统计（对应 GoalReportStat）。
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct GoalReportStat
{
    pub goal_title: String,
    pub focus_sessions: i32,
    pub total_seconds: i32,
    pub pomodoro_focus_seconds: i32,
    pub pomodoro_break_seconds: i32,
    pub stopwatch_seconds: i32,
    pub countdown_seconds: i32,
    pub pomodoro_count: i32,
    pub fragment_count: i32,
    pub is_completed: bool,
    pub is_failed: bool,
    pub is_pending: bool,
    pub is_recurring: bool,
    pub recurring_completions: i32,
}

/// 报表统计（对应 ReportStats + EnrichReportWithGoalInfo）。
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct ReportStats
{
    pub start: NaiveDate,
    pub end: NaiveDate,
    pub pomodoro_sessions: i32,
    pub total_pomodoro_seconds: i32,
    pub fragment_sessions: i32,
    pub total_fragment_seconds: i32,
    pub break_sessions: i32,
    pub total_break_seconds: i32,
    pub goals: Vec<GoalReportStat>,
    pub active_goal_count: i32,
    pub completed_goal_count: i32,
}

impl ReportStats
{
    /// 按口径把一条会话计入汇总（与 DayStats::absorb 同一 classify，字段名不同）。
    fn absorb(&mut self, session: &SessionRecord)
    {
        match classify(session) {
            Some(SessionKind::Pomodoro) => {
                self.pomodoro_sessions += 1;
                self.total_pomodoro_seconds += session.duration_seconds;
            }
            Some(SessionKind::Fragment) => {
                self.fragment_sessions += 1;
                self.total_fragment_seconds += session.duration_seconds;
            }
            Some(SessionKind::Break) => {
                self.break_sessions += 1;
                self.total_break_seconds += session.duration_seconds;
            }
            None => {}
        }
    }
}

/// 区间内最新一次非 Active 状态变更（对应 GetLatestStatusChangeInRange）。
fn latest_status_in_range(goal: &Goal, start: NaiveDate, end: NaiveDate) -> Option<GoalStatus>
{
    let mut latest: Option<crate::model::StatusChange> = None;
    for change in &goal.status_history {
        if change.status == GoalStatus::Active {
            continue;
        }
        let date = change.timestamp.date_naive();
        if date >= start && date <= end && latest.as_ref().is_none_or(|l| change.timestamp > l.timestamp)
        {
            latest = Some(change.clone());
        }
    }
    latest.map(|c| c.status)
}

/// 区间内"完成一次"次数（Completed 且非最终完成，对应 CountCompletionsInRange）。
fn completions_in_range(goal: &Goal, start: NaiveDate, end: NaiveDate) -> i32
{
    goal.status_history
        .iter()
        .filter(|c| {
            c.status == GoalStatus::Completed
                && !c.is_final_completion
                && c.timestamp.date_naive() >= start
                && c.timestamp.date_naive() <= end
        })
        .count() as i32
}

/// 报告期内有状态变更的目标（按标题去重，同名保留最新一次变更；
/// 保持首次出现顺序）。
fn latest_status_per_title(
    goals: &[Goal],
    start: NaiveDate,
    end: NaiveDate,
) -> Vec<(String, GoalStatus, chrono::DateTime<chrono::FixedOffset>)>
{
    let mut result: Vec<(String, GoalStatus, chrono::DateTime<chrono::FixedOffset>)> = Vec::new();
    // 标题 → result 下标：同名目标保持首次出现顺序，后来的状态只更新已在位的那条。
    // 原来是每条状态变更都 `iter_mut().find` 扫一遍（O(G²)）。
    let mut index_by_title: HashMap<String, usize> = HashMap::new();
    fn collect(
        goals: &[Goal],
        start: NaiveDate,
        end: NaiveDate,
        result: &mut Vec<(String, GoalStatus, chrono::DateTime<chrono::FixedOffset>)>,
        index_by_title: &mut HashMap<String, usize>,
    )
    {
        for goal in goals {
            if goal.id != GLOBAL_GOAL_ID {
                if let Some(change) = goal
                    .status_history
                    .iter()
                    .filter(|c| c.status != GoalStatus::Active)
                    .filter(|c| {
                        let date = c.timestamp.date_naive();
                        date >= start && date <= end
                    })
                    .max_by_key(|c| c.timestamp)
                {
                    match index_by_title.get(goal.title.as_str()).copied() {
                        Some(index) if change.timestamp > result[index].2 => {
                            result[index].1 = change.status;
                            result[index].2 = change.timestamp;
                        }
                        Some(_) => {}
                        None => {
                            index_by_title.insert(goal.title.clone(), result.len());
                            result.push((goal.title.clone(), change.status, change.timestamp));
                        }
                    }
                }
            }
            collect(&goal.children, start, end, result, index_by_title);
        }
    }
    collect(goals, start, end, &mut result, &mut index_by_title);
    result
}

/// 标题 → 目标（先序遍历的第一次出现）。对应原先逐条 `find_by_title` 的匹配顺序，
/// 但只建一次索引，供状态富集与“仅状态目标”两段共用。
fn goals_by_title(goals: &[Goal]) -> HashMap<&str, &Goal>
{
    fn collect<'a>(goals: &'a [Goal], map: &mut HashMap<&'a str, &'a Goal>)
    {
        for goal in goals {
            map.entry(goal.title.as_str()).or_insert(goal);
            collect(&goal.children, map);
        }
    }
    let mut map = HashMap::new();
    collect(goals, &mut map);
    map
}

/// 报表统计（含状态富集，对应 GetReportStatsAsync + EnrichReportWithGoalInfoAsync）。
pub fn report_stats(
    sessions: &[SessionRecord],
    goals: &[Goal],
    start: NaiveDate,
    end: NaiveDate,
) -> ReportStats
{
    let mut stats = ReportStats {
        start,
        end,
        ..Default::default()
    };

    let mut goal_list: Vec<GoalReportStat> = Vec::new();
    // 标题 → goal_list 下标：保持**首次出现顺序**（会话顺序），同名只累加同一条。
    // 原来是每来一条会话就 `iter().position` 扫一遍（O(S×G)）。
    let mut goal_index: HashMap<String, usize> = HashMap::new();
    let goals_by_title = goals_by_title(goals);

    for session in sessions {
        if session.goal_id.as_deref() == Some(GLOBAL_GOAL_ID) {
            continue;
        }
        let date = session.end_time.date_naive();
        if date < start || date > end {
            continue;
        }
        let title = session.goal_title.clone().unwrap_or_default();
        stats.absorb(session);
        if title.is_empty() {
            continue;
        }
        let index = if let Some(&index) = goal_index.get(title.as_str()) {
            index
        } else {
            let index = goal_list.len();
            goal_index.insert(title.clone(), index);
            goal_list.push(GoalReportStat {
                goal_title: title,
                ..Default::default()
            });
            index
        };
        let entry = &mut goal_list[index];
        match session.session_type {
            SessionType::Focus => {
                entry.focus_sessions += 1;
                entry.total_seconds += session.duration_seconds;
            }
            SessionType::Break => {
                entry.total_seconds += session.duration_seconds;
            }
        }
        match session.timer_type {
            TimerSessionType::PomodoroFocus => {
                entry.pomodoro_focus_seconds += session.duration_seconds;
                entry.pomodoro_count += 1;
            }
            TimerSessionType::PomodoroBreak => {
                entry.pomodoro_break_seconds += session.duration_seconds;
            }
            TimerSessionType::Stopwatch => {
                entry.stopwatch_seconds += session.duration_seconds;
                entry.fragment_count += 1;
            }
            TimerSessionType::Countdown => {
                entry.countdown_seconds += session.duration_seconds;
                entry.fragment_count += 1;
            }
        }
    }

    // 富集：按标题找目标，写状态与重复完成次数。索引只建一次；同名目标取先序第一个，
    // 与原先逐条 `find_by_title` 的匹配顺序一致。
    for entry in &mut goal_list {
        let Some(goal) = goals_by_title.get(entry.goal_title.as_str()).copied() else {
            continue;
        };
        entry.is_recurring = goal.goal_type == GoalType::Recurring;
        match latest_status_in_range(goal, start, end) {
            Some(GoalStatus::Completed) => entry.is_completed = true,
            Some(GoalStatus::Failed) => entry.is_failed = true,
            Some(GoalStatus::Pending) => entry.is_pending = true,
            _ => {}
        }
        entry.recurring_completions = completions_in_range(goal, start, end);
    }

    // 报告期内有状态变更但无会话记录的目标也纳入
    // （同名目标保留最新一次状态变更）
    for (title, status, _timestamp) in latest_status_per_title(goals, start, end) {
        if goal_index.contains_key(title.as_str()) {
            continue;
        }
        let mut entry = GoalReportStat {
            goal_title: title.clone(),
            ..Default::default()
        };
        if let Some(goal) = goals_by_title.get(title.as_str()).copied() {
            entry.is_recurring = goal.goal_type == GoalType::Recurring;
            entry.recurring_completions = completions_in_range(goal, start, end);
        }
        match status {
            GoalStatus::Completed => entry.is_completed = true,
            GoalStatus::Failed => entry.is_failed = true,
            GoalStatus::Pending => entry.is_pending = true,
            GoalStatus::Active => {}
        }
        goal_index.insert(title, goal_list.len());
        goal_list.push(entry);
    }

    stats.active_goal_count = goal_list.iter().filter(|g| g.focus_sessions > 0).count() as i32;
    stats.completed_goal_count = goal_list.iter().filter(|g| g.is_completed).count() as i32;
    stats.goals = goal_list;
    stats
}

#[cfg(test)]
mod tests
{
    use super::*;
    use chrono::{FixedOffset, TimeZone};

    fn ts(date: NaiveDate, h: u32, m: u32) -> chrono::DateTime<FixedOffset>
    {
        FixedOffset::east_opt(8 * 3600)
            .unwrap()
            .from_local_datetime(&date.and_hms_opt(h, m, 0).unwrap())
            .unwrap()
    }

    fn session(goal_id: &str, title: &str, timer: TimerSessionType, date: NaiveDate, secs: i32) -> SessionRecord
    {
        let start = ts(date, 9, 0);
        SessionRecord {
            id: String::new(),
            start_time: start,
            end_time: start + chrono::Duration::seconds(secs as i64),
            duration_seconds: secs,
            session_type: if timer == TimerSessionType::PomodoroBreak {
                SessionType::Break
            } else {
                SessionType::Focus
            },
            timer_type: timer,
            goal_id: Some(goal_id.to_string()),
            goal_title: Some(title.to_string()),
        }
    }

    #[test]
    fn daily_classifies_and_excludes_global()
    {
        let d = NaiveDate::from_ymd_opt(2026, 10, 1).unwrap();
        let sessions = vec![
            session("g1", "A", TimerSessionType::PomodoroFocus, d, 1500),
            session("g1", "A", TimerSessionType::PomodoroFocus, d, 1200),
            session("g1", "A", TimerSessionType::Stopwatch, d, 600),
            session("g1", "A", TimerSessionType::Countdown, d, 300),
            session("g1", "A", TimerSessionType::PomodoroBreak, d, 300),
            session(GLOBAL_GOAL_ID, "全局", TimerSessionType::PomodoroFocus, d, 9999),
        ];
        let stats = daily_stats(&sessions, d);
        assert_eq!(stats.focus_sessions, 2);
        assert_eq!(stats.total_focus_seconds, 2700);
        assert_eq!(stats.fragment_sessions, 2);
        assert_eq!(stats.total_fragment_seconds, 900);
        assert_eq!(stats.break_sessions, 1);
        assert_eq!(stats.total_break_seconds, 300);
    }

    #[test]
    fn weekly_window_starts_on_sunday()
    {
        // 2026-10-03 是周六；本周日为 2026-09-27
        let today = NaiveDate::from_ymd_opt(2026, 10, 3).unwrap();
        assert_eq!(week_start(today), NaiveDate::from_ymd_opt(2026, 9, 27).unwrap());
        let weeks = weekly_stats(&[], today);
        assert_eq!(weeks.len(), 7);
        assert_eq!(weeks[6].date, today);
    }

    #[test]
    fn streak_breaks_on_gap()
    {
        let today = NaiveDate::from_ymd_opt(2026, 10, 3).unwrap();
        let d = |offset: i64| today - chrono::Duration::days(offset);
        let sessions = vec![
            session("g", "A", TimerSessionType::PomodoroFocus, d(0), 600),
            session("g", "A", TimerSessionType::PomodoroFocus, d(1), 600),
            session("g", "A", TimerSessionType::PomodoroFocus, d(3), 600),
        ];
        assert_eq!(streak_days(&sessions, today), 2);
        assert_eq!(active_days(&sessions), 3);
        // 未来日期不干扰
        let future = vec![session("g", "A", TimerSessionType::Stopwatch, d(-1), 600)];
        assert_eq!(streak_days(&future, today), 0);
    }

    #[test]
    fn goal_activity_groups_and_orders()
    {
        let today = NaiveDate::from_ymd_opt(2026, 10, 3).unwrap();
        let sessions = vec![
            session("g1", "A", TimerSessionType::PomodoroFocus, today, 600),
            session("g1", "A", TimerSessionType::Stopwatch, today, 300),
            session("g2", "B", TimerSessionType::PomodoroFocus, today, 600),
            session("g2", "B", TimerSessionType::PomodoroFocus, today, 600),
            session(GLOBAL_GOAL_ID, "全局", TimerSessionType::PomodoroFocus, today, 600),
            session("g1", "A", TimerSessionType::Stopwatch, today - chrono::Duration::days(1), 300),
        ];
        let activity = today_goal_activity(&sessions, today);
        assert_eq!(activity.len(), 2);
        // A 与 B 总次数并列（2），稳定排序保持首次出现顺序：A 在前
        assert_eq!(activity[0].goal_title, "A");
        assert_eq!(activity[0].pomodoro_count, 1);
        assert_eq!(activity[0].fragment_count, 1);
        assert_eq!(activity[1].goal_title, "B");
        assert_eq!(activity[1].pomodoro_count, 2);
    }

    #[test]
    fn detail_range_counts_completed_goals()
    {
        let start = NaiveDate::from_ymd_opt(2026, 9, 28).unwrap();
        let end = NaiveDate::from_ymd_opt(2026, 9, 30).unwrap();
        let mut goal = Goal::default();
        goal.id = "g1".to_string();
        goal.completed_at = Some(ts(NaiveDate::from_ymd_opt(2026, 9, 29).unwrap(), 10, 0));
        let sessions = vec![session("g1", "A", TimerSessionType::PomodoroFocus, start, 1500)];
        let range = detail_range(&sessions, &[goal], start, end);
        assert_eq!(range.len(), 3);
        assert_eq!(range[&start].total_focus_seconds, 1500);
        assert_eq!(range[&start].completed_goals, 0);
        assert_eq!(range[&NaiveDate::from_ymd_opt(2026, 9, 29).unwrap()].completed_goals, 1);
    }

    #[test]
    fn dashboard_matches_the_individual_aggregations()
    {
        let today = NaiveDate::from_ymd_opt(2026, 10, 3).unwrap();
        let day = |offset: i64| today - chrono::Duration::days(offset);
        let sessions = vec![
            session("g1", "A", TimerSessionType::PomodoroFocus, today, 1500),
            session("g1", "A", TimerSessionType::Stopwatch, today, 600),
            session("g2", "B", TimerSessionType::PomodoroFocus, today, 900),
            session("g1", "A", TimerSessionType::PomodoroBreak, today, 300),
            session(GLOBAL_GOAL_ID, "全局", TimerSessionType::PomodoroFocus, today, 9999),
            session("g1", "A", TimerSessionType::PomodoroFocus, day(1), 1200),
            session("g3", "C", TimerSessionType::Countdown, day(2), 300),
            session("g1", "A", TimerSessionType::PomodoroFocus, day(3), 600),
            session("g3", "C", TimerSessionType::PomodoroFocus, day(7), 450),
            session("g2", "B", TimerSessionType::Stopwatch, day(40), 200),
            session("g2", "B", TimerSessionType::PomodoroFocus, day(100), 100),
        ];
        let mut completed = Goal::default();
        completed.id = "g1".to_string();
        completed.completed_at = Some(ts(day(5), 10, 0));
        let mut outside = Goal::default();
        outside.id = "g2".to_string();
        outside.completed_at = Some(ts(day(100), 10, 0));
        let goals = vec![completed, outside];

        let dash = dashboard(&sessions, &goals, today);
        let heat_start = week_start(today) - chrono::Duration::days(77);
        let heat_end = week_start(today) + chrono::Duration::days(6);

        assert_eq!(dash.today, daily_stats(&sessions, today));
        assert_eq!(dash.yesterday, daily_stats(&sessions, day(1)));
        assert_eq!(dash.weekly, weekly_stats(&sessions, today));
        assert_eq!(dash.monthly, monthly_stats(&sessions, today.year(), today.month()));
        assert_eq!(dash.total, total_stats(&sessions));
        assert_eq!(dash.streak_days, streak_days(&sessions, today));
        assert_eq!(dash.active_days, active_days(&sessions));
        assert_eq!(dash.activity, today_goal_activity(&sessions, today));
        let expected_heatmap: Vec<DayStats> =
            detail_range(&sessions, &goals, heat_start, heat_end).into_values().collect();
        assert_eq!(dash.heatmap, expected_heatmap);
        assert_eq!(dash.heatmap.len(), 84);
        assert_eq!(dash.weekly.len(), 7);
    }

    #[test]
    fn dashboard_on_empty_data_still_has_the_full_heatmap_window()
    {
        let today = NaiveDate::from_ymd_opt(2026, 10, 3).unwrap();
        let dash = dashboard(&[], &[], today);
        assert_eq!(dash.weekly.len(), 7);
        assert_eq!(dash.heatmap.len(), 84);
        assert!(dash.heatmap.iter().all(|day| day == &DayStats::new(day.date)));
        assert_eq!(dash.today, DayStats::new(today));
        assert_eq!(dash.streak_days, 0);
        assert_eq!(dash.active_days, 0);
        assert!(dash.activity.is_empty());
    }

    fn status_goal(id: &str, title: &str, status: GoalStatus, at: chrono::DateTime<FixedOffset>) -> Goal
    {
        let mut goal = Goal::default();
        goal.id = id.to_string();
        goal.title = title.to_string();
        goal.status_history.push(crate::model::StatusChange {
            status,
            timestamp: at,
            is_final_completion: status == GoalStatus::Completed,
        });
        goal
    }

    #[test]
    fn report_enriches_status_and_recurring()
    {
        let start = NaiveDate::from_ymd_opt(2026, 9, 1).unwrap();
        let end = NaiveDate::from_ymd_opt(2026, 9, 30).unwrap();
        let done = NaiveDate::from_ymd_opt(2026, 9, 15).unwrap();
        let sessions = vec![
            session("g1", "写作", TimerSessionType::PomodoroFocus, done, 1500),
            session("g1", "写作", TimerSessionType::Stopwatch, done, 600),
        ];
        let mut recurring = status_goal("g2", "健身", GoalStatus::Completed, ts(done, 12, 0));
        recurring.goal_type = GoalType::Recurring;
        // 区间内完成两次（非最终完成）
        for day in [2u32, 9u32] {
            recurring.status_history.push(crate::model::StatusChange {
                status: GoalStatus::Completed,
                timestamp: ts(NaiveDate::from_ymd_opt(2026, 9, day).unwrap(), 8, 0),
                is_final_completion: false,
            });
        }
        let goals = vec![
            status_goal("g1", "写作", GoalStatus::Completed, ts(done, 18, 0)),
            recurring,
        ];
        let report = report_stats(&sessions, &goals, start, end);

        assert_eq!(report.pomodoro_sessions, 1);
        assert_eq!(report.fragment_sessions, 1);
        assert_eq!(report.goals.len(), 2);
        let writing = report.goals.iter().find(|g| g.goal_title == "写作").unwrap();
        assert!(writing.is_completed);
        assert_eq!(writing.pomodoro_count, 1);
        assert_eq!(writing.fragment_count, 1);
        let fitness = report.goals.iter().find(|g| g.goal_title == "健身").unwrap();
        assert!(fitness.is_recurring);
        assert!(fitness.is_completed);
        assert_eq!(fitness.recurring_completions, 2);
        assert!(fitness.focus_sessions == 0); // 无会话，仅状态富集
        assert_eq!(report.active_goal_count, 1);
        assert_eq!(report.completed_goal_count, 2);
    }

    /// 分组改索引后仍要守住两条旧语义：`goal_list` 按会话首次出现排序；
    /// 同名目标的状态富集仍取目标树先序的第一个（不是“状态最新的那个”）。
    #[test]
    fn report_keeps_first_seen_order_and_first_goal_by_title()
    {
        let start = NaiveDate::from_ymd_opt(2026, 9, 1).unwrap();
        let end = NaiveDate::from_ymd_opt(2026, 9, 30).unwrap();
        let done = NaiveDate::from_ymd_opt(2026, 9, 15).unwrap();
        let sessions = vec![
            session("g-b1", "乙", TimerSessionType::PomodoroFocus, done, 60),
            session("g-a1", "甲", TimerSessionType::PomodoroFocus, done, 120),
            session("g-b2", "乙", TimerSessionType::Stopwatch, done, 30),
        ];

        let b_first = status_goal("g-b1", "乙", GoalStatus::Active, ts(done, 8, 0));
        let b_second = status_goal("g-b2", "乙", GoalStatus::Completed, ts(done, 12, 0));
        let a_first = status_goal("g-a1", "甲", GoalStatus::Failed, ts(done, 11, 0));
        let mut a_second = status_goal("g-a2", "甲", GoalStatus::Completed, ts(done, 12, 0));
        a_second.children.push(status_goal(
            "g-c",
            "丙",
            GoalStatus::Pending,
            ts(done, 9, 0),
        ));
        let goals = vec![b_first, b_second, a_first, a_second];

        let report = report_stats(&sessions, &goals, start, end);

        let titles: Vec<&str> = report.goals.iter().map(|g| g.goal_title.as_str()).collect();
        assert_eq!(titles, ["乙", "甲", "丙"], "会话首次出现顺序 + 仅状态目标按遍历顺序追加");

        let second = &report.goals[0];
        assert_eq!(second.pomodoro_count, 1);
        assert_eq!(second.fragment_count, 1);
        assert!(!second.is_completed, "同名目标取先序第一个（Active），不是后面的 Completed");

        let first = &report.goals[1];
        assert!(first.is_failed, "同名目标取先序第一个（Failed），不是后面的 Completed");
        assert!(!first.is_completed);

        let status_only = &report.goals[2];
        assert!(status_only.is_pending);
        assert_eq!(status_only.focus_sessions, 0);
    }
}
