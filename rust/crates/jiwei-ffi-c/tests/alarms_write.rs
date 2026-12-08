//! 闹钟写事务的 FFI 接缝（票 03）：页 / 闹钟增删改、每次重读最新、删选中页选相邻页。
//!
//! 这些调用同时充当"每个导出都有真实调用方"那条门禁的调用点。

use std::ffi::{CStr, CString};
use std::path::{Path, PathBuf};

use jiwei_ffi_c::{
    jiwei_alarms_add_alarm, jiwei_alarms_add_page, jiwei_alarms_alarms_batch,
    jiwei_alarms_delete_alarm, jiwei_alarms_delete_page, jiwei_alarms_free,
    jiwei_alarms_load, jiwei_alarms_mark_fired_many, jiwei_alarms_pages_batch,
    jiwei_alarms_rename_page, jiwei_alarms_selected_page, jiwei_alarms_set_alarm_enabled,
    jiwei_alarms_set_page_enabled, jiwei_alarms_set_selected_page, jiwei_alarms_snapshot_json,
    jiwei_alarms_update_alarm, jiwei_string_free,
};

fn unique_dir(tag: &str) -> PathBuf
{
    let dir = std::env::temp_dir().join(format!(
        "jiwei-ffi-alarms-write-{tag}-{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.as_nanos())
    ));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).expect("临时目录");
    dir
}

fn c_path(path: &Path) -> CString
{
    CString::new(path.to_string_lossy().as_bytes()).expect("路径不含 NUL")
}

fn c_text(text: &str) -> CString
{
    CString::new(text).expect("文本不含 NUL")
}

fn take_string(ptr: *mut std::ffi::c_char) -> String
{
    assert!(!ptr.is_null(), "FFI 返回了 NULL");
    // SAFETY: 指针由 FFI 的 String -> CString::into_raw 产生
    let text = unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned();
    jiwei_string_free(ptr);
    text
}

fn last_error() -> String
{
    // SAFETY: 线程本地的核心错误，下一个 FFI 调用前有效。
    unsafe { CStr::from_ptr(jiwei_ffi_c::jiwei_last_error()) }
        .to_string_lossy()
        .into_owned()
}

fn page_ids(handle: *mut jiwei_ffi_c::AlarmsHandle) -> Vec<String>
{
    let total = jiwei_alarms_pages_batch(handle, std::ptr::null_mut(), 0);
    if total <= 0 {
        return Vec::new();
    }
    let mut rows = vec![std::ptr::null(); total as usize];
    assert_eq!(jiwei_alarms_pages_batch(handle, rows.as_mut_ptr(), total), total);
    rows.into_iter()
        .map(|row| {
            // SAFETY: 行指针与字符串借用句柄，句柄仍存活
            let row = unsafe { &*row };
            unsafe { CStr::from_ptr(row.id) }.to_string_lossy().into_owned()
        })
        .collect()
}

fn alarm_ids(handle: *mut jiwei_ffi_c::AlarmsHandle, page_id: &str) -> Vec<String>
{
    let page = c_text(page_id);
    let total = jiwei_alarms_alarms_batch(handle, page.as_ptr(), std::ptr::null_mut(), 0);
    if total <= 0 {
        return Vec::new();
    }
    let mut rows = vec![std::ptr::null(); total as usize];
    assert_eq!(
        jiwei_alarms_alarms_batch(handle, page.as_ptr(), rows.as_mut_ptr(), total),
        total
    );
    rows.into_iter()
        .map(|row| {
            // SAFETY: 行指针与字符串借用句柄，句柄仍存活
            let row = unsafe { &*row };
            unsafe { CStr::from_ptr(row.id) }.to_string_lossy().into_owned()
        })
        .collect()
}

#[test]
fn page_and_alarm_edits_round_trip_through_the_file()
{
    let dir = unique_dir("round-trip");
    let path = dir.join("alarms.json");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    assert!(!handle.is_null());

    let first_page = take_string(jiwei_alarms_selected_page(handle));
    assert_eq!(page_ids(handle).len(), 1);

    let leisure = c_text("休闲");
    let leisure_id = take_string(jiwei_alarms_add_page(handle, leisure.as_ptr()));
    assert_eq!(leisure_id.len(), 36);
    assert_eq!(take_string(jiwei_alarms_selected_page(handle)), leisure_id);
    assert_eq!(page_ids(handle), vec![first_page.clone(), leisure_id.clone()]);

    let renamed = c_text("工作");
    assert_eq!(jiwei_alarms_rename_page(handle, c_text(&leisure_id).as_ptr(), renamed.as_ptr()), 1);
    assert_eq!(jiwei_alarms_set_page_enabled(handle, c_text(&leisure_id).as_ptr(), 0), 1);

    let time = c_text("07:05");
    let label = c_text("起床");
    let sound = c_text("音效二");
    let alarm_id = take_string(jiwei_alarms_add_alarm(
        handle,
        c_text(&leisure_id).as_ptr(),
        time.as_ptr(),
        label.as_ptr(),
        sound.as_ptr(),
        1,
    ));
    assert_eq!(alarm_id.len(), 36);
    assert_eq!(alarm_ids(handle, &leisure_id), vec![alarm_id.clone()]);

    let new_time = c_text("08:30");
    let new_label = c_text("开会");
    let new_sound = c_text("音效三");
    assert_eq!(
        jiwei_alarms_update_alarm(
            handle,
            c_text(&alarm_id).as_ptr(),
            new_time.as_ptr(),
            new_label.as_ptr(),
            new_sound.as_ptr(),
            1,
        ),
        1
    );
    assert_eq!(jiwei_alarms_set_alarm_enabled(handle, c_text(&alarm_id).as_ptr(), 0), 1);

    // 每次写后从磁盘重读：新句柄看到的是同一份编辑结果。
    jiwei_alarms_free(handle);
    let reloaded = jiwei_alarms_load(c_path(&path).as_ptr());
    let snapshot = take_string(jiwei_alarms_snapshot_json(reloaded));
    assert!(snapshot.contains("\"Name\": \"工作\""));
    assert!(snapshot.contains("\"Time\": \"08:30\""));
    assert!(snapshot.contains("\"Label\": \"开会\""));
    assert!(snapshot.contains("\"Sound\": \"音效三\""));
    assert!(snapshot.contains("\"Enabled\": false"));
    assert_eq!(take_string(jiwei_alarms_selected_page(reloaded)), leisure_id);

    // 选中页 / 删闹钟 / 删页也落盘。
    assert_eq!(
        jiwei_alarms_set_selected_page(reloaded, c_text(&first_page).as_ptr()),
        1
    );
    assert_eq!(take_string(jiwei_alarms_selected_page(reloaded)), first_page);
    assert_eq!(jiwei_alarms_delete_alarm(reloaded, c_text(&alarm_id).as_ptr()), 1);
    assert!(alarm_ids(reloaded, &leisure_id).is_empty());
    assert_eq!(jiwei_alarms_delete_page(reloaded, c_text(&leisure_id).as_ptr()), 1);
    assert_eq!(page_ids(reloaded), vec![first_page]);
    jiwei_alarms_free(reloaded);

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn add_alarm_rejects_bad_time_and_sound_without_writing()
{
    let dir = unique_dir("validate");
    let path = dir.join("alarms.json");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    let page = take_string(jiwei_alarms_selected_page(handle));
    let page_c = c_text(&page);

    assert!(jiwei_alarms_add_alarm(
        handle,
        page_c.as_ptr(),
        c_text("7:00").as_ptr(),
        c_text("坏").as_ptr(),
        c_text("音效一").as_ptr(),
        1,
    )
    .is_null());
    assert!(jiwei_alarms_add_alarm(
        handle,
        page_c.as_ptr(),
        c_text("07:00").as_ptr(),
        c_text("坏").as_ptr(),
        c_text("不存在").as_ptr(),
        1,
    )
    .is_null());
    assert!(alarm_ids(handle, &page).is_empty());
    assert!(!path.exists(), "失败的写事务不落盘");
    jiwei_alarms_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn deleting_the_selected_page_chooses_right_then_left_and_rejects_the_last()
{
    let dir = unique_dir("delete-page");
    let path = dir.join("alarms.json");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    let a = take_string(jiwei_alarms_selected_page(handle));
    let b = take_string(jiwei_alarms_add_page(handle, c_text("B").as_ptr()));
    let c = take_string(jiwei_alarms_add_page(handle, c_text("C").as_ptr()));
    assert_eq!(take_string(jiwei_alarms_selected_page(handle)), c);

    // 选中 B，删 B → 右侧的 C。
    assert_eq!(jiwei_alarms_set_selected_page(handle, c_text(&b).as_ptr()), 1);
    assert_eq!(jiwei_alarms_delete_page(handle, c_text(&b).as_ptr()), 1);
    assert_eq!(take_string(jiwei_alarms_selected_page(handle)), c);

    // 选中 C（最后一页），删 C → 左侧的 A。
    assert_eq!(jiwei_alarms_set_selected_page(handle, c_text(&c).as_ptr()), 1);
    assert_eq!(jiwei_alarms_delete_page(handle, c_text(&c).as_ptr()), 1);
    assert_eq!(take_string(jiwei_alarms_selected_page(handle)), a);

    // 只剩一页：拒绝删除，并把原因写进 last_error。
    assert_eq!(jiwei_alarms_delete_page(handle, c_text(&a).as_ptr()), 0);
    let error = unsafe { CStr::from_ptr(jiwei_ffi_c::jiwei_last_error()) }
        .to_string_lossy()
        .into_owned();
    assert!(error.contains("最后一页"), "{error}");
    assert_eq!(page_ids(handle), vec![a]);

    jiwei_alarms_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}

fn fired_marks(handle: *mut jiwei_ffi_c::AlarmsHandle, page_id: &str) -> Vec<(String, String, String)>
{
    let page = c_text(page_id);
    let total = jiwei_alarms_alarms_batch(handle, page.as_ptr(), std::ptr::null_mut(), 0);
    let mut rows = vec![std::ptr::null(); total.max(0) as usize];
    if total > 0 {
        assert_eq!(
            jiwei_alarms_alarms_batch(handle, page.as_ptr(), rows.as_mut_ptr(), total),
            total
        );
    }
    rows.into_iter()
        .map(|row| {
            // SAFETY: 行指针与字符串借用句柄，句柄仍存活
            let row = unsafe { &*row };
            (
                unsafe { CStr::from_ptr(row.id) }.to_string_lossy().into_owned(),
                unsafe { CStr::from_ptr(row.last_fired_date) }.to_string_lossy().into_owned(),
                unsafe { CStr::from_ptr(row.last_fired_time) }.to_string_lossy().into_owned(),
            )
        })
        .collect()
}

#[test]
fn mark_fired_many_writes_each_own_due_date_and_time_in_one_transaction()
{
    let dir = unique_dir("mark-fired");
    let path = dir.join("alarms.json");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    let page = take_string(jiwei_alarms_selected_page(handle));
    let page_c = c_text(&page);
    let first = take_string(jiwei_alarms_add_alarm(
        handle,
        page_c.as_ptr(),
        c_text("06:59").as_ptr(),
        c_text("起床").as_ptr(),
        c_text("音效一").as_ptr(),
        1,
    ));
    let second = take_string(jiwei_alarms_add_alarm(
        handle,
        page_c.as_ptr(),
        c_text("07:00").as_ptr(),
        c_text("开会").as_ptr(),
        c_text("音效二").as_ptr(),
        1,
    ));

    let ids = [c_text(&first), c_text(&second)];
    let dates = [c_text("2026-11-01"), c_text("2026-11-02")];
    let times = [c_text("06:59"), c_text("07:00")];
    let id_ptrs: Vec<*const std::ffi::c_char> = ids.iter().map(|value| value.as_ptr()).collect();
    let date_ptrs: Vec<*const std::ffi::c_char> = dates.iter().map(|value| value.as_ptr()).collect();
    let time_ptrs: Vec<*const std::ffi::c_char> = times.iter().map(|value| value.as_ptr()).collect();
    assert_eq!(
        jiwei_alarms_mark_fired_many(
            handle,
            id_ptrs.as_ptr(),
            date_ptrs.as_ptr(),
            time_ptrs.as_ptr(),
            2
        ),
        1
    );

    jiwei_alarms_free(handle);
    let reloaded = jiwei_alarms_load(c_path(&path).as_ptr());
    let marks = fired_marks(reloaded, &page);
    assert_eq!(
        marks,
        vec![
            (first, "2026-11-01".to_string(), "06:59".to_string()),
            (second, "2026-11-02".to_string(), "07:00".to_string()),
        ]
    );

    // 不存在的 id：整组拒绝，文件里已有标记原样保留。
    let before = take_string(jiwei_alarms_snapshot_json(reloaded));
    let bad_ids = [c_text("gone")];
    let bad_dates = [c_text("2026-11-03")];
    let bad_times = [c_text("07:00")];
    let bad_id_ptrs: Vec<*const std::ffi::c_char> =
        bad_ids.iter().map(|value| value.as_ptr()).collect();
    let bad_date_ptrs: Vec<*const std::ffi::c_char> =
        bad_dates.iter().map(|value| value.as_ptr()).collect();
    let bad_time_ptrs: Vec<*const std::ffi::c_char> =
        bad_times.iter().map(|value| value.as_ptr()).collect();
    assert_eq!(
        jiwei_alarms_mark_fired_many(
            reloaded,
            bad_id_ptrs.as_ptr(),
            bad_date_ptrs.as_ptr(),
            bad_time_ptrs.as_ptr(),
            1
        ),
        0
    );
    assert_eq!(take_string(jiwei_alarms_snapshot_json(reloaded)), before);
    jiwei_alarms_free(reloaded);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn limits_and_names_return_the_core_error_text()
{
    let dir = unique_dir("limits");
    let path = dir.join("alarms.json");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());

    // 页数上限：默认一页 + 再加 7 页 = 8，第九页拒绝。
    for index in 2..=8 {
        let id = take_string(jiwei_alarms_add_page(handle, c_text(&format!("新页 {index}")).as_ptr()));
        assert_eq!(id.len(), 36);
    }
    assert!(jiwei_alarms_add_page(handle, c_text("第九页").as_ptr()).is_null());
    assert_eq!(last_error(), "最多 8 个闹钟页");

    // 页名：trim 后必填 / 唯一 / 最多 16 个 Unicode 字符。
    let daily = page_ids(handle)[0].clone();
    assert_eq!(jiwei_alarms_rename_page(handle, c_text(&daily).as_ptr(), c_text("  ").as_ptr()), 0);
    assert_eq!(last_error(), "页名不能为空");
    assert_eq!(
        jiwei_alarms_rename_page(handle, c_text(&daily).as_ptr(), c_text("新页 2").as_ptr()),
        0
    );
    assert_eq!(last_error(), "已经有同名页「新页 2」");
    assert_eq!(
        jiwei_alarms_rename_page(handle, c_text(&daily).as_ptr(), c_text(&"字".repeat(17)).as_ptr()),
        0
    );
    assert_eq!(last_error(), "页名最多 16 个字");

    // 条数上限：每页 20 条。
    let page = c_text(&daily);
    for minute in 0..20 {
        let alarm = take_string(jiwei_alarms_add_alarm(
            handle,
            page.as_ptr(),
            c_text(&format!("07:{minute:02}")).as_ptr(),
            c_text("").as_ptr(),
            c_text("音效一").as_ptr(),
            1,
        ));
        assert_eq!(alarm.len(), 36);
    }
    assert!(jiwei_alarms_add_alarm(
        handle,
        page.as_ptr(),
        c_text("08:00").as_ptr(),
        c_text("").as_ptr(),
        c_text("音效一").as_ptr(),
        1,
    )
    .is_null());
    assert_eq!(last_error(), "每页最多 20 条");

    // 文本最多 24 个字符；空文本合法。
    let first = alarm_ids(handle, &daily)[0].clone();
    assert_eq!(
        jiwei_alarms_update_alarm(
            handle,
            c_text(&first).as_ptr(),
            c_text("07:00").as_ptr(),
            c_text(&"文".repeat(25)).as_ptr(),
            c_text("音效一").as_ptr(),
            1,
        ),
        0
    );
    assert_eq!(last_error(), "文本最多 24 个字");
    assert_eq!(
        jiwei_alarms_update_alarm(
            handle,
            c_text(&first).as_ptr(),
            c_text("07:00").as_ptr(),
            c_text(&"文".repeat(24)).as_ptr(),
            c_text("音效一").as_ptr(),
            0,
        ),
        1
    );
    let after = take_string(jiwei_alarms_snapshot_json(handle));
    assert!(after.contains("\"Enabled\": false"), "编辑也要写启用开关");

    jiwei_alarms_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn transaction_rereads_latest_external_file_before_applying()
{
    let dir = unique_dir("external");
    let path = dir.join("alarms.json");
    std::fs::write(
        &path,
        r#"{
  "Version": 1,
  "SelectedPageId": "p1",
  "Pages": [ { "Id": "p1", "Name": "日常", "Enabled": true, "Alarms": [] } ]
}"#,
    )
    .expect("写夹具");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());

    // 外部先加了一页；本进程的下一笔写必须基于这份最新内容，而不是加载时的旧快照。
    std::fs::write(
        &path,
        r#"{
  "Version": 1,
  "SelectedPageId": "p1",
  "Pages": [
    { "Id": "p1", "Name": "日常", "Enabled": true, "Alarms": [] },
    { "Id": "p2", "Name": "外部", "Enabled": true, "Alarms": [] }
  ]
}"#,
    )
    .expect("外部改写");

    assert_eq!(jiwei_alarms_set_page_enabled(handle, c_text("p1").as_ptr(), 0), 1);
    assert_eq!(page_ids(handle), vec!["p1".to_string(), "p2".to_string()]);
    let snapshot = take_string(jiwei_alarms_snapshot_json(handle));
    assert!(snapshot.contains("\"Name\": \"外部\""), "外部页不能被旧快照覆盖");
    assert!(snapshot.contains("\"Enabled\": false"));

    jiwei_alarms_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}
