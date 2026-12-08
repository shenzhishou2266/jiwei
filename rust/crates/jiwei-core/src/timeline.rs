//! 时间线操作：全局目标保障、时间线条目的增删改查。
//! 行为与快速记录窗、时间线窗的目标处理方法一致。

use crate::goals_ops::Timestamp;
use crate::model::{find_goal, find_goal_mut};
use crate::model::{Attachment, Goal, TimelineEntry, TimelineEntryType};

/// 确保全局目标存在（全局目标保障）：
/// 不存在时按固定 ID 创建（时间线为空——创建后立即清除）。
/// 返回是否新建了全局目标；调用方决定是否保存。
pub fn ensure_global_goal(goals: &mut Vec<Goal>, now: Timestamp) -> bool
{
    if goals.iter().any(|goal| goal.id == crate::GLOBAL_GOAL_ID) {
        return false;
    }
    let mut goal = crate::goals_ops::new_goal("全局目标", "记录与任何目标无关的想法和内容", crate::model::GoalType::LongTerm, now);
    goal.id = crate::GLOBAL_GOAL_ID.to_string();
    goal.timeline.clear();
    goals.push(goal);
    true
}

/// 添加时间线条目（对应 Goal.AddTimelineEntry：更新 UpdatedAt）。
pub fn add_entry(
    goals: &mut [Goal],
    goal_id: &str,
    content: &str,
    entry_type: TimelineEntryType,
    attachments: Vec<Attachment>,
    now: Timestamp,
) -> Result<(), String>
{
    let goal = find_goal_mut(goals, goal_id).ok_or_else(|| format!("目标 {goal_id} 不存在"))?;
    goal.timeline.push(TimelineEntry::new(now, content, entry_type, attachments));
    goal.updated_at = now;
    Ok(())
}

/// 更新时间线条目（编辑场景：覆盖内容与附件列表）。成功返回**这个条目不再引用的旧附件**
/// （调用方负责物理文件清理），目标不存在或下标越界报错。
///
/// 是"**不再被引用**"，不是"原来那一整份"：一次没动附件的保存返回空。曾经返回整份旧列表，
/// 调用方只能自己拿"留下的那些"去减——少了这一步就会把**还挂着的**文件当垃圾删掉
/// （端到端实测：普通保存一次，仍被引用的 `images/kept.png` 就没了）。
///
/// 判据是**位置**（`attachments::same_location`：分隔符 / `.` / `..` / 大小写都不敏感）：
///   - 同一个文件换个类别仍是同一个文件，所以不按"类别+路径"比；
///   - 手写数据里 `images\a.png` 与 `images/a.png` 是同一个文件（输出反斜杠）；
///   - 同路径重复两条时删掉一条，文件仍被另一条引用，**不算没人要**。
///
/// 交回的是"这个条目不再引用的旧附件"（同一位置可能重复出现）。**"哪些文件可以删"是另一层**：
/// 还要看整棵树里有没有别人还指着它（`attachments::cleanable_files`）。
pub fn update_entry(
    goals: &mut [Goal],
    goal_id: &str,
    index: usize,
    content: &str,
    attachments: Vec<Attachment>,
    now: Timestamp,
) -> Result<Vec<Attachment>, String>
{
    let goal = find_goal_mut(goals, goal_id).ok_or_else(|| format!("目标 {goal_id} 不存在"))?;
    let entry = goal
        .timeline
        .get_mut(index)
        .ok_or_else(|| format!("时间线条目 {index} 不存在"))?;
    let previous = std::mem::replace(&mut entry.attachments, attachments);
    entry.content = content.to_string();
    goal.updated_at = now;

    let mut removed = Vec::new();
    for old in previous {
        let still_attached = entry
            .attachments
            .iter()
            .any(|kept| crate::attachments::same_location(&kept.path, &old.path));
        if !still_attached {
            removed.push(old);
        }
    }
    Ok(removed)
}

/// 删除时间线条目（对应 Goal.Timeline.Remove，不改 UpdatedAt）。
/// 返回被删条目（含附件列表，调用方负责物理文件清理）。
pub fn remove_entry(goals: &mut [Goal], goal_id: &str, index: usize) -> Result<TimelineEntry, String>
{
    let goal = find_goal_mut(goals, goal_id).ok_or_else(|| format!("目标 {goal_id} 不存在"))?;
    if index >= goal.timeline.len() {
        return Err(format!("时间线条目 {index} 不存在"));
    }
    Ok(goal.timeline.remove(index))
}

/// 目标时间线条目的**借用视图**（按存储顺序）。
///
/// **寿命 = 传入的 `goals`**：FFI 层的时间线句柄只记指针与长度，所以这条规则必须由
/// 调用方守住（见 `jiwei_ffi.h` 里 `jiwei_timeline_query` 的约定）。它存在的原因很具体：
/// 以前这里返回一份 `Vec<TimelineEntryRow>`（content / attachments 全 clone），FFI 再把
/// content 拷成 C 串、Qt 再转一次 QString——打开一次时间线，同一条内容在内存里活了三份。
pub fn entries<'a>(goals: &'a [Goal], goal_id: &str) -> Result<&'a [TimelineEntry], String>
{
    let goal = find_goal(goals, goal_id).ok_or_else(|| format!("目标 {goal_id} 不存在"))?;
    Ok(&goal.timeline)
}

/// 给旧数据里没有 `Id` 的条目补一个**确定性**身份。
///
/// 读入时补，下一次保存自然写回；不为补 id 专门启动一次写盘（读路径仍然只读）。
/// 同一个目标 + 同一条内容每次加载得到同一个 id，所以分析板的引用在补 id 前后不会断。
///
/// 判据用自实现的 FNV-1a，不用 `DefaultHasher`：后者的算法不保证跨 Rust 版本稳定。
/// 两条完全相同的条目会撞成同一个 id——时间线本来也分不出它们（见 `timelineRowKey`）。
pub fn ensure_entry_ids(goals: &mut [Goal]) -> bool
{
    let mut changed = false;
    for goal in goals {
        changed |= ensure_goal_entry_ids(goal);
    }
    changed
}

fn ensure_goal_entry_ids(goal: &mut Goal) -> bool
{
    let goal_id = goal.id.clone();
    let mut changed = false;
    for entry in goal.timeline.iter_mut() {
        if entry.id.is_empty() {
            entry.id = legacy_entry_id(&goal_id, entry);
            changed = true;
        }
    }
    for child in goal.children.iter_mut() {
        changed |= ensure_goal_entry_ids(child);
    }
    changed
}

fn legacy_entry_id(goal_id: &str, entry: &TimelineEntry) -> String
{
    fn feed(hash: &mut u64, bytes: &[u8])
    {
        for byte in bytes {
            *hash ^= u64::from(*byte);
            *hash = hash.wrapping_mul(0x0000_0100_0000_01b3);
        }
    }

    let mut hash = 0xcbf2_9ce4_8422_2325u64;
    feed(&mut hash, goal_id.as_bytes());
    feed(&mut hash, &entry.timestamp.timestamp().to_le_bytes());
    feed(&mut hash, &[entry.entry_type as u8]);
    feed(&mut hash, entry.content.as_bytes());
    for attachment in &entry.attachments {
        feed(&mut hash, &[attachment.kind as u8]);
        feed(&mut hash, attachment.path.as_bytes());
    }
    format!("legacy-{hash:016x}")
}

#[cfg(test)]
mod tests
{
    use super::*;
    use crate::model::TimelineEntryType;
    use chrono::{DateTime, FixedOffset, TimeZone};

    fn ts(secs: i64) -> DateTime<FixedOffset>
    {
        chrono::FixedOffset::east_opt(8 * 3600)
            .unwrap()
            .with_ymd_and_hms(2026, 5, 28, 12, 0, 0)
            .unwrap()
            + chrono::Duration::seconds(secs)
    }

    fn goal_with_timeline(id: &str, entries: usize) -> Goal
    {
        let mut goal = Goal::default();
        goal.id = id.to_string();
        for i in 0..entries {
            goal.timeline.push(TimelineEntry::new(
                ts(i as i64),
                format!("条目{i}"),
                TimelineEntryType::System,
                Vec::new(),
            ));
        }
        goal
    }

    #[test]
    fn ensure_global_goal_creates_once_with_empty_timeline()
    {
        let mut goals = vec![goal_with_timeline("a", 1)];
        assert!(ensure_global_goal(&mut goals, ts(0)));
        assert_eq!(goals.len(), 2);
        let global = goals.last().unwrap();
        assert_eq!(global.id, crate::GLOBAL_GOAL_ID);
        assert_eq!(global.title, "全局目标");
        assert!(global.timeline.is_empty());
        // 已存在时不再创建
        assert!(!ensure_global_goal(&mut goals, ts(1)));
        assert_eq!(goals.len(), 2);
    }

    #[test]
    fn add_update_remove_entry_roundtrip()
    {
        let mut goals = vec![goal_with_timeline("a", 2)];
        add_entry(
            &mut goals,
            "a",
            "一条记录",
            TimelineEntryType::Record,
            vec![Attachment::image("images/x.png")],
            ts(100),
        )
        .unwrap();
        assert_eq!(goals[0].timeline.len(), 3);
        assert_eq!(goals[0].timeline[2].content, "一条记录");
        assert_eq!(goals[0].timeline[2].entry_type, TimelineEntryType::Record);
        assert_eq!(goals[0].updated_at, ts(100));

        let removed = update_entry(&mut goals, "a", 2, "改过了", Vec::new(), ts(101)).unwrap();
        assert_eq!(removed, vec![Attachment::image("images/x.png")]);
        assert_eq!(goals[0].timeline[2].content, "改过了");
        assert!(goals[0].timeline[2].attachments.is_empty());

        let entry = remove_entry(&mut goals, "a", 2).unwrap();
        assert_eq!(entry.content, "改过了");
        assert_eq!(goals[0].timeline.len(), 2);
        // 删除不改 UpdatedAt
        assert_eq!(goals[0].updated_at, ts(101));
    }

    #[test]
    fn ids_are_stable_across_edit_and_unique_across_entries()
    {
        let mut goals = vec![goal_with_timeline("a", 0)];
        add_entry(&mut goals, "a", "一", TimelineEntryType::Record, Vec::new(), ts(1)).unwrap();
        add_entry(&mut goals, "a", "二", TimelineEntryType::Record, Vec::new(), ts(2)).unwrap();
        let first = goals[0].timeline[0].id.clone();
        let second = goals[0].timeline[1].id.clone();
        assert!(!first.is_empty());
        assert_ne!(first, second, "两条新条目必须有不同 id");

        update_entry(&mut goals, "a", 0, "改过了", Vec::new(), ts(3)).unwrap();
        assert_eq!(goals[0].timeline[0].id, first, "编辑不能换身份");

        let removed = remove_entry(&mut goals, "a", 0).unwrap();
        assert_eq!(removed.id, first, "删除要把整条身份带回");
    }

    #[test]
    fn legacy_entries_get_the_same_deterministic_id_every_load()
    {
        fn legacy_goal() -> Goal
        {
            let mut goal = goal_with_timeline("a", 0);
            goal.timeline.push(TimelineEntry {
                timestamp: ts(7),
                content: "旧条目".to_string(),
                entry_type: TimelineEntryType::Record,
                attachments: vec![Attachment::image("images/a.png")],
                id: String::new(),
            });
            goal
        }

        let mut goals = vec![legacy_goal()];
        assert!(ensure_entry_ids(&mut goals));
        let first = goals[0].timeline[0].id.clone();
        assert!(first.starts_with("legacy-"));
        assert!(!ensure_entry_ids(&mut goals), "已经有 id 时不再改");

        // 同一条旧数据再加载一次：得到同一个 id（板上的引用不会断）
        let mut again = vec![legacy_goal()];
        ensure_entry_ids(&mut again);
        assert_eq!(again[0].timeline[0].id, first);

        // 补过 id 之后再编辑内容：id 仍不变
        goals[0].timeline[0].content = "改过".to_string();
        assert!(!ensure_entry_ids(&mut goals));
        assert_eq!(goals[0].timeline[0].id, first);
    }

    #[test]
    fn update_reports_only_the_attachments_it_no_longer_references()
    {
        let mut goals = vec![goal_with_timeline("a", 1)];
        let both = vec![Attachment::image("images/a.png"), Attachment::image("images/b.png")];
        add_entry(&mut goals, "a", "两条附件", TimelineEntryType::Record, both.clone(), ts(10))
            .unwrap();

        // 一次没动附件的保存（只改内容）：没有任何文件"没人要了"
        assert_eq!(update_entry(&mut goals, "a", 1, "只改内容", both.clone(), ts(11)).unwrap(), vec![]);

        // 留一张、换一张：交回的只有真的不再被引用的那张
        let removed = update_entry(
            &mut goals,
            "a",
            1,
            "换掉 b",
            vec![Attachment::image("images/a.png"), Attachment::image("images/c.png")],
            ts(12),
        )
        .unwrap();
        assert_eq!(removed, vec![Attachment::image("images/b.png")]);

        // 同路径重复两条，只删一条：文件仍被另一条引用，所以**不交回**
        let twice = vec![Attachment::image("images/d.png"), Attachment::image("images/d.png")];
        update_entry(&mut goals, "a", 1, "两条重复", twice.clone(), ts(13)).unwrap();
        assert_eq!(
            update_entry(&mut goals, "a", 1, "删掉一条", vec![Attachment::image("images/d.png")], ts(14))
                .unwrap(),
            vec![]
        );
        // 再把最后一条也删掉：这次才真的没人要了（"同一个文件只说一次"是 `cleanable` 那一层的事）
        assert_eq!(
            update_entry(&mut goals, "a", 1, "都删掉", Vec::new(), ts(15)).unwrap(),
            vec![Attachment::image("images/d.png")]
        );

        // 路径被**重新编码**过（写反斜杠）：仍是同一个文件，不能当成"没人要了"
        update_entry(&mut goals, "a", 1, "反斜杠", vec![Attachment::image("images\\e.png")], ts(16))
            .unwrap();
        assert_eq!(
            update_entry(&mut goals, "a", 1, "换成斜杠", vec![Attachment::image("images/e.png")], ts(17))
                .unwrap(),
            vec![]
        );
    }

    #[test]
    fn errors_on_missing_goal_or_index()
    {
        let mut goals = vec![goal_with_timeline("a", 1)];
        assert!(add_entry(&mut goals, "missing", "x", TimelineEntryType::Thought, Vec::new(), ts(0)).is_err());
        assert!(update_entry(&mut goals, "a", 9, "x", Vec::new(), ts(0)).is_err());
        assert!(remove_entry(&mut goals, "a", 9).is_err());
        assert!(entries(&goals, "missing").is_err());
    }

    #[test]
    fn entries_are_a_view_not_a_copy()
    {
        let goals = vec![goal_with_timeline("a", 2)];
        let view = entries(&goals, "a").unwrap();
        assert_eq!(
            view.as_ptr(),
            goals[0].timeline.as_ptr(),
            "借用视图必须指向目标树里的那条时间线，不能是复制出来的"
        );
    }

    #[test]
    fn entries_borrow_the_timeline_in_storage_order()
    {
        let mut goals = vec![goal_with_timeline("a", 2)];
        add_entry(
            &mut goals,
            "a",
            "带图",
            TimelineEntryType::Decision,
            vec![Attachment::image("images/1.png"), Attachment::image("images/2.png")],
            ts(50),
        )
        .unwrap();
        let borrowed = entries(&goals, "a").unwrap();
        assert_eq!(borrowed.len(), 3);
        assert_eq!(borrowed[2].entry_type, TimelineEntryType::Decision);
        assert_eq!(
            borrowed[2].attachments,
            vec![Attachment::image("images/1.png"), Attachment::image("images/2.png")]
        );
        assert_eq!(borrowed[2].timestamp, ts(50));
        assert!(entries(&goals, "missing").is_err());
    }
}
