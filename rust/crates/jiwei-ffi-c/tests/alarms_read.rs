//! 闹钟读路径的 FFI 接缝：坏文件仍是可用句柄、批次行借用指针、保存前 `.bak`。
//!
//! 这些调用同时充当“每个导出都有真实调用方”那条门禁的调用点。

use std::ffi::{CStr, CString};
use std::path::{Path, PathBuf};

use jiwei_ffi_c::{
    jiwei_alarms_alarms_batch, jiwei_alarms_free, jiwei_alarms_load, jiwei_alarms_load_error,
    jiwei_alarms_pages_batch, jiwei_alarms_selected_page, jiwei_alarms_set_page_enabled,
    jiwei_alarms_snapshot_json, jiwei_string_free,
};

fn unique_dir(tag: &str) -> PathBuf
{
    let dir = std::env::temp_dir().join(format!(
        "jiwei-ffi-alarms-{tag}-{}-{}",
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

fn take_string(ptr: *mut std::ffi::c_char) -> String
{
    assert!(!ptr.is_null(), "FFI 返回了 NULL");
    // SAFETY: 指针由 FFI 的 String -> CString::into_raw 产生
    let text = unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned();
    jiwei_string_free(ptr);
    text
}

fn borrowed(ptr: *const std::ffi::c_char) -> String
{
    assert!(!ptr.is_null(), "借用字符串不应为 NULL");
    // SAFETY: 借用指针随句柄存活
    unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned()
}

#[test]
fn reads_pages_alarms_and_selected_page_from_the_file()
{
    let dir = unique_dir("read");
    let path = dir.join("alarms.json");
    std::fs::write(
        &path,
        r#"{
            "Version": 1,
            "SelectedPageId": "page-work",
            "Pages": [
                { "Id": "page-daily", "Name": "日常", "Enabled": true, "Alarms": [] },
                { "Id": "page-work", "Name": "临时", "Enabled": false, "Alarms": [
                    { "Id": "a-late", "Time": "09:15", "Label": "开会", "Sound": "音效二", "Enabled": true },
                    { "Id": "a-early", "Time": "07:00", "Label": "起床", "Sound": "音效一", "Enabled": true },
                    { "Id": "a-bad", "Time": "7:00", "Label": "坏时间", "Sound": "未知", "Enabled": true }
                ] }
            ],
            "LastFired": { "a-early": { "Date": "2026-11-01", "Time": "07:00" } }
        }"#,
    )
    .expect("写夹具");

    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    assert!(!handle.is_null());
    assert_eq!(take_string(jiwei_alarms_load_error(handle)), "");
    assert_eq!(take_string(jiwei_alarms_selected_page(handle)), "page-work");

    let snapshot = take_string(jiwei_alarms_snapshot_json(handle));
    assert!(snapshot.contains("\"Version\": 1"));
    assert!(snapshot.contains("\"SelectedPageId\": \"page-work\""));

    let page_count = jiwei_alarms_pages_batch(handle, std::ptr::null_mut(), 0);
    assert_eq!(page_count, 2);
    let mut pages = vec![std::ptr::null(); page_count as usize];
    assert_eq!(jiwei_alarms_pages_batch(handle, pages.as_mut_ptr(), page_count), 2);
    // SAFETY: 行指针随句柄存活
    let first = unsafe { &*pages[0] };
    let second = unsafe { &*pages[1] };
    assert_eq!(borrowed(first.name), "日常");
    assert_eq!(first.enabled, 1);
    assert_eq!(first.alarm_count, 0);
    assert_eq!(borrowed(second.name), "临时");
    assert_eq!(second.enabled, 0);
    assert_eq!(second.alarm_count, 3);

    let page_id = CString::new("page-work").unwrap();
    let alarm_count = jiwei_alarms_alarms_batch(handle, page_id.as_ptr(), std::ptr::null_mut(), 0);
    assert_eq!(alarm_count, 3);
    let mut alarms = vec![std::ptr::null(); alarm_count as usize];
    assert_eq!(
        jiwei_alarms_alarms_batch(handle, page_id.as_ptr(), alarms.as_mut_ptr(), alarm_count),
        3
    );
    // SAFETY: 行指针随句柄存活
    let rows: Vec<&jiwei_ffi_c::AlarmRow> =
        alarms.iter().map(|ptr| unsafe { &**ptr }).collect();
    assert_eq!(borrowed(rows[0].id), "a-early");
    assert_eq!(borrowed(rows[0].time), "07:00");
    assert_eq!(rows[0].time_valid, 1);
    assert_eq!(borrowed(rows[0].last_fired_date), "2026-11-01");
    assert_eq!(borrowed(rows[1].id), "a-late");
    assert_eq!(rows[1].time_valid, 1);
    assert_eq!(borrowed(rows[2].id), "a-bad");
    assert_eq!(rows[2].time_valid, 0);
    assert_eq!(borrowed(rows[2].sound), "音效一"); // 未知值只在内存里回落；文件原值不动
    assert_eq!(borrowed(rows[2].last_fired_date), "");

    jiwei_alarms_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn bad_file_returns_usable_default_and_backs_up_before_first_save()
{
    let dir = unique_dir("bad");
    let path = dir.join("alarms.json");
    let original = br#"{ "Version": 1, "Pages": ["#;
    std::fs::write(&path, original).expect("写坏文件");

    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    assert!(!handle.is_null(), "坏文件必须给可用句柄");
    let error = take_string(jiwei_alarms_load_error(handle));
    assert!(!error.is_empty(), "坏文件要报告原因");
    assert_eq!(take_string(jiwei_alarms_selected_page(handle)).len(), 36);
    assert_eq!(
        std::fs::read(&path).expect("原文件还在"),
        original,
        "读路径一个字节都不动"
    );
    let snapshot = take_string(jiwei_alarms_snapshot_json(handle));
    assert!(snapshot.contains("\"Name\": \"日常\""));

    // 第一次真实写事务：先备份坏文件，再写默认文档
    let page_id = CString::new(take_string(jiwei_alarms_selected_page(handle))).unwrap();
    assert_eq!(jiwei_alarms_set_page_enabled(handle, page_id.as_ptr(), 1), 1);
    let backup = path.with_extension("json.bak");
    assert_eq!(std::fs::read(&backup).expect("应生成 .bak"), original);
    let saved = std::fs::read_to_string(&path).expect("新文件");
    assert!(saved.contains("\"Name\": \"日常\""));
    jiwei_alarms_free(handle);

    let _ = std::fs::remove_dir_all(&dir);
}

#[test]
fn missing_file_is_a_default_document_without_writing()
{
    let dir = unique_dir("missing");
    let path = dir.join("alarms.json");
    let handle = jiwei_alarms_load(c_path(&path).as_ptr());
    assert!(!handle.is_null());
    assert_eq!(take_string(jiwei_alarms_load_error(handle)), "");
    let page_count = jiwei_alarms_pages_batch(handle, std::ptr::null_mut(), 0);
    assert_eq!(page_count, 1);
    assert!(!path.exists(), "读路径不能写盘");
    jiwei_alarms_free(handle);
    let _ = std::fs::remove_dir_all(&dir);
}
