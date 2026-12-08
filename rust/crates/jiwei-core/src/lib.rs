//! 积微核心领域层（jiwei-core）。
//!
//! 模块划分：
//! - [`model`]：数据模型，字段与历史 JSON 格式一一对应；
//! - [`alarms`]：闹钟文档（alarms.json 的页 / 闹钟 / 最后触发标记）；
//! - [`preserve`]：历史 Preserve 格式（`$id/$values/$ref`）兼容归一化；
//! - [`storage`]：goals.json / sessions.json / settings.json / alarms.json 的读写；
//! - [`timer`]：番茄钟与秒表/倒计时状态机（互斥判定在 C++ 会话控制器）；
//! - [`recorder`]：计时完成/停止后的会话与时间线记录；
//! - [`format`]：时长展示文案的三种口径（短/长/中文），一套分解；
//! - [`sessions`]：会话记录的域策略（删除目标善后 / 孤儿清理 / 改名同步）；
//! - [`attachments`]：附件来源判定与清理策略（自产无人引用可清、引用型永不删，ADR-0032）。

pub mod attachments;
pub mod alarms;
pub mod format;
pub mod goals_ops;
pub mod model;
pub mod preserve;
pub mod query;
pub mod recorder;
pub mod sessions;
pub mod stats;
pub mod storage;
pub mod timeline;
pub mod timer;

pub use model::{
    AppSettings, Goal, GoalStatus, GoalType, SessionRecord, SessionType, StatusChange,
    TimelineEntry, TimelineEntryType, TimerSessionType,
};
pub use query::{GoalRow, GoalsTab, SortBy, SortOrder};
pub use timer::{GeneralTimer, PomodoroTimer};

/// 核心库版本，与 Cargo 包版本一致。
pub const CORE_VERSION: &str = env!("CARGO_PKG_VERSION");

/// 全局目标哨兵 ID：与早期实现保持一致，用于记录与具体目标无关的内容。
pub const GLOBAL_GOAL_ID: &str = "global-goal";

#[cfg(test)]
mod tests
{
    use super::*;

    #[test]
    fn global_goal_id_is_stable()
    {
        assert_eq!(GLOBAL_GOAL_ID, "global-goal");
    }

    #[test]
    fn core_version_is_semver_like()
    {
        assert!(CORE_VERSION.split('.').count() >= 2);
    }
}
