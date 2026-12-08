//! 持久化：goals.json / sessions.json / settings.json 的读写。
//!
//! 读取：兼容旧版输出（历史 Preserve 格式元数据经 [`preserve::normalize`]
//! 归一化后解析）；文件不存在时返回空数据/默认设置（按既有行为）。
//!
//! 写入：三份都是普通 JSON（`serde_json::to_string_pretty`，字段名 PascalCase）。
//! goals.json 不再生成 `$id/$values` 元数据与 `Parent` 反引用——写侧与旧版解绑
//! （ADR-0028 的前提、ADR-0078 的落点）。
//! 旧 Preserve 文件仍能读：读侧照旧走 [`preserve::normalize`]，普通 JSON 对它是恒等。

use std::io::ErrorKind;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

use serde::{de::DeserializeOwned, Serialize};
use serde_json::Value;

use crate::alarms::{self, AlarmsDocument};
use crate::model::{AppSettings, Goal, SessionRecord, TimelineEntryType};
use crate::preserve;

pub const GOALS_FILE: &str = "goals.json";
pub const SESSIONS_FILE: &str = "sessions.json";
pub const SETTINGS_FILE: &str = "settings.json";
pub const ALARMS_FILE: &str = "alarms.json";

/// 默认数据目录：`%APPDATA%\积微`。
pub fn default_data_dir() -> PathBuf
{
    std::env::var("APPDATA")
        .map(|appdata| Path::new(&appdata).join("积微"))
        .unwrap_or_else(|_| PathBuf::from("."))
}

/// 去掉文本开头的 UTF-8 BOM（U+FEFF）。
///
/// 记事本 / 某些导出工具会把 BOM 写进 JSON；`serde_json` 不认它，整份文件会被判成
/// 解析失败。BOM 不是数据的一部分，读侧统一在**共享读路径**剥掉，四个文件一视同仁。
pub fn strip_bom(text: &str) -> &str
{
    text.strip_prefix('\u{feff}').unwrap_or(text)
}

/// 读一份 JSON 文本并剥掉开头的 BOM。文件不存在由调用方先行判断（各文件的默认值不同）。
fn read_text(path: &Path) -> Result<String, String>
{
    let text = std::fs::read_to_string(path)
        .map_err(|e| format!("读取 {path:?} 失败: {e}"))?;
    Ok(strip_bom(&text).to_string())
}

/// 把一份**旧 Preserve 形状**的文本归一化成普通结构。
///
/// 只有根是对象（`{ "$id": …, "$values": … }`）时才需要走这条路；普通 JSON 的根是数组，
/// 直接建类型即可（见 [`load_goals`]）。字符串里出现 `"$values"` 不算——判据只看**根形状**，
/// 因为用户完全可以在时间线正文里写这四个字。
fn read_normalized_text(text: &str, path: &Path) -> Result<Value, String>
{
    let mut value: Value =
        serde_json::from_str(strip_bom(text)).map_err(|e| format!("解析 {path:?} 失败: {e}"))?;
    preserve::normalize(&mut value);
    Ok(value)
}

/// 一份**普通 JSON**（没有 `$id` / `$values` 反引用）**直接解析成类型**。
///
/// 与 `read_normalized` 的差别就是省掉那两趟：它先建一整棵 `Value` 树、`preserve::normalize`
/// 走一遍、再 `from_value` 把整棵树重新物化成类型；这里一次建类型。
///
/// **哪两份能走这条**：`sessions.json` / `settings.json`——按 `storage.rs` 文件头，它们没有对象
/// 引用（`normalize` 对它们是恒等），旧版那侧写的也是普通形状。`goals.json` **不走这条**：
/// 新版写出的虽然是普通 JSON（ADR-0078），但用户磁盘上可能仍是旧版 Preserve 文件——读侧
/// 必须继续归一化，`Value` 那趟省不掉（ADR-0054 的决定）。
///
/// 实测（release，1 MB / 5000 条会话）：**5.6 ms → 1.0 ms**（`cargo test -p jiwei-core` 里那份
/// 计时夹具；见 ADR-0054）。
fn read_plain<T: DeserializeOwned>(path: &Path, what: &str) -> Result<T, String>
{
    let text = read_text(path)?;
    serde_json::from_str(&text).map_err(|e| format!("解析{what}失败: {e}"))
}

/// 从 JSON 字符串解析目标列表（自动归一化历史 Preserve 格式）。
pub fn load_goals_from_str(json: &str) -> Result<Vec<Goal>, String>
{
    let mut value: Value = serde_json::from_str(strip_bom(json))
        .map_err(|e| format!("解析目标数据失败: {e}"))?;
    preserve::normalize(&mut value);
    let mut goals: Vec<Goal> = deserialize_from(value, "目标数据")?;
    // 旧数据没有条目 id：读入时补确定性 id，下一次保存写回（读路径不写盘）。
    crate::timeline::ensure_entry_ids(&mut goals);
    Ok(goals)
}

fn deserialize_from<T: DeserializeOwned>(value: Value, what: &str) -> Result<T, String>
{
    serde_json::from_value(value).map_err(|e| format!("解析{what}失败: {e}"))
}

fn write_pretty<T: Serialize + ?Sized>(path: &Path, data: &T, what: &str) -> Result<(), String>
{
    let json = serde_json::to_string_pretty(data)
        .map_err(|e| format!("序列化{what}失败: {e}"))?;
    write_text(path, &json)
}

/// 把已经序列化好的文本整份写到 `path`（父目录不存在时先建）。
///
/// 与 [`write_pretty`] 分开是为了让 FFI 的写快照能拿到**写出的同一份字节**：它要在
/// 不重新读盘的前提下算内容指纹（与 C++ `Watcher` 的 FNV-1a 64 同一口径），
/// 所以序列化与落盘之间不能再插一次读。
fn write_text(path: &Path, text: &str) -> Result<(), String>
{
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent).map_err(|e| format!("创建目录失败: {e}"))?;
    }
    std::fs::write(path, text).map_err(|e| format!("写入 {:?} 失败: {e}", path))
}

/// 一次用户动作要落**多份**文件时的提交。
///
/// 顺序是：先把每份文本写进同目录的唯一临时文件（目标文件一个都还没碰；权限、磁盘空间、
/// 目录不存在等错误都在这一阶段暴露），再逐个改名覆盖目标。中途某次改名失败时，把已经
/// 换掉的目标恢复成**写前字节**（原文件不存在就删掉），于是返回失败时读者看到的仍是
/// 写前那一份，而不是半次动作。
///
/// **边界**：这不是跨文件原子提交。两次改名之间进程崩溃、断电，仍可能留下前一份新、
/// 后一份旧的文件（恢复逻辑只在函数还能继续运行时生效）。要更强的保证得引入日志 /
/// 单文件容器；本仓的两份文件写路径（计时记录、删目标、改名同步会话）按这个边界定。
pub fn commit_texts(files: &[(&Path, &str)]) -> Result<(), String>
{
    static NEXT_TEMP: AtomicU64 = AtomicU64::new(0);
    if files.is_empty() {
        return Ok(());
    }

    // 写前字节：改名失败时用它回滚已经换掉的目标。
    let mut originals = Vec::with_capacity(files.len());
    for (path, _) in files {
        match std::fs::read(path) {
            Ok(bytes) => originals.push(Some(bytes)),
            Err(error) if error.kind() == ErrorKind::NotFound => originals.push(None),
            Err(error) => return Err(format!("读取 {path:?} 失败: {error}")),
        }
    }

    // 阶段一：只写临时文件。任何一份写不进去，目标文件都保持原样。
    let mut temps = Vec::with_capacity(files.len());
    for (path, text) in files {
        match stage_text(path, text, &NEXT_TEMP) {
            Ok(temp) => temps.push(temp),
            Err(error) => {
                for temp in &temps {
                    let _ = std::fs::remove_file(temp);
                }
                return Err(error);
            }
        }
    }

    // 阶段二：逐个改名覆盖。失败时回滚已经改过名的那些。
    for (index, ((path, _), temp)) in files.iter().zip(temps.iter()).enumerate() {
        if let Err(error) = std::fs::rename(temp, path) {
            for temp in &temps[index..] {
                let _ = std::fs::remove_file(temp);
            }
            let mut rollback_errors = Vec::new();
            for rollback_index in (0..index).rev() {
                let (rollback_path, _) = files[rollback_index];
                let restored = match &originals[rollback_index] {
                    Some(bytes) => std::fs::write(rollback_path, bytes),
                    None => match std::fs::remove_file(rollback_path) {
                        Ok(()) => Ok(()),
                        Err(error) if error.kind() == ErrorKind::NotFound => Ok(()),
                        Err(error) => Err(error),
                    },
                };
                if let Err(error) = restored {
                    rollback_errors.push(format!("{rollback_path:?}: {error}"));
                }
            }
            let mut message = format!("写入 {path:?} 失败: {error}");
            if !rollback_errors.is_empty() {
                message.push_str(&format!("；回滚失败：{}", rollback_errors.join("; ")));
            }
            return Err(message);
        }
    }
    Ok(())
}

/// 把一份文本写进同目录的唯一临时文件，返回临时文件路径。
fn stage_text(path: &Path, text: &str, counter: &AtomicU64) -> Result<PathBuf, String>
{
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent).map_err(|e| format!("创建目录失败: {e}"))?;
    }
    let file_name = path
        .file_name()
        .map_or_else(|| "jiwei".to_string(), |name| name.to_string_lossy().into_owned());
    let serial = counter.fetch_add(1, Ordering::Relaxed);
    let temp = path.with_file_name(format!(
        ".{file_name}.{}.{serial}.tmp",
        std::process::id()
    ));
    if let Err(error) = std::fs::write(&temp, text) {
        let _ = std::fs::remove_file(&temp);
        return Err(format!("写入 {temp:?} 失败: {error}"));
    }
    Ok(temp)
}

// ---- 目标 ----

pub fn load_goals(path: &Path) -> Result<Vec<Goal>, String>
{
    if !path.exists() {
        return Ok(Vec::new());
    }
    let text = read_text(path)?;
    load_goals_from_text(&text, path)
}

/// 从**已经读出的文本**解析目标（不碰文件系统；`path` 只用于错误文本）。
///
/// 这是 `load_goals` 与 FFI 的读快照共用的那一段：快照那一层要先拿同一份文本算内容
/// 指纹（见 `jiwei-ffi-c` 的 `goals_content_stamp`），不能再让这里替它读一遍盘。
///
/// **普通 JSON 直接建类型**（ADR-0078 之后写侧只写普通 JSON，根是数组）。旧 Preserve
/// 文件的根是对象，仍走 `Value → preserve::normalize → from_value`，读侧兼容一个字都不动。
/// 判据用**根形状**而不是 `text.contains("$values")`：时间线正文里完全可能出现这四个字，
/// 那样会把一份普通文件误判成旧形状（仍然读得对，只是白付一次整棵树的钱）。
/// 实测（release，5.3 MB / 20000 条）：整份读取 33.8 ms → 11.5 ms（ADR-0147）。
pub fn load_goals_from_text(text: &str, path: &Path) -> Result<Vec<Goal>, String>
{
    let text = strip_bom(text);
    let mut goals: Vec<Goal> = if text.trim_start().starts_with('{') {
        deserialize_from(read_normalized_text(text, path)?, "目标数据")?
    } else {
        serde_json::from_str(text)
            .map_err(|e| format!("解析 {path:?} 失败: {e}"))?
    };
    // 旧数据没有条目 id：读入时补确定性 id，下一次保存写回（读路径不写盘）。
    crate::timeline::ensure_entry_ids(&mut goals);
    Ok(goals)
}

// ---- 旧分类一次性迁移（ADR-0018）----

/// 把 2026 年改版前的时间线分类**就地**迁移到新版（旧想法 `1` / 旧问题 `2` → 记录 `1`）。
///
/// ## 为什么"该不该迁"不在这里判断
///
/// 旧分类与新版**重号**：旧 `1`=想法，新 `1`=记录；旧 `2`=问题，新 `2`=思考。
/// 也就是说"这条 `2` 到底是旧问题还是新思考"**无法从数据本身回答**——同一个数字在两代里
/// 有两个含义。这个函数因此只做"把 `2` 改写成 `1`"这一件事，**要不要调它**交给调用方按
/// `AppSettings::migrated_legacy_timeline_kinds` 决定（一次性标记，见 ADR-0018）。
///
/// 曾经在这里用"文件里出现过决策 `3`"当判据（以为只有新版会写出 `3`），结果是：
/// 用户数据里**本来就有一条决策**时，整个迁移被跳过，旧问题原样留成 `2`，界面上跑到
/// "思考"那一档去（`build/tools/test-migration-mixed.py` 复现了这个缺陷）。数据的形状
/// 分不出两代，任何"从内容推断"的判据都会在某个真实数据上翻车。
///
/// 改了也不是随便改：本函数**只在明确知道数据是旧版时**才该被调用，否则一条新版"思考"
/// 会被降级成"记录"。
///
/// 返回是否改动了数据（`false` 时调用方不必落盘）。
pub fn migrate_legacy_kinds(goals: &mut [Goal]) -> bool
{
    let mut changed = false;
    for goal in goals.iter_mut() {
        migrate_goal(goal, &mut changed);
    }
    changed
}

fn migrate_goal(goal: &mut Goal, changed: &mut bool)
{
    for entry in goal.timeline.iter_mut() {
        // 旧想法(1) 与新版记录(1) 同号同义，原地不动；旧问题(2) 归入记录(1)。
        if entry.entry_type == TimelineEntryType::Thought {
            entry.entry_type = TimelineEntryType::Record;
            *changed = true;
        }
    }
    for child in goal.children.iter_mut() {
        migrate_goal(child, changed);
    }
}

/// 只写 goals.json。**不再顺手扫媒体目录**（ADR-0083）：那样每次保存都要 `read_dir` +
/// 每个文件一次 `stat`，代价跟着媒体库大小走（实测 2000 个文件约 64ms），而一次编辑本来
/// 只需要写 JSON。无人引用的自产附件由调用方在**真的产生垃圾**的时机清一次
/// （删目标之后；删时间线条目交回的清单由界面当场删）与启动维护里清一次。
/// 把已经序列化好的 goals JSON 文本整份写盘（FFI 的写快照与 `save_goals` 共用）。
pub fn write_goals_text(path: &Path, text: &str) -> Result<(), String>
{
    write_text(path, text)
}

/// 把目标序列化成普通 JSON 文本（与 `save_goals` 写出的字节逐字一致）。
///
/// FFI 的写快照用它：序列化一次、写盘、再按**同一份文本**算内容指纹，于是发布进读快照的
/// 条目与 C++ `Watcher` 紧接着从磁盘读到的哈希是同一个值，不需要额外读一遍盘。
pub fn goals_json(goals: &[Goal]) -> Result<String, String>
{
    serde_json::to_string_pretty(goals).map_err(|e| format!("序列化目标数据失败: {e}"))
}

pub fn save_goals(path: &Path, goals: &[Goal]) -> Result<(), String>
{
    // 写成普通 JSON：不再为旧数据生成 $id/$values 装饰树与 Parent 反引用
    // （ADR-0028 已解绑，ADR-0078 落地）。旧 Preserve 文件读侧仍能读（preserve::normalize）。
    let json = goals_json(goals)?;
    write_goals_text(path, &json)
}

// ---- 会话记录 ----

pub fn load_sessions(path: &Path) -> Result<Vec<SessionRecord>, String>
{
    if !path.exists() {
        return Ok(Vec::new());
    }
    let text = read_text(path)?;
    load_sessions_from_text(&text, path)
}

/// 从**已经读出的文本**解析会话记录（不碰文件系统；`path` 只用于错误文本）。
///
/// 与 `load_goals_from_text` 同一判据：根是对象（`{ "$id", "$values" }`）时是历史
/// Preserve 形状，走 `Value → preserve::normalize → from_value`；根是数组（新版写出的
/// 普通 JSON）直接建类型，保留 ADR-0054 的单次解析快路。
pub fn load_sessions_from_text(text: &str, path: &Path) -> Result<Vec<SessionRecord>, String>
{
    let text = strip_bom(text);
    if text.trim_start().starts_with('{') {
        deserialize_from(read_normalized_text(text, path)?, "会话数据")
    } else {
        serde_json::from_str(text).map_err(|e| format!("解析会话数据失败: {e}"))
    }
}

pub fn save_sessions(path: &Path, sessions: &[SessionRecord]) -> Result<(), String>
{
    write_pretty(path, &sessions, "会话数据")
}

/// 把会话记录序列化成普通 JSON 文本（与 `save_sessions` 写出的字节逐字一致）。
///
/// 一次动作同时改 goals 与 sessions 时，调用方要先准备两份文本再一起提交
/// （[`commit_texts`]），不能在序列化与落盘之间留下半次动作。
pub fn sessions_json(sessions: &[SessionRecord]) -> Result<String, String>
{
    serde_json::to_string_pretty(sessions).map_err(|e| format!("序列化会话数据失败: {e}"))
}

// ---- 设置 ----

pub fn load_settings(path: &Path) -> Result<AppSettings, String>
{
    if !path.exists() {
        return Ok(fixup_settings(AppSettings::default()));
    }
    // 设置没有对象引用：一次解析（见 `read_plain`）。
    let settings: AppSettings = read_plain(path, "设置")?;
    Ok(fixup_settings(settings))
}

pub fn save_settings(path: &Path, settings: &AppSettings) -> Result<(), String>
{
    write_pretty(path, settings, "设置")
}

/// 数据目录为空时回落到默认目录（与既有设置构造行为一致）。
pub fn fixup_settings(mut settings: AppSettings) -> AppSettings
{
    if settings.data_storage_path.is_empty() {
        settings.data_storage_path = default_data_dir().to_string_lossy().into_owned();
    }
    // 时间戳负值一律 clamp 到 0（0 = 从未）。显示侧用本地时间。
    settings.last_update_attempt_at = settings.last_update_attempt_at.max(0);
    settings.last_update_success_at = settings.last_update_success_at.max(0);
    // 关闭行为只认两个值；磁盘上出现别的字符串时读侧回落 Tray，但**不**在这里改写文件。
    if settings.close_behavior != "Exit" {
        settings.close_behavior = "Tray".to_string();
    }
    settings
}

// ---- 闹钟 ----

/// 一次闹钟读的结果：文档总是可用的；`error` 只表达**原文件读不出来 / 版本不认识**。
pub struct AlarmsLoad
{
    pub doc: AlarmsDocument,
    pub error: Option<String>,
}

/// 读 `alarms.json`。
///
/// - 文件不存在 → 默认文档（一页「日常」），无错误，**不写盘**；
/// - 解析失败 / `Version` 大于 1 → 默认文档 + 错误，原文件一个字节不动；
/// - 可修复项（空页、坏 id、非法时间、未知音效、非法选中页）在内存里修，不写盘。
pub fn load_alarms(path: &Path) -> AlarmsLoad
{
    let fallback_id = alarms::stable_page_id(&path.to_string_lossy().replace('\\', "/"));
    if !path.exists() {
        return AlarmsLoad {
            doc: alarms::default_document_with_id(fallback_id),
            error: None,
        };
    }

    let text = match read_text(path) {
        Ok(text) => text,
        Err(error) => {
            return AlarmsLoad {
                doc: alarms::default_document_with_id(fallback_id),
                error: Some(error),
            };
        }
    };

    let mut doc: AlarmsDocument = match serde_json::from_str(&text) {
        Ok(doc) => doc,
        Err(error) => {
            return AlarmsLoad {
                doc: alarms::default_document_with_id(fallback_id),
                error: Some(format!("解析闹钟数据失败: {error}")),
            };
        }
    };

    if doc.version > alarms::ALARMS_VERSION {
        return AlarmsLoad {
            doc: alarms::default_document_with_id(fallback_id),
            error: Some(format!(
                "闹钟数据版本 {} 不受支持（当前最高 {}）",
                doc.version,
                alarms::ALARMS_VERSION
            )),
        };
    }

    // 可修复项只在内存里修、不写盘；但**不静默**：诊断信息走 stderr（本轮读到的修复项）。
    for warning in alarms::fixup_alarms_with_fallback(&mut doc, &fallback_id) {
        eprintln!("闹钟数据修复: {warning}");
    }
    AlarmsLoad { doc, error: None }
}

/// 保存闹钟文档：先剪掉已不存在的 `LastFired`，再整份写回。
pub fn save_alarms(path: &Path, doc: &mut AlarmsDocument) -> Result<(), String>
{
    alarms::prune_last_fired(doc);
    write_pretty(path, doc, "闹钟数据")
}

/// 坏文件第一次保存前的备份：**逐字节复制**原文件到同目录 `alarms.json.bak`
/// （覆盖旧备份）。原文件不存在时什么都不做。
pub fn backup_alarms(path: &Path) -> Result<(), String>
{
    if !path.exists() {
        return Ok(());
    }
    let backup = path.with_extension("json.bak");
    let bytes = std::fs::read(path).map_err(|e| format!("读取 {path:?} 失败: {e}"))?;
    std::fs::write(&backup, bytes).map_err(|e| format!("备份 {backup:?} 失败: {e}"))
}

// 域策略（不是读写）住在自己的模块里，`storage` 只管文件的读与写：
// - 会话记录的（删除目标善后 / 孤儿清理 / 改名同步标题）在 [`crate::sessions`]；
// - 附件来源与清理在 [`crate::attachments`]（保存后的那次清理就是它）。

#[cfg(test)]
mod tests
{
    use super::*;
    use crate::model::{GoalStatus, GoalType, TimelineEntryType, TimerSessionType};

    // 与历史数据实际输出同构的最小样例（$id/$values 包装、枚举为整数、时间带偏移）。
    const LEGACY_GOALS_JSON: &str = r#"{
  "$id": "1",
  "$values": [
    {
      "$id": "2",
      "Id": "goal-a",
      "Title": "示例目标",
      "Description": null,
      "ProcessAnalysis": null,
      "ResultFeedback": null,
      "Status": 0,
      "Type": 1,
      "Children": {
        "$id": "3",
        "$values": [
          {
            "$id": "4",
            "Id": "goal-b",
            "Title": "子目标",
            "Description": null,
            "ProcessAnalysis": null,
            "ResultFeedback": null,
            "Status": 0,
            "Type": 0,
            "Children": { "$id": "5", "$values": [] },
            "Parent": { "$ref": "2" },
            "CreatedAt": "2026-05-28T01:30:25.5457556+08:00",
            "CompletedAt": null,
            "FailedAt": null,
            "PendingAt": null,
            "StatusHistory": { "$id": "6", "$values": [
              { "$id": "7", "Status": 0, "Timestamp": "2026-05-28T01:30:25.5474768+08:00", "IsFinalCompletion": false }
            ] },
            "UpdatedAt": "2026-05-28T09:00:00.0000000+08:00",
            "Timeline": { "$id": "8", "$values": [
              { "$id": "9", "Timestamp": "2026-05-28T09:00:00.0000000+08:00", "Content": "完成了一个工作番茄钟，时长：25分钟", "Type": 0, "ImagePathList": { "$id": "10", "$values": [] } },
              { "$id": "13", "Timestamp": "2026-05-28T09:10:00.0000000+08:00", "Content": "旧文件里的想法", "Type": 1, "ImagePathList": { "$id": "14", "$values": [] } },
              { "$id": "15", "Timestamp": "2026-05-28T09:20:00.0000000+08:00", "Content": "旧文件里的问题", "Type": 2, "ImagePathList": { "$id": "16", "$values": [] } }
            ] },
            "TotalElapsedSeconds": 1500,
            "RecurringCompletionCount": 0
          }
        ]
      },
      "Parent": null,
      "CreatedAt": "2026-05-28T01:30:25.0000000+08:00",
      "CompletedAt": null,
      "FailedAt": null,
      "PendingAt": null,
      "StatusHistory": { "$id": "11", "$values": [] },
      "UpdatedAt": "2026-05-28T10:00:00.0000000+08:00",
      "Timeline": { "$id": "12", "$values": [] },
      "TotalElapsedSeconds": 100,
      "RecurringCompletionCount": 2
    }
  ]
}"#;

    #[test]
    fn parses_legacy_goals_format()
    {
        let goals = load_goals_from_str(LEGACY_GOALS_JSON).expect("解析应成功");
        assert_eq!(goals.len(), 1);
        let root = &goals[0];
        assert_eq!(root.id, "goal-a");
        assert_eq!(root.title, "示例目标");
        assert_eq!(root.goal_type, GoalType::ShortTerm);
        assert_eq!(root.status, GoalStatus::Active);
        assert_eq!(root.total_elapsed_seconds, 100);
        assert_eq!(root.recurring_completion_count, 2);
        assert_eq!(root.children.len(), 1);

        let child = &root.children[0];
        assert_eq!(child.id, "goal-b");
        assert_eq!(child.total_elapsed_seconds, 1500);
        assert_eq!(child.total_duration_including_children(), 1500);
        assert_eq!(root.total_duration_including_children(), 1600);
        assert_eq!(child.timeline.len(), 3);
        assert_eq!(child.timeline[0].entry_type, TimelineEntryType::System);
        assert!(child.timeline[0].content.contains("番茄钟"));
        assert!(!child.timeline[0].has_attachments());
        assert_eq!(child.created_at.timestamp(), 1779903025);
    }

    /// 旧分类迁移（ADR-0018）：旧想法(1) 与新版记录同号同义 → 原地不动；
    /// 旧问题(2) 必须留成"思考"会导致显示错类，所以改成记录(1)（用户选了不留差别）。
    #[test]
    fn migrates_legacy_kinds_to_record()
    {
        let mut goals = load_goals_from_str(LEGACY_GOALS_JSON).expect("解析应成功");
        assert!(migrate_legacy_kinds(&mut goals), "旧数据应被判为需要迁移");

        let timeline = &goals[0].children[0].timeline;
        // 系统条目不动
        assert_eq!(timeline[0].entry_type, TimelineEntryType::System);
        // 旧想法 → 记录：编号没变（旧 1 = 新 1），因此内容与时间戳都必须原样
        assert_eq!(timeline[1].entry_type, TimelineEntryType::Record);
        assert_eq!(timeline[1].content, "旧文件里的想法");
        // 旧问题 → 记录
        assert_eq!(timeline[2].entry_type, TimelineEntryType::Record);
        assert_eq!(timeline[2].content, "旧文件里的问题");
    }

    /// 迁移必须**只发生一次**。这是整个迁移最容易写错的地方：旧 1/2 与新版重号，
    /// 迁移本身是幂等的：跑完第一遍之后，这棵树里已经没有"旧问题"的 `2` 了，
    /// 第二遍什么都不用改（也不该报告"改了"——调用方据此决定落不落盘）。
    #[test]
    fn migration_is_idempotent()
    {
        let mut goals = load_goals_from_str(LEGACY_GOALS_JSON).expect("解析应成功");
        assert!(migrate_legacy_kinds(&mut goals));
        let after_first: Vec<TimelineEntryType> = goals[0].children[0]
            .timeline
            .iter()
            .map(|e| e.entry_type)
            .collect();

        assert!(!migrate_legacy_kinds(&mut goals), "第二次不该报告改动");
        let after_second: Vec<TimelineEntryType> = goals[0].children[0]
            .timeline
            .iter()
            .map(|e| e.entry_type)
            .collect();
        assert_eq!(after_first, after_second, "第二遍不能改动任何分类");
    }

    /// **这条钉的是 ADR-0018 里踩过的一个真实缺陷**：旧数据里本来就有一条决策(`3`) 时，
    /// 曾经拿"文件里出现过 3"当"已经是新版"的判据 —— 于是整个迁移被跳过，旧问题原样留成
    /// `2`，界面上它就跑到"思考"那一档去了（用户报的"切 tab 分类不对"就是这个）。
    ///
    /// 现在的判据是设置里的**一次性标记**（不由数据形状推断），所以这个函数只管迁移本身：
    /// 只要被调用，全部 `2` 都归入记录，跟树里有没有 `3` 无关。
    #[test]
    fn migration_converts_every_thought_regardless_of_decisions_present()
    {
        let json = r#"[
          {
            "Id": "root", "Title": "根", "Children": [],
            "Timeline": [
              { "Timestamp": "2026-05-28T08:00:00.0000000+08:00", "Content": "旧操作", "Type": 0 },
              { "Timestamp": "2026-05-28T09:00:00.0000000+08:00", "Content": "旧想法", "Type": 1 },
              { "Timestamp": "2026-05-28T10:00:00.0000000+08:00", "Content": "旧问题", "Type": 2 },
              { "Timestamp": "2026-05-28T11:00:00.0000000+08:00", "Content": "已有决策", "Type": 3 }
            ]
          }
        ]"#;
        let mut goals = load_goals_from_str(json).expect("解析应成功");
        assert!(
            migrate_legacy_kinds(&mut goals),
            "有决策(3) 也不能挡住迁移——判据不在数据里"
        );
        let kinds: Vec<_> = goals[0]
            .timeline
            .iter()
            .map(|e| e.entry_type)
            .collect();
        assert_eq!(
            kinds,
            vec![
                TimelineEntryType::System,
                TimelineEntryType::Record,
                TimelineEntryType::Record,
                TimelineEntryType::Decision,
            ],
            "旧问题(2) 必须归入记录，决策(3) 必须原地不动"
        );
    }

    /// 迁移要走进子孙目标：条目挂在整棵树上，只看根会漏掉子目标的旧问题。
    #[test]
    fn migration_walks_descendants()
    {
        let json = r#"[
          {
            "Id": "root", "Title": "根",
            "Children": [
              { "Id": "child", "Title": "子", "Children": [], "Timeline": [
                { "Timestamp": "2026-05-28T09:00:00.0000000+08:00", "Content": "子目标里的旧问题", "Type": 2 }
              ] }
            ],
            "Timeline": []
          }
        ]"#;
        let mut goals = load_goals_from_str(json).expect("解析应成功");
        assert!(migrate_legacy_kinds(&mut goals));
        assert_eq!(
            goals[0].children[0].timeline[0].entry_type,
            TimelineEntryType::Record
        );
    }

    /// 完全没有旧数据的文件（空时间线）不该被写成"需要迁移"，否则每次启动都会白写一次盘。
    #[test]
    fn migration_reports_no_change_on_clean_data()
    {
        let mut goals = load_goals_from_str(LEGACY_GOALS_JSON).expect("解析应成功");
        assert!(migrate_legacy_kinds(&mut goals));
        // 清掉时间线里的条目后，没有任何东西需要迁移
        goals[0].children[0].timeline.clear();
        goals[0].timeline.clear();
        assert!(!migrate_legacy_kinds(&mut goals));
    }

    /// 写侧只写普通 JSON：不再有 `$id/$values` 与 `Parent` 反引用（ADR-0078）。
    /// 读侧仍走 `normalize`，所以同一份数据写出去、读回来必须逐字段一致
    /// （子目标、时间线、附件都在）。
    #[test]
    fn round_trip_writes_plain_json()
    {
        use crate::model::Attachment;

        let mut goals = load_goals_from_str(LEGACY_GOALS_JSON).expect("解析应成功");
        // 给时间线挂一个附件，确保往返比较也覆盖 Attachments。
        goals[0].children[0].timeline[0].attachments = vec![Attachment::image("images/a.png")];
        let expected = serde_json::to_value(&goals).unwrap();

        let dir = std::env::temp_dir().join(format!("jiwei-test-{}", std::process::id()));
        let path = dir.join(GOALS_FILE);
        save_goals(&path, &goals).expect("保存应成功");

        let reloaded = load_goals(&path).expect("重载应成功");
        assert_eq!(reloaded.len(), 1);
        assert_eq!(reloaded[0].children[0].title, "子目标");
        assert_eq!(reloaded[0].children[0].total_elapsed_seconds, 1500);
        assert_eq!(
            serde_json::to_value(&reloaded).unwrap(),
            expected,
            "往返数据应一致（含子目标 / 时间线 / 附件）"
        );

        // 写出的是普通 JSON：没有 Preserve 元数据，也没有 Parent 反引用
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(!text.contains("\"$id\""), "不该再写 $id：{text}");
        assert!(!text.contains("\"$values\""), "不该再写 $values：{text}");
        assert!(!text.contains("\"Parent\""), "不该再写 Parent：{text}");

        let value: Value = serde_json::from_str(&text).unwrap();
        let roots = value.as_array().expect("根应是普通数组");
        assert!(roots[0].get("$id").is_none(), "根不该带 $id");
        assert!(
            roots[0].get("Children").unwrap().is_array(),
            "Children 应是普通数组"
        );
        assert!(roots[0].get("Parent").is_none(), "根目标不该有 Parent");
        let child = &roots[0].get("Children").unwrap().as_array().unwrap()[0];
        assert!(child.get("Parent").is_none(), "子目标不该有 Parent");
        assert!(child.get("Timeline").unwrap().is_array(), "Timeline 应是普通数组");

        std::fs::remove_dir_all(&dir).ok();
    }

    /// 普通 JSON（根是数组）走“直接建类型”的快路；判据是**根形状**，不是字符串里有没有
    /// `$values`——时间线正文完全可能写这四个字。旧 Preserve 文件仍走原来的归一化（上面那条
    /// `loads_legacy_preserve_file_from_disk` 钉住）。
    #[test]
    fn plain_json_with_dollar_words_in_content_uses_the_fast_path()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-plain-fast-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(GOALS_FILE);
        std::fs::write(
            &path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[
                {"Timestamp":"2026-05-28T09:00:00.0000000+08:00",
                 "Content":"正文里写了 $values 与 $id，不是元数据","Type":1}
            ]}]"#,
        )
        .unwrap();

        let goals = load_goals(&path).expect("普通 JSON 应能直接读");
        assert_eq!(goals[0].timeline[0].content, "正文里写了 $values 与 $id，不是元数据");
        assert!(!goals[0].timeline[0].id.is_empty(), "旧数据没有 id 时读入应补一个");

        std::fs::remove_dir_all(&dir).ok();
    }

    /// 旧的历史 Preserve 文件（`$id/$values` + `Parent`）仍然能从磁盘 load：
    /// 写侧退役不等于读侧丢兼容（ADR-0078）。顺带钉住读进来后写回是普通 JSON、再读等值。
    #[test]
    fn loads_legacy_preserve_file_from_disk()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-legacy-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(GOALS_FILE);
        std::fs::write(&path, LEGACY_GOALS_JSON).unwrap();

        let goals = load_goals(&path).expect("旧 Preserve 文件应能 load");
        assert_eq!(goals.len(), 1);
        assert_eq!(goals[0].id, "goal-a");
        assert_eq!(goals[0].children.len(), 1);
        assert_eq!(goals[0].children[0].id, "goal-b");
        assert_eq!(goals[0].children[0].timeline.len(), 3);
        let expected = serde_json::to_value(&goals).unwrap();

        save_goals(&path, &goals).expect("保存应成功");
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(!text.contains("\"$values\""), "写回后应是普通 JSON：{text}");
        assert!(!text.contains("\"$id\""), "写回后不该再有 $id：{text}");
        assert_eq!(
            serde_json::to_value(load_goals(&path).unwrap()).unwrap(),
            expected,
            "旧文件读进来、普通 JSON 写回、再读应当等值"
        );

        std::fs::remove_dir_all(&dir).ok();
    }

    /// **附件的形状进数据**（ADR-0031）：老数据里的 `ImagePathList` 读成"类别=图片"的附件；
    /// 改一次再写出去，磁盘上已经是新字段、旧字段不再出现；再读回来形状不变。
    ///
    /// 走的是核心自己的时间线接口（界面"编辑一条记录"走的就是这条路），所以这条同时钉住了
    /// "读 → 改 → 写 → 回读"整条往返，而不只是序列化。
    #[test]
    fn attachments_replace_the_legacy_image_field_on_round_trip()
    {
        use crate::model::{Attachment, AttachmentKind};

        let dir = std::env::temp_dir().join(format!("jiwei-attachments-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(GOALS_FILE);
        // 老数据：只有 ImagePathList，没有 Attachments
        std::fs::write(
            &path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[
                {"Timestamp":"2026-05-28T09:00:00.0000000+08:00","Content":"两张图","Type":1,
                 "ImagePathList":["images/a.png","images/b.png"]}
            ]}]"#,
        )
        .unwrap();

        // 读：老字段按"类别=图片"映射进附件列表（顺序不变）
        let mut goals = load_goals(&path).expect("解析应成功");
        assert_eq!(
            goals[0].timeline[0].attachments,
            vec![Attachment::image("images/a.png"), Attachment::image("images/b.png")]
        );

        // 改：换成"一张图 + 一个其它文件"，**不再被引用**的那张图要交回来（调用方清理文件）
        let removed = crate::timeline::update_entry(
            &mut goals,
            "g1",
            0,
            "改过了",
            vec![
                Attachment::image("images/a.png"),
                Attachment {
                    kind: AttachmentKind::Other,
                    path: "D:/x.pdf".to_string(),
                },
            ],
            crate::goals_ops::now(),
        )
        .expect("更新应成功");
        assert_eq!(removed, vec![Attachment::image("images/b.png")]);

        // 写：磁盘上是新字段（每项含类别与路径），旧字段不再由新版写出
        save_goals(&path, &goals).expect("保存应成功");
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("\"Attachments\""), "应当写新字段：{text}");
        assert!(text.contains("\"Kind\""), "每项都要有类别：{text}");
        assert!(text.contains("\"Path\""), "每项都要有路径：{text}");
        assert!(!text.contains("ImagePathList"), "旧字段不该再出现：{text}");

        // 回读：形状与内容都还在
        let reloaded = load_goals(&path).unwrap();
        assert_eq!(reloaded[0].timeline[0].content, "改过了");
        assert_eq!(
            reloaded[0].timeline[0].attachments,
            vec![
                Attachment::image("images/a.png"),
                Attachment {
                    kind: AttachmentKind::Other,
                    path: "D:/x.pdf".to_string(),
                },
            ]
        );
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 读取**逐项容错**：类别号不认识、路径缺失或为空的那一项被丢掉，不拖垮整份 goals.json
    /// （写入时未知类别号是**拒绝**的——两侧口径不同是刻意的：读要能打开"别人写的、我还
    /// 不认识"的文件，写不能让不认识的东西落盘。见 `model.rs` 的 `de::attachments`）。
    #[test]
    fn unknown_or_malformed_attachments_are_skipped_on_read()
    {
        use crate::model::{Attachment, AttachmentKind};

        let json = r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[
            {"Timestamp":"2026-05-28T09:00:00.0000000+08:00","Content":"混着坏项","Type":1,
             "Attachments":[
                {"Kind":0,"Path":"images/a.png"},
                {"Kind":9,"Path":"future.bin"},
                {"Kind":1},
                {"Kind":2,"Path":""},
                {"Kind":3,"Path":"D:/x.pdf"}
             ]}
        ]}]"#;
        let goals = load_goals_from_str(json).expect("坏项不该让整份文件读不出来");
        assert_eq!(
            goals[0].timeline[0].attachments,
            vec![
                Attachment::image("images/a.png"),
                Attachment {
                    kind: AttachmentKind::Other,
                    path: "D:/x.pdf".to_string(),
                },
            ]
        );
    }

    #[test]
    fn parses_legacy_sessions_format()
    {
        let json = r#"{
          "$id": "1",
          "$values": [
            { "$id": "2", "Id": "s1",
              "StartTime": "2026-05-28T09:00:00.0000000+08:00",
              "EndTime": "2026-05-28T09:25:00.0000000+08:00",
              "DurationSeconds": 1500, "Type": 0, "TimerType": 0,
              "GoalId": "goal-b", "GoalTitle": "子目标" }
          ]
        }"#;
        // 走真正的磁盘读路径（此前这里自己手动 normalize，绕开了 load_sessions，
        // 于是"读路径不认 Preserve 根形状"这个缺陷抓不到）。
        let dir = std::env::temp_dir().join(format!("jiwei-sessions-legacy-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(SESSIONS_FILE);
        std::fs::write(&path, json).unwrap();

        let sessions = load_sessions(&path).expect("历史 Preserve 形状的 sessions 应能读");
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].timer_type, TimerSessionType::PomodoroFocus);
        assert_eq!(sessions[0].duration_seconds, 1500);
        assert_eq!(sessions[0].goal_id.as_deref(), Some("goal-b"));
        assert_eq!(
            sessions[0].end_time.timestamp() - sessions[0].start_time.timestamp(),
            1500
        );
        std::fs::remove_dir_all(&dir).ok();
    }

    /// 普通 JSON（根是数组）仍走单次解析快路；Preserve 形状与它按同一个**根形状**
    /// 判据分支（与 `load_goals_from_text` 一致）。
    #[test]
    fn sessions_plain_array_uses_the_single_parse_fast_path()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-sessions-plain-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(SESSIONS_FILE);
        std::fs::write(
            &path,
            r#"[{"Id":"s1","StartTime":"2026-05-28T09:00:00+08:00","EndTime":"2026-05-28T09:25:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":null,"GoalTitle":null}]"#,
        )
        .unwrap();
        let sessions = load_sessions(&path).expect("普通数组应能读");
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].duration_seconds, 1500);
        std::fs::remove_dir_all(&dir).ok();
    }

    /// UTF-8 BOM 让整份 JSON 读失败：四个文件都必须经共享读路径剥掉开头 U+FEFF。
    #[test]
    fn utf8_bom_is_stripped_on_every_read_path()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-bom-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let write_bom = |name: &str, text: &str| {
            let path = dir.join(name);
            let mut bytes = vec![0xEF, 0xBB, 0xBF];
            bytes.extend_from_slice(text.as_bytes());
            std::fs::write(&path, bytes).unwrap();
            path
        };

        // goals：普通 JSON 与旧 Preserve 两种根形状都要过
        let goals_path = write_bom(GOALS_FILE, r#"[{"Id":"g1","Title":"BOM 目标"}]"#);
        let goals = load_goals(&goals_path).expect("带 BOM 的 goals 应能读");
        assert_eq!(goals[0].title, "BOM 目标");
        let legacy_goals = dir.join("legacy-goals.json");
        std::fs::write(
            &legacy_goals,
            format!("\u{feff}{LEGACY_GOALS_JSON}"),
        )
        .unwrap();
        assert_eq!(
            load_goals(&legacy_goals).expect("带 BOM 的旧 Preserve goals 应能读")[0].id,
            "goal-a"
        );

        // sessions：同样是带 BOM 的 Preserve 形状（两个兼容缺陷叠在一起）
        let sessions_path = write_bom(
            SESSIONS_FILE,
            r#"{"$id":"1","$values":[{"$id":"2","Id":"s1","StartTime":"2026-05-28T09:00:00+08:00","EndTime":"2026-05-28T09:25:00+08:00","DurationSeconds":1500,"Type":0,"TimerType":0,"GoalId":"g1","GoalTitle":"BOM 目标"}]}"#,
        );
        let sessions = load_sessions(&sessions_path).expect("带 BOM 的 sessions 应能读");
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].goal_id.as_deref(), Some("g1"));

        // settings
        let settings_path = write_bom(SETTINGS_FILE, r#"{"Theme":"Dark","WorkDuration":30}"#);
        let settings = load_settings(&settings_path).expect("带 BOM 的 settings 应能读");
        assert_eq!(settings.theme, "Dark");
        assert_eq!(settings.work_duration, 30);

        // alarms
        let alarms_path = write_bom(
            ALARMS_FILE,
            r#"{"Version":1,"SelectedPageId":"p1","Pages":[{"Id":"p1","Name":"日常","Enabled":true,"Alarms":[]}]}"#,
        );
        let alarms = load_alarms(&alarms_path);
        assert!(alarms.error.is_none(), "带 BOM 的 alarms 应能读：{:?}", alarms.error);
        assert_eq!(alarms.doc.pages[0].name, "日常");

        std::fs::remove_dir_all(&dir).ok();
    }

    /// 多文件提交：第二份改名失败时，第一份要恢复成写前字节。
    /// 这条钉住"一次动作要么都可见、要么都不留下"里失败那一半。
    #[cfg(windows)]
    #[test]
    fn commit_texts_rolls_back_when_a_later_target_fails()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-commit-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let first = dir.join("goals.json");
        let second = dir.join("sessions.json");
        std::fs::write(&first, "old-goals").unwrap();
        std::fs::write(&second, "old-sessions").unwrap();
        // Windows 上只读文件不能被改名覆盖：staging 与读原字节都能过，第二次改名失败。
        let mut permissions = std::fs::metadata(&second).unwrap().permissions();
        permissions.set_readonly(true);
        std::fs::set_permissions(&second, permissions).unwrap();

        let error = commit_texts(&[(&first, "new-goals"), (&second, "new-sessions")])
            .expect_err("第二份写不进去时整次提交应失败");
        assert!(error.contains("写入"), "{error}");
        assert_eq!(
            std::fs::read_to_string(&first).unwrap(),
            "old-goals",
            "第一份必须回滚到写前字节"
        );
        assert_eq!(
            std::fs::read_to_string(&second).unwrap(),
            "old-sessions",
            "第二份保持原样"
        );

        let mut permissions = std::fs::metadata(&second).unwrap().permissions();
        permissions.set_readonly(false);
        std::fs::set_permissions(&second, permissions).unwrap();
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn settings_missing_file_falls_back_to_defaults()
    {
        let path = std::env::temp_dir().join("jiwei-settings-missing.json");
        let _ = std::fs::remove_file(&path);
        let settings = load_settings(&path).unwrap();
        assert_eq!(settings.work_duration, 25);
        assert!(!settings.data_storage_path.is_empty()); // fixup 填默认目录
    }

    #[test]
    fn nullable_string_vec_elements_become_empty()
    {
        // 未初始化时白噪音状态可能是 [null, null, ...]
        let json = r#"{ "Theme": "Light", "WhiteNoiseStates": [null, "a,true,50", null] }"#;
        let settings: AppSettings = serde_json::from_str(json).unwrap();
        assert_eq!(settings.white_noise_states, vec!["", "a,true,50", ""]);
    }

    /// `SoundSources` 是**用户手写、程序只读**的字段（ADR-0019 / ADR-0021 / ADR-0022）：核心必须
    /// 原样解析、并在一次"读 → 改 → 整包写回"里原样留下——否则用户手写的状态槽提示音会被任何
    /// 一次无关的设置保存抹掉。
    #[test]
    fn sound_sources_survive_a_settings_round_trip()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-sound-sources-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("settings.json");
        std::fs::write(
            &path,
            r#"{ "Theme": "Light", "SoundSources": ["complete,aaa.mp3", "fail,none", "pending"] }"#,
        )
        .unwrap();

        let settings = load_settings(&path).unwrap();
        assert_eq!(
            settings.sound_sources,
            vec!["complete,aaa.mp3", "fail,none", "pending"]
        );

        save_settings(&path, &settings).unwrap();
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("\"SoundSources\""), "新字段必须以 PascalCase 键名落盘");
        assert!(text.contains("complete,aaa.mp3"), "手写的状态槽来源必须原样保留");
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 缺 `SoundSources` 的旧文件读到的是**默认值**：三个预设的文件映射 + 四个槽位的生效值
    /// 都已展开（ADR-0027 / ADR-0023）。于是新用户第一次保存设置时，文件里就能看见
    /// 有哪几个键、当前各指向什么。
    #[test]
    fn sound_sources_default_spells_out_presets_and_slots()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-sound-seed-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("settings.json");
        std::fs::write(&path, r#"{ "Theme": "Light" }"#).unwrap();

        let settings = load_settings(&path).unwrap();
        // 这份内容**就是**"初始状态"的定义：三个预设指向出厂文件，四个槽位各自生效值
        assert_eq!(
            settings.sound_sources,
            vec![
                "音效一,intro-01.aac",
                "音效二,old-church-bell.aac",
                "音效三,achievement_s.aac",
                "complete,achievement.aac",
                "fail,none",
                "pending,none",
                "reactivate,none",
            ]
        );

        // 写一次就落进文件（这就是"初始状态"被生成出来的时刻——不需要额外的启动写）
        save_settings(&path, &settings).unwrap();
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("complete,achievement.aac"), "{text}");
        assert!(text.contains("音效一,intro-01.aac"), "{text}");
    }

    /// **已知代价**（ADR-0022）：`SoundSources` 写错形状（例如写成字符串）时，失败的是**整份**
    /// settings.json 的反序列化，于是所有设置回落默认值——包括 `DataStoragePath`。
    ///
    /// 这条测试存在的意义就是"别把它当缺陷去修"：按本仓口径，旧数据做一次迁移，而不是让解析器
    /// 永远容忍旧形状。真要改成"一个字段坏掉只丢它自己"，那是 `AppSettings` 反序列化粒度的
    /// 改动，得单独写一份 ADR。
    #[test]
    fn a_wrong_shaped_sound_sources_fails_the_whole_load()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-sound-badshape-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("settings.json");
        std::fs::write(
            &path,
            r#"{ "Theme": "Dark", "SoundSources": "complete,none\nfail,preset:音效二" }"#,
        )
        .unwrap();

        assert!(load_settings(&path).is_err(), "字符串形状应当被拒绝（严不严是刻意的）");
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 闹钟：文件不存在 / Pages 为空 → 一页「日常」，读路径**不写盘**。
    #[test]
    fn alarms_missing_or_empty_pages_give_one_default_page_without_writing()
    {
        let dir = std::env::temp_dir().join(format!(
            "jiwei-alarms-default-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_nanos())
        ));
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join(ALARMS_FILE);

        let missing = load_alarms(&path);
        assert!(missing.error.is_none());
        assert_eq!(missing.doc.pages.len(), 1);
        assert_eq!(missing.doc.pages[0].name, "日常");
        assert!(missing.doc.pages[0].enabled);
        assert_eq!(missing.doc.selected_page_id, missing.doc.pages[0].id);
        assert!(!path.exists(), "缺文件读路径不能写盘");
        // 同一份空文档反复读，页身份必须稳定（否则选中页每次重读都换一个 id）。
        let missing_again = load_alarms(&path);
        assert_eq!(missing_again.doc.selected_page_id, missing.doc.selected_page_id);

        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(&path, r#"{ "Version": 1, "SelectedPageId": "x", "Pages": [] }"#).unwrap();
        let bytes = std::fs::read(&path).unwrap();
        let empty = load_alarms(&path);
        assert!(empty.error.is_none());
        assert_eq!(empty.doc.pages.len(), 1);
        assert_eq!(empty.doc.pages[0].name, "日常");
        assert_eq!(empty.doc.selected_page_id, empty.doc.pages[0].id);
        assert_eq!(load_alarms(&path).doc.selected_page_id, empty.doc.selected_page_id);
        assert_eq!(std::fs::read(&path).unwrap(), bytes, "空页读路径不能写盘");

        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 坏 JSON / 未来版本：可用默认文档 + load error，原文件逐字节不动。
    #[test]
    fn alarms_bad_file_keeps_original_bytes()
    {
        let dir = std::env::temp_dir().join(format!(
            "jiwei-alarms-bad-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_nanos())
        ));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(ALARMS_FILE);

        for fixture in [r#"{ "Version": 1, "Pages": ["#, r#"{ "Version": 99, "Pages": [] }"#] {
            std::fs::write(&path, fixture).unwrap();
            let bytes = std::fs::read(&path).unwrap();
            let loaded = load_alarms(&path);
            assert!(loaded.error.is_some(), "应报告读失败：{fixture}");
            assert_eq!(loaded.doc.pages.len(), 1, "坏文件也要给可用文档");
            assert_eq!(loaded.doc.pages[0].name, "日常");
            assert_eq!(std::fs::read(&path).unwrap(), bytes, "坏文件原字节不能动");
        }

        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 单条非法值不拖垮整份；非法 Time 原串保留、未知 Sound 内存回落、坏选中页选第一页。
    #[test]
    fn alarms_tolerates_invalid_values_without_rewriting()
    {
        let dir = std::env::temp_dir().join(format!(
            "jiwei-alarms-values-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_nanos())
        ));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(ALARMS_FILE);
        std::fs::write(
            &path,
            r#"{
                "Version": 1,
                "SelectedPageId": "no-such-page",
                "Pages": [{
                    "Id": "page-a",
                    "Name": "日常",
                    "Alarms": [
                        { "Id": "a1", "Time": "7:00", "Label": "坏时间", "Sound": "不存在", "Enabled": true }
                    ]
                }],
                "LastFired": { "a1": { "Date": "2026-11-01", "Time": "07:00" }, "gone": { "Date": "x", "Time": "y" } }
            }"#,
        )
        .unwrap();
        let bytes = std::fs::read(&path).unwrap();

        let loaded = load_alarms(&path);
        assert!(loaded.error.is_none());
        assert_eq!(loaded.doc.selected_page_id, "page-a");
        let alarm = &loaded.doc.pages[0].alarms[0];
        assert_eq!(alarm.time, "7:00");
        assert!(!alarm.time_valid());
        assert_eq!(alarm.sound, "音效一");
        assert!(loaded.doc.last_fired.contains_key("a1"));
        assert!(!loaded.doc.last_fired.contains_key("gone"));
        assert_eq!(std::fs::read(&path).unwrap(), bytes, "读路径不能改写任何值");

        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 保存前剪掉 `LastFired` 里已删掉的闹钟，其余字段往返。
    #[test]
    fn alarms_save_prunes_last_fired_and_round_trips()
    {
        let dir = std::env::temp_dir().join(format!(
            "jiwei-alarms-save-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .map_or(0, |d| d.as_nanos())
        ));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join(ALARMS_FILE);

        let mut doc = alarms::default_document();
        doc.pages[0].alarms.push(alarms::Alarm {
            id: "a1".to_string(),
            time: "07:00".to_string(),
            label: "起床".to_string(),
            sound: "音效二".to_string(),
            enabled: true,
        });
        doc.last_fired.insert(
            "a1".to_string(),
            alarms::FiredMark { date: "2026-11-01".to_string(), time: "07:00".to_string() },
        );
        doc.last_fired.insert(
            "gone".to_string(),
            alarms::FiredMark { date: "2026-10-01".to_string(), time: "06:00".to_string() },
        );
        save_alarms(&path, &mut doc).unwrap();

        let reloaded = load_alarms(&path);
        assert!(reloaded.error.is_none());
        assert_eq!(reloaded.doc.pages[0].alarms[0].label, "起床");
        assert_eq!(reloaded.doc.pages[0].alarms[0].sound, "音效二");
        assert!(reloaded.doc.last_fired.contains_key("a1"));
        assert!(!reloaded.doc.last_fired.contains_key("gone"));

        let _ = std::fs::remove_dir_all(&dir);
    }

    /// **ADR-0020 的可执行版本**：核心不认识的字段会在整包写回时丢掉。
    ///
    /// 这条钉住的是**当前行为**，不是我们希望的：与外部写入者共享 settings.json 的代价就是
    /// "文件里我们没建模的键会被我们抹掉"。如果哪天给 `AppSettings` 加了 catch-all，
    /// 这条会红——那时应当连同 ADR-0020 一起改，而不是把这条测试删掉。
    #[test]
    fn unmodelled_settings_fields_are_dropped_on_write_back()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-unknown-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("settings.json");
        std::fs::write(
            &path,
            r#"{ "Theme": "Light", "SomeLegacyOnlyField": 42, "SoundSources": ["complete,none"] }"#,
        )
        .unwrap();

        let settings = load_settings(&path).unwrap();
        save_settings(&path, &settings).unwrap();

        let text = std::fs::read_to_string(&path).unwrap();
        assert!(
            !text.contains("SomeLegacyOnlyField"),
            "未建模的字段应当被丢掉（ADR-0020）"
        );
        assert!(text.contains("\"SoundSources\""), "建模过的字段应当留下");
        assert!(text.contains("complete,none"), "建模过的字段的值应当原样留下");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
