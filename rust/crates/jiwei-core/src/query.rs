//! 目标展示管线：状态 tab / 搜索 / 排序 → 扁平卡片行。
//!
//! 排序口径见 ADR-0029：**更新时间那把键取"该目标与它全部会显示出来的子孙"里最大的
//! `UpdatedAt`**（读侧派生，不写盘）；创建时间那把键只取自身。**两把键都排同级**——顶层卡片
//! 之间、同一个父目标下的子卡片之间都排，方向跟着箭头走。
//! tab / 搜索 / 独立展示 / 显示名这些规则与目标页模型一一对应；
//! 该对应关系只是历史注解，不再作为对齐基准（ADR-0028）。

use std::collections::{HashMap, HashSet};

use chrono::{DateTime, FixedOffset, TimeZone};

use crate::model::{Goal, GoalStatus, GoalType};

/// 排序依据。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SortBy
{
    UpdatedAt,
    CreatedAt,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SortOrder
{
    Ascending,
    Descending,
}

/// 展示的 tab：全部 或 某个状态。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum GoalsTab
{
    All,
    Status(GoalStatus),
}

/// 一张卡片行（扁平展示，depth 表示层级缩进）。
#[derive(Debug, Clone)]
pub struct GoalRow
{
    pub id: String,
    pub title: String,
    /// 创建时间（epoch 秒；详情窗"创建于"展示用）
    pub created_epoch: i64,
    pub status: GoalStatus,
    pub goal_type: GoalType,
    pub depth: i32,
    pub elapsed_seconds: i32,
    pub elapsed_with_children: i32,
    /// 重名去重后的显示名（目标显示名逻辑；与 title 相同表示无重名）。
    /// 规则见 [`display_titles`]——以前由 C++ 侧借 created_epoch 哨兵自行推导。
    pub display_title: String,
    /// 状态 tab 下父目标不匹配时，独立展示的子目标需显示"隶属于"标签：
    /// 此字段为父目标的显示名；其余行（含全部 tab）为空。
    pub show_parent_ref: bool,
    pub parent_title: String,
    pub parent_id: Option<String>,
    pub has_children: bool,
    pub is_recurring: bool,
    pub recurring_completion_count: i32,
}

/// 全部目标 → id 到显示名的映射（重名计数与显示名计算）：
/// 标题在全部目标（含全局目标）中出现多次时，附加创建时间 "yyyy-MM-dd HH:mm"（本地时区，
/// 与早期实现的 epoch→本地时间一致）。
pub fn display_titles(goals: &[Goal]) -> HashMap<String, String>
{
    fn count<'a>(goals: &'a [Goal], counts: &mut HashMap<&'a str, u32>)
    {
        for goal in goals {
            *counts.entry(goal.title.as_str()).or_insert(0) += 1;
            count(&goal.children, counts);
        }
    }
    fn fill(goals: &[Goal], counts: &HashMap<&str, u32>, out: &mut HashMap<String, String>)
    {
        for goal in goals {
            let duplicated = counts.get(goal.title.as_str()).copied().unwrap_or(0) > 1;
            let display = if duplicated {
                // 与 C++ QDateTime::fromSecsSinceEpoch(epoch) 同口径：epoch → 本地时间
                match chrono::Local.timestamp_opt(goal.created_at.timestamp(), 0) {
                    chrono::LocalResult::Single(time) => {
                        format!("{} ({})", goal.title, time.format("%Y-%m-%d %H:%M"))
                    }
                    _ => goal.title.clone(),
                }
            } else {
                goal.title.clone()
            };
            out.insert(goal.id.clone(), display);
            fill(&goal.children, counts, out);
        }
    }

    let mut counts: HashMap<&str, u32> = HashMap::new();
    count(goals, &mut counts);
    let mut out: HashMap<String, String> = HashMap::new();
    fill(goals, &counts, &mut out);
    out
}

struct Node<'a>
{
    goal: &'a Goal,
    parent_id: Option<&'a str>,
    depth: i32,
}

fn collect_nodes<'a>(goals: &'a [Goal], parent_id: Option<&'a str>, depth: i32, out: &mut Vec<Node<'a>>)
{
    fn walk<'a>(
        goals: &'a [Goal],
        parent_id: Option<&'a str>,
        depth: i32,
        out: &mut Vec<Node<'a>>,
        seen: &mut HashSet<&'a str>,
    )
    {
        for goal in goals {
            // 去重：历史数据中扁平列表与嵌套结构可能共享对象（HashSet 语义）。
            // 重复 id 整棵子树跳过：后一个同 id 节点连它的 children 都不收。
            if !seen.insert(goal.id.as_str()) {
                continue;
            }
            let children = &goal.children;
            out.push(Node { goal, parent_id, depth });
            walk(children, Some(&goal.id), depth + 1, out, seen);
        }
    }

    let mut seen = HashSet::new();
    walk(goals, parent_id, depth, out, &mut seen);
}

/// id → 节点下标。`collect_nodes` 已按 id 去重，所以每条 id 只到**第一次出现**的那个节点；
/// 借用目标 id、不 clone 字符串，搜索沿父链向上找父级时 O(1) 命中。
fn build_node_index<'a>(nodes: &[Node<'a>]) -> HashMap<&'a str, usize>
{
    let mut index = HashMap::with_capacity(nodes.len());
    for (position, node) in nodes.iter().enumerate() {
        index.entry(node.goal.id.as_str()).or_insert(position);
    }
    index
}

fn matches_search(goal: &Goal, search: &str) -> bool
{
    goal.title.to_lowercase().contains(search) || goal.description.to_lowercase().contains(search)
}

fn add_descendants_in_status<'a>(goal: &'a Goal, status: GoalStatus, ids: &mut HashSet<&'a str>)
{
    if goal.status != status {
        return;
    }
    ids.insert(goal.id.as_str());
    for child in &goal.children {
        add_descendants_in_status(child, status, ids);
    }
}

/// 全局目标哨兵：不出现在列表中（按当前设计）。
const GLOBAL_GOAL_ID: &str = crate::GLOBAL_GOAL_ID;

/// 展示骨架里的一行：会显示出来的那个目标，加它嵌在谁下面（`parent_id` 为 None = 顶层卡片）。
/// `children` 是嵌在它下面的行；**顺序不在这里定**，由 [`emit_displayed`] 按排序键决定。
struct Displayed<'a>
{
    goal: &'a Goal,
    parent_id: Option<&'a str>,
    depth: i32,
    show_parent_ref: bool,
    children: Vec<Displayed<'a>>,
}

pub fn query(
    goals: &[Goal],
    tab: GoalsTab,
    search: &str,
    sort_by: SortBy,
    order: SortOrder,
) -> Vec<GoalRow>
{
    let mut nodes = Vec::new();
    collect_nodes(goals, None, 0, &mut nodes);
    // 一次建好 id → 下标，tab / 搜索里不再对每个匹配节点回扫整份 nodes（ADR-0067）。
    let node_index = build_node_index(&nodes);

    let search_lower = search.to_lowercase();
    let display_names = display_titles(goals);

    // ---- 第一趟：建展示骨架（会显示什么、谁嵌在谁下面）----
    // 这一趟只做 tab / 搜索的筛选，**一个顺序决定都不做**。可见集合与顺序无关，所以
    // "先定集合、再算键、再排"不会循环（ADR-0029）。
    let mut tops: Vec<Displayed> = match tab {
        GoalsTab::All => all_tab_tops(&nodes, &node_index, &search_lower),
        GoalsTab::Status(status) => status_tab_tops(&nodes, &node_index, status, &search_lower),
    };

    // ---- 第二趟：算键 ----
    let keys = if sort_by == SortBy::UpdatedAt {
        visible_updated_max(goals, &displayed_ids(&tops))
    } else {
        HashMap::new()
    };

    // ---- 第三趟：排 + 出票 ----
    tops.sort_by(|a, b| compare_displayed(a, b, sort_by, order, &keys));
    let mut rows = Vec::new();
    for top in tops.iter_mut() {
        emit_displayed(top, sort_by, order, &keys, &display_names, &mut rows);
    }
    rows
}

/// 全部 tab 的骨架：顶层目标各成一张卡片；搜索时只保留"含匹配目标的那些顶层祖先"
/// （对应 GetVisibleGoalsAllTab）。
fn all_tab_tops<'a>(
    nodes: &[Node<'a>],
    node_index: &HashMap<&str, usize>,
    search: &str,
) -> Vec<Displayed<'a>>
{
    let mut visible_roots: Option<HashSet<&str>> = None;
    if !search.is_empty() {
        let mut roots = HashSet::new();
        for node in nodes {
            if node.goal.id == GLOBAL_GOAL_ID {
                continue;
            }
            if matches_search(node.goal, search) {
                // 顶层祖先：parent_id 只记直接父级，所以沿父链逐级向上找根
                let mut ancestor = node.parent_id;
                let mut current = node;
                while let Some(pid) = ancestor {
                    match node_index.get(pid) {
                        Some(&position) => {
                            let parent_node = &nodes[position];
                            ancestor = parent_node.parent_id;
                            current = parent_node;
                        }
                        None => break,
                    }
                }
                if current.depth == 0 {
                    roots.insert(current.goal.id.as_str());
                }
            }
        }
        visible_roots = Some(roots);
    }

    let filter = ChildFilter { status: None, search };
    let mut tops = Vec::new();
    for node in nodes {
        if node.depth != 0 || node.goal.id == GLOBAL_GOAL_ID {
            continue;
        }
        if let Some(roots) = &visible_roots {
            if !roots.contains(node.goal.id.as_str()) {
                continue;
            }
        }
        let mut top = Displayed {
            goal: node.goal,
            parent_id: None,
            depth: 0,
            show_parent_ref: false,
            children: Vec::new(),
        };
        build_children(
            node.goal,
            0,
            &filter,
            matches_search_or_empty(node.goal, search),
            &mut top.children,
        );
        tops.push(top);
    }
    tops
}

/// 状态 tab 的骨架（对应 GetVisibleGoalsStatusTab）：父目标不在可见结果里的目标**独立成
/// 顶层卡片**（带"隶属于"），它的同状态子孙嵌在它下面。
fn status_tab_tops<'a>(
    nodes: &[Node<'a>],
    node_index: &HashMap<&str, usize>,
    status: GoalStatus,
    search: &str,
) -> Vec<Displayed<'a>>
{
    let status_nodes: Vec<&Node> = nodes
        .iter()
        .filter(|n| n.goal.status == status && n.goal.id != GLOBAL_GOAL_ID)
        .collect();

    let mut visible_ids: Option<HashSet<&str>> = None;
    if !search.is_empty() {
        let mut ids = HashSet::new();
        for node in &status_nodes {
            if matches_search(node.goal, search) {
                // 向上找同状态祖先
                let mut ancestor: &Node = node;
                while let Some(pid) = ancestor.parent_id {
                    match node_index.get(pid) {
                        Some(&position) if nodes[position].goal.status == status => {
                            ancestor = &nodes[position];
                        }
                        _ => break,
                    }
                }
                add_descendants_in_status(ancestor.goal, status, &mut ids);
            }
        }
        visible_ids = Some(ids);
    }

    let matching: Vec<&Node> = match &visible_ids {
        Some(ids) => status_nodes
            .iter()
            .copied()
            .filter(|n| ids.contains(n.goal.id.as_str()))
            .collect(),
        None => status_nodes,
    };
    let matching_ids: HashSet<&str> = matching.iter().map(|n| n.goal.id.as_str()).collect();

    let filter = ChildFilter { status: Some(status), search };
    let mut tops = Vec::new();
    for node in &matching {
        // 父目标也在可见结果里 —— 它会嵌在父卡片下面，不单独出票
        if node.parent_id.is_some_and(|pid| matching_ids.contains(pid)) {
            continue;
        }
        // 独立展示的卡片一律作为顶层显示（depth 0），子孙深度相对它起算
        let mut top = Displayed {
            goal: node.goal,
            parent_id: node.parent_id,
            depth: 0,
            show_parent_ref: node.parent_id.is_some(),
            children: Vec::new(),
        };
        build_children(
            node.goal,
            0,
            &filter,
            matches_search_or_empty(node.goal, search),
            &mut top.children,
        );
        tops.push(top);
    }
    tops
}

/// 搜索为空 = 父目标"匹配"（原先内联在 `emit_children` 里的那条判定）。
fn matches_search_or_empty(goal: &Goal, search: &str) -> bool
{
    search.is_empty() || matches_search(goal, search)
}

/// 子目标过滤条件：
struct ChildFilter<'a>
{
    /// 状态 tab 下只显示该状态的子目标；全部 tab 为 None。
    status: Option<GoalStatus>,
    search: &'a str,
}

/// 子树中是否存在匹配搜索的目标（用于把匹配链上的祖先一并显示）。
fn subtree_matches(goal: &Goal, search: &str) -> bool
{
    if matches_search(goal, search) {
        return true;
    }
    goal.children.iter().any(|child| subtree_matches(child, search))
}

/// 排序键：更新时间那把键是**读侧派生**的（可见子树里最大的 `UpdatedAt`，ADR-0029）；
/// 创建时间那把键就是自身创建时间。
fn sort_key(
    node: &Displayed,
    sort_by: SortBy,
    keys: &HashMap<&str, DateTime<FixedOffset>>,
) -> DateTime<FixedOffset>
{
    match sort_by {
        SortBy::UpdatedAt => keys
            .get(node.goal.id.as_str())
            .copied()
            .unwrap_or(node.goal.updated_at),
        SortBy::CreatedAt => node.goal.created_at,
    }
}

fn compare_displayed(
    a: &Displayed,
    b: &Displayed,
    sort_by: SortBy,
    order: SortOrder,
    keys: &HashMap<&str, DateTime<FixedOffset>>,
) -> std::cmp::Ordering
{
    let cmp = sort_key(a, sort_by, keys).cmp(&sort_key(b, sort_by, keys));
    if order == SortOrder::Descending {
        cmp.reverse()
    } else {
        cmp
    }
}

/// 出票：**两把键都排同级，方向也跟着箭头走**——顶层卡片之间、同一个父目标下的子卡片之间
/// 都排。创建时间此前刻意不排兄弟（"保持存储顺序"），那条不对称已取消（ADR-0029 修订二）：
/// 它让"创建时间 · 降序"下顶层是新→旧、子目标却是老→新，方向相反，看着像 bug。
/// 稳定排序，所以平局保持 DFS / 存储顺序。
fn emit_displayed(
    node: &mut Displayed,
    sort_by: SortBy,
    order: SortOrder,
    keys: &HashMap<&str, DateTime<FixedOffset>>,
    display_names: &HashMap<String, String>,
    rows: &mut Vec<GoalRow>,
)
{
    node.children
        .sort_by(|a, b| compare_displayed(a, b, sort_by, order, keys));
    rows.push(row_of(node, display_names));
    for child in node.children.iter_mut() {
        emit_displayed(child, sort_by, order, keys, display_names, rows);
    }
}

/// 递归建子孙（筛选口径与 ADR-0029 之前**逐字一致**，递归过滤）：
/// 状态过滤始终生效；父自身不匹配搜索时只显示匹配搜索的子目标及其"匹配链"祖先
/// （父匹配时显示全部子目标）。
fn build_children<'a>(
    parent: &'a Goal,
    parent_depth: i32,
    filter: &ChildFilter,
    parent_matches: bool,
    out: &mut Vec<Displayed<'a>>,
)
{
    for child in &parent.children {
        if let Some(status) = filter.status {
            if child.status != status {
                continue;
            }
        }
        let child_matches = filter.search.is_empty() || matches_search(child, filter.search);
        if !parent_matches && !child_matches && !subtree_matches(child, filter.search) {
            continue;
        }
        let mut node = Displayed {
            goal: child,
            parent_id: Some(parent.id.as_str()),
            depth: parent_depth + 1,
            show_parent_ref: false,
            children: Vec::new(),
        };
        // 子目标自身匹配时其子孙不再按搜索过滤
        build_children(child, parent_depth + 1, filter, child_matches, &mut node.children);
        out.push(node);
    }
}

/// 骨架里全部**会显示出来**的目标 id（可见集合）。
fn displayed_ids<'a>(tops: &[Displayed<'a>]) -> HashSet<&'a str>
{
    fn walk<'a>(node: &Displayed<'a>, out: &mut HashSet<&'a str>)
    {
        out.insert(node.goal.id.as_str());
        for child in &node.children {
            walk(child, out);
        }
    }
    let mut out = HashSet::new();
    for top in tops {
        walk(top, &mut out);
    }
    out
}

/// 每个目标"自己 + 全部**会显示出来**的子孙"里最大的 `UpdatedAt`。
///
/// 不可见的中间层**照样穿过去**，但不把它们的 `UpdatedAt` 算进来：排序只对看得见的东西负责。
/// 而"子孙显示在别处"（状态 tab 里的独立卡片）**不等于**它不算这个目标的后代——否则又是
/// "子目标更新、顶层目标不动"那个反馈。
fn visible_updated_max<'a>(
    goals: &'a [Goal],
    visible: &HashSet<&str>,
) -> HashMap<&'a str, DateTime<FixedOffset>>
{
    fn walk<'a>(
        goal: &'a Goal,
        visible: &HashSet<&str>,
        out: &mut HashMap<&'a str, DateTime<FixedOffset>>,
    ) -> Option<DateTime<FixedOffset>>
    {
        let mut best = if visible.contains(goal.id.as_str()) {
            Some(goal.updated_at)
        } else {
            None
        };
        for child in &goal.children {
            if let Some(child_best) = walk(child, visible, out) {
                best = Some(match best {
                    Some(current) => current.max(child_best),
                    None => child_best,
                });
            }
        }
        if let Some(value) = best {
            out.insert(goal.id.as_str(), value);
        }
        best
    }

    let mut out = HashMap::new();
    for goal in goals {
        walk(goal, visible, &mut out);
    }
    out
}

/// 一行骨架 → 一张卡片行。
fn row_of(node: &Displayed, display_names: &HashMap<String, String>) -> GoalRow
{
    GoalRow {
        id: node.goal.id.clone(),
        title: node.goal.title.clone(),
        created_epoch: node.goal.created_at.timestamp(),
        status: node.goal.status,
        goal_type: node.goal.goal_type,
        depth: node.depth,
        elapsed_seconds: node.goal.total_elapsed_seconds,
        elapsed_with_children: node.goal.total_duration_including_children(),
        display_title: display_names
            .get(&node.goal.id)
            .cloned()
            .unwrap_or_else(|| node.goal.title.clone()),
        show_parent_ref: node.show_parent_ref,
        parent_title: if node.show_parent_ref {
            node.parent_id
                .and_then(|pid| display_names.get(pid).cloned())
                .unwrap_or_default()
        } else {
            String::new()
        },
        parent_id: node.parent_id.map(str::to_string),
        has_children: !node.goal.children.is_empty(),
        is_recurring: node.goal.goal_type == GoalType::Recurring,
        recurring_completion_count: node.goal.recurring_completion_count,
    }
}

#[cfg(test)]
mod tests
{
    use super::*;
    use chrono::TimeZone;

    fn ts(secs: i64) -> chrono::DateTime<chrono::FixedOffset>
    {
        chrono::FixedOffset::east_opt(8 * 3600)
            .unwrap()
            .with_ymd_and_hms(2026, 5, 28, 12, 0, 0)
            .unwrap()
            + chrono::Duration::seconds(secs)
    }

    fn goal(id: &str, title: &str, status: GoalStatus, updated: i64) -> Goal
    {
        let mut g = Goal::default();
        g.id = id.to_string();
        g.title = title.to_string();
        g.status = status;
        g.updated_at = ts(updated);
        g.created_at = ts(0);
        g
    }

    #[test]
    fn all_tab_shows_roots_sorted()
    {
        let goals = vec![
            goal("a", "A", GoalStatus::Active, 100),
            goal("b", "B", GoalStatus::Completed, 200),
            {
                let child = goal("c", "C", GoalStatus::Active, 300);
                let mut root_b = goal("b2", "B2", GoalStatus::Active, 400);
                root_b.children.push(child);
                root_b
            },
        ];
        let rows = query(&goals, GoalsTab::All, "", SortBy::UpdatedAt, SortOrder::Descending);
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        // b2(400) → b(200) → c 是 b2 的子目标 → a(100)；c 在 b2 之后按插入序
        assert_eq!(ids, vec!["b2", "c", "b", "a"]);
    }

    #[test]
    fn status_tab_shows_independent_children_with_parent_ref()
    {
        // 父目标 Completed，子目标 Active：进行中 tab 只显示子目标（带"隶属于"）
        let mut root = goal("root", "根", GoalStatus::Completed, 100);
        root.children.push(goal("leaf", "叶", GoalStatus::Active, 200));
        let rows = query(
            &[root],
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].id, "leaf");
        assert!(rows[0].show_parent_ref);
        assert_eq!(rows[0].parent_id.as_deref(), Some("root"));
    }

    #[test]
    fn status_tab_groups_matching_family()
    {
        // 父子都 Active：子目标嵌在父卡片下（depth=1）
        let mut root = goal("root", "根", GoalStatus::Active, 100);
        root.children.push(goal("leaf", "叶", GoalStatus::Active, 200));
        let rows = query(
            &[root],
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        assert_eq!(rows.len(), 2);
        assert_eq!(rows[0].id, "root");
        assert_eq!(rows[1].id, "leaf");
        assert_eq!(rows[1].depth, 1);
        assert!(!rows[1].show_parent_ref);
    }

    #[test]
    fn search_matches_ancestors()
    {
        let mut root = goal("root", "编程", GoalStatus::Active, 100);
        root.children.push(goal("leaf", "Rust 学习", GoalStatus::Active, 200));
        // 搜索"rust"应显示其顶层祖先"编程"
        let rows = query(&[root], GoalsTab::All, "rust", SortBy::UpdatedAt, SortOrder::Descending);
        assert_eq!(rows.len(), 2); // 祖先 + 匹配目标
        assert_eq!(rows[0].title, "编程");
    }

    #[test]
    fn search_filters_children_when_parent_does_not_match()
    {
        let mut root = goal("root", "编程", GoalStatus::Active, 100);
        let mut mid = goal("mid", "前端开发", GoalStatus::Active, 200);
        mid.children.push(goal("deep", "Rust 学习", GoalStatus::Active, 300));
        mid.children.push(goal("deep2", "设计模式", GoalStatus::Active, 400));
        root.children.push(mid);

        let rows = query(std::slice::from_ref(&root), GoalsTab::All, "rust", SortBy::UpdatedAt, SortOrder::Descending);
        // 只显示匹配链：编程 > 前端开发 > Rust 学习（设计模式被过滤）
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["root", "mid", "deep"]);
        let _ = &root; // root 仅用于构造
    }

    #[test]
    fn status_tab_filters_independent_subtree_by_status()
    {
        // root(Failed) > mid(Active) > deep(Active)：进行中 tab 显示 mid 与 deep，不含 root
        let mut root = goal("root", "根", GoalStatus::Failed, 100);
        let mut mid = goal("mid", "中", GoalStatus::Active, 200);
        mid.children.push(goal("deep", "深", GoalStatus::Active, 300));
        mid.children.push(goal("deep-done", "已完成子", GoalStatus::Completed, 400));
        root.children.push(mid);

        let rows = query(
            std::slice::from_ref(&root),
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        // mid 独立展示（带"隶属于"），deep 嵌在 mid 下；已完成子不出现，且无重复行
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["mid", "deep"]);
        assert!(rows[0].show_parent_ref);
        assert_eq!(rows[0].parent_id.as_deref(), Some("root"));
        assert_eq!(rows[1].depth, 1);
        assert!(!rows[1].show_parent_ref);
    }

    #[test]
    fn global_goal_excluded()
    {
        let goals = vec![
            goal("global-goal", "全局目标", GoalStatus::Active, 999),
            goal("a", "A", GoalStatus::Active, 100),
        ];
        let rows = query(&goals, GoalsTab::All, "", SortBy::UpdatedAt, SortOrder::Descending);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].id, "a");
    }

    #[test]
    fn display_titles_dedup_duplicates_only()
    {
        let mut root = goal("r", "阅读", GoalStatus::Active, 100);
        root.children.push(goal("c", "阅读", GoalStatus::Active, 200));
        let goals = vec![root, goal("u", "唯一", GoalStatus::Active, 300)];

        let names = display_titles(&goals);
        assert_eq!(names["u"], "唯一", "不重名保持原标题");
        assert!(names["r"].starts_with("阅读 ("), "重名附加创建时间: {}", names["r"]);
        assert!(names["c"].starts_with("阅读 ("));

        // 查询行直接携带 display_title，C++ 侧不再自行推导
        let rows = query(&goals, GoalsTab::All, "", SortBy::UpdatedAt, SortOrder::Descending);
        for row in &rows {
            assert_eq!(row.display_title, names[&row.id], "row {}", row.id);
        }
    }

    #[test]
    fn status_tab_parent_title_uses_display_name()
    {
        // 父目标 Completed：进行中 tab 只显示子目标（show_parent_ref），
        // "隶属于"标签应使用父目标的显示名（重名时带创建时间）
        let mut parent = goal("p", "阅读", GoalStatus::Completed, 100);
        parent.children.push(goal("leaf", "阅读", GoalStatus::Active, 200));
        let goals = vec![parent, goal("p2", "阅读", GoalStatus::Active, 300)];

        let rows = query(
            &goals,
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        let leaf = rows.iter().find(|r| r.id == "leaf").expect("leaf row");
        assert!(leaf.show_parent_ref);
        assert!(leaf.parent_title.starts_with("阅读 ("), "parent_title: {}", leaf.parent_title);
    }

    /// 排序键的第一条：顶层卡片按**子树里最新的**更新时间排（ADR-0029）。这条钉住的正是用户
    /// 反馈的现象——给子目标新增一条时间线记录，顶层目标就该排到最前面。
    #[test]
    fn top_level_sorts_by_latest_updated_in_subtree()
    {
        let mut ent = goal("ent", "娱乐", GoalStatus::Active, 100);
        ent.children.push(goal("live", "看直播", GoalStatus::Active, 500));
        let goals = vec![ent, goal("work", "工作", GoalStatus::Active, 300)];

        let rows = query(&goals, GoalsTab::All, "", SortBy::UpdatedAt, SortOrder::Descending);
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        // 娱乐自己(100) 排在工作(300) 前面，因为它的子目标刚更新过(500)
        assert_eq!(ids, vec!["ent", "live", "work"]);
    }

    /// 兄弟之间也按同一个键排（各自子树的最大值），不只是顶层。
    #[test]
    fn siblings_sort_by_their_own_visible_subtree()
    {
        let mut root = goal("root", "根", GoalStatus::Active, 100);
        let mut first = goal("a", "甲", GoalStatus::Active, 200);
        first.children.push(goal("a1", "甲一", GoalStatus::Active, 900)); // 甲自己旧、孙辈最新
        root.children.push(first);
        root.children.push(goal("b", "乙", GoalStatus::Active, 300));

        let rows = query(&[root], GoalsTab::All, "", SortBy::UpdatedAt, SortOrder::Descending);
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["root", "a", "a1", "b"]);
    }

    /// 被 tab 滤掉的子孙**不计入**祖先的键：卡片不该因为一个看不见的子目标跳到前面去。
    #[test]
    fn filtered_descendants_do_not_lift_their_ancestor()
    {
        let mut old = goal("old", "老目标", GoalStatus::Active, 100);
        old.children.push(goal("done", "已完成的子", GoalStatus::Completed, 900));
        let goals = vec![old, goal("fresh", "新目标", GoalStatus::Active, 500)];

        let rows = query(
            &goals,
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        // "已完成的子"在"进行中" tab 里根本不显示，所以 老目标 的键还是它自己(100)
        assert_eq!(ids, vec!["fresh", "old"]);
    }

    /// 但不可见的**中间层**不等于它的孩子也不可见：孩子在状态 tab 里独立成卡片，它仍然是
    /// 顶层卡片的后代，要算进去——否则又是"子目标更新、顶层目标不动"那个反馈。
    #[test]
    fn visible_descendant_through_invisible_middle_counts()
    {
        let mut top = goal("top", "娱乐", GoalStatus::Active, 100);
        let mut mid = goal("mid", "看直播", GoalStatus::Completed, 150);
        mid.children.push(goal("deep", "直播复盘", GoalStatus::Active, 900));
        top.children.push(mid);
        let goals = vec![top, goal("other", "别的", GoalStatus::Active, 500)];

        let rows = query(
            &goals,
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["top", "deep", "other"]);
        // "直播复盘"独立成卡片，带"隶属于 看直播"
        let deep = rows.iter().find(|r| r.id == "deep").expect("deep row");
        assert!(deep.show_parent_ref);
        assert_eq!(deep.parent_id.as_deref(), Some("mid"));
    }

    /// 状态 tab 里"父目标已完成、子目标还在进行中"长什么样——**现状的答案**是：一张卡片只出现在
    /// "自己状态"那个 tab 里，跨状态的父子被**拆到两个 tab** 显示：
    ///
    /// - 「进行中」tab：子目标**独立成卡片**（带"隶属于"），父目标不出现；
    /// - 「完成」tab：只有父目标，**子目标不跟着父目标进来**。
    ///
    /// 这条是 characterization 测试：它钉住的正是"子目标要不要跟着父目标走"这个口径。真要改，
    /// 先改这条测试——别让它静默漂移。
    #[test]
    fn cross_status_family_shows_in_each_own_tab_only()
    {
        let mut root = goal("root", "根", GoalStatus::Completed, 100);
        root.children.push(goal("leaf", "叶", GoalStatus::Active, 200));

        let active = query(
            std::slice::from_ref(&root),
            GoalsTab::Status(GoalStatus::Active),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        let active_ids: Vec<&str> = active.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(active_ids, vec!["leaf"]);
        assert!(active[0].show_parent_ref, "子目标独立成卡片并标注隶属");

        let done = query(
            &[root],
            GoalsTab::Status(GoalStatus::Completed),
            "",
            SortBy::UpdatedAt,
            SortOrder::Descending,
        );
        let done_ids: Vec<&str> = done.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(done_ids, vec!["root"], "完成 tab 里只有父目标，未完成的子目标不跟着进来");
    }

    /// 创建时间那把键**也排同级**：兄弟按各自创建时间排，方向跟箭头走。
    /// 存储顺序刻意与创建时间顺序**相反**，用来钉住"不是按存储顺序出来的"（ADR-0029 修订二）。
    #[test]
    fn created_at_key_sorts_siblings_newest_first_when_descending()
    {
        let mut root = goal("root", "根", GoalStatus::Active, 100);
        root.created_at = ts(10);
        let mut second = goal("second", "后建的", GoalStatus::Active, 100);
        second.created_at = ts(20);
        let mut first = goal("first", "先建的", GoalStatus::Active, 100);
        first.created_at = ts(30);
        root.children.push(second); // 存储顺序 = 添加顺序：[second, first]
        root.children.push(first);
        let mut later = goal("later", "更晚建的顶层", GoalStatus::Active, 100);
        later.created_at = ts(40);

        let rows = query(&[root, later], GoalsTab::All, "", SortBy::CreatedAt, SortOrder::Descending);
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        // 顶层新→旧；子目标同样新→旧（不再"保持存储顺序"）
        assert_eq!(ids, vec!["later", "root", "first", "second"]);
    }

    /// 方向箭头同样管到子目标这一层：升序时兄弟是**老→新**。
    /// 存储顺序同样刻意与期望顺序相反（[first, second] → 期望 [second, first]），
    /// 否则这条会在"兄弟压根没排"的变异下**照样绿**——那是空测试。
    #[test]
    fn created_at_key_applies_the_arrow_to_siblings()
    {
        let mut root = goal("root", "根", GoalStatus::Active, 100);
        root.created_at = ts(10);
        let mut first = goal("first", "先建的", GoalStatus::Active, 100);
        first.created_at = ts(30);
        let mut second = goal("second", "后建的", GoalStatus::Active, 100);
        second.created_at = ts(20);
        root.children.push(first); // 存储顺序 = 添加顺序：[first, second]
        root.children.push(second);
        let mut later = goal("later", "更晚建的顶层", GoalStatus::Active, 100);
        later.created_at = ts(40);

        let rows = query(&[root, later], GoalsTab::All, "", SortBy::CreatedAt, SortOrder::Ascending);
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["root", "second", "first", "later"]);
    }

    /// 重复 id 只保留**先遇到的那个节点及其整棵子树**：后一个同 id 节点连它的子目标一起跳过。
    /// 去重从 `Vec::iter().any` 换成 `HashSet<&str>` 之后，这条语义不能变成"只跳过重复的根"。
    #[test]
    fn duplicate_id_keeps_first_node_and_its_subtree_only()
    {
        let mut first = goal("dup", "第一个", GoalStatus::Active, 100);
        first.children.push(goal("first-child", "第一个的子", GoalStatus::Active, 100));
        let mut second = goal("dup", "第二个", GoalStatus::Completed, 200);
        second.children.push(goal("second-child", "第二个的子", GoalStatus::Completed, 200));

        let rows = query(
            &[first, second],
            GoalsTab::All,
            "",
            SortBy::CreatedAt,
            SortOrder::Ascending,
        );
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["dup", "first-child"]);
        assert_eq!(rows[0].title, "第一个", "重复 id 保留先遇到的节点");
        assert!(!rows.iter().any(|r| r.id == "second-child"), "后一个节点的子树整棵跳过");
    }

    /// 搜索向上找顶层祖先时要走完整条父链（deep → leaf → mid → root），
    /// 不能只认直接父级。命中目标在最深处，前面三层都只是"匹配链"祖先。
    #[test]
    fn search_walks_the_whole_parent_chain_to_the_root()
    {
        let mut root = goal("root", "编程", GoalStatus::Active, 100);
        let mut mid = goal("mid", "前端开发", GoalStatus::Active, 200);
        let mut leaf = goal("leaf", "浏览器", GoalStatus::Active, 300);
        leaf.children.push(goal("note", "Rust 笔记", GoalStatus::Active, 400));
        mid.children.push(leaf);
        root.children.push(mid);

        let rows = query(
            &[root],
            GoalsTab::All,
            "笔记",
            SortBy::CreatedAt,
            SortOrder::Ascending,
        );
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["root", "mid", "leaf", "note"]);
    }

    /// 状态 tab 的搜索同样沿父链找**最近的同状态祖先**（中间夹着别的状态就停），
    /// 再把该祖宗的同状态子孙整组抬出来。
    #[test]
    fn status_tab_search_walks_parent_chain_until_status_changes()
    {
        let mut root = goal("root", "根", GoalStatus::Completed, 100);
        let mut mid = goal("mid", "中", GoalStatus::Active, 200);
        let mut leaf = goal("leaf", "叶", GoalStatus::Active, 300);
        leaf.children.push(goal("note", "Rust 笔记", GoalStatus::Active, 400));
        mid.children.push(leaf);
        root.children.push(mid);

        let rows = query(
            &[root],
            GoalsTab::Status(GoalStatus::Active),
            "笔记",
            SortBy::CreatedAt,
            SortOrder::Ascending,
        );
        let ids: Vec<&str> = rows.iter().map(|r| r.id.as_str()).collect();
        assert_eq!(ids, vec!["mid", "leaf", "note"]);
        assert!(rows[0].show_parent_ref, "最近同状态祖先之上是已完成目标，mid 独立成卡片");
        assert_eq!(rows[0].parent_id.as_deref(), Some("root"));
    }
}
