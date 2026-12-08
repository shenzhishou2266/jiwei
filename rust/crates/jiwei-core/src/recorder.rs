//! 会话记录器：计时完成/停止后的记录与持久化。
//! 时间线文案保持既有口径（用户可见数据）。

use std::path::Path;

use chrono::{Duration, Local};

use crate::model::{find_goal_mut, SessionRecord, TimerSessionType};
use crate::storage;

/// 会话记录所需的数据文件路径。
#[derive(Debug, Clone)]
pub struct RecordingPaths
{
    pub goals: PathBufLike,
    pub sessions: PathBufLike,
}

pub type PathBufLike = std::path::PathBuf;

/// 记录一次计时。
///
/// - `elapsed_seconds <= 0` 时静默忽略；
/// - 在目标的时间线追加记录、累加目标时长（含子孙的查询由模型计算）；
/// - 追加一条 SessionRecord（StartTime = 现在 - elapsed）。
pub fn record_session(
    goals_path: &Path,
    sessions_path: &Path,
    goal_id: &str,
    elapsed_seconds: i32,
    timer_type: TimerSessionType,
    is_stop_record: bool,
) -> Result<(), String>
{
    if elapsed_seconds <= 0 {
        return Ok(());
    }

    let mut goals = storage::load_goals(goals_path)?;
    let (goal_id_owned, goal_title) =
        append_timeline_entry(&mut goals, goal_id, elapsed_seconds, timer_type, is_stop_record)?;

    // goals 与 sessions 是**一次动作**：两份文本都准备好再提交。任何一份写失败时，
    // `commit_texts` 会把另一份恢复成写前字节，不会留下"目标时长加了、会话没记上"。
    let mut sessions = storage::load_sessions(sessions_path)?;
    sessions.push(new_session_record(
        &goal_id_owned,
        &goal_title,
        elapsed_seconds,
        timer_type,
    ));
    let goals_text = storage::goals_json(&goals)?;
    let sessions_text = storage::sessions_json(&sessions)?;
    storage::commit_texts(&[
        (goals_path, goals_text.as_str()),
        (sessions_path, sessions_text.as_str()),
    ])
}

/// 在**已经加载的目标树**上追加一条记录（计时完成/停止），返回 `(目标 id, 标题)`。
///
/// 会话记录的两条入口共用这一段：按路径整份读写的旧入口 [`record_session`]，以及
/// 写会话句柄（`jiwei_record_session_in`）——后者由调用方负责把同一棵树写回并发布读快照，
/// 所以本函数只改内存、不碰文件。
pub fn append_timeline_entry(
    goals: &mut [crate::model::Goal],
    goal_id: &str,
    elapsed_seconds: i32,
    timer_type: TimerSessionType,
    is_stop_record: bool,
) -> Result<(String, String), String>
{
    let goal = find_goal_mut(goals, goal_id)
        .ok_or_else(|| format!("目标 {goal_id} 不存在"))?;

    let duration_text = format_duration(elapsed_seconds);
    let entry_text = entry_text(timer_type, &duration_text, is_stop_record);

    goal.timeline
        .push(crate::model::TimelineEntry::system(Local::now().fixed_offset(), entry_text));
    goal.total_elapsed_seconds += elapsed_seconds;
    goal.updated_at = Local::now().fixed_offset();
    Ok((goal.id.clone(), goal.title.clone()))
}

/// 构造一条会话记录（时间线之外的 sessions.json 那一半）。
///
/// 与 [`append_session_record`] 共用；写会话拿它先算好整份 sessions，再与 goals 一起提交。
pub fn new_session_record(
    goal_id: &str,
    goal_title: &str,
    elapsed_seconds: i32,
    timer_type: TimerSessionType,
) -> SessionRecord
{
    let end_time = Local::now().fixed_offset();
    SessionRecord {
        id: crate::goals_ops::new_id(),
        start_time: end_time - Duration::seconds(elapsed_seconds as i64),
        end_time,
        duration_seconds: elapsed_seconds,
        session_type: crate::timer::session_type_of(timer_type),
        timer_type,
        goal_id: Some(goal_id.to_string()),
        goal_title: Some(goal_title.to_string()),
    }
}

/// 往 `sessions.json` 追加一条会话记录（整份读、追加、整份写；与旧入口同一形状）。
pub fn append_session_record(
    sessions_path: &Path,
    goal_id: &str,
    goal_title: &str,
    elapsed_seconds: i32,
    timer_type: TimerSessionType,
) -> Result<(), String>
{
    let mut sessions = storage::load_sessions(sessions_path)?;
    sessions.push(new_session_record(
        goal_id,
        goal_title,
        elapsed_seconds,
        timer_type,
    ));
    storage::save_sessions(sessions_path, &sessions)
}

/// 时长文案（按当前设计）："2天3小时4分钟5秒"。
/// 实现已归入 [`crate::format`]（三种口径一套分解），这里保留原名供调用方使用。
pub use crate::format::format_duration_chinese as format_duration;

/// 时间线文案（按具体分支生成）。
pub fn entry_text(timer_type: TimerSessionType, duration_text: &str, is_stop_record: bool) -> String
{
    let duration = duration_text.to_string();
    match (timer_type, is_stop_record) {
        (TimerSessionType::PomodoroFocus, true) => format!("停止了一个工作番茄钟，实际完成时长：{duration}"),
        (TimerSessionType::PomodoroBreak, true) => format!("停止了一个休息番茄钟，实际完成时长：{duration}"),
        (TimerSessionType::Countdown, true) => format!("倒计时记录，时长：{duration}"),
        (TimerSessionType::Stopwatch, true) => format!("计时器记录，时长：{duration}"),
        (TimerSessionType::PomodoroFocus, false) => format!("完成了一个工作番茄钟，时长：{duration}"),
        (TimerSessionType::PomodoroBreak, false) => format!("完成了一个休息番茄钟，时长：{duration}"),
        (TimerSessionType::Countdown, false) => format!("完成了一次倒计时，时长：{duration}"),
        (TimerSessionType::Stopwatch, false) => format!("计时器记录，时长：{duration}"),
    }
}

#[cfg(test)]
mod tests
{
    use super::*;
    use crate::model::{Goal, GoalStatus};

    fn setup_dir() -> std::path::PathBuf
    {
        let dir = std::env::temp_dir().join(format!("jiwei-recorder-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn records_session_and_timeline_entry()
    {
        let dir = setup_dir();
        let goals_path = dir.join(storage::GOALS_FILE);
        let sessions_path = dir.join(storage::SESSIONS_FILE);

        let mut goal = Goal::default();
        goal.id = "goal-x".to_string();
        goal.title = "练习目标".to_string();
        storage::save_goals(&goals_path, &[goal]).unwrap();

        record_session(&goals_path, &sessions_path, "goal-x", 1500, TimerSessionType::PomodoroFocus, false)
            .expect("记录应成功");

        let goals = storage::load_goals(&goals_path).unwrap();
        assert_eq!(goals[0].total_elapsed_seconds, 1500);
        assert_eq!(goals[0].timeline.len(), 1);
        assert_eq!(goals[0].timeline[0].content, "完成了一个工作番茄钟，时长：25分钟");
        assert_eq!(goals[0].status, GoalStatus::Active);

        let sessions = storage::load_sessions(&sessions_path).unwrap();
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].duration_seconds, 1500);
        assert_eq!(sessions[0].goal_title.as_deref(), Some("练习目标"));
        assert_eq!(
            sessions[0].end_time.timestamp() - sessions[0].start_time.timestamp(),
            1500
        );

        // 手动停止文案
        record_session(&goals_path, &sessions_path, "goal-x", 300, TimerSessionType::Stopwatch, true).unwrap();
        let goals = storage::load_goals(&goals_path).unwrap();
        assert_eq!(goals[0].timeline[1].content, "计时器记录，时长：5分钟");
        assert_eq!(goals[0].total_elapsed_seconds, 1800);

        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn duration_text_format_is_stable()
    {
        assert_eq!(format_duration(25 * 60), "25分钟");
        assert_eq!(format_duration(3661), "1小时1分钟1秒");
        assert_eq!(format_duration(90061), "1天1小时1分钟1秒");
        assert_eq!(format_duration(45), "45秒");
    }

    #[test]
    fn entry_texts_format_is_stable()
    {
        assert_eq!(
            entry_text(TimerSessionType::PomodoroFocus, "25分钟".into(), false),
            "完成了一个工作番茄钟，时长：25分钟"
        );
        assert_eq!(
            entry_text(TimerSessionType::PomodoroBreak, "5分钟".into(), false),
            "完成了一个休息番茄钟，时长：5分钟"
        );
        assert_eq!(
            entry_text(TimerSessionType::Countdown, "10分钟".into(), false),
            "完成了一次倒计时，时长：10分钟"
        );
        assert_eq!(
            entry_text(TimerSessionType::Stopwatch, "90秒".into(), false),
            "计时器记录，时长：90秒"
        );
        assert_eq!(
            entry_text(TimerSessionType::PomodoroFocus, "11分钟".into(), true),
            "停止了一个工作番茄钟，实际完成时长：11分钟"
        );
    }
}
