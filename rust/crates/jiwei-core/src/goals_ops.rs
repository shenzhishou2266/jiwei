//! 目标树变更操作：状态流转、增删、改字段、重复目标、挂靠调整。
//! 时间线文案与父目标镜像规则与目标页行为一致。
//!
//! 模型不持有 Parent 指针，父目标镜像在树遍历时完成。

use chrono::{DateTime, FixedOffset};

use crate::model::{find_goal, find_goal_mut, parent_of};
use crate::model::{Goal, GoalStatus, StatusChange};

pub type Timestamp = DateTime<FixedOffset>;

/// 当前本地时间（变更操作的时间戳来源，便于测试注入点集中在 core）。
pub fn now() -> Timestamp
{
    chrono::Local::now().fixed_offset()
}

/// 生成唯一 ID（GUID v4 形态的 36 字符小写十六进制，与 UUID v4 同形态）。
pub fn new_id() -> String
{
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::time::{SystemTime, UNIX_EPOCH};

    static COUNTER: AtomicU64 = AtomicU64::new(0);
    let count = COUNTER.fetch_add(1, Ordering::Relaxed);
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_nanos() as u64);
    // 简易混合（无需 rand 依赖）：纳秒 × 黄金比例常量 × 进程内计数/进程 id
    let a = nanos.wrapping_mul(0x9E37_79B9_7F4A_7C15).wrapping_add(count);
    let b = (std::process::id() as u64)
        .wrapping_mul(0xBF58_476D_1CE4_E5B9)
        .wrapping_add(nanos.rotate_left(17));

    let mut hex = format!("{a:016x}{b:016x}").into_bytes();
    // GUID v4 版本位/变体位（不参与唯一性，仅保持与标准 GUID 同形态）
    hex[12] = b'4';
    hex[16] = b"89ab"[(a & 0x3) as usize];
    let hex = String::from_utf8(hex).expect("十六进制字符串");

    format!(
        "{}-{}-{}-{}-{}",
        &hex[0..8],
        &hex[8..12],
        &hex[12..16],
        &hex[16..20],
        &hex[20..32]
    )
}

/// 修复空 ID 目标（历史上 NewGoal 未生成 ID 的缺陷遗留数据），返回修复数量。
/// 空 ID 会导致目标查找/删除/计时关联互相错串，应在应用启动时调用并落盘。
pub fn repair_missing_ids(goals: &mut [Goal]) -> usize
{
    fn repair(goals: &mut [Goal]) -> usize
    {
        let mut fixed = 0;
        for goal in goals {
            if goal.id.is_empty() {
                goal.id = new_id();
                fixed += 1;
            }
            fixed += repair(&mut goal.children);
        }
        fixed
    }
    repair(goals)
}

/// 状态流转动作（四个分支）。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StatusAction
{
    Complete,
    Fail,
    Pending,
    Reactivate,
}

/// 根列表中移除目标（含从任意层级父目标的 children 移除），返回被移除的子树。
/// 移除子目标或目标；会在**直接父目标**的时间线记一句
/// `移除了子目标「X」`（ADR-0030）。
///
/// **不管为什么摘下来，都是这一句**：真删除与"挂靠到别处 / 设为顶层"在这一层不分家——
/// 父目标的时间线讲的是**归属关系**（"我少了一个子目标"），子目标的存亡不是它的事；而
/// "删除了"在挂靠场景下是假话（那个目标还在）。要再分开，就得同时给 `add_child` 加一个
/// 对称的 reason，否则又会变成"得到不分来源、失去分原因"那种不对称（ADR-0030）。
///
/// 目标本来就在根列表里时（没有父目标）不记任何条目——没有地方可记。
/// **被移动的那个目标自己的时间线也不记**：归属变更在它身上不留痕（同上）。
pub fn remove_from_tree(goals: &mut Vec<Goal>, id: &str, now: Timestamp) -> Result<Goal, String>
{
    if let Some(index) = goals.iter().position(|g| g.id == id) {
        return Ok(goals.remove(index));
    }

    /// 在 parent 子树中查找并移除目标；命中时由直接父目标记录时间线。
    fn remove_in(parent: &mut Goal, id: &str, now: Timestamp) -> Option<Goal>
    {
        if let Some(index) = parent.children.iter().position(|c| c.id == id) {
            let removed = parent.children.remove(index);
            parent.updated_at = now;
            parent.timeline.push(crate::model::TimelineEntry::system(
                now,
                format!("移除了子目标\"{}\"", removed.title),
            ));
            return Some(removed);
        }
        for child in parent.children.iter_mut() {
            if let Some(removed) = remove_in(child, id, now) {
                return Some(removed);
            }
        }
        None
    }

    for root in goals.iter_mut() {
        if let Some(removed) = remove_in(root, id, now) {
            return Ok(removed);
        }
    }
    Err(format!("目标 {id} 不存在"))
}

/// 状态流转：变更状态 + StatusHistory + 时间线 + 父目标镜像。
pub fn change_status(goals: &mut [Goal], id: &str, action: StatusAction, now: Timestamp) -> Result<(), String>
{
    // 先取标题（供父目标镜像），再变更
    let title = find_goal_mut(goals, id)
        .ok_or_else(|| format!("目标 {id} 不存在"))?
        .title
        .clone();

    let goal = find_goal_mut(goals, id).expect("目标已确认存在");
    match action {
        StatusAction::Complete => {
            goal.status = GoalStatus::Completed;
            goal.completed_at = Some(now);
            goal.status_history.push(StatusChange {
                status: GoalStatus::Completed,
                timestamp: now,
                is_final_completion: true,
            });
            goal.timeline
                .push(crate::model::TimelineEntry::system(now, "目标已完成"));
        }
        StatusAction::Fail => {
            goal.status = GoalStatus::Failed;
            goal.failed_at = Some(now);
            goal.status_history.push(StatusChange {
                status: GoalStatus::Failed,
                timestamp: now,
                is_final_completion: false,
            });
            goal.timeline
                .push(crate::model::TimelineEntry::system(now, "目标已失败"));
        }
        StatusAction::Pending => {
            goal.status = GoalStatus::Pending;
            goal.pending_at = Some(now);
            goal.status_history.push(StatusChange {
                status: GoalStatus::Pending,
                timestamp: now,
                is_final_completion: false,
            });
            goal.timeline
                .push(crate::model::TimelineEntry::system(now, "目标已搁置"));
        }
        StatusAction::Reactivate => {
            goal.status = GoalStatus::Active;
            goal.status_history.push(StatusChange {
                status: GoalStatus::Active,
                timestamp: now,
                is_final_completion: false,
            });
            goal.timeline
                .push(crate::model::TimelineEntry::system(now, "目标已重新开始"));
        }
    }

    // 状态流转是这个目标最重的一次变更，必须推 UpdatedAt——否则排序（ADR-0029 的读侧派生）
    // 连触发器都没有，"完成"之后目标不会排到前面。
    goal.updated_at = now;

    // 父目标镜像（完成/失败/重新开始/搁置时向父目标写入时间线）
    let mirror_text = match action {
        StatusAction::Complete => Some(format!("子目标\"{title}\"已完成")),
        StatusAction::Fail => Some(format!("子目标\"{title}\"已失败")),
        StatusAction::Reactivate => Some(format!("子目标\"{title}\"已重新开始")),
        StatusAction::Pending => Some(format!("子目标\"{title}\"已搁置")),
    };
    if let Some(mirror) = mirror_text {
        if let Some(parent) = parent_of(goals, id) {
            let parent_id = parent.id.clone();
            if let Some(parent) = find_goal_mut(goals, &parent_id) {
                parent
                    .timeline
                    .push(crate::model::TimelineEntry::system(now, mirror));
            }
        }
    }
    Ok(())
}

/// 新建目标（含"目标已创建"时间线与初始状态历史）。
pub fn new_goal(title: &str, description: &str, goal_type: crate::model::GoalType, now: Timestamp) -> Goal
{
    let mut goal = Goal {
        id: new_id(),
        title: title.to_string(),
        description: description.to_string(),
        goal_type,
        ..Goal::default()
    };
    goal.created_at = now;
    goal.updated_at = now;
    goal.status_history.push(StatusChange {
        status: GoalStatus::Active,
        timestamp: now,
        is_final_completion: false,
    });
    goal.timeline
        .push(crate::model::TimelineEntry::system(now, "目标已创建"));
    goal
}

/// 添加根目标。
pub fn add_root(goals: &mut Vec<Goal>, goal: Goal)
{
    goals.push(goal);
}

/// 添加子目标（父目标 updated_at + 时间线镜像）。
pub fn add_child(goals: &mut [Goal], parent_id: &str, child: Goal, now: Timestamp) -> Result<(), String>
{
    let title = child.title.clone();
    let parent = find_goal_mut(goals, parent_id).ok_or_else(|| format!("父目标 {parent_id} 不存在"))?;
    parent.children.push(child);
    parent.updated_at = now;
    parent.timeline.push(crate::model::TimelineEntry::system(
        now,
        format!("添加了子目标\"{title}\""),
    ));
    Ok(())
}

/// 详情窗"保存"的结果。
///
/// **五个字段里真的有变化才推 `UpdatedAt`、才落盘**（ADR-0029 的补记）。没有这个判据时，
/// "打开详情窗、什么都不改、点保存"也会把目标顶到列表最前面，还白写一次 goals.json——
/// 进而让所有订阅 `DataChange` 的窗口白刷一轮。
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct FieldUpdate
{
    /// 标题变了：`(旧标题, 新标题)`，供会话记录同步。没变是 `None`。
    pub renamed: Option<(String, String)>,
    /// 五个字段里有任何一个真的变了。`false` 时调用方**不要落盘**。
    pub changed: bool,
}

/// 详情窗字段位（与 FFI 的 `mask` 同值；C++ 侧 `data/GoalFields.h` 是同一组位）。
///
/// 位序是一次 ABI 约定：加字段往下加，别改已有位的含义。
pub mod fields
{
    pub const TITLE: u32 = 1 << 0;
    pub const DESCRIPTION: u32 = 1 << 1;
    pub const PROCESS_ANALYSIS: u32 = 1 << 2;
    pub const RESULT_FEEDBACK: u32 = 1 << 3;
    pub const GOAL_TYPE: u32 = 1 << 4;
    pub const ALL: u32 = TITLE | DESCRIPTION | PROCESS_ANALYSIS | RESULT_FEEDBACK | GOAL_TYPE;
}

/// 更新目标字段；标题变化时返回 `(旧标题, 新标题)` 供会话记录同步。
///
/// 五个字段与现值全等时是**空保存**：不推 `UpdatedAt`、调用方也不该落盘（[`FieldUpdate`]）。
/// 只改**类型**也算真实变化——类型是目标自己的内容，不是元数据。
///
/// 这是"整组覆盖"入口；详情窗只提交改过的字段，走 [`update_fields_masked`]
/// （ADR-0164）。
pub fn update_fields(
    goals: &mut [Goal],
    id: &str,
    title: &str,
    description: &str,
    process_analysis: &str,
    result_feedback: &str,
    goal_type: crate::model::GoalType,
    now: Timestamp,
) -> Result<FieldUpdate, String>
{
    update_fields_masked(
        goals,
        id,
        title,
        description,
        process_analysis,
        result_feedback,
        goal_type,
        fields::ALL,
        now,
    )
}

/// 只更新 `mask` 置位的字段；未置位字段**原样保留调用方树里的值**，参数里对应的
/// 字符串/类型被忽略。
///
/// 会话记录同步的判据同样只看标题位：未置位时即便 `title` 参数与现值不同，也不算改名。
/// 空 `mask` 时什么都不改，`changed == false`（调用方因此不落盘）。
pub fn update_fields_masked(
    goals: &mut [Goal],
    id: &str,
    title: &str,
    description: &str,
    process_analysis: &str,
    result_feedback: &str,
    goal_type: crate::model::GoalType,
    mask: u32,
    now: Timestamp,
) -> Result<FieldUpdate, String>
{
    // 空 mask 是真正的 no-op：连"目标存不存在"都不问（调用方没有要求改任何一格）。
    if mask == 0 {
        return Ok(FieldUpdate::default());
    }
    let goal = find_goal_mut(goals, id).ok_or_else(|| format!("目标 {id} 不存在"))?;
    // 只把置位字段拿去比较/写回；未置位时沿用现值。
    let next_title = if mask & fields::TITLE != 0 { title } else { goal.title.as_str() };
    let next_description = if mask & fields::DESCRIPTION != 0 {
        description
    } else {
        goal.description.as_str()
    };
    let next_process = if mask & fields::PROCESS_ANALYSIS != 0 {
        process_analysis
    } else {
        goal.process_analysis.as_str()
    };
    let next_result = if mask & fields::RESULT_FEEDBACK != 0 {
        result_feedback
    } else {
        goal.result_feedback.as_str()
    };
    let next_type = if mask & fields::GOAL_TYPE != 0 { goal_type } else { goal.goal_type };

    let renamed = if goal.title != next_title {
        Some((goal.title.clone(), next_title.to_string()))
    } else {
        None
    };
    let changed = goal.title != next_title
        || goal.description != next_description
        || goal.process_analysis != next_process
        || goal.result_feedback != next_result
        || goal.goal_type != next_type;
    if !changed {
        return Ok(FieldUpdate { renamed, changed: false });
    }
    if mask & fields::TITLE != 0 {
        goal.title = title.to_string();
    }
    if mask & fields::DESCRIPTION != 0 {
        goal.description = description.to_string();
    }
    if mask & fields::PROCESS_ANALYSIS != 0 {
        goal.process_analysis = process_analysis.to_string();
    }
    if mask & fields::RESULT_FEEDBACK != 0 {
        goal.result_feedback = result_feedback.to_string();
    }
    if mask & fields::GOAL_TYPE != 0 {
        goal.goal_type = goal_type;
    }
    goal.updated_at = now;
    Ok(FieldUpdate { renamed, changed: true })
}

/// 重复目标"完成一次"。
pub fn increment_recurring(goals: &mut [Goal], id: &str, now: Timestamp) -> Result<i32, String>
{
    let goal = find_goal_mut(goals, id).ok_or_else(|| format!("目标 {id} 不存在"))?;
    goal.recurring_completion_count += 1;
    let count = goal.recurring_completion_count;
    goal.status_history.push(StatusChange {
        status: GoalStatus::Completed,
        timestamp: now,
        is_final_completion: false,
    });
    goal.timeline.push(crate::model::TimelineEntry::system(
        now,
        format!("重复目标完成第 {count} 次"),
    ));
    goal.updated_at = now;
    Ok(count)
}

/// 挂靠到新父目标（NULL/空 = 设为顶层）。
///
/// 这是**归属变更**：旧父目标的时间线记"移除了子目标「X」"（与真删除同一句——父目标只讲归属，
/// ADR-0030），新父目标记"添加了子目标「X」"。
///
/// **先校验、后改树**：新父不存在 / 等于自己 / 在自己的子孙里，都在 `remove_from_tree`
/// 之前返回。此前是先摘子树再交给 `add_child` 校验，失败时句柄里的树已经少了一棵；
/// 同一句柄后续哪怕保存的是另一次成功动作，也会把这棵子树写丢。
pub fn set_parent(goals: &mut Vec<Goal>, id: &str, new_parent_id: Option<&str>, now: Timestamp) -> Result<(), String>
{
    // 目标本身必须存在：否则 `remove_from_tree` 也会失败，但先把判据说清楚。
    let target = find_goal(goals, id).ok_or_else(|| format!("目标 {id} 不存在"))?;

    if let Some(parent_id) = new_parent_id.filter(|s| !s.is_empty()) {
        if parent_id == id {
            return Err("不能把目标挂到自己下面".to_string());
        }
        find_goal(goals, parent_id)
            .ok_or_else(|| format!("父目标 {parent_id} 不存在"))?;
        // 新父在待移动目标的子树里 = 会成环。这里只读一遍，之后才动内存。
        if find_goal(&target.children, parent_id).is_some() {
            return Err("不能把目标挂到自己的子孙目标下面".to_string());
        }
    }

    let removed = remove_from_tree(goals, id, now)?; // 旧父目标记"移除了子目标"
    match new_parent_id.filter(|s| !s.is_empty()) {
        Some(parent_id) => {
            // 新父目标时间线记"添加了子目标"
            add_child(goals, &parent_id, removed, now)
        }
        None => {
            // 置顶（置为顶层目标：移除子目标后直接加入根列表，无额外时间线——）
            // 根列表没有"目标"可以承载条目，所以这一次归属变更只有旧父目标那一句）
            goals.push(removed);
            Ok(())
        }
    }
}

#[cfg(test)]
mod tests
{
    use super::*;
    use crate::model::TimelineEntryType;
    use chrono::TimeZone;

    fn ts(secs: i64) -> Timestamp
    {
        chrono::FixedOffset::east_opt(8 * 3600)
            .unwrap()
            .with_ymd_and_hms(2026, 5, 28, 12, 0, 0)
            .unwrap()
            + chrono::Duration::seconds(secs)
    }

    fn sample() -> Vec<Goal>
    {
        let mut root = new_goal("根目标", "", crate::model::GoalType::LongTerm, ts(0));
        let mut child = new_goal("子目标", "", crate::model::GoalType::ShortTerm, ts(0));
        child.id = "child-1".to_string();
        root.children.push(child);
        root.id = "root-1".to_string();
        vec![root]
    }

    #[test]
    fn complete_appends_history_timeline_and_parent_mirror()
    {
        let mut goals = sample();
        change_status(&mut goals, "child-1", StatusAction::Complete, ts(100)).unwrap();
        let root = &goals[0];
        let child = &root.children[0];
        assert_eq!(child.status, GoalStatus::Completed);
        assert!(child.completed_at.is_some());
        assert!(child.status_history.last().unwrap().is_final_completion);
        assert_eq!(child.timeline.last().unwrap().content, "目标已完成");
        // 父目标镜像
        let mirror = root
            .timeline
            .iter()
            .find(|e| e.entry_type == TimelineEntryType::System && e.content.contains("已完成"))
            .expect("父目标应有镜像时间线");
        assert_eq!(mirror.content, "子目标\"子目标\"已完成");
    }

    /// 状态流转必须推自己的 UpdatedAt：它是排序（ADR-0029 的读侧派生）唯一的触发器。
    /// 父目标的镜像**刻意不推**父目标自己的 UpdatedAt——对排序冗余（子目标的 UpdatedAt
    /// 一动，父目标的可见子树最大值就跟上了，见 ADR-0029 第 8 条）。
    #[test]
    fn status_change_bumps_own_updated_at_only()
    {
        let mut goals = sample();
        change_status(&mut goals, "child-1", StatusAction::Complete, ts(100)).unwrap();
        assert_eq!(goals[0].children[0].updated_at, ts(100));
        assert_eq!(goals[0].updated_at, ts(0), "父目标只加镜像，不动自己的 UpdatedAt");
    }

    #[test]
    fn remove_child_records_parent_timeline()
    {
        let mut goals = sample();
        let removed = remove_from_tree(&mut goals, "child-1", ts(50)).unwrap();
        assert_eq!(removed.id, "child-1");
        assert!(goals[0].children.is_empty());
        assert_eq!(
            goals[0].timeline.last().unwrap().content,
            "移除了子目标\"子目标\""
        );
    }

    /// 父目标的时间线只讲**归属关系**：真删除与"挂靠 / 置顶"写的是**同一句**
    /// `移除了子目标「X」`——子目标的存亡不是父目标的记录该断言的事（ADR-0030）。
    /// 顺带钉住：全仓不再有"删除了子目标"这个说法。
    #[test]
    fn removal_reads_the_same_whether_moved_or_deleted()
    {
        // 走挂靠：旧父"移除了"，新父"添加了"
        let mut moved = sample();
        let mut other = new_goal("新家", "", crate::model::GoalType::LongTerm, ts(0));
        other.id = "other-9".to_string();
        moved.push(other);
        set_parent(&mut moved, "child-1", Some("other-9"), ts(20)).unwrap();
        assert_eq!(moved[0].timeline.last().unwrap().content, "移除了子目标\"子目标\"");
        let new_parent = moved.iter().find(|g| g.id == "other-9").expect("新父目标");
        assert_eq!(new_parent.timeline.last().unwrap().content, "添加了子目标\"子目标\"");

        // 走真删除：同一句
        let mut deleted = sample();
        remove_from_tree(&mut deleted, "child-1", ts(20)).unwrap();
        assert_eq!(
            deleted[0].timeline.last().unwrap().content,
            "移除了子目标\"子目标\"",
            "真删除与挂靠走在父目标侧写同一句"
        );

        let all: Vec<&str> = moved
            .iter()
            .chain(deleted.iter())
            .flat_map(|g| g.timeline.iter().map(|e| e.content.as_str()))
            .collect();
        assert!(
            !all.iter().any(|c| c.contains("删除了子目标")),
            "父目标侧不再有\"删除了子目标\"这个说法：{all:?}"
        );
    }

    /// 设为顶层（`new_parent_id = None`）也是归属变更：旧父目标记"移除了"，不是"删除了"。
    #[test]
    fn set_as_top_level_records_removal_on_old_parent()
    {
        let mut goals = sample();
        set_parent(&mut goals, "child-1", None, ts(30)).unwrap();

        assert_eq!(goals[0].timeline.last().unwrap().content, "移除了子目标\"子目标\"");
        assert_eq!(goals.len(), 2, "被置顶的目标进了根列表");
        assert_eq!(goals[1].id, "child-1");
        assert!(
            goals[1].timeline.iter().all(|e| !e.content.contains("子目标")),
            "被移动的目标自己的时间线不记归属变更（ADR-0030）"
        );
    }

    #[test]
    fn update_fields_reports_rename()
    {
        let mut goals = sample();
        let outcome = update_fields(&mut goals, "root-1", "新名字", "", "", "", crate::model::GoalType::LongTerm, ts(10)).unwrap();
        assert_eq!(outcome.renamed, Some(("根目标".to_string(), "新名字".to_string())));
        assert!(outcome.changed);
        assert_eq!(goals[0].updated_at, ts(10));
    }

    /// 只改**类型**也是一次真实变化——类型是目标自己的内容，不是元数据。
    /// （这条回答"为什么改目标类型会推 UpdatedAt"，也是 `update_fields` 做差分时最容易
    /// 被漏掉的一格。）
    #[test]
    fn update_fields_counts_a_type_only_change()
    {
        let mut goals = sample();
        let outcome = update_fields(&mut goals, "root-1", "根目标", "", "", "", crate::model::GoalType::ShortTerm, ts(10)).unwrap();
        assert!(outcome.changed, "只改类型也算变化");
        assert!(outcome.renamed.is_none());
        assert_eq!(goals[0].goal_type, crate::model::GoalType::ShortTerm);
        assert_eq!(goals[0].updated_at, ts(10));
    }

    /// 五个字段一个都没变 = 空保存：**不推 UpdatedAt**（调用方因此也不落盘）。
    /// 否则"打开详情窗、什么都不改、点保存"就会把目标顶到列表最前面。
    #[test]
    fn update_fields_without_changes_keeps_updated_at()
    {
        let mut goals = sample();
        let outcome = update_fields(&mut goals, "root-1", "根目标", "", "", "", crate::model::GoalType::LongTerm, ts(999)).unwrap();
        assert!(!outcome.changed);
        assert_eq!(goals[0].updated_at, ts(0), "空保存不该动 UpdatedAt");
    }

    // ---- 只提交脏字段（ADR-0164）----

    fn sample_with_all_fields() -> Vec<Goal>
    {
        let mut goals = sample();
        update_fields(
            &mut goals,
            "root-1",
            "根目标",
            "描述",
            "过程",
            "结果",
            crate::model::GoalType::LongTerm,
            ts(0),
        )
        .unwrap();
        goals
    }

    /// 只置位标题：其余四个字段（含类型）保持原值，参数里的空串不能把它们清掉。
    #[test]
    fn masked_update_changes_only_the_set_fields()
    {
        let mut goals = sample_with_all_fields();
        let outcome = update_fields_masked(
            &mut goals,
            "root-1",
            "新标题",
            "不该写入的描述",
            "不该写入的过程",
            "不该写入的结果",
            crate::model::GoalType::Recurring,
            fields::TITLE,
            ts(10),
        )
        .unwrap();

        assert!(outcome.changed);
        assert_eq!(outcome.renamed, Some(("根目标".to_string(), "新标题".to_string())));
        let goal = &goals[0];
        assert_eq!(goal.title, "新标题");
        assert_eq!(goal.description, "描述");
        assert_eq!(goal.process_analysis, "过程");
        assert_eq!(goal.result_feedback, "结果");
        assert_eq!(goal.goal_type, crate::model::GoalType::LongTerm);
        assert_eq!(goal.updated_at, ts(10));
    }

    /// 未置位字段保留**调用方树里的现值**：即使参数看起来"改了"，也不参与比较与写回。
    /// 这是"别处刚写过这一格"能在合并时不被打回旧值的核心判据（FFI 那一层再把树换成
    /// 磁盘最新的一份，见 `jiwei-ffi-c` 的同名测试）。
    #[test]
    fn masked_update_ignores_values_for_unset_fields()
    {
        let mut goals = sample_with_all_fields();
        // 模拟别处先写过描述：树里的现值已经不是调用方打开时看到的那份。
        goals[0].description = "别处写的描述".to_string();

        let outcome = update_fields_masked(
            &mut goals,
            "root-1",
            "根目标",
            "打开时的旧描述",
            "过程",
            "新结果",
            crate::model::GoalType::LongTerm,
            fields::RESULT_FEEDBACK,
            ts(20),
        )
        .unwrap();

        assert!(outcome.changed);
        assert!(outcome.renamed.is_none(), "标题未置位，参数不同也不算改名");
        assert_eq!(goals[0].description, "别处写的描述", "未置位字段不能被参数覆盖");
        assert_eq!(goals[0].result_feedback, "新结果");
    }

    /// 空 mask：什么都不改、不推 UpdatedAt。
    #[test]
    fn masked_update_with_empty_mask_is_a_noop()
    {
        let mut goals = sample_with_all_fields();
        let before_title = goals[0].title.clone();
        let before_description = goals[0].description.clone();
        let before_process = goals[0].process_analysis.clone();
        let before_result = goals[0].result_feedback.clone();
        let before_type = goals[0].goal_type;
        let before_updated = goals[0].updated_at;
        let outcome = update_fields_masked(
            &mut goals,
            "root-1",
            "新标题",
            "新描述",
            "新过程",
            "新结果",
            crate::model::GoalType::Recurring,
            0,
            ts(999),
        )
        .unwrap();

        assert!(!outcome.changed);
        assert!(outcome.renamed.is_none());
        let goal = &goals[0];
        assert_eq!(goal.title, before_title);
        assert_eq!(goal.description, before_description);
        assert_eq!(goal.process_analysis, before_process);
        assert_eq!(goal.result_feedback, before_result);
        assert_eq!(goal.goal_type, before_type);
        assert_eq!(goal.updated_at, before_updated, "空 mask 不该动 UpdatedAt");

        // 连"目标存不存在"都不问：没有要求改任何一格，就什么都不做。
        let missing = update_fields_masked(
            &mut goals,
            "no-such-goal",
            "",
            "",
            "",
            "",
            crate::model::GoalType::LongTerm,
            0,
            ts(1),
        )
        .unwrap();
        assert!(!missing.changed);
    }

    /// 只改类型也算真实变化（与整组入口同一条判据）。
    #[test]
    fn masked_update_counts_a_type_only_change()
    {
        let mut goals = sample_with_all_fields();
        let outcome = update_fields_masked(
            &mut goals,
            "root-1",
            "根目标",
            "描述",
            "过程",
            "结果",
            crate::model::GoalType::Recurring,
            fields::GOAL_TYPE,
            ts(30),
        )
        .unwrap();

        assert!(outcome.changed);
        assert!(outcome.renamed.is_none());
        assert_eq!(goals[0].goal_type, crate::model::GoalType::Recurring);
        assert_eq!(goals[0].updated_at, ts(30));
    }

    #[test]
    fn recurring_increments()
    {
        let mut goals = sample();
        let count = increment_recurring(&mut goals, "root-1", ts(10)).unwrap();
        assert_eq!(count, 1);
        assert_eq!(goals[0].timeline.last().unwrap().content, "重复目标完成第 1 次");
    }

    #[test]
    fn set_parent_moves_between_trees()
    {
        let mut goals = sample();
        let mut other = new_goal("其他", "", crate::model::GoalType::LongTerm, ts(0));
        other.id = "other-1".to_string();
        goals.push(other);
        set_parent(&mut goals, "child-1", Some("other-1"), ts(20)).unwrap();
        assert!(goals[0].children.is_empty());
        assert_eq!(goals[1].children[0].id, "child-1");
        // 从父目标挂到另一个父目标：旧父一句"移除了"、新父一句"添加了"（ADR-0030）。
        assert_eq!(goals[1].children.len(), 1);
    }

    /// **校验必须发生在摘子树之前**：新父不存在 / 等于自己 / 在自己的子孙里时，
    /// 句柄里的树必须一个字节都没变。此前是先 `remove_from_tree` 再交给 `add_child`
    /// 校验，失败后树已经少了一棵；同一句柄下一次成功保存就会把它写丢。
    #[test]
    fn set_parent_invalid_targets_leave_the_tree_untouched()
    {
        let mut goals = sample();
        let mut mid = new_goal("中层", "", crate::model::GoalType::LongTerm, ts(0));
        mid.id = "mid-1".to_string();
        let mut deep = new_goal("深层", "", crate::model::GoalType::ShortTerm, ts(0));
        deep.id = "deep-1".to_string();
        mid.children.push(deep);
        goals[0].children.push(mid);
        let before = serde_json::to_value(&goals).unwrap();

        for (id, parent) in [
            ("child-1", Some("no-such-parent")),
            ("child-1", Some("child-1")),
            ("root-1", Some("mid-1")),
            ("root-1", Some("deep-1")),
        ] {
            let result = set_parent(&mut goals, id, parent, ts(20));
            assert!(result.is_err(), "{id} 挂到 {parent:?} 应失败");
            assert_eq!(
                serde_json::to_value(&goals).unwrap(),
                before,
                "{id} 挂到 {parent:?} 失败后树不能少东西"
            );
        }

        // 失败之后同一棵树仍可正常完成另一次挂靠：不会被上一次的半成品挡住。
        let mut other = new_goal("新家", "", crate::model::GoalType::LongTerm, ts(0));
        other.id = "other-1".to_string();
        goals.push(other);
        set_parent(&mut goals, "child-1", Some("other-1"), ts(30)).unwrap();
        assert_eq!(goals.last().unwrap().children[0].id, "child-1");
    }

    #[test]
    fn new_goal_gets_unique_guid_like_id()
    {
        let a = new_goal("A", "", crate::model::GoalType::LongTerm, ts(0));
        let b = new_goal("B", "", crate::model::GoalType::ShortTerm, ts(0));
        assert!(!a.id.is_empty());
        assert_eq!(a.id.len(), 36);
        assert_eq!(a.id.chars().filter(|c| *c == '-').count(), 4);
        assert!(a.id.chars().all(|c| c.is_ascii_hexdigit() || c == '-'));
        assert_ne!(a.id, b.id);
    }

    #[test]
    fn repair_missing_ids_fills_empty_and_nested()
    {
        let mut root = new_goal("正常", "", crate::model::GoalType::LongTerm, ts(0));
        let mut broken = Goal::default(); // 空 ID（早期缺陷产物）
        broken.title = "空ID".to_string();
        let mut broken_child = Goal::default();
        broken_child.title = "空ID子".to_string();
        broken.children.push(broken_child);
        root.children.push(broken);

        let fixed = repair_missing_ids(std::slice::from_mut(&mut root));
        assert_eq!(fixed, 2);
        assert!(!root.id.is_empty());
        assert!(!root.children[0].id.is_empty());
        assert!(!root.children[0].children[0].id.is_empty());
        assert_ne!(root.children[0].id, root.children[0].children[0].id, "空 ID 修复后应各不相同");
        // 再次调用不再修复
        assert_eq!(repair_missing_ids(std::slice::from_mut(&mut root)), 0);
    }

    #[test]
    fn removes_grandchild_and_records_parent_timeline()
    {
        // 三层：root → mid → deep
        let mut goals = sample();
        let mut mid = new_goal("中层", "", crate::model::GoalType::LongTerm, ts(0));
        mid.id = "mid-1".to_string();
        let mut deep = new_goal("深层", "", crate::model::GoalType::ShortTerm, ts(0));
        deep.id = "deep-1".to_string();
        mid.children.push(deep);
        goals[0].children.push(mid);

        let removed = remove_from_tree(&mut goals, "deep-1", ts(60)).unwrap();
        assert_eq!(removed.id, "deep-1");
        let mid = goals[0]
            .children
            .iter()
            .find(|c| c.id == "mid-1")
            .expect("mid 应存在");
        assert!(mid.children.is_empty());
        assert_eq!(mid.timeline.last().unwrap().content, "移除了子目标\"深层\"");

        // 深层挂靠也可用：把 mid 从 root 挂到新父
        let mut other = new_goal("新父", "", crate::model::GoalType::LongTerm, ts(0));
        other.id = "other-2".to_string();
        goals.push(other);
        set_parent(&mut goals, "mid-1", Some("other-2"), ts(70)).unwrap();
        assert!(goals[0].children.iter().all(|c| c.id != "mid-1"));
        assert_eq!(goals[1].children[0].id, "mid-1");
    }
}
