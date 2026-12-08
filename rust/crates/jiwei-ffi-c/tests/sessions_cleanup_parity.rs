//! 孤儿会话清理的两个入口必须给出同一个结论：
//! - `jiwei_sessions_cleanup_orphaned_in`：用已经打开的目标句柄（启动写会话走这条）；
//! - `jiwei_sessions_cleanup_orphaned`：按路径自己加载 goals.json（对照/外部消费方）。
//!
//! 判据（id **或**标题任一命中现存目标就保留）与"只在真删掉东西时落盘"都由核心的
//! `sessions::cleanup_orphaned_sessions` 保证；这条测试钉住两条 FFI 入口没有把口径分叉。

use std::ffi::{CStr, CString};
use std::path::{Path, PathBuf};

use jiwei_ffi_c::{
    jiwei_goals_add_child, jiwei_goals_add_root, jiwei_goals_free, jiwei_goals_load,
    jiwei_sessions_cleanup_orphaned, jiwei_sessions_cleanup_orphaned_in, jiwei_string_free,
};

fn c_path(path: &Path) -> CString
{
    CString::new(path.to_string_lossy().as_bytes()).expect("路径不含 NUL")
}

fn take_string(ptr: *mut std::ffi::c_char) -> String
{
    assert!(!ptr.is_null(), "FFI 返回了 NULL");
    // SAFETY: 指针由 FFI 的 String -> CString::into_raw 产生
    let text = unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned();
    jiwei_string_free(ptr);
    text
}

fn sessions_json(root_id: &str, child_id: &str) -> String
{
    format!(
        r#"[
  {{"Id":"hit-id","StartTime":"2026-10-23T10:00:00+08:00","EndTime":"2026-10-23T10:25:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":"{root_id}","GoalTitle":null}},
  {{"Id":"hit-child-id","StartTime":"2026-10-23T10:01:00+08:00","EndTime":"2026-10-23T10:26:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":"{child_id}","GoalTitle":null}},
  {{"Id":"hit-title","StartTime":"2026-10-23T10:02:00+08:00","EndTime":"2026-10-23T10:27:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":null,"GoalTitle":"存活"}},
  {{"Id":"orphan-id","StartTime":"2026-10-23T10:03:00+08:00","EndTime":"2026-10-23T10:28:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":"已经删掉的目标","GoalTitle":null}},
  {{"Id":"orphan-title","StartTime":"2026-10-23T10:04:00+08:00","EndTime":"2026-10-23T10:29:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":null,"GoalTitle":"已经删掉的目标"}},
  {{"Id":"norefs","StartTime":"2026-10-23T10:05:00+08:00","EndTime":"2026-10-23T10:30:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":null,"GoalTitle":null}}
]"#
    )
}

fn unique_dir(tag: &str) -> PathBuf
{
    let dir = std::env::temp_dir().join(format!(
        "jiwei-cleanup-parity-{tag}-{}",
        std::process::id()
    ));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    dir
}

#[test]
fn handle_entry_and_path_entry_reach_the_same_conclusion()
{
    let dir = unique_dir("both");
    let goals_path = dir.join("goals.json");
    let goals_c = c_path(&goals_path);

    // 目标树经句柄建出来：根 + 子目标（会话清理按 id 与标题双键匹配整棵子树）。
    let handle = jiwei_goals_load(goals_c.as_ptr());
    assert!(!handle.is_null(), "加载空目标集合应得到句柄");
    let root_title = CString::new("存活").unwrap();
    let root_id = take_string(jiwei_goals_add_root(
        handle,
        root_title.as_ptr(),
        std::ptr::null(),
        1,
    ));
    let child_title = CString::new("存活子").unwrap();
    let root_id_c = CString::new(root_id.as_str()).unwrap();
    let child_id = take_string(jiwei_goals_add_child(
        handle,
        root_id_c.as_ptr(),
        child_title.as_ptr(),
        std::ptr::null(),
        1,
    ));

    let sessions = sessions_json(&root_id, &child_id);
    let sessions_a = dir.join("sessions-a.json");
    let sessions_b = dir.join("sessions-b.json");
    std::fs::write(&sessions_a, &sessions).unwrap();
    std::fs::write(&sessions_b, &sessions).unwrap();
    let sessions_a_c = c_path(&sessions_a);
    let sessions_b_c = c_path(&sessions_b);

    // 句柄入口：直接用写会话已经开着的那棵树。
    let removed_in = jiwei_sessions_cleanup_orphaned_in(handle, sessions_a_c.as_ptr());
    // 路径入口：自己重新加载 goals.json。
    let removed_path = jiwei_sessions_cleanup_orphaned(sessions_b_c.as_ptr(), goals_c.as_ptr());

    assert_eq!(removed_in, 2, "id 孤儿 + 标题孤儿各删一条");
    assert_eq!(removed_path, removed_in, "两条入口的删除条数必须一致");

    let after_a = std::fs::read_to_string(&sessions_a).unwrap();
    let after_b = std::fs::read_to_string(&sessions_b).unwrap();
    assert_eq!(after_a, after_b, "两条入口写回的 sessions.json 必须逐字一致");
    assert_eq!(after_a.matches("\"Id\"").count(), 4, "四条有引用的会话保留");

    for id in ["hit-id", "hit-child-id", "hit-title", "norefs"] {
        assert!(after_a.contains(&format!("\"{id}\"")), "{id} 应保留");
    }
    for id in ["orphan-id", "orphan-title"] {
        assert!(!after_a.contains(&format!("\"{id}\"")), "{id} 应删除");
    }

    jiwei_goals_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn handle_entry_does_not_write_when_nothing_is_orphaned()
{
    // 现状口径：没有孤儿时一个字节都不写（文件 mtime/内容都不该被保存动作碰）。
    let dir = unique_dir("noop");
    let goals_path = dir.join("goals.json");
    let goals_c = c_path(&goals_path);
    let handle = jiwei_goals_load(goals_c.as_ptr());
    assert!(!handle.is_null());
    let root_title = CString::new("存活").unwrap();
    let root_id = take_string(jiwei_goals_add_root(
        handle,
        root_title.as_ptr(),
        std::ptr::null(),
        1,
    ));

    let sessions_path = dir.join("sessions.json");
    let sessions = format!(
        r#"[{{"Id":"keep","StartTime":"2026-10-23T10:00:00+08:00","EndTime":"2026-10-23T10:25:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":"{root_id}","GoalTitle":null}}]"#
    );
    std::fs::write(&sessions_path, &sessions).unwrap();
    let before = std::fs::metadata(&sessions_path).unwrap().modified().unwrap();
    let sessions_c = c_path(&sessions_path);

    assert_eq!(
        jiwei_sessions_cleanup_orphaned_in(handle, sessions_c.as_ptr()),
        0
    );

    let after = std::fs::metadata(&sessions_path).unwrap().modified().unwrap();
    assert_eq!(before, after, "没有孤儿时不应重写 sessions.json");
    assert_eq!(std::fs::read_to_string(&sessions_path).unwrap(), sessions);

    jiwei_goals_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}
