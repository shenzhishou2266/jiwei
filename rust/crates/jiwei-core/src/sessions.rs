//! 会话记录域策略：目标删除/改名后的会话善后。
//! 按目标删除会话 / 清理孤立会话 /
//! UpdateSessionGoalTitleAsync。此前这三个策略住在 storage 模块里，让它偏离了
//! "纯读写"的职责；落地读写一律走 [`crate::storage`]，本模块只声明策略。

use std::path::Path;

use crate::model::{collect_ids_and_titles, Goal, SessionRecord};
use crate::storage;

/// 就地同步会话记录里的目标标题；返回是否有改动。
///
/// 这是 [`sync_session_titles`] 的纯函数部分：写会话可以先用它算出"要不要写 sessions"，
/// 再与 goals 一起提交，避免先写一份、另一份失败留下半次动作。
pub fn sync_titles_in(sessions: &mut [SessionRecord], goal_id: &str, new_title: &str) -> bool
{
    let mut changed = false;
    for session in sessions {
        if session.goal_id.as_deref() == Some(goal_id)
            && session.goal_title.as_deref() != Some(new_title)
        {
            session.goal_title = Some(new_title.to_string());
            changed = true;
        }
    }
    changed
}

/// 目标改名后同步会话记录中的目标标题。
pub fn sync_session_titles(path: &Path, goal_id: &str, new_title: &str) -> Result<(), String>
{
    if !path.exists() {
        return Ok(());
    }
    let mut sessions = storage::load_sessions(path)?;
    if sync_titles_in(&mut sessions, goal_id, new_title) {
        storage::save_sessions(path, &sessions)
    } else {
        Ok(())
    }
}

/// 按目标子树过滤会话记录：返回 `(保留的会话, 删除条数)`。
///
/// 这是 [`delete_sessions_by_goal`] 的纯函数部分；与 `cleanup` 的谓词刻意不同：这里
/// `Some(...)` 即视为有引用（空串也算）。
pub fn retain_sessions_for_goal(
    sessions: Vec<SessionRecord>,
    goal: &Goal,
) -> (Vec<SessionRecord>, usize)
{
    let mut ids = std::collections::HashSet::new();
    let mut titles = std::collections::HashSet::new();
    collect_ids_and_titles(goal, &mut ids, &mut titles);
    let before = sessions.len();
    let kept: Vec<SessionRecord> = sessions
        .into_iter()
        .filter(|session| {
            let has_ref = session.goal_id.is_some() || session.goal_title.is_some();
            if !has_ref {
                return true;
            }
            let id_match = session.goal_id.as_deref().is_some_and(|id| ids.contains(id));
            let title_match = session
                .goal_title
                .as_deref()
                .is_some_and(|title| titles.contains(title));
            !(id_match || title_match)
        })
        .collect();
    let removed = before - kept.len();
    (kept, removed)
}

/// 删除目标及其子孙关联的会话记录（
/// 按 id 与标题匹配整个子树；无目标关联的会话保留）。返回删除条数。
pub fn delete_sessions_by_goal(path: &Path, goal: &Goal) -> Result<usize, String>
{
    if !path.exists() {
        return Ok(0);
    }
    let sessions = storage::load_sessions(path)?;
    let (kept, removed) = retain_sessions_for_goal(sessions, goal);
    if removed > 0 {
        storage::save_sessions(path, &kept)?;
    }
    Ok(removed)
}

/// 清理引用已不存在目标的孤立会话记录（
/// 无目标引用的会话保留；有引用时按 id 或标题任一命中现有目标即保留）。返回删除条数。
pub fn cleanup_orphaned_sessions(sessions_path: &Path, goals: &[Goal]) -> Result<usize, String>
{
    if !sessions_path.exists() {
        return Ok(0);
    }
    let mut ids = std::collections::HashSet::new();
    let mut titles = std::collections::HashSet::new();
    for goal in goals {
        collect_ids_and_titles(goal, &mut ids, &mut titles);
    }
    rewrite_sessions(sessions_path, |session| {
        // 与 delete 的谓词刻意不同：这里按空串判定"有引用"
        let goal_id = session.goal_id.as_deref().unwrap_or("");
        let goal_title = session.goal_title.as_deref().unwrap_or("");
        let has_ref = !goal_id.is_empty() || !goal_title.is_empty();
        if !has_ref {
            return true;
        }
        let id_exists = !goal_id.is_empty() && ids.contains(goal_id);
        let title_exists = !goal_title.is_empty() && titles.contains(goal_title);
        id_exists || title_exists
    })
}

/// 载入 → 按谓词过滤 → 有变化才写回；返回删除条数。
/// 两个清理策略共用这份脚手架（它们的差异只在谓词，即两种口径）。
fn rewrite_sessions(path: &Path, keep: impl Fn(&SessionRecord) -> bool) -> Result<usize, String>
{
    let sessions = storage::load_sessions(path)?;
    let before = sessions.len();
    let filtered: Vec<SessionRecord> = sessions.into_iter().filter(|s| keep(s)).collect();
    let removed = before - filtered.len();
    if removed > 0 {
        storage::save_sessions(path, &filtered)?;
    }
    Ok(removed)
}

#[cfg(test)]
mod tests
{
    use super::*;
    use crate::storage::SESSIONS_FILE;

    fn sessions_with(ids_titles: &[(&str, Option<&str>, Option<&str>)]) -> Vec<SessionRecord>
    {
        ids_titles
            .iter()
            .enumerate()
            .map(|(i, (id, goal_id, goal_title))| SessionRecord {
                id: format!("s{i}-{id}"),
                goal_id: goal_id.map(str::to_string),
                goal_title: goal_title.map(str::to_string),
                ..Default::default()
            })
            .collect()
    }

    #[test]
    fn cleanup_orphaned_keeps_referenced_and_unreferenced()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-cleanup-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let sessions_path = dir.join(SESSIONS_FILE);

        let mut alive = Goal::default();
        alive.id = "alive".to_string();
        alive.title = "存活".to_string();
        let mut child = Goal::default();
        child.id = "alive-child".to_string();
        child.title = "存活子".to_string();
        alive.children.push(child);

        let sessions = sessions_with(&[
            ("a", Some("alive"), None),
            ("b", Some("alive-child"), None),
            ("c", None, Some("存活")),
            ("d", Some("deleted"), None),
            ("e", None, Some("已删目标")),
            ("f", None, None),
        ]);
        storage::save_sessions(&sessions_path, &sessions).unwrap();

        let removed = cleanup_orphaned_sessions(&sessions_path, &[alive]).unwrap();
        assert_eq!(removed, 2); // d（id 不存在）+ e（标题不存在）
        let kept = storage::load_sessions(&sessions_path).unwrap();
        assert_eq!(kept.len(), 4);
        assert!(kept.iter().any(|s| s.id.ends_with("-f"))); // 无引用会话保留
        assert!(kept.iter().all(|s| !s.id.ends_with("-d") && !s.id.ends_with("-e")));

        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn delete_by_goal_is_the_inverse_of_cleanup()
    {
        // 同一个子树引用：cleanup 保留它们，delete 删除它们——两个互为反函数的策略
        let dir = std::env::temp_dir().join(format!("jiwei-delete-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let sessions_path = dir.join(SESSIONS_FILE);

        let mut goal = Goal::default();
        goal.id = "g".to_string();
        goal.title = "标题".to_string();

        let sessions = sessions_with(&[
            ("hit-id", Some("g"), None),
            ("hit-title", None, Some("标题")),
            ("miss", Some("other"), Some("其他")),
            ("norefs", None, None),
        ]);
        storage::save_sessions(&sessions_path, &sessions).unwrap();

        let removed = delete_sessions_by_goal(&sessions_path, &goal).unwrap();
        assert_eq!(removed, 2, "命中 id 与命中标题的都删除");
        let kept = storage::load_sessions(&sessions_path).unwrap();
        assert_eq!(kept.len(), 2);
        assert!(kept.iter().all(|s| !s.id.ends_with("-hit-id") && !s.id.ends_with("-hit-title")));

        // 反过来：同样的数据加上"另一个现存目标"，cleanup 只删无引用/孤儿——
        // 对现存目标的引用（hit-id / hit-title）全部保留
        let mut other = Goal::default();
        other.id = "other".to_string();
        other.title = "其他".to_string();
        storage::save_sessions(&sessions_path, &sessions).unwrap();
        let removed = cleanup_orphaned_sessions(&sessions_path, &[goal, other]).unwrap();
        assert_eq!(removed, 0);

        std::fs::remove_dir_all(&dir).ok();
    }
}
