//! 用本机早期实现真实数据验证兼容层。
//!
//! 数据文件不存在（如未安装过早期实现）时测试直接通过，保证 CI 环境可跑。

use jiwei_core::storage;

fn legacy_data_dir() -> Option<std::path::PathBuf>
{
    // JIWEI_TEST_DATA_DIR 可指向任意早期实现数据目录（如自定义存储位置）
    if let Ok(custom) = std::env::var("JIWEI_TEST_DATA_DIR") {
        return Some(std::path::PathBuf::from(custom));
    }
    let dir = storage::default_data_dir();
    dir.exists().then_some(dir)
}

#[test]
fn loads_real_goals_json()
{
    let Some(dir) = legacy_data_dir() else {
        println!("未找到历史数据目录，跳过");
        return;
    };
    let path = dir.join(storage::GOALS_FILE);
    if !path.exists() {
        println!("goals.json 不存在，跳过");
        return;
    }
    let goals = storage::load_goals(&path).expect("真实 goals.json 应可解析");
    let mut all = Vec::new();
    for goal in &goals {
        goal.collect_all(&mut all);
    }
    println!(
        "goals.json: {} 个根目标 / {} 个目标（含子孙）",
        goals.len(),
        all.len()
    );
    for goal in &all {
        println!(
            "  - [状态{:?}] {} (累计 {}s, 时间线 {} 条)",
            goal.status, goal.title, goal.total_elapsed_seconds, goal.timeline.len()
        );
    }
}

#[test]
fn loads_real_sessions_json()
{
    let Some(dir) = legacy_data_dir() else { return };
    let path = dir.join(storage::SESSIONS_FILE);
    if !path.exists() {
        println!("sessions.json 不存在，跳过");
        return;
    }
    let sessions = storage::load_sessions(&path).expect("真实 sessions.json 应可解析");
    let total: i32 = sessions.iter().map(|s| s.duration_seconds).sum();
    println!(
        "sessions.json: {} 条会话，累计 {} 分 {} 秒",
        sessions.len(),
        total / 60,
        total % 60
    );
}

#[test]
fn loads_real_settings_json()
{
    let Some(dir) = legacy_data_dir() else { return };
    let path = dir.join(storage::SETTINGS_FILE);
    if !path.exists() {
        println!("settings.json 不存在，跳过");
        return;
    }
    let settings = storage::load_settings(&path).expect("真实 settings.json 应可解析");
    println!(
        "settings.json: 主题={}, 番茄钟={}分钟, 声音={}, 存储目录={}",
        settings.theme, settings.work_duration, settings.notification_sound_name, settings.data_storage_path
    );
    assert!(!settings.theme.is_empty());
}
