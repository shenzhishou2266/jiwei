//! 数据模型：与历史数据 goals.json / sessions.json / settings.json 字段一一对应。
//!
//! 兼容性约定：
//! - JSON 属性名沿用历史数据的 PascalCase；
//! - 枚举在历史数据中序列化为整数，数值与历史声明顺序一致（serde_repr）；
//! - 时间为 ISO 8601 带本地偏移（如 `2026-05-28T01:30:25.5457556+08:00`）；
//! - `Parent` 引用不在本模型中建模，层级关系由树形结构（Children）推导，
//!   兼容层会忽略该字段（见 [`crate::preserve`]）；
//! - 历史数据中的可空字符串（null）反序列化为空字符串，可空时间反序列化为 Option。

use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

use chrono::{DateTime, FixedOffset};
use serde::{Deserialize, Serialize};
use serde_repr::{Deserialize_repr, Serialize_repr};

/// 反序列化辅助：历史数据中的可空字符串 null → 空字符串。
mod de
{
    use serde::{Deserialize, Deserializer};

    use super::{Attachment, AttachmentKind};

    pub fn string<'de, D>(deserializer: D) -> Result<String, D::Error>
    where
        D: Deserializer<'de>,
    {
        let opt: Option<String> = Deserialize::deserialize(deserializer)?;
        Ok(opt.unwrap_or_default())
    }

    pub fn string_vec<'de, D>(deserializer: D) -> Result<Vec<String>, D::Error>
    where
        D: Deserializer<'de>,
    {
        // string[] 元素可为 null（如未初始化时全为 null），逐元素容错为空字符串
        let opt: Option<Vec<Option<String>>> = Deserialize::deserialize(deserializer)?;
        Ok(opt
            .unwrap_or_default()
            .into_iter()
            .map(Option::unwrap_or_default)
            .collect())
    }

    /// `CloseBehavior` 的**宽松**反序列化：只认字符串 `"Exit"`，其余（未知字符串 / 数字 /
    /// null / 缺字段）一律回落成 `"Tray"`，不让整份设置回落默认。
    ///
    /// 磁盘上的原值保留到下一次真正写这个字段——这与"整份设置被重置"是两件事。
    pub fn close_behavior<'de, D>(deserializer: D) -> Result<String, D::Error>
    where
        D: Deserializer<'de>,
    {
        let value: Option<serde_json::Value> = Deserialize::deserialize(deserializer)?;
        Ok(match value {
            Some(serde_json::Value::String(text)) if text == "Exit" => "Exit".to_string(),
            _ => "Tray".to_string(),
        })
    }

    /// 跳过版本号的**宽松**反序列化：非字符串 / null → 空串（空串 = 没跳过）。
    pub fn lenient_string<'de, D>(deserializer: D) -> Result<String, D::Error>
    where
        D: Deserializer<'de>,
    {
        let value: Option<serde_json::Value> = Deserialize::deserialize(deserializer)?;
        Ok(match value {
            Some(serde_json::Value::String(text)) => text,
            _ => String::new(),
        })
    }

    /// 条目的**附件列表**（ADR-0031）：每项 `{"Kind": 0, "Path": "images/x.png"}`。
    ///
    /// 读取**逐项容错**：类别号不认识、路径缺失或为空的那一项被丢掉，不拖垮整份 goals.json。
    /// 这条与"写入时未知类别号直接拒绝"是一对（写入的判据在 FFI 边界，见 `jiwei_timeline_add`）：
    /// 读的一侧必须能打开"别人写的、我还不认识"的文件，否则加第五类就等于让旧版读不了数据。
    ///
    /// **已知代价**（与 ADR-0020 那条同一性质）：被丢掉的那一项在下一次落盘时就不在文件里了
    /// ——goals.json 是整份重写的。要既容错又不丢，得让"未知类别"在模型里活得下去（例如把类别
    /// 存成裸数字），那是加第五类时才值得付的代价，本次不做。
    pub fn attachments<'de, D>(deserializer: D) -> Result<Vec<Attachment>, D::Error>
    where
        D: Deserializer<'de>,
    {
        /// 先按"未经校验的形状"取回来，再逐项决定收不收。
        #[derive(Deserialize)]
        #[serde(rename_all = "PascalCase")]
        struct Item
        {
            #[serde(default)]
            kind: Option<i64>,
            #[serde(default)]
            path: Option<String>,
        }

        let opt: Option<Vec<Option<Item>>> = Deserialize::deserialize(deserializer)?;
        Ok(opt
            .unwrap_or_default()
            .into_iter()
            .flatten()
            .filter_map(|item| {
                let kind = AttachmentKind::from_ffi(i32::try_from(item.kind?).ok()?)?;
                let path = item.path.unwrap_or_default();
                if path.is_empty() {
                    return None;
                }
                Some(Attachment { kind, path })
            })
            .collect())
    }

    // `sound_sources` 是严格的 `Vec<String>`：不进这个模块（那个"数组或 '\n' 连接字符串都认"的
    // 反序列化器已在 ADR-0022 里删掉）。为什么不留兼容、以及写错形状的已知代价，见 ADR-0022 第 3 节；
    // 那条代价有测试钉住（`storage.rs::a_wrong_shaped_sound_sources_fails_the_whole_load`）。
}

/// `SoundSources` 的**初始形态**（ADR-0027 / ADR-0023）：两类项都展开写出来——
///
/// - **三个预设各指向哪个文件**（界面那三个按钮选的是预设，这里决定它响哪个音）；
/// - **四个状态槽各自生效值**（"完成"的内置默认音就是音效四 = `achievement.aac`）。
///
/// **一处定义**：`AppSettings::default()` 用的就是它，而首次运行写出来的那份也是它（ADR-0027）
/// ——所以"代码里的初始状态"与"文件里的初始状态"不可能是两个答案。
pub fn default_sound_sources() -> Vec<String>
{
    vec![
        // 三个预设 → 出厂文件（改这一行就能让某个预设指向别的音，见 ADR-0023）
        "音效一,intro-01.aac".to_string(),
        "音效二,old-church-bell.aac".to_string(),
        "音效三,achievement_s.aac".to_string(),
        // 四个状态槽 → 各自的生效值
        "complete,achievement.aac".to_string(),
        "fail,none".to_string(),
        "pending,none".to_string(),
        "reactivate,none".to_string(),
    ]
}

// ---- 枚举：数值与历史声明顺序一致 ----

/// 目标状态（Active/Completed/Failed/Pending）。
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize_repr, Deserialize_repr)]
#[repr(u8)]
pub enum GoalStatus
{
    #[default]
    Active = 0,
    Completed = 1,
    Failed = 2,
    Pending = 3,
}

impl GoalStatus
{
    /// FFI 边界的整数 → 枚举。
    pub fn from_ffi(value: i32) -> Option<Self>
    {
        match value {
            0 => Some(Self::Active),
            1 => Some(Self::Completed),
            2 => Some(Self::Failed),
            3 => Some(Self::Pending),
            _ => None,
        }
    }
}

/// 目标类型（LongTerm/ShortTerm/Recurring）。
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize_repr, Deserialize_repr)]
#[repr(u8)]
pub enum GoalType
{
    #[default]
    LongTerm = 0,
    ShortTerm = 1,
    Recurring = 2,
}

impl GoalType
{
    /// FFI 边界的整数 → 枚举。
    pub fn from_ffi(value: i32) -> Option<Self>
    {
        match value {
            0 => Some(Self::LongTerm),
            1 => Some(Self::ShortTerm),
            2 => Some(Self::Recurring),
            _ => None,
        }
    }
}

/// 时间线条目分类（Operation/Thought/Question）。
///
/// 四类，**每一类有且只有一个磁盘编号**（见 GLOSSARY.md 与 ADR-0018）：
///
/// | 分类 | 编号 | 谁写的 |
/// | --- | --- | --- |
/// | System | 0 | 只有核心自动写（计时记录、目标状态镜像） |
/// | Record | 1 | 用户 |
/// | Thought | 2 | 用户 |
/// | Decision | 3 | 用户 |
///
/// **编号只增不改**：磁盘上的数字是跨版本、跨客户端的身份，已经发出去的编号永远不再换含义。
/// 加分类只能往后取新号。
///
/// 旧分类（想法=1、问题=2）与新版**重号**，迁移见 [`crate::timeline::migrate_legacy_kinds`]。
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize_repr, Deserialize_repr)]
#[repr(u8)]
pub enum TimelineEntryType
{
    #[default]
    System = 0,
    Record = 1,
    Thought = 2,
    Decision = 3,
}

impl TimelineEntryType
{
    /// FFI 边界的整数 → 分类（未知值报错）。这是**唯一**的整数映射口径，
    /// 界面侧不再各写一份 `match`。
    pub fn from_ffi(value: i32) -> Option<Self>
    {
        match value {
            0 => Some(Self::System),
            1 => Some(Self::Record),
            2 => Some(Self::Thought),
            3 => Some(Self::Decision),
            _ => None,
        }
    }

    /// 分类 → FFI 边界整数（与 `from_ffi` 严格互逆）。
    pub fn to_ffi(self) -> i32
    {
        self as i32
    }
}

/// 会话类型（Focus/Break）。
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize_repr, Deserialize_repr)]
#[repr(u8)]
pub enum SessionType
{
    #[default]
    Focus = 0,
    Break = 1,
}

/// 计时器会话类型（顺序与历史数据一致）。
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize_repr, Deserialize_repr)]
#[repr(u8)]
pub enum TimerSessionType
{
    #[default]
    PomodoroFocus = 0,
    PomodoroBreak = 1,
    Stopwatch = 2,
    Countdown = 3,
}

impl TimerSessionType
{
    /// FFI 边界的整数 → 枚举（未知值报错）。
    pub fn from_ffi(value: i32) -> Option<Self>
    {
        match value {
            0 => Some(Self::PomodoroFocus),
            1 => Some(Self::PomodoroBreak),
            2 => Some(Self::Stopwatch),
            3 => Some(Self::Countdown),
            _ => None,
        }
    }
}

/// 目标状态变更记录。
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "PascalCase", default)]
pub struct StatusChange
{
    pub status: GoalStatus,
    pub timestamp: DateTime<FixedOffset>,
    pub is_final_completion: bool,
}

/// 附件类别（ADR-0031）。**编号只增不改**：磁盘上的数字是跨版本、跨客户端的身份，
/// 已经发出去的编号永远不再换含义（与条目分类、目标状态同一套规矩）。
///
/// 这四类与**条目分类**（[`TimelineEntryType`]）是两套互不相干的编号：前者说"挂上来的是什么
/// 文件"，后者说"这条记录是什么性质"。
///
/// **没有 derive `Deserialize`**：磁盘上的类别号只有一个读取口径，就是下面 [`de::attachments`]
/// 那个**逐项容错**的解析器（它自己按 `from_ffi` 映射）。再挂一个严格的反序列化器，等于同一个
/// 形状有两个宽容度不同的入口——用错了那一个，一条坏项会让整份 goals.json 读不出来。
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize_repr)]
#[repr(u8)]
pub enum AttachmentKind
{
    Image = 0,
    Video = 1,
    /// 应用内录音（自产，落在数据目录的 `recordings/`，见 ADR-0032）。
    Voice = 2,
    /// word / Freeplane 这类别的程序的文件（引用型，只记原路径）。
    Other = 3,
}

impl AttachmentKind
{
    /// FFI 边界的整数 → 类别（未知值报错）。**这是唯一的整数映射口径**。
    pub fn from_ffi(value: i32) -> Option<Self>
    {
        match value {
            0 => Some(Self::Image),
            1 => Some(Self::Video),
            2 => Some(Self::Voice),
            3 => Some(Self::Other),
            _ => None,
        }
    }

    /// 类别 → FFI 边界整数（与 `from_ffi` 严格互逆）。
    pub fn to_ffi(self) -> i32
    {
        self as i32
    }
}

/// 条目上的一个附件：**类别 + 路径**（ADR-0031）。
///
/// 路径的**形状就是来源**（ADR-0032）：数据目录内的相对路径 = 自产（应用可清理），
/// 绝对路径 = 引用（应用永远不删原文件）。来源不是字段，所以不必存、也不会自相矛盾。
///
/// 与 [`AttachmentKind`] 同理：`Deserialize` 只有 [`de::attachments`] 那一个容错口径。
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "PascalCase")]
pub struct Attachment
{
    pub kind: AttachmentKind,
    pub path: String,
}

impl Attachment
{
    /// 一个图片附件（老数据迁移与测试里最常见的那个形状）。
    pub fn image(path: impl Into<String>) -> Self
    {
        Self {
            kind: AttachmentKind::Image,
            path: path.into(),
        }
    }
}

/// 时间线条目。
///
/// `Attachments` 是**新字段**（ADR-0031）：每条附件带类别与路径。旧的 `ImagePathList`
/// **只读不写**——读进来时按"类别=图片"映射进附件列表，写出去一律是新字段。
/// 这条兼容只为了让升级那一刻的历史数据不丢，不是一条要长期维持的形状（ADR-0028）。
#[derive(Debug, Clone, Default, Serialize)]
#[serde(rename_all = "PascalCase")]
pub struct TimelineEntry
{
    pub timestamp: DateTime<FixedOffset>,
    pub content: String,
    #[serde(rename = "Type")]
    pub entry_type: TimelineEntryType,
    pub attachments: Vec<Attachment>,
    /// 条目的稳定身份（分析板活引用用）。
    ///
    /// 新条目创建时生成；编辑只改内容、**不换 id**；旧数据没有这个字段时由
    /// [`crate::timeline::ensure_entry_ids`] 在读入后补一个确定性的 `legacy-` id。
    /// 它**不参与** `timelineRowKey`：行控件的复用仍按内容判，编辑后才会更新。
    pub id: String,
}

/// 新条目的稳定 id。
///
/// 不引入 UUID 依赖：纳秒时间 + 进程内计数器足够；这是单机个人数据，不是分布式主键。
/// 若系统时钟不可用，计数器仍保证同一次运行内不重复。
pub(crate) fn new_timeline_entry_id() -> String
{
    static SEQUENCE: AtomicU64 = AtomicU64::new(0);
    let nanos = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    let seq = SEQUENCE.fetch_add(1, Ordering::Relaxed);
    format!("entry-{nanos:x}-{seq:x}")
}

impl TimelineEntry
{
    /// 新建一条条目：身份在这里生成，调用点不必记得补 id。
    pub fn new(
        timestamp: DateTime<FixedOffset>,
        content: impl Into<String>,
        entry_type: TimelineEntryType,
        attachments: Vec<Attachment>,
    ) -> Self
    {
        Self {
            timestamp,
            content: content.into(),
            entry_type,
            attachments,
            id: new_timeline_entry_id(),
        }
    }

    /// 核心自动写的一条系统条目（状态镜像、计时记录、目标创建）。
    pub fn system(timestamp: DateTime<FixedOffset>, content: impl Into<String>) -> Self
    {
        Self::new(timestamp, content, TimelineEntryType::System, Vec::new())
    }
}

/// 手写反序列化：只为把**旧字段** `ImagePathList` 收进附件列表。
/// serde 的 derive 做不到这件事（它看不见"另一个字段"），而这正是这次迁移的核心行为，
/// 所以宁可手写一份、把它放在模型的同一条注释里，也不放到读取路径上去。
impl<'de> Deserialize<'de> for TimelineEntry
{
    fn deserialize<D>(deserializer: D) -> Result<Self, D::Error>
    where
        D: serde::Deserializer<'de>,
    {
        #[derive(Deserialize, Default)]
        #[serde(rename_all = "PascalCase", default)]
        struct Raw
        {
            timestamp: DateTime<FixedOffset>,
            #[serde(deserialize_with = "de::string")]
            content: String,
            #[serde(rename = "Type")]
            entry_type: TimelineEntryType,
            #[serde(deserialize_with = "de::attachments")]
            attachments: Vec<Attachment>,
            /// 旧的图片字段：**只读**。它不在 `TimelineEntry` 上，因此不可能被写出去。
            #[serde(rename = "ImagePathList", deserialize_with = "de::string_vec")]
            legacy_image_path_list: Vec<String>,
            /// 稳定身份；旧数据没有这个字段时为空，读入后由 `ensure_entry_ids` 补。
            #[serde(deserialize_with = "de::string")]
            id: String,
        }

        let raw = Raw::deserialize(deserializer)?;
        let mut attachments = raw.attachments;
        // 老数据（只有 ImagePathList）：按"类别=图片"读出来。两个字段同时存在时
        // 新字段在前、旧字段按原顺序接在后面——顺序就是添加顺序，读的时候也一样。
        attachments.extend(raw.legacy_image_path_list.into_iter().map(Attachment::image));
        Ok(TimelineEntry {
            timestamp: raw.timestamp,
            content: raw.content,
            entry_type: raw.entry_type,
            attachments,
            id: raw.id,
        })
    }
}

impl TimelineEntry
{
    pub fn has_attachments(&self) -> bool
    {
        !self.attachments.is_empty()
    }
}

/// 目标（层级结构：Children 嵌套，扁平列表中只存根目标）。
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "PascalCase", default)]
pub struct Goal
{
    pub id: String,
    #[serde(deserialize_with = "de::string")]
    pub title: String,
    #[serde(deserialize_with = "de::string")]
    pub description: String,
    #[serde(deserialize_with = "de::string")]
    pub process_analysis: String,
    #[serde(deserialize_with = "de::string")]
    pub result_feedback: String,
    pub status: GoalStatus,
    #[serde(rename = "Type")]
    pub goal_type: GoalType,
    pub children: Vec<Goal>,
    // 历史数据中的 Parent 引用（$ref）不做建模，加载后由树形结构推导。
    pub created_at: DateTime<FixedOffset>,
    pub completed_at: Option<DateTime<FixedOffset>>,
    pub failed_at: Option<DateTime<FixedOffset>>,
    pub pending_at: Option<DateTime<FixedOffset>>,
    pub status_history: Vec<StatusChange>,
    pub updated_at: DateTime<FixedOffset>,
    pub timeline: Vec<TimelineEntry>,
    pub total_elapsed_seconds: i32,
    pub recurring_completion_count: i32,
}

impl Goal
{
    /// 含所有子孙目标的累计秒数。
    pub fn total_duration_including_children(&self) -> i32
    {
        self.total_elapsed_seconds
            + self
                .children
                .iter()
                .map(|c| c.total_duration_including_children())
                .sum::<i32>()
    }

    /// 深度优先收集全部目标（含自身与子孙）。
    pub fn collect_all<'a>(&'a self, out: &mut Vec<&'a Goal>)
    {
        out.push(self);
        for child in &self.children {
            child.collect_all(out);
        }
    }
}

// ---- 目标树规范操作（唯一的树遍历实现；goals_ops/timeline/recorder/sessions 共用）----

/// 按 ID 深度优先查找目标（只读）。
pub fn find_goal<'a>(goals: &'a [Goal], id: &str) -> Option<&'a Goal>
{
    for goal in goals {
        if goal.id == id {
            return Some(goal);
        }
        if let Some(found) = find_goal(&goal.children, id) {
            return Some(found);
        }
    }
    None
}

/// 按 ID 深度优先查找目标（可变；所有变更操作的入口）。
pub fn find_goal_mut<'a>(goals: &'a mut [Goal], id: &str) -> Option<&'a mut Goal>
{
    for goal in goals.iter_mut() {
        if goal.id == id {
            return Some(goal);
        }
        if let Some(found) = find_goal_mut(&mut goal.children, id) {
            return Some(found);
        }
    }
    None
}

/// 查找目标的父目标（树中直接持有它的那个）。
pub fn parent_of<'a>(goals: &'a [Goal], id: &str) -> Option<&'a Goal>
{
    for goal in goals {
        if goal.children.iter().any(|c| c.id == id) {
            return Some(goal);
        }
        if let Some(found) = parent_of(&goal.children, id) {
            return Some(found);
        }
    }
    None
}

/// 收集目标及其全部子孙的 ID（删除目标后清理计时器引用等场景）。
pub fn subtree_ids(goal: &Goal) -> Vec<String>
{
    let mut ids = Vec::new();
    fn collect(goal: &Goal, ids: &mut Vec<String>)
    {
        ids.push(goal.id.clone());
        for child in &goal.children {
            collect(child, ids);
        }
    }
    collect(goal, &mut ids);
    ids
}

/// 收集目标子树的全部 id 与标题（会话清理按"id 或标题"双键匹配，见 sessions 模块）。
pub fn collect_ids_and_titles(
    goal: &Goal,
    ids: &mut std::collections::HashSet<String>,
    titles: &mut std::collections::HashSet<String>,
)
{
    ids.insert(goal.id.clone());
    titles.insert(goal.title.clone());
    for child in &goal.children {
        collect_ids_and_titles(child, ids, titles);
    }
}

/// 会话记录（sessions.json 的元素）。
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "PascalCase", default)]
pub struct SessionRecord
{
    pub id: String,
    pub start_time: DateTime<FixedOffset>,
    pub end_time: DateTime<FixedOffset>,
    pub duration_seconds: i32,
    #[serde(rename = "Type")]
    pub session_type: SessionType,
    pub timer_type: TimerSessionType,
    pub goal_id: Option<String>,
    pub goal_title: Option<String>,
}

/// 应用设置（settings.json）。默认值与历史设置的字段初始值一致。
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "PascalCase", default)]
pub struct AppSettings
{
    #[serde(deserialize_with = "de::string")]
    pub theme: String,
    pub work_duration: i32,
    pub break_duration: i32,
    pub long_break_duration: i32,
    pub sessions_before_long_break: i32,
    pub countdown_default_days: i32,
    pub countdown_default_hours: i32,
    pub countdown_default_minutes: i32,
    pub countdown_default_seconds: i32,
    pub notification_sound_enabled: bool,
    #[serde(deserialize_with = "de::string")]
    pub notification_sound_name: String,
    pub notification_sound_volume: i32,
    /// 提示音**状态槽来源**（每项 `槽位,值`，见 ADR-0019 / ADR-0021 / ADR-0022）。
    ///
    /// **只讲四个目标状态槽**（完成/失败/搁置/重新开始），计时槽不参与——它响什么只由
    /// `notification_sound_name`（唯一真源、不写镜像）决定。每项三种形态之一：
    ///
    /// - **缺项** / `default` = 该槽用内置默认音（完成=音效四，其余=无）；
    /// - `none` = 明确无声音；
    /// - **裸文件名**（如 `aaa.mp3`）= exe 旁 `Resources/audio` 下的这个文件。
    ///
    /// 形状是**字符串数组**（与 `white_noise_states` 一致），**严格按数组反序列化**——旧形状
    /// （ADR-0019~0021 的单个 `'\n'` 连接字符串）不再容忍，理由与代价见 `de` 模块。
    ///
    /// 默认值（`Default`）是**四个槽位各自生效值展开写出来**的初始状态：新用户第一次保存设置时
    /// 文件里就有这四项，看得见有哪些槽、当前各响什么。注意它把"完成槽的默认音是
    /// `achievement.aac`"钉进了文件——以后改音频表，只影响还没写过这个字段的用户。
    ///
    /// 这是一个**用户手写、程序只读**的字段：核心只负责"原样存、原样取"，既不校验槽位名，
    /// 也不校验文件名——也**没有任何写入路径**（ADR-0021）。
    pub sound_sources: Vec<String>,
    pub white_noise_enabled: bool,
    #[serde(deserialize_with = "de::string_vec")]
    pub white_noise_states: Vec<String>,
    #[serde(deserialize_with = "de::string")]
    pub data_storage_path: String,
    pub widget_window_enabled: bool,
    pub widget_window_left: f64,
    pub widget_window_top: f64,
    pub widget_window_topmost: bool,
    pub auto_show_widget_on_minimize: bool,
    /// 旧时间线分类的一次性迁移**跑过了没有**（ADR-0018）。
    ///
    /// 为什么需要这个标记、而不从 goals.json 里推断：旧分类与新版**重号**
    /// （旧 1=想法 / 新 1=记录，旧 2=问题 / 新 2=思考），所以"这条 `2` 是旧问题还是新思考"
    /// **只能由"迁移跑没跑过"回答**，数据本身答不了。曾经用"文件里出现过决策(3)"当判据，
    /// 结果用户数据里本来就有一条决策时整个迁移被跳过，旧问题原样留成 `2`，
    /// 界面上就跑到"思考"那一档去了（`build/tools/test-migration-mixed.py` 复现）。
    ///
    /// 放在 settings.json 而不是 goals.json：goals.json 的根是历史 Preserve 的纯数组
    /// （`$id/$values`），没有放元信息的位置；设置这一侧本来就是"应用级元信息"的家。
    /// 旧版本的客户端读不懂它会忽略，不影响它使用自己的字段。
    pub migrated_legacy_timeline_kinds: bool,
    /// 关闭窗口的行为：`"Tray"`（默认，收进托盘）/ `"Exit"`（完全退出）。
    /// 宽松反序列化见 `de::close_behavior`。
    #[serde(deserialize_with = "de::close_behavior")]
    pub close_behavior: String,
    /// 开机自启的**意图**（注册表实际值另算；两者不一致时启动 reconcile）。
    pub autostart_enabled: bool,
    /// 首次「收进托盘」提示出现过了没有。
    pub tray_hint_shown: bool,
    /// 自动检查更新（旧文件缺这个字段时也默认开）。
    pub auto_check_updates: bool,
    /// 上次检查**开始**的 UTC Unix 秒；0 = 从未。
    pub last_update_attempt_at: i64,
    /// 上次检查**成功**的 UTC Unix 秒；0 = 从未。
    pub last_update_success_at: i64,
    /// 用户跳过的版本号；空 = 没跳过。宽松反序列化见 `de::lenient_string`。
    #[serde(deserialize_with = "de::lenient_string")]
    pub skipped_update_version: String,
    /// 听写用哪一条 ASR（模型目录的 id）；空 = 用目录里的默认项。
    ///
    /// 老文件没有这个字段时走 `Default`（空串），行为与"没有选择 UI"时完全一样。
    /// 目录里查不到这个 id 时由 C++ 侧回落到默认模型，不在这里校验。
    #[serde(deserialize_with = "de::lenient_string")]
    pub asr_model_id: String,
}

impl Default for AppSettings
{
    fn default() -> Self
    {
        Self {
            theme: "Light".to_string(),
            work_duration: 25,
            break_duration: 5,
            long_break_duration: 15,
            sessions_before_long_break: 4,
            countdown_default_days: 0,
            countdown_default_hours: 0,
            countdown_default_minutes: 5,
            countdown_default_seconds: 0,
            notification_sound_enabled: true,
            notification_sound_name: "音效一".to_string(),
            notification_sound_volume: 80,
            // 初始形态：三个预设 → 出厂文件、四个状态槽各自生效值，都展开写出来（见 default_sound_sources()）
            sound_sources: default_sound_sources(),
            white_noise_enabled: false,
            white_noise_states: vec![String::new(); 10],
            data_storage_path: String::new(),
            widget_window_enabled: true,
            widget_window_left: -1.0,
            widget_window_top: -1.0,
            widget_window_topmost: false,
            auto_show_widget_on_minimize: true,
            // 默认**未迁移**：老用户的 settings.json 里没有这个字段，读出来就是 false，
            // 于是启动时那次迁移会跑（那正是需要的）；新装用户跑一次也就置位了。
            migrated_legacy_timeline_kinds: false,
            close_behavior: "Tray".to_string(),
            autostart_enabled: false,
            tray_hint_shown: false,
            // 旧文件没有这个字段时也走这里：自动检查对老用户同样是**开**（ADR-0142）。
            auto_check_updates: true,
            last_update_attempt_at: 0,
            last_update_success_at: 0,
            skipped_update_version: String::new(),
            asr_model_id: String::new(),
        }
    }
}

#[cfg(test)]
mod tests
{
    use super::*;

    #[test]
    fn goal_enums_match_csharp_order()
    {
        assert_eq!(GoalStatus::Completed as u8, 1);
        assert_eq!(GoalType::Recurring as u8, 2);
        assert_eq!(SessionType::Break as u8, 1);
        assert_eq!(TimerSessionType::Countdown as u8, 3);
    }

    /// 时间线四类的磁盘编号是**跨版本契约**（ADR-0018）：0/1/2 三个编号沿用旧版，
    /// 只有"决策"取了新号 3。这条测试是那份契约的可执行版本——改错编号会红。
    #[test]
    fn timeline_kind_numbers_are_frozen()
    {
        assert_eq!(TimelineEntryType::System as u8, 0);
        assert_eq!(TimelineEntryType::Record as u8, 1);
        assert_eq!(TimelineEntryType::Thought as u8, 2);
        assert_eq!(TimelineEntryType::Decision as u8, 3);
    }

    #[test]
    fn timeline_kind_ffi_mapping_is_bijective()
    {
        for kind in [
            TimelineEntryType::System,
            TimelineEntryType::Record,
            TimelineEntryType::Thought,
            TimelineEntryType::Decision,
        ] {
            assert_eq!(TimelineEntryType::from_ffi(kind.to_ffi()), Some(kind));
        }
        // 边界外一律报错，不回退成默认值（静默写错分类比报错难查得多）
        assert_eq!(TimelineEntryType::from_ffi(-1), None);
        assert_eq!(TimelineEntryType::from_ffi(4), None);
    }

    #[test]
    fn duration_includes_descendants()
    {
        let mut child = Goal::default();
        child.total_elapsed_seconds = 60;
        let mut root = Goal::default();
        root.total_elapsed_seconds = 30;
        root.children.push(child);
        assert_eq!(root.total_duration_including_children(), 90);
    }

    #[test]
    fn settings_defaults_are_stable()
    {
        let s = AppSettings::default();
        assert_eq!(s.theme, "Light");
        assert_eq!(s.work_duration, 25);
        assert_eq!(s.break_duration, 5);
        assert_eq!(s.long_break_duration, 15);
        assert_eq!(s.sessions_before_long_break, 4);
        assert_eq!(s.countdown_default_minutes, 5);
        assert_eq!(s.notification_sound_name, "音效一");
        assert_eq!(s.notification_sound_volume, 80);
        assert_eq!(s.widget_window_left, -1.0);
        assert_eq!(s.white_noise_states.len(), 10);
    }
}
