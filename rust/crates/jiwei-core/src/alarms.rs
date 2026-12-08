//! 闹钟文档模型（`alarms.json`）：页 / 闹钟 / 选中页 / 最后触发标记。
//!
//! 读侧刻意**宽容**：文件不存在、页为空、id 缺失或重复、时间不合法、音效不认识，
//! 都仍然给一份可以用的文档；原文件一个字节也不动。真正的校验（页名、上限、时间）在
//! 写事务里，由 FFI 的写操作统一判。

use std::collections::{BTreeMap, HashSet};
use std::cmp::Ordering;

use serde::{Deserialize, Serialize};

use crate::goals_ops::new_id;

pub const ALARMS_VERSION: i32 = 1;
pub const MAX_PAGES: usize = 8;
pub const MAX_ALARMS_PER_PAGE: usize = 20;
pub const SOUND_PRESETS: [&str; 3] = ["音效一", "音效二", "音效三"];
pub const DEFAULT_PAGE_NAME: &str = "日常";
pub const FALLBACK_PAGE_NAME: &str = "未命名";
pub const FALLBACK_SOUND: &str = "音效一";

/// 最后触发标记：**应响日 + 应响时分**（不是实际响的墙钟时刻）。
#[derive(Debug, Clone, Default, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "PascalCase", default)]
pub struct FiredMark
{
    pub date: String,
    pub time: String,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "PascalCase", default)]
pub struct Alarm
{
    pub id: String,
    pub time: String,
    pub label: String,
    pub sound: String,
    pub enabled: bool,
}

impl Alarm
{
    pub fn time_valid(&self) -> bool
    {
        parse_hhmm(&self.time).is_some()
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "PascalCase", default)]
pub struct AlarmPage
{
    pub id: String,
    pub name: String,
    pub enabled: bool,
    pub alarms: Vec<Alarm>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "PascalCase", default)]
pub struct AlarmsDocument
{
    pub version: i32,
    pub selected_page_id: String,
    pub pages: Vec<AlarmPage>,
    pub last_fired: BTreeMap<String, FiredMark>,
}

impl Default for AlarmsDocument
{
    fn default() -> Self
    {
        Self {
            version: ALARMS_VERSION,
            selected_page_id: String::new(),
            pages: Vec::new(),
            last_fired: BTreeMap::new(),
        }
    }
}

impl Default for AlarmPage
{
    fn default() -> Self
    {
        Self {
            id: String::new(),
            name: String::new(),
            enabled: true,
            alarms: Vec::new(),
        }
    }
}

impl Default for Alarm
{
    fn default() -> Self
    {
        Self {
            id: String::new(),
            time: String::new(),
            label: String::new(),
            sound: FALLBACK_SOUND.to_string(),
            enabled: true,
        }
    }
}

/// 严格 `HH:mm`：两位时 + 两位分，00–23 / 00–59。
pub fn parse_hhmm(value: &str) -> Option<(u8, u8)>
{
    let bytes = value.as_bytes();
    if bytes.len() != 5 || bytes[2] != b':' {
        return None;
    }
    let digit = |byte: u8| -> Option<u8> {
        byte.is_ascii_digit().then_some(byte - b'0')
    };
    let hour = digit(bytes[0])? * 10 + digit(bytes[1])?;
    let minute = digit(bytes[3])? * 10 + digit(bytes[4])?;
    if hour > 23 || minute > 59 {
        return None;
    }
    Some((hour, minute))
}

/// 未知音效在内存里回落到音效一；磁盘上的原值在读路径不重写。
pub fn effective_sound(value: &str) -> &str
{
    if SOUND_PRESETS.contains(&value) {
        value
    } else {
        FALLBACK_SOUND
    }
}

/// 默认文档：一页「日常」、总开关开、无闹钟、选中它、LastFired 空。
pub fn default_document() -> AlarmsDocument
{
    default_document_with_id(new_id())
}

/// 指定页 id 的默认文档（缺文件 / 坏文件 / 空页用**路径派生的稳定 id**，
/// 这样同一份空文档反复读不会每次换一个选中页 id）。
pub fn default_document_with_id(page_id: String) -> AlarmsDocument
{
    AlarmsDocument {
        version: ALARMS_VERSION,
        selected_page_id: page_id.clone(),
        pages: vec![AlarmPage {
            id: page_id,
            name: DEFAULT_PAGE_NAME.to_string(),
            enabled: true,
            alarms: Vec::new(),
        }],
        last_fired: BTreeMap::new(),
    }
}

/// 从路径派生一个 GUID 形态的稳定 id（FNV-1a 双种子，只为“同一路径重复读同一个 id”，
/// 不做安全用途）。文件不存在 / 坏文件 / 空页时用它当内存里的默认页身份。
pub fn stable_page_id(path: &str) -> String
{
    fn fnv1a(bytes: &[u8], seed: u64) -> u64
    {
        let mut hash = seed;
        for byte in bytes {
            hash ^= u64::from(*byte);
            hash = hash.wrapping_mul(0x0000_0100_0000_01b3);
        }
        hash
    }
    let first = fnv1a(path.as_bytes(), 0xcbf2_9ce4_8422_2325);
    let second = fnv1a(path.as_bytes(), 0x9e37_79b9_7f4a_7c15);
    let mut hex = format!("{first:016x}{second:016x}").into_bytes();
    hex[12] = b'4';
    hex[16] = b"89ab"[(first & 0x3) as usize];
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

/// 把文档修成**内存里可用**的形状。只改内存，不写盘。
///
/// 返回的字符串是给诊断用的修复说明；调用方目前不展示它们（读路径的
/// `load_error` 只表达“文件读不出来”，不把可修复项当成错误）。
pub fn fixup_alarms(doc: &mut AlarmsDocument) -> Vec<String>
{
    fixup_alarms_with_fallback(doc, &new_id())
}

/// 同 [`fixup_alarms`]，但空页 / 缺失页 id 优先用 `fallback_id`（读路径按路径派生，
/// 保证同一份空文档反复读身份不变）。
pub fn fixup_alarms_with_fallback(doc: &mut AlarmsDocument, fallback_id: &str) -> Vec<String>
{
    let mut warnings = Vec::new();

    if doc.version < 1 {
        doc.version = ALARMS_VERSION;
    }

    let mut page_ids = HashSet::new();
    if doc.pages.is_empty() {
        let page_id = if fallback_id.is_empty() {
            new_id()
        } else {
            fallback_id.to_string()
        };
        doc.pages.push(AlarmPage {
            id: page_id,
            name: DEFAULT_PAGE_NAME.to_string(),
            enabled: true,
            alarms: Vec::new(),
        });
        warnings.push("页为空，已补一页「日常」".to_string());
    }

    let mut fallback_available = !fallback_id.is_empty();
    let mut alarm_ids = HashSet::new();
    for page in &mut doc.pages {
        if page.id.is_empty() || !page_ids.insert(page.id.clone()) {
            let candidate = if fallback_available && !page_ids.contains(fallback_id) {
                fallback_available = false;
                fallback_id.to_string()
            } else {
                new_id()
            };
            page.id = candidate;
            page_ids.insert(page.id.clone());
            warnings.push("页 id 缺失或重复，已重新生成".to_string());
        }
        if page.name.is_empty() {
            page.name = FALLBACK_PAGE_NAME.to_string();
            warnings.push("页名缺失，已回落「未命名」".to_string());
        }
        for alarm in &mut page.alarms {
            if alarm.id.is_empty() || !alarm_ids.insert(alarm.id.clone()) {
                alarm.id = new_id();
                alarm_ids.insert(alarm.id.clone());
                warnings.push("闹钟 id 缺失或重复，已重新生成".to_string());
            }
            let sound = effective_sound(&alarm.sound);
            if sound != alarm.sound {
                alarm.sound = sound.to_string();
                warnings.push("未知音效，已在内存里回落「音效一」".to_string());
            }
        }
    }

    if !doc.pages.iter().any(|page| page.id == doc.selected_page_id) {
        doc.selected_page_id = doc.pages[0].id.clone();
        warnings.push("选中页不存在，已选第一页".to_string());
    }

    let alive: HashSet<&str> = doc
        .pages
        .iter()
        .flat_map(|page| page.alarms.iter().map(|alarm| alarm.id.as_str()))
        .collect();
    let before = doc.last_fired.len();
    // 坏标记（未知 id、非 `YYYY-MM-DD`、非严格 `HH:mm`）只在内存里剪掉：
    // 它们不参与去重，也不跟着下一次保存回写。日期 / 时分是 `mark_fired_many`
    // 同一套判据——读路径宽容，但不把“读不懂的标记”当成已响。
    doc.last_fired.retain(|alarm_id, mark| {
        alive.contains(alarm_id.as_str()) && fired_mark_valid(mark)
    });
    if doc.last_fired.len() != before {
        warnings.push("LastFired 有坏标记，已在内存里剪掉".to_string());
    }

    warnings
}

/// 闹钟在界面上的排序：合法时间按 HH:mm、再按文本、再按 id；非法时间排在后面。
/// 页内顺序因此是确定的（数组顺序不承诺）。
pub fn sorted_alarms(page: &AlarmPage) -> Vec<&Alarm>
{
    let mut alarms: Vec<&Alarm> = page.alarms.iter().collect();
    alarms.sort_by(|left, right| match (parse_hhmm(&left.time), parse_hhmm(&right.time)) {
        (Some(a), Some(b)) => a
            .cmp(&b)
            .then_with(|| left.label.cmp(&right.label))
            .then_with(|| left.id.cmp(&right.id)),
        (Some(_), None) => Ordering::Less,
        (None, Some(_)) => Ordering::Greater,
        (None, None) => left
            .time
            .cmp(&right.time)
            .then_with(|| left.label.cmp(&right.label))
            .then_with(|| left.id.cmp(&right.id)),
    });
    alarms
}

fn page_index(doc: &AlarmsDocument, page_id: &str) -> Option<usize>
{
    doc.pages.iter().position(|page| page.id == page_id)
}

fn alarm_index(doc: &AlarmsDocument, alarm_id: &str) -> Option<(usize, usize)>
{
    doc.pages.iter().enumerate().find_map(|(page_index, page)| {
        page.alarms
            .iter()
            .position(|alarm| alarm.id == alarm_id)
            .map(|alarm_index| (page_index, alarm_index))
    })
}

/// 选中页必须存在；返回核心错误文本。
pub fn set_selected_page(doc: &mut AlarmsDocument, page_id: &str) -> Result<(), String>
{
    let index = page_index(doc, page_id).ok_or_else(|| format!("闹钟页不存在: {page_id}"))?;
    doc.selected_page_id = doc.pages[index].id.clone();
    Ok(())
}

/// 页名：trim 后必填、唯一（精确比较）、最多 16 个 Unicode 字符。
///
/// `renaming` 是改名的页 id：它自己不算重名。返回去掉首尾空白后的名字。
fn validate_page_name(
    doc: &AlarmsDocument,
    name: &str,
    renaming: Option<&str>,
) -> Result<String, String>
{
    let trimmed = name.trim();
    if trimmed.is_empty() {
        return Err("页名不能为空".to_string());
    }
    if trimmed.chars().count() > 16 {
        return Err("页名最多 16 个字".to_string());
    }
    let duplicate = doc.pages.iter().any(|page| {
        page.name == trimmed && renaming.is_none_or(|id| page.id != id)
    });
    if duplicate {
        return Err(format!("已经有同名页「{trimmed}」"));
    }
    Ok(trimmed.to_string())
}

/// 新增页并立即选中（票 03：保存后就是当前页）。返回新页 id。
///
/// 页数上限 8；页名按 [`validate_page_name`] 校验。
pub fn add_page(doc: &mut AlarmsDocument, name: &str) -> Result<String, String>
{
    if doc.pages.len() >= MAX_PAGES {
        return Err(format!("最多 {MAX_PAGES} 个闹钟页"));
    }
    let name = validate_page_name(doc, name, None)?;
    let page = AlarmPage {
        id: new_id(),
        name,
        enabled: true,
        alarms: Vec::new(),
    };
    let id = page.id.clone();
    doc.pages.push(page);
    doc.selected_page_id = id.clone();
    Ok(id)
}

pub fn rename_page(doc: &mut AlarmsDocument, page_id: &str, name: &str) -> Result<(), String>
{
    let index = page_index(doc, page_id).ok_or_else(|| format!("闹钟页不存在: {page_id}"))?;
    let name = validate_page_name(doc, name, Some(page_id))?;
    doc.pages[index].name = name;
    Ok(())
}

pub fn set_page_enabled(doc: &mut AlarmsDocument, page_id: &str, enabled: bool) -> Result<(), String>
{
    let index = page_index(doc, page_id).ok_or_else(|| format!("闹钟页不存在: {page_id}"))?;
    doc.pages[index].enabled = enabled;
    Ok(())
}

/// 删除页：最后一页拒绝；删的是选中页时选**相邻页**（右优先，删最后一页则左）。
pub fn delete_page(doc: &mut AlarmsDocument, page_id: &str) -> Result<(), String>
{
    if doc.pages.len() <= 1 {
        return Err("这是最后一页，不能删除。".to_string());
    }
    let index = page_index(doc, page_id).ok_or_else(|| format!("闹钟页不存在: {page_id}"))?;
    let deleted_selected = doc.selected_page_id == doc.pages[index].id;
    let successor = if index + 1 < doc.pages.len() {
        Some(doc.pages[index + 1].id.clone())
    } else if index > 0 {
        Some(doc.pages[index - 1].id.clone())
    } else {
        None
    };
    doc.pages.remove(index);
    if deleted_selected {
        if let Some(id) = successor {
            doc.selected_page_id = id;
        }
    }
    if page_index(doc, &doc.selected_page_id).is_none() {
        doc.selected_page_id = doc.pages[0].id.clone();
    }
    Ok(())
}

fn validate_time(time: &str) -> Result<(), String>
{
    if parse_hhmm(time).is_none() {
        return Err(format!("时间格式应为 HH:mm: {time}"));
    }
    Ok(())
}

fn validate_sound(sound: &str) -> Result<(), String>
{
    if !SOUND_PRESETS.contains(&sound) {
        return Err(format!("未知音效: {sound}"));
    }
    Ok(())
}

/// 文本可选，但最多 24 个 Unicode 字符（空串合法；显示占位由页面拥有）。
fn validate_label(label: &str) -> Result<(), String>
{
    if label.chars().count() > 24 {
        return Err("文本最多 24 个字".to_string());
    }
    Ok(())
}

/// 新增闹钟，返回新 id。时间 / 文本 / 音效在写侧校验（读侧仍宽容）。
///
/// 每页最多 20 条；并发或手改文件绕过界面时由这里拒绝。
pub fn add_alarm(
    doc: &mut AlarmsDocument,
    page_id: &str,
    time: &str,
    label: &str,
    sound: &str,
    enabled: bool,
) -> Result<String, String>
{
    let index = page_index(doc, page_id).ok_or_else(|| format!("闹钟页不存在: {page_id}"))?;
    if doc.pages[index].alarms.len() >= MAX_ALARMS_PER_PAGE {
        return Err(format!("每页最多 {MAX_ALARMS_PER_PAGE} 条"));
    }
    validate_time(time)?;
    validate_label(label)?;
    validate_sound(sound)?;
    let alarm = Alarm {
        id: new_id(),
        time: time.to_string(),
        label: label.to_string(),
        sound: sound.to_string(),
        enabled,
    };
    let id = alarm.id.clone();
    doc.pages[index].alarms.push(alarm);
    Ok(id)
}

pub fn update_alarm(
    doc: &mut AlarmsDocument,
    alarm_id: &str,
    time: &str,
    label: &str,
    sound: &str,
    enabled: bool,
) -> Result<(), String>
{
    validate_time(time)?;
    validate_label(label)?;
    validate_sound(sound)?;
    let (page_index, alarm_index) =
        alarm_index(doc, alarm_id).ok_or_else(|| format!("闹钟不存在: {alarm_id}"))?;
    let alarm = &mut doc.pages[page_index].alarms[alarm_index];
    alarm.time = time.to_string();
    alarm.label = label.to_string();
    alarm.sound = sound.to_string();
    alarm.enabled = enabled;
    Ok(())
}

pub fn set_alarm_enabled(
    doc: &mut AlarmsDocument,
    alarm_id: &str,
    enabled: bool,
) -> Result<(), String>
{
    let (page_index, alarm_index) =
        alarm_index(doc, alarm_id).ok_or_else(|| format!("闹钟不存在: {alarm_id}"))?;
    doc.pages[page_index].alarms[alarm_index].enabled = enabled;
    Ok(())
}

pub fn delete_alarm(doc: &mut AlarmsDocument, alarm_id: &str) -> Result<(), String>
{
    let (page_index, alarm_index) =
        alarm_index(doc, alarm_id).ok_or_else(|| format!("闹钟不存在: {alarm_id}"))?;
    doc.pages[page_index].alarms.remove(alarm_index);
    doc.last_fired.remove(alarm_id);
    Ok(())
}

/// 一次写入一组「闹钟 id + 各自的应响日 + 应响时分」。
///
/// 合并响铃一组可以跨应响分钟（休眠补响 / 时钟跳变），所以标记不能共用一个时刻。
/// 任一 id 不存在、日期 / 时分不合法 → 整组拒绝（一次事务：要么全写，要么不动）。
pub fn mark_fired_many(
    doc: &mut AlarmsDocument,
    marks: &[(String, String, String)],
) -> Result<(), String>
{
    let alive: HashSet<&str> = doc
        .pages
        .iter()
        .flat_map(|page| page.alarms.iter().map(|alarm| alarm.id.as_str()))
        .collect();
    for (alarm_id, date, time) in marks {
        if !alive.contains(alarm_id.as_str()) {
            return Err(format!("闹钟不存在: {alarm_id}"));
        }
        if date.len() != 10
            || chrono::NaiveDate::parse_from_str(date, "%Y-%m-%d").is_err()
        {
            return Err(format!("应响日不合法: {date}"));
        }
        if parse_hhmm(time).is_none() {
            return Err(format!("应响时分不合法: {time}"));
        }
    }
    for (alarm_id, date, time) in marks {
        doc.last_fired.insert(
            alarm_id.clone(),
            FiredMark { date: date.clone(), time: time.clone() },
        );
    }
    Ok(())
}

/// 标记合法：`YYYY-MM-DD` + 严格 `HH:mm`（与 `mark_fired_many` 同一套判据）。
fn fired_mark_valid(mark: &FiredMark) -> bool
{
    mark.date.len() == 10
        && chrono::NaiveDate::parse_from_str(&mark.date, "%Y-%m-%d").is_ok()
        && parse_hhmm(&mark.time).is_some()
}

/// 保存前剪掉已不存在的闹钟 id 与坏标记（`LastFired` 只服务去重，不跟着历史无限长大）。
pub fn prune_last_fired(doc: &mut AlarmsDocument)
{
    let alive: HashSet<&str> = doc
        .pages
        .iter()
        .flat_map(|page| page.alarms.iter().map(|alarm| alarm.id.as_str()))
        .collect();
    doc.last_fired
        .retain(|alarm_id, mark| alive.contains(alarm_id.as_str()) && fired_mark_valid(mark));
}

#[cfg(test)]
mod tests
{
    use super::*;

    #[test]
    fn strict_time_parser_accepts_only_two_digit_hh_mm()
    {
        assert_eq!(parse_hhmm("00:00"), Some((0, 0)));
        assert_eq!(parse_hhmm("07:05"), Some((7, 5)));
        assert_eq!(parse_hhmm("23:59"), Some((23, 59)));
        for bad in ["7:00", "07:5", "24:00", "23:60", "07-00", "", "0700", "07:0a"] {
            assert_eq!(parse_hhmm(bad), None, "{bad}");
        }
    }

    #[test]
    fn default_document_is_one_enabled_page()
    {
        let doc = default_document();
        assert_eq!(doc.version, ALARMS_VERSION);
        assert_eq!(doc.pages.len(), 1);
        assert_eq!(doc.pages[0].name, "日常");
        assert!(doc.pages[0].enabled);
        assert!(doc.pages[0].alarms.is_empty());
        assert_eq!(doc.selected_page_id, doc.pages[0].id);
    }

    #[test]
    fn fixup_repairs_ids_names_sounds_and_selected_page_in_memory()
    {
        let mut doc = AlarmsDocument {
            version: 0,
            selected_page_id: "missing-page".to_string(),
            pages: vec![
                AlarmPage {
                    id: String::new(),
                    name: String::new(),
                    enabled: true,
                    alarms: vec![
                        Alarm {
                            id: "same".to_string(),
                            time: "7:00".to_string(),
                            label: String::new(),
                            sound: "不存在".to_string(),
                            enabled: true,
                        },
                        Alarm {
                            id: "same".to_string(),
                            time: "08:00".to_string(),
                            label: "起床".to_string(),
                            sound: "音效二".to_string(),
                            enabled: false,
                        },
                    ],
                },
                AlarmPage {
                    id: String::new(),
                    name: "休闲".to_string(),
                    enabled: false,
                    alarms: Vec::new(),
                },
            ],
            last_fired: BTreeMap::new(),
        };
        let warnings = fixup_alarms(&mut doc);
        assert!(!warnings.is_empty());
        assert_eq!(doc.version, ALARMS_VERSION);
        assert_eq!(doc.pages[0].name, "未命名");
        assert_eq!(doc.pages[0].alarms[0].sound, "音效一");
        assert_eq!(doc.pages[0].alarms[0].time, "7:00"); // 原串保留
        assert!(!doc.pages[0].alarms[0].time_valid());
        assert!(doc.pages[0].alarms[1].time_valid());
        assert_eq!(doc.selected_page_id, doc.pages[0].id);
        let unique: HashSet<&str> = doc
            .pages
            .iter()
            .flat_map(|page| page.alarms.iter().map(|alarm| alarm.id.as_str()))
            .collect();
        assert_eq!(unique.len(), 2);
    }

    #[test]
    fn fixup_prunes_unknown_and_malformed_last_fired_marks()
    {
        let mut doc = default_document();
        let page = doc.pages[0].id.clone();
        let id = add_alarm(&mut doc, &page, "07:00", "", "音效一", true).expect("闹钟");
        doc.last_fired.insert(
            id.clone(),
            FiredMark { date: "2026-11-02".into(), time: "07:00".into() },
        );
        // 未知 id、坏日期、坏时分都只在内存里剪掉；合法标记保留。
        doc.last_fired.insert(
            "gone".into(),
            FiredMark { date: "2026-11-02".into(), time: "07:00".into() },
        );
        doc.last_fired.insert(
            "bad-date".into(),
            FiredMark { date: "2026-13-01".into(), time: "07:00".into() },
        );
        doc.last_fired.insert(
            "bad-time".into(),
            FiredMark { date: "2026-11-02".into(), time: "7:00".into() },
        );
        let warnings = fixup_alarms(&mut doc);
        assert!(warnings.iter().any(|warning| warning.contains("LastFired")));
        assert_eq!(doc.last_fired.len(), 1);
        assert!(doc.last_fired.contains_key(&id));

        // 保存前的剪枝用同一套判据：合法 id + 合法标记才留下。
        let mut doc = AlarmsDocument {
            version: ALARMS_VERSION,
            selected_page_id: "p".into(),
            pages: vec![AlarmPage {
                id: "p".into(),
                name: "日常".into(),
                enabled: true,
                alarms: vec![Alarm { id: "a".into(), time: "07:00".into(), ..Default::default() }],
            }],
            last_fired: BTreeMap::from([
                ("a".to_string(), FiredMark { date: "2026-11-02".into(), time: "07:00".into() }),
                ("a-bad".to_string(), FiredMark { date: "2026-11-02".into(), time: "7:00".into() }),
            ]),
        };
        prune_last_fired(&mut doc);
        assert_eq!(doc.last_fired.len(), 1);
        assert!(doc.last_fired.contains_key("a"));
    }

    #[test]
    fn sorting_is_time_then_label_then_id_with_invalid_last()
    {
        let page = AlarmPage {
            id: "p".to_string(),
            name: "日常".to_string(),
            enabled: true,
            alarms: vec![
                Alarm { id: "c".into(), time: "08:00".into(), label: "乙".into(), ..Default::default() },
                Alarm { id: "b".into(), time: "07:00".into(), label: "乙".into(), ..Default::default() },
                Alarm { id: "a".into(), time: "07:00".into(), label: "甲".into(), ..Default::default() },
                Alarm { id: "d".into(), time: "7:00".into(), label: "坏".into(), ..Default::default() },
            ],
        };
        let ids: Vec<&str> = sorted_alarms(&page).iter().map(|alarm| alarm.id.as_str()).collect();
        assert_eq!(ids, vec!["b", "a", "c", "d"]);
    }

    fn three_pages() -> AlarmsDocument
    {
        AlarmsDocument {
            version: ALARMS_VERSION,
            selected_page_id: "b".to_string(),
            pages: ["a", "b", "c"]
                .into_iter()
                .map(|id| AlarmPage {
                    id: id.to_string(),
                    name: id.to_string(),
                    enabled: true,
                    alarms: Vec::new(),
                })
                .collect(),
            last_fired: BTreeMap::new(),
        }
    }

    #[test]
    fn add_page_appends_and_selects_it()
    {
        let mut doc = default_document();
        let id = add_page(&mut doc, "休闲").expect("新增页");
        assert_eq!(doc.pages.last().map(|page| page.id.as_str()), Some(id.as_str()));
        assert_eq!(doc.selected_page_id, id);
    }

    #[test]
    fn delete_selected_page_picks_right_then_left()
    {
        let mut doc = three_pages();
        delete_page(&mut doc, "b").expect("删中间页");
        assert_eq!(doc.selected_page_id, "c", "删选中页优先选右侧相邻页");

        delete_page(&mut doc, "c").expect("删最后一页");
        assert_eq!(doc.selected_page_id, "a", "删最后一页选左侧相邻页");
    }

    #[test]
    fn delete_page_rejects_the_last_page()
    {
        let mut doc = default_document();
        let selected = doc.selected_page_id.clone();
        assert!(delete_page(&mut doc, &selected).is_err());
        assert_eq!(doc.pages.len(), 1);
    }

    #[test]
    fn page_names_are_trimmed_required_unique_and_at_most_16_chars()
    {
        let mut doc = default_document();
        assert_eq!(add_page(&mut doc, "   ").unwrap_err(), "页名不能为空");
        assert_eq!(
            add_page(&mut doc, &"页".repeat(17)).unwrap_err(),
            "页名最多 16 个字"
        );
        assert_eq!(
            add_page(&mut doc, "日常").unwrap_err(),
            "已经有同名页「日常」"
        );
        assert_eq!(
            add_page(&mut doc, " 日常 ").unwrap_err(),
            "已经有同名页「日常」"
        );

        let id = add_page(&mut doc, "  休闲  ").expect("新增页");
        assert_eq!(doc.pages.last().unwrap().name, "休闲", "落盘名字去掉首尾空白");
        assert_eq!(
            add_page(&mut doc, "休闲").unwrap_err(),
            "已经有同名页「休闲」"
        );

        // 改成自己的名字不算重名；改成别人的名字才算。
        rename_page(&mut doc, &id, "休闲").expect("改成同名");
        assert_eq!(
            rename_page(&mut doc, &id, "日常").unwrap_err(),
            "已经有同名页「日常」"
        );
        rename_page(&mut doc, &id, &"字".repeat(16)).expect("16 个字合法");
        assert_eq!(
            rename_page(&mut doc, &id, &"字".repeat(17)).unwrap_err(),
            "页名最多 16 个字"
        );
    }

    #[test]
    fn page_count_is_capped_at_eight()
    {
        let mut doc = default_document();
        for index in 2..=MAX_PAGES {
            add_page(&mut doc, &format!("新页 {index}")).expect("未到上限");
        }
        assert_eq!(doc.pages.len(), MAX_PAGES);
        assert_eq!(
            add_page(&mut doc, "第九页").unwrap_err(),
            format!("最多 {MAX_PAGES} 个闹钟页")
        );
        assert_eq!(doc.pages.len(), MAX_PAGES);
    }

    #[test]
    fn alarm_count_and_label_length_are_capped()
    {
        let mut doc = default_document();
        let page = doc.pages[0].id.clone();
        for minute in 0..MAX_ALARMS_PER_PAGE {
            add_alarm(&mut doc, &page, &format!("07:{minute:02}"), "", "音效一", true)
                .expect("未到上限");
        }
        assert_eq!(doc.pages[0].alarms.len(), MAX_ALARMS_PER_PAGE);
        assert_eq!(
            add_alarm(&mut doc, &page, "08:00", "", "音效一", true).unwrap_err(),
            format!("每页最多 {MAX_ALARMS_PER_PAGE} 条")
        );

        let id = doc.pages[0].alarms[0].id.clone();
        assert_eq!(
            update_alarm(&mut doc, &id, "07:00", &"文".repeat(25), "音效一", true).unwrap_err(),
            "文本最多 24 个字"
        );
        update_alarm(&mut doc, &id, "07:00", &"文".repeat(24), "音效一", true)
            .expect("24 个字合法");
        assert_eq!(doc.pages[0].alarms[0].label, "文".repeat(24));
    }

    #[test]
    fn alarm_writes_validate_time_and_sound_but_keep_ids()
    {
        let mut doc = three_pages();
        assert!(add_alarm(&mut doc, "a", "7:00", "", "音效一", true).is_err());
        assert!(add_alarm(&mut doc, "a", "07:00", "", "未知", true).is_err());
        let id = add_alarm(&mut doc, "a", "07:00", "", "音效一", false).expect("新增闹钟");
        assert_eq!(doc.pages[0].alarms.len(), 1);
        assert!(!doc.pages[0].alarms[0].enabled, "新增时启用开关要落盘");
        update_alarm(&mut doc, &id, "08:30", "起床", "音效二", true).expect("更新闹钟");
        assert_eq!(doc.pages[0].alarms[0].id, id, "编辑不换 id");
        assert_eq!(doc.pages[0].alarms[0].time, "08:30");
        assert_eq!(doc.pages[0].alarms[0].label, "起床");
        assert!(doc.pages[0].alarms[0].enabled, "编辑时启用开关要落盘");
        set_alarm_enabled(&mut doc, &id, false).expect("关单条");
        assert!(!doc.pages[0].alarms[0].enabled);
        delete_alarm(&mut doc, &id).expect("删除闹钟");
        assert!(doc.pages[0].alarms.is_empty());
    }

    #[test]
    fn mark_fired_many_records_each_own_due_date_and_time()
    {
        let mut doc = three_pages();
        let first = add_alarm(&mut doc, "a", "06:59", "起床", "音效一", true).expect("第一条");
        let second = add_alarm(&mut doc, "a", "07:00", "开会", "音效二", true).expect("第二条");
        mark_fired_many(
            &mut doc,
            &[
                (first.clone(), "2026-11-01".to_string(), "06:59".to_string()),
                (second.clone(), "2026-11-02".to_string(), "07:00".to_string()),
            ],
        )
        .expect("整组写入");

        assert_eq!(doc.last_fired[&first].date, "2026-11-01");
        assert_eq!(doc.last_fired[&first].time, "06:59");
        assert_eq!(doc.last_fired[&second].date, "2026-11-02");
        assert_eq!(doc.last_fired[&second].time, "07:00");
    }

    #[test]
    fn mark_fired_many_rejects_unknown_or_bad_marks_without_writing()
    {
        let mut doc = three_pages();
        let id = add_alarm(&mut doc, "a", "07:00", "", "音效一", true).expect("闹钟");
        assert!(mark_fired_many(
            &mut doc,
            &[(id.clone(), "2026-11-02".to_string(), "07:00".to_string())],
        )
        .is_ok());
        let before = doc.last_fired.clone();

        assert!(mark_fired_many(
            &mut doc,
            &[
                (id.clone(), "2026-11-03".to_string(), "07:00".to_string()),
                ("gone".to_string(), "2026-11-03".to_string(), "07:00".to_string()),
            ],
        )
        .is_err());
        assert_eq!(doc.last_fired, before, "整组拒绝时一条也不写");

        assert!(mark_fired_many(
            &mut doc,
            &[(id.clone(), "2026-13-01".to_string(), "07:00".to_string())],
        )
        .is_err());
        assert!(mark_fired_many(
            &mut doc,
            &[(id, "2026-11-03".to_string(), "7:00".to_string())],
        )
        .is_err());
        assert_eq!(doc.last_fired, before);
    }
}
