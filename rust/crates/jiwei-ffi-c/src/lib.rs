//! 积微 FFI（C ABI）边界层。
//!
//! 面向 C++ 宿主暴露稳定的 C 接口。约定：
//! - 所有导出函数 `#[unsafe(no_mangle)] extern "C"`；
//! - 返回的字符串为 UTF-8；静态串无需释放，其余用 `jiwei_string_free` 释放；
//! - 失败约定：返回 NULL / 0 / -1（按函数而定），错误详情经 `jiwei_last_error` 获取；
//! - 句柄一律由对应 `*_free` 释放，NULL 安全；
//! - 对应头文件 `include/jiwei_ffi.h` 手写维护，接口增多后再引入 cbindgen。

use std::ffi::{c_char, CStr, CString};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};

use jiwei_core::alarms::{Alarm, AlarmPage, AlarmsDocument};
use jiwei_core::model::{
    AppSettings, Attachment, AttachmentKind, Goal, SessionRecord, TimelineEntry, TimerSessionType,
};
use jiwei_core::recorder;
use jiwei_core::stats::{self, DayStats, ReportStats};
use jiwei_core::storage;
use jiwei_core::timeline;
use jiwei_core::timer::{GeneralTimer, PomodoroTimer};

// ---- 错误传递：线程本地的最近一次错误 ----

thread_local! {
    static LAST_ERROR: std::cell::RefCell<Option<CString>> =
        const { std::cell::RefCell::new(None) };
}

fn set_last_error(message: impl Into<String>)
{
    // C 侧按 NUL 结尾读取：存 CString 而不是裸 String（String 的缓冲不保证有结尾 0）。
    let text = message.into();
    let message = CString::new(text.clone())
        .unwrap_or_else(|_| CString::new(text.replace('\0', "")).expect("去掉 NUL 后合法"));
    LAST_ERROR.with(|slot| *slot.borrow_mut() = Some(message));
}

/// 最近一次 FFI 错误详情（线程本地；指针在下一次 FFI 调用前有效）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_last_error() -> *const c_char
{
    LAST_ERROR.with(|slot| {
        slot.borrow().as_ref().map_or(std::ptr::null(), |text| text.as_ptr())
    })
}

// ---- 版本与链路自检 ----

/// 版本描述串（静态存储期，NUL 结尾，无需释放）。
const VERSION_MESSAGE: &str = concat!("jiwei-core ", env!("CARGO_PKG_VERSION"), " (Rust FFI)\0");

/// 返回核心库版本描述串。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_version() -> *const c_char
{
    VERSION_MESSAGE.as_ptr() as *const c_char
}

/// FFI 链路自检：返回 a + b。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_add(a: i32, b: i32) -> i32
{
    a.wrapping_add(b)
}

// ---- 工具 ----

unsafe fn path_from_c(path: *const c_char) -> Result<PathBuf, String>
{
    if path.is_null() {
        return Err("路径为空".to_string());
    }
    // SAFETY: 调用方保证 path 指向 NUL 结尾的字符串
    let cstr = unsafe { CStr::from_ptr(path) };
    cstr.to_str()
        .map(PathBuf::from)
        .map_err(|_| "路径不是有效 UTF-8".to_string())
}

fn string_to_c(text: &str) -> *mut c_char
{
    match CString::new(text) {
        Ok(cstring) => cstring.into_raw(),
        Err(_) => std::ptr::null_mut(),
    }
}

/// Rust 字符串 → NUL 结尾的 C 指针，**所有权转移给调用方**（`CString::into_raw`，
/// 由持有它的句柄负责最终释放）。
///
/// 批次结构体里的字符串字段用它：指针生命周期与句柄相同，调用方**不得**对它调
/// `jiwei_string_free`（那是句柄的事）。含内嵌 NUL 时返回 NULL——与旧 getter 的失败
/// 分支一致；扁平行字段来自 JSON，正常不会有内嵌 NUL。
fn c_string_ref(text: &str) -> *const c_char
{
    match CString::new(text) {
        Ok(cstring) => cstring.into_raw(),
        Err(_) => std::ptr::null(),
    }
}

/// C 字符串 → Rust String。安全前提：指针非空且指向 NUL 结尾的 UTF-8 串
/// （导出接口按约定如此；NULL 的语义由调用点先行判断，如 name 为 NULL 表示不变）。
unsafe fn c_to_string(text: *const c_char) -> String
{
    // SAFETY: 调用方保证 text 非空且以 NUL 结尾
    unsafe { CStr::from_ptr(text) }.to_string_lossy().into_owned()
}

/// 变更类导出的句柄解引用（C ABI 的 const 指针 → 可变引用）。
/// 安全前提：宿主单线程、同一句柄无并发访问（C++ 侧保证，与互斥注册表同一契约）。
unsafe fn mut_ref<'a, T>(handle: *const T) -> Option<&'a mut T>
{
    // SAFETY: 调用方保证唯一访问
    unsafe { (handle as *mut T).as_mut() }
}

// ---- FFI 样板宏家族：getter 与变更操作的统一形状 ----
//
// 约 90 个导出的实现都由这三族宏生成/吸收；语义一律是"空句柄/越界 → 默认值"。
// 新增导出优先用宏声明，不再手抄判空/取值/错误包装（口径漂移与样板膨胀都出在这）。

/// 无下标 getter：空句柄返回 $default，命中返回 |$h| 表达式。
macro_rules! value_getter
{
    ($(#[$doc:meta])* $name:ident, $handle:ty, $ret:ty, $default:expr, |$h:ident| $value:expr) => {
        $(#[$doc])*
        #[unsafe(no_mangle)]
        pub extern "C" fn $name(handle: *const $handle) -> $ret
        {
            // SAFETY: 句柄由对应的 load/new 函数创建
            match unsafe { handle.as_ref() } {
                Some($h) => $value,
                None => $default,
            }
        }
    };
}

/// 索引 getter：空句柄/越界返回 $default，命中返回 |$item| 表达式。
/// $rows 可以是多级字段路径（如 report.goals）。
macro_rules! index_getter
{
    ($(#[$doc:meta])* $name:ident, $handle:ty, $($rows:ident).+, $ret:ty, $default:expr, |$item:ident| $value:expr) => {
        $(#[$doc])*
        #[unsafe(no_mangle)]
        pub extern "C" fn $name(handle: *const $handle, index: i32) -> $ret
        {
            // SAFETY: 句柄由对应的 load 函数创建
            unsafe { handle.as_ref() }
                .and_then(|h| h.$($rows).+.get(index.max(0) as usize))
                .map_or($default, |$item| $value)
        }
    };
}

/// 变更类导出：闭包体返回 Result<(), String>；成功 1，失败 0 且错误进 last_error。
macro_rules! ffi_action
{
    ($($body:tt)*) => {
        {
            let result = (|| -> Result<(), String> { $($body)* })();
            match result {
                Ok(()) => 1,
                Err(e) => {
                    set_last_error(e);
                    0
                }
            }
        }
    };
}

/// 快照加载导出：闭包体返回 Result<T, String>；成功装箱返回句柄，失败 NULL。
macro_rules! ffi_boxed
{
    ($handle:ty, $($body:tt)*) => {
        {
            let result = (|| -> Result<$handle, String> { $($body)* })();
            match result {
                Ok(handle) => Box::into_raw(Box::new(handle)),
                Err(e) => {
                    set_last_error(e);
                    std::ptr::null_mut()
                }
            }
        }
    };
}

// ---- 设置 ----

/// settings.json 的指纹：mtime 纳秒 + 文件大小 + 内容哈希。
///
/// mtime + 大小与 `TimelineWindow::dataStamp()` 同一套口径（便宜的文件属性读）。额外的
/// 内容哈希是为了兜住 **NTFS 的 100ns 时间粒度**：同一刻度内连写两次会让 mtime 与大小
/// 都不变，只靠属性就会漏掉一次外部改动——而"漏掉"是静默的正确性问题，不是性能问题。
/// settings.json 只有几百字节，读它并哈希一遍的成本可以忽略。
fn settings_stamp(path: &Path) -> (i64, u64, u64)
{
    // FNV-1a 64：这里只用来判"一样不一样"，不用于安全用途。
    fn hash(bytes: &[u8]) -> u64
    {
        let mut h: u64 = 0xcbf2_9ce4_8422_2325;
        for byte in bytes {
            h ^= u64::from(*byte);
            h = h.wrapping_mul(0x0000_0100_0000_01b3);
        }
        h
    }
    match (std::fs::metadata(path), std::fs::read(path)) {
        (Ok(metadata), Ok(bytes)) => {
            let nanos = metadata
                .modified()
                .ok()
                .and_then(|time| time.duration_since(std::time::UNIX_EPOCH).ok())
                .map_or(0, |since| since.as_nanos() as i64);
            (nanos, metadata.len(), hash(&bytes))
        }
        // 文件不存在（首次运行/被删）：用 mtime 永不取到的哨兵值，
        // 这样它在本次进程里再次出现时一定判定为"变了"。
        _ => (i64::MIN, 0, 0),
    }
}

pub struct SettingsHandle
{
    settings: AppSettings,
    path: PathBuf,
    /// 上次读到/写到磁盘时该文件的指纹；用于 `jiwei_settings_refresh` 的惰性重读。
    stamp: (i64, u64, u64),
}

impl SettingsHandle
{
    fn load(path: &Path) -> Result<Self, String>
    {
        let settings = storage::load_settings(path)?;
        Ok(Self {
            settings,
            path: path.to_path_buf(),
            stamp: settings_stamp(path),
        })
    }

    /// 应用一次设置改动并落盘，**只影响这次真正改到的字段**。
    ///
    /// 为什么不能整包写回：本句柄可能在页面构造时加载、之后长期持有（设置页就是这种用法），
    /// 而同一个 settings.json 还有别的写入者——小组件拖完窗口用另一个句柄存位置。直接写回
    /// 内存里的整包快照，会把别人后写的字段回退成本句柄加载时的旧值（"拖好小组件位置、
    /// 再去设置页改任意一项，位置被还原"就是这个原因）。
    ///
    /// 做法：先把改动应用到内存快照（getter 立刻读到新值），再把同一个改动重放到
    /// **磁盘上的最新内容**上写回。读不到文件（首次运行/文件被删）时退回内存快照。
    fn update<F>(&mut self, apply: F) -> Result<(), String>
    where
        F: Fn(&mut AppSettings),
    {
        apply(&mut self.settings);
        let mut latest = storage::load_settings(&self.path).unwrap_or_else(|_| self.settings.clone());
        apply(&mut latest);
        storage::save_settings(&self.path, &latest)?;
        // 落盘后把内存快照对齐到"磁盘真实内容"。
        //
        // 此前只改 `self.settings` 里那一个字段，其余字段停在加载时的值上：另一个句柄
        // （客户端 / 小组件位置）写过的字段，本句柄读到的仍是旧值，而设置页会拿这些
        // 旧值当"当前已保存值"回退非法输入、甚至在下次保存时按旧值写回。
        self.settings = latest;
        self.stamp = settings_stamp(&self.path);
        Ok(())
    }

    /// 磁盘内容变了才重读（指纹未变则什么都不做）。
    ///
    /// **C++ 侧现在不再调它**（`jiwei_settings_refresh` 的调用点在第八轮被删掉了）：
    /// "设置文件变了没有"改由 C++ 的 `data/DataChange`（同一套 mtime + size + 内容哈希口径）
    /// 统一判定，并驱动 `Settings::reload()`。留着这个入口是为了**非 Qt 的消费方**——
    /// 它们没有那个监视器，还需要一个"按指纹惰性重读"的办法。
    /// 句柄不存在（NULL）时返回 0。
    fn refresh(&mut self) -> bool
    {
        let stamp = settings_stamp(&self.path);
        if stamp == self.stamp {
            return false;
        }
        if let Ok(settings) = storage::load_settings(&self.path) {
            self.settings = settings;
            self.stamp = stamp;
            return true;
        }
        false
    }
}

/// 惰性重读：settings.json 的指纹与上次读到时不同才重新加载。返回值表示是否真的重读了。
/// 每次取用设置前调一次即可——未变时只是一次文件属性读（不解析 JSON）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_refresh(handle: *mut SettingsHandle) -> i32
{
    // SAFETY: 句柄由 jiwei_settings_load 创建
    match unsafe { mut_ref(handle) } {
        Some(handle) => i32::from(handle.refresh()),
        None => 0,
    }
}

/// 设置快照（一次性取回全部标量字段）。
///
/// 为什么是宽值结构体而不是句柄：这些字段都是定宽标量，按值返回不需要任何所有权约定
/// （没有东西要释放），C++ 侧也就不必新增 RAII 守卫。行为对标 `GoalRepository::rowAt`
/// 装配 `GoalRow` 的那一层——把"逐个 getter 调 20 次"收成一次调用。
///
/// 字符串字段（theme / notification sound name / data storage path）不在这里：
/// 它们是变长 UTF-8，按值放进结构体就得引入所有权约定，改为经
/// `jiwei_settings_snapshot_text` 取，且一律是"用户动作节奏"的读取。
#[repr(C)]
pub struct SettingsSnapshot
{
    /// theme == "Dark"；字符串比较留在核心（ADR-0003 呈现口径归核心）。
    pub theme_is_dark: i32,
    pub work_duration: i32,
    pub break_duration: i32,
    pub long_break_duration: i32,
    pub sessions_before_long_break: i32,
    pub countdown_default_days: i32,
    pub countdown_default_hours: i32,
    pub countdown_default_minutes: i32,
    pub countdown_default_seconds: i32,
    pub notification_sound_enabled: i32,
    pub notification_sound_volume: i32,
    pub white_noise_enabled: i32,
    pub widget_window_enabled: i32,
    pub widget_window_topmost: i32,
    pub auto_show_widget_on_minimize: i32,
    /// 旧时间线分类的一次性迁移跑过没有（ADR-0018）。调用方据此决定要不要调
    /// `jiwei_goals_migrate_timeline_kinds`——**判据必须来自这个标记，不能从 goals.json
    /// 的形状推断**（两代编号重号，数据答不了）。
    pub migrated_legacy_timeline_kinds: i32,
    pub widget_window_left: f64,
    pub widget_window_top: f64,
    /// 关闭窗口行为（0 = Tray，1 = Exit）。
    pub close_behavior: i32,
    pub autostart_enabled: i32,
    pub tray_hint_shown: i32,
    pub auto_check_updates: i32,
    /// 上次检查开始 / 成功的 UTC Unix 秒；0 = 从未。放在末尾，避免改动已有字段偏移。
    pub last_update_attempt_at: i64,
    pub last_update_success_at: i64,
}

/// 快照字段编号（给 `jiwei_settings_snapshot_text`；标量字段走结构体，不需编号）。
pub const SETTINGS_TEXT_NOTIFICATION_NAME: i32 = 0;
pub const SETTINGS_TEXT_DATA_STORAGE_PATH: i32 = 1;
/// 提示音槽位来源（`'\n'` 连接的 `槽位,来源`，见 ADR-0019）。
pub const SETTINGS_TEXT_SOUND_SOURCES: i32 = 2;
/// 用户跳过的更新版本号（空串 = 没跳过）。编号**只追加**，0–2 不动。
pub const SETTINGS_TEXT_SKIPPED_UPDATE_VERSION: i32 = 3;
/// 听写选中的 ASR 模型 id（空串 = 用目录默认项）。编号只追加。
pub const SETTINGS_TEXT_ASR_MODEL_ID: i32 = 4;

/// 取快照。句柄为 NULL 时返回全零结构体（对应各 getter 的 -1/0 默认值语义）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_snapshot(handle: *const SettingsHandle) -> SettingsSnapshot
{
    let zero = SettingsSnapshot {
        theme_is_dark: 0,
        work_duration: 0,
        break_duration: 0,
        long_break_duration: 0,
        sessions_before_long_break: 0,
        countdown_default_days: 0,
        countdown_default_hours: 0,
        countdown_default_minutes: 0,
        countdown_default_seconds: 0,
        notification_sound_enabled: 0,
        notification_sound_volume: 0,
        white_noise_enabled: 0,
        widget_window_enabled: 0,
        widget_window_topmost: 0,
        auto_show_widget_on_minimize: 0,
        migrated_legacy_timeline_kinds: 0,
        widget_window_left: 0.0,
        widget_window_top: 0.0,
        close_behavior: 0,
        autostart_enabled: 0,
        tray_hint_shown: 0,
        auto_check_updates: 0,
        last_update_attempt_at: 0,
        last_update_success_at: 0,
    };
    // SAFETY: 句柄由 jiwei_settings_load 创建
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return zero;
    };
    let s = &h.settings;
    SettingsSnapshot {
        theme_is_dark: i32::from(s.theme == "Dark"),
        work_duration: s.work_duration,
        break_duration: s.break_duration,
        long_break_duration: s.long_break_duration,
        sessions_before_long_break: s.sessions_before_long_break,
        countdown_default_days: s.countdown_default_days,
        countdown_default_hours: s.countdown_default_hours,
        countdown_default_minutes: s.countdown_default_minutes,
        countdown_default_seconds: s.countdown_default_seconds,
        notification_sound_enabled: i32::from(s.notification_sound_enabled),
        notification_sound_volume: s.notification_sound_volume,
        white_noise_enabled: i32::from(s.white_noise_enabled),
        widget_window_enabled: i32::from(s.widget_window_enabled),
        widget_window_topmost: i32::from(s.widget_window_topmost),
        auto_show_widget_on_minimize: i32::from(s.auto_show_widget_on_minimize),
        migrated_legacy_timeline_kinds: i32::from(s.migrated_legacy_timeline_kinds),
        widget_window_left: s.widget_window_left,
        widget_window_top: s.widget_window_top,
        close_behavior: i32::from(s.close_behavior == "Exit"),
        autostart_enabled: i32::from(s.autostart_enabled),
        tray_hint_shown: i32::from(s.tray_hint_shown),
        auto_check_updates: i32::from(s.auto_check_updates),
        last_update_attempt_at: s.last_update_attempt_at,
        last_update_success_at: s.last_update_success_at,
    }
}

/// 取快照里的字符串字段（`field` 用上面的 SETTINGS_TEXT_* 编号）。需用 `jiwei_string_free` 释放。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_snapshot_text(
    handle: *const SettingsHandle,
    field: i32,
) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_settings_load 创建
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return std::ptr::null_mut();
    };
    match field {
        SETTINGS_TEXT_NOTIFICATION_NAME => string_to_c(&h.settings.notification_sound_name),
        SETTINGS_TEXT_DATA_STORAGE_PATH => string_to_c(&h.settings.data_storage_path),
        SETTINGS_TEXT_SOUND_SOURCES => string_to_c(&h.settings.sound_sources.join("\n")),
        SETTINGS_TEXT_SKIPPED_UPDATE_VERSION => string_to_c(&h.settings.skipped_update_version),
        SETTINGS_TEXT_ASR_MODEL_ID => string_to_c(&h.settings.asr_model_id),
        _ => std::ptr::null_mut(),
    }
}

/// 加载 settings.json；文件不存在返回默认设置（保存路径仍指向传入位置）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_load(path: *const c_char) -> *mut SettingsHandle
{
    let result = unsafe { path_from_c(path) }.and_then(|path| SettingsHandle::load(&path));
    match result {
        Ok(handle) => Box::into_raw(Box::new(handle)),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_free(handle: *mut SettingsHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// 主题（"Light"/"Dark"）；需用 jiwei_string_free 释放。
///
/// **保留但当前无 C++ 调用方**：`jiwei-ffi-check` 与外部消费方拿它做"设置读路径能不能通"
/// 的自检（见仓库根的 `jiwei_ffi.h` 里那条"无调用方的导出必须在这里留名"的约定）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_theme(handle: *const SettingsHandle) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_settings_load 创建
    match unsafe { handle.as_ref() } {
        Some(handle) => string_to_c(&handle.settings.theme),
        None => std::ptr::null_mut(),
    }
}

/// 数据存储目录（已回落默认值）；需用 jiwei_string_free 释放。
/// **保留但当前无 C++ 调用方**（C++ 走 `_snapshot_text`）：留给外部消费方。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_data_path(handle: *const SettingsHandle) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_settings_load 创建
    match unsafe { handle.as_ref() } {
        Some(handle) => string_to_c(&handle.settings.data_storage_path),
        None => std::ptr::null_mut(),
    }
}

// 提示音 / 白噪音读取（M8 设置页）。
//
// 标量字段一律经 `jiwei_settings_snapshot` 取（一次调用拿回全部，C++ 侧走的就是它）。
// **逐字段窄 getter 已删除**（23 个，全仓零引用）：它们与快照是同一批值的两条读法，
// 留着就是"该走哪条路"的第二份说明。下面两个留着给**外部（非 Qt）消费方**当窄读法：
// 白噪音状态是快照覆盖不到的；提示音名与快照的一档同值（保留清单与理由见
// `every_export_has_a_caller_or_is_reserved`，ADR-0015）。

/// 提示音名称（需用 jiwei_string_free 释放）。
/// **保留给外部（非 Qt）消费方**：C++ 侧走 `_snapshot_text` 的提示音名那一档（与它同值）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_notification_name(handle: *const SettingsHandle) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_settings_load 创建
    unsafe { handle.as_ref() }.map_or(std::ptr::null_mut(), |h| {
        string_to_c(&h.settings.notification_sound_name)
    })
}

/// 白噪音状态列表（"名称,启用,音量" 以 '\n' 连接，需用 jiwei_string_free 释放）。
///
/// **保留但当前无 C++ 调用方**：快照的字符串档只覆盖提示音名与数据目录，这一项取不到，
/// 留这个入口给外部消费方与自检（`jiwei-ffi-check`）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_white_noise_states(handle: *const SettingsHandle) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_settings_load 创建
    unsafe { handle.as_ref() }.map_or(std::ptr::null_mut(), |h| {
        string_to_c(&h.settings.white_noise_states.join("\n"))
    })
}

// 设置写入：每个 setter 变更后自动保存；成功返回 1，失败返回 0。

macro_rules! settings_int_setter
{
    ($name:ident, $($field:ident).+) => {
        #[unsafe(no_mangle)]
        pub extern "C" fn $name(handle: *const SettingsHandle, value: i32) -> i32
        {
            // SAFETY: 句柄由 jiwei_settings_load 创建
            ffi_action! {
                let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
                handle.update(|s| s.$($field).+ = value)
            }
        }
    };
}

settings_int_setter!(jiwei_settings_set_work_minutes, work_duration);
settings_int_setter!(jiwei_settings_set_break_minutes, break_duration);
settings_int_setter!(jiwei_settings_set_long_break_minutes, long_break_duration);
settings_int_setter!(jiwei_settings_set_sessions_before_long_break, sessions_before_long_break);

/// 番茄钟时长组：专注 / 休息 / 长休息 / 长休息间隔，一次合并写回。
///
/// `mask` 的 bit0..bit3 分别对应四个字段，**只改置位的字段**。设置页的四个输入框同属
/// 一组，用户只改其中一个时不能把屏幕上另外三个旧值写回去（另一个实例可能刚改过它们）。
/// 一次用户动作仍然只产生一次文件写入（ADR-0019）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_durations(
    handle: *const SettingsHandle,
    work_minutes: i32,
    break_minutes: i32,
    long_break_minutes: i32,
    sessions_before_long_break: i32,
    mask: u32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| {
            if mask & 0b0001 != 0 {
                s.work_duration = work_minutes;
            }
            if mask & 0b0010 != 0 {
                s.break_duration = break_minutes;
            }
            if mask & 0b0100 != 0 {
                s.long_break_duration = long_break_minutes;
            }
            if mask & 0b1000 != 0 {
                s.sessions_before_long_break = sessions_before_long_break;
            }
        })
    }
}

/// 标记"旧时间线分类的一次性迁移跑过了"（ADR-0018）。成功返回 1。
///
/// 调用方在 `jiwei_goals_migrate_timeline_kinds` **成功之后**置位；置位后下次启动就不再调迁移。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_migrated_legacy_timeline_kinds(
    handle: *const SettingsHandle,
    value: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.migrated_legacy_timeline_kinds = value != 0)
    }
}

/// 主题（"Light"/"Dark"）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_theme(handle: *const SettingsHandle, theme: *const c_char) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: theme 按约定指向 NUL 结尾字符串
        let theme = unsafe { c_to_string(theme) };
        handle.update(|s| s.theme = theme.clone())
    }
}

/// 倒计时默认时长（天/时/分/秒）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_countdown_defaults(
    handle: *const SettingsHandle,
    days: i32,
    hours: i32,
    minutes: i32,
    seconds: i32,
) -> i32
{
    jiwei_settings_set_countdown_defaults_masked(handle, days, hours, minutes, seconds, 0b1111)
}

/// 倒计时默认时长：`mask` 的 bit0..bit3 只改置位的字段（同 `set_durations`）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_countdown_defaults_masked(
    handle: *const SettingsHandle,
    days: i32,
    hours: i32,
    minutes: i32,
    seconds: i32,
    mask: u32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| {
            if mask & 0b0001 != 0 {
                s.countdown_default_days = days;
            }
            if mask & 0b0010 != 0 {
                s.countdown_default_hours = hours;
            }
            if mask & 0b0100 != 0 {
                s.countdown_default_minutes = minutes;
            }
            if mask & 0b1000 != 0 {
                s.countdown_default_seconds = seconds;
            }
        })
    }
}

/// 提示音设置：开关 + 音量 + 计时槽预设名（`name` 为 NULL 表示该字段不变）。成功返回 1。
///
/// **一次写全，不拆成两个 setter**：一次用户操作只该产生一次文件写入，否则两次写之间的失败
/// 会留下"半个保存"（开关改了、预设名没改）。见 ADR-0019。
///
/// **没有 `sources` 参数**（ADR-0021）：`SoundSources` 是用户手写、程序只读的字段，
/// 于是"界面不碰它"是结构上的事实——想写也没有地方写。读它走
/// `jiwei_settings_snapshot_text(SETTINGS_TEXT_SOUND_SOURCES)`。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_sounds(
    handle: *const SettingsHandle,
    enabled: i32,
    volume: i32,
    name: *const c_char,
) -> i32
{
    jiwei_settings_set_sounds_masked(handle, enabled, volume, name, 0b111)
}

/// 提示音设置：`mask` 的 bit0 = 开关、bit1 = 音量、bit2 = 计时槽预设名。
/// 只改置位的字段；一次用户动作仍只写一次文件（ADR-0019）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_sounds_masked(
    handle: *const SettingsHandle,
    enabled: i32,
    volume: i32,
    name: *const c_char,
    mask: u32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: name 按约定指向 NUL 结尾字符串（NULL 表示不变）
        let name = if name.is_null() || mask & 0b100 == 0 {
            None
        } else {
            Some(unsafe { c_to_string(name) })
        };
        handle.update(|s| {
            if mask & 0b001 != 0 {
                s.notification_sound_enabled = enabled != 0;
            }
            if mask & 0b010 != 0 {
                s.notification_sound_volume = volume;
            }
            if let Some(name) = &name {
                s.notification_sound_name = name.clone();
            }
        })
    }
}

/// **首次运行**把默认设置写出来（ADR-0027）：文件不存在 → 整份落盘，于是"第一次打开程序、
/// 什么都不改"之后文件里就有一份完整的默认值；之后每次启动只是加载它。
///
/// **判据就是"文件在不在"**：文件在就一个字节都不写——它既不是"每次启动重写一遍设置"
/// （那曾是缺陷：设置页装音量时触发了一次误保存），也不是"每次启动把设置补齐到当前形态"。
/// 也因此它不是这个字段的 setter：没有任何调用方能**指定一个值**写进去（ADR-0021 第 4 节仍成立）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_normalize(handle: *const SettingsHandle) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        if !handle.path.exists() {
            // `update()` 读不到文件时会退回内存快照（那份就是默认值）再整份写出去
            handle.update(|_| {})?;
        }
        Ok(())
    }
}

/// 白噪音设置（states 为 '\n' 连接的 "名称,启用,音量"，NULL 表示不变）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_white_noise(
    handle: *const SettingsHandle,
    enabled: i32,
    states: *const c_char,
) -> i32
{
    jiwei_settings_set_white_noise_masked(handle, enabled, states, 0b11)
}

/// 白噪音设置：`mask` 的 bit0 = 启用、bit1 = 状态文本。只改置位的字段。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_white_noise_masked(
    handle: *const SettingsHandle,
    enabled: i32,
    states: *const c_char,
    mask: u32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: states 按约定指向 NUL 结尾字符串（NULL 表示不变）
        let states = if states.is_null() || mask & 0b10 == 0 {
            None
        } else {
            let text = unsafe { CStr::from_ptr(states) }.to_string_lossy();
            Some(
                text.split('\n')
                    .filter(|s| !s.is_empty())
                    .map(str::to_string)
                    .collect::<Vec<String>>(),
            )
        };
        handle.update(|s| {
            if mask & 0b01 != 0 {
                s.white_noise_enabled = enabled != 0;
            }
            if let Some(states) = &states {
                s.white_noise_states = states.clone();
            }
        })
    }
}

/// 小组件开关（enabled/auto_show/topmost 为 -1 表示不变）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_widget(
    handle: *const SettingsHandle,
    enabled: i32,
    auto_show: i32,
    topmost: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| {
            if enabled >= 0 {
                s.widget_window_enabled = enabled != 0;
            }
            if auto_show >= 0 {
                s.auto_show_widget_on_minimize = auto_show != 0;
            }
            if topmost >= 0 {
                s.widget_window_topmost = topmost != 0;
            }
        })
    }
}

/// 数据存储路径。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_data_path(
    handle: *const SettingsHandle,
    path: *const c_char,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: path 按约定指向 NUL 结尾字符串
        let path = unsafe { c_to_string(path) };
        handle.update(|s| s.data_storage_path = path.clone())
    }
}

/// 小组件窗口位置。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_widget_position(
    handle: *const SettingsHandle,
    left: f64,
    top: f64,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| {
            s.widget_window_left = left;
            s.widget_window_top = top;
        })
    }
}

/// 关闭窗口行为（1 = Exit，其它 = Tray）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_close_behavior(
    handle: *const SettingsHandle,
    value: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.close_behavior = if value == 1 { "Exit" } else { "Tray" }.to_string())
    }
}

/// 开机自启意图。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_autostart_enabled(
    handle: *const SettingsHandle,
    value: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.autostart_enabled = value != 0)
    }
}

/// 首次「收进托盘」提示是否已显示。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_tray_hint_shown(
    handle: *const SettingsHandle,
    value: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.tray_hint_shown = value != 0)
    }
}

/// 自动检查更新开关。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_auto_check_updates(
    handle: *const SettingsHandle,
    value: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.auto_check_updates = value != 0)
    }
}

/// 上次检查开始的 UTC Unix 秒（负值 clamp 到 0）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_last_update_attempt_at(
    handle: *const SettingsHandle,
    value: i64,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.last_update_attempt_at = value.max(0))
    }
}

/// 上次检查成功的 UTC Unix 秒（负值 clamp 到 0）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_last_update_success_at(
    handle: *const SettingsHandle,
    value: i64,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        handle.update(|s| s.last_update_success_at = value.max(0))
    }
}

/// 跳过的更新版本号：NULL = 该字段不变，空串 = 清空。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_skipped_update_version(
    handle: *const SettingsHandle,
    version: *const c_char,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: version 按约定指向 NUL 结尾字符串（NULL 表示不变）
        let version = if version.is_null() {
            None
        } else {
            Some(unsafe { c_to_string(version) })
        };
        handle.update(|s| {
            if let Some(version) = &version {
                s.skipped_update_version = version.clone();
            }
        })
    }
}

/// 听写选中的 ASR 模型 id：NULL = 不变，空串 = 回到目录默认项。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_settings_set_asr_model_id(
    handle: *const SettingsHandle,
    model_id: *const c_char,
) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_settings_load 创建
        let handle = unsafe { mut_ref(handle) }
            .ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: model_id 按约定指向 NUL 结尾字符串（NULL 表示不变）
        let model_id = if model_id.is_null() {
            None
        } else {
            Some(unsafe { c_to_string(model_id) })
        };
        handle.update(|s| {
            if let Some(model_id) = &model_id {
                s.asr_model_id = model_id.clone();
            }
        })
    }
}

// ---- 目标集合（M3 数据层，不透明句柄）----

// ---- 目标读快照（ADR-0151）----
//
// **不是 C++ 侧常驻缓存**（ADR-0001 否决的那条）：这是 Rust 核心按「路径 + 内容指纹」持有的
// **这一代**解析结果，指纹由 C++ `Watcher` 已有的 FNV-1a 64 内容哈希提供。无 stamp 的
// `jiwei_goals_load` 永远重新解析，测试/外部调用方不受影响。
//
// 正确性代价：外部写入已经发生、`Watcher` 还没检测到的窗口（约 100ms 去抖 + 一轮轮询）里，
// 带 stamp 的读可能拿到上一代。界面读取都由 `Watcher::dataChangedPaths` 触发，因此通常踩不到；
// 这是相对「每次读都重新解析」的语义变化，写在 ADR-0151 里。

/// 最多按路径保留几份读快照。数据目录可切换，但界面同时只用一个；生产实际只有 1 条。
/// 留一点余量给测试里并发创建的临时目录，同时仍然是有界的（不会随写入次数增长）。
const GOALS_SNAPSHOT_CAPACITY: usize = 16;

struct CachedGoals
{
    path: PathBuf,
    /// 内容指纹（FNV-1a 64 的小写十六进制；与 C++ `Watcher::contentStamp` 同一格式）。
    stamp: String,
    goals: Arc<Vec<Goal>>,
}

static GOALS_SNAPSHOTS: Mutex<Vec<CachedGoals>> = Mutex::new(Vec::new());
static GOALS_SNAPSHOT_HITS: AtomicU64 = AtomicU64::new(0);
static GOALS_SNAPSHOT_MISSES: AtomicU64 = AtomicU64::new(0);

/// FNV-1a 64：只用来判「是不是同一份内容」，不做安全用途。
///
/// 与 C++ `app/src/data/DataChange.cpp` 的 `contentHash` **逐位相同**：同样的 offset basis、
/// 同样的乘法，输出为小写十六进制、无前导零（`QByteArray::number(hash, 16)` 也是这个格式）。
/// 两侧一旦漂移，写后发布的条目就永远命中不了——表现为「写一次又解析一次」，但数据仍然正确。
fn goals_content_stamp(bytes: &[u8]) -> String
{
    let mut hash: u64 = 0xcbf2_9ce4_8422_2325;
    for byte in bytes {
        hash ^= u64::from(*byte);
        hash = hash.wrapping_mul(0x0000_0100_0000_01b3);
    }
    format!("{hash:x}")
}

fn cached_goals(path: &Path, stamp: &str) -> Option<Arc<Vec<Goal>>>
{
    if stamp.is_empty() {
        return None;
    }
    let cache = GOALS_SNAPSHOTS
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    cache
        .iter()
        .find(|entry| entry.path == path && entry.stamp == stamp)
        .map(|entry| {
            GOALS_SNAPSHOT_HITS.fetch_add(1, Ordering::Relaxed);
            Arc::clone(&entry.goals)
        })
}

/// 放进读快照：同一路径只留一条（后写的替换先写的），总数不超过容量。
fn remember_goals(path: &Path, stamp: String, goals: Arc<Vec<Goal>>)
{
    let mut cache = GOALS_SNAPSHOTS
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    if let Some(entry) = cache.iter_mut().find(|entry| entry.path == path) {
        entry.stamp = stamp;
        entry.goals = goals;
        return;
    }
    if cache.len() >= GOALS_SNAPSHOT_CAPACITY {
        cache.remove(0);
    }
    cache.push(CachedGoals {
        path: path.to_path_buf(),
        stamp,
        goals,
    });
}

/// 带内容指纹的读：命中就复用；未命中才读盘、解析，并按**刚读到的字节**记下指纹。
///
/// 为什么记「算出来的指纹」而不是调用方给的那个：调用方的指纹可能来自上一拍（Watcher 还
/// 没检测到外部写）。按给定的旧指纹存，会把新内容标成旧代；之后内容若真的回到旧代，
/// 就会拿到错误的一份。按算出来的指纹存，最坏只是「旧 stamp 继续未命中、多解析一次」，
/// 直到 Watcher 追上来。
fn load_goals_snapshot(path: &Path, stamp: &str) -> Result<Arc<Vec<Goal>>, String>
{
    if let Some(goals) = cached_goals(path, stamp) {
        return Ok(goals);
    }
    if !path.exists() {
        return Ok(Arc::new(Vec::new()));
    }
    let text = std::fs::read_to_string(path)
        .map_err(|e| format!("读取 {path:?} 失败: {e}"))?;
    let computed = goals_content_stamp(text.as_bytes());
    let goals = Arc::new(storage::load_goals_from_text(&text, path)?);
    if !stamp.is_empty() {
        GOALS_SNAPSHOT_MISSES.fetch_add(1, Ordering::Relaxed);
        remember_goals(path, computed, Arc::clone(&goals));
    }
    Ok(goals)
}

/// 写成功后发布新条目：按**写出的字节**算指纹，并持住写会话那棵树（Arc 共享，不深拷贝）。
/// 返回发布用的指纹，供句柄把它交给 C++（`jiwei_goals_last_saved_stamp`）。
fn publish_goals_snapshot(path: &Path, text: &str, goals: Arc<Vec<Goal>>) -> String
{
    let stamp = goals_content_stamp(text.as_bytes());
    remember_goals(path, stamp.clone(), goals);
    stamp
}

/// 读快照计数器（测试 / `--debug-page-timing` 探针用）。
/// `hits` 只统计带指纹且命中的读；`misses` 只统计带指纹、真正读盘解析的读。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_snapshot_stats(
    hits: *mut u64,
    misses: *mut u64,
    entries: *mut u64,
)
{
    let entries_now = GOALS_SNAPSHOTS
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .len() as u64;
    // SAFETY: 调用方按约定传入可写的 u64 指针或 NULL
    unsafe {
        if !hits.is_null() {
            *hits = GOALS_SNAPSHOT_HITS.load(Ordering::Relaxed);
        }
        if !misses.is_null() {
            *misses = GOALS_SNAPSHOT_MISSES.load(Ordering::Relaxed);
        }
        if !entries.is_null() {
            *entries = entries_now;
        }
    }
}

/// 清空读快照与计数器（测试用；生产不需要）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_snapshot_reset()
{
    GOALS_SNAPSHOTS
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .clear();
    GOALS_SNAPSHOT_HITS.store(0, Ordering::Relaxed);
    GOALS_SNAPSHOT_MISSES.store(0, Ordering::Relaxed);
}

pub struct GoalsHandle
{
    goals: Arc<Vec<Goal>>,
    path: PathBuf,
    /// 最近一次加载/保存对应的内容指纹。写会话结束后由 C++ 取走并放进
    /// `AppContext::goalsStamp`（ADR-0151），于是 Watcher 稍后发出的自写回声会让读者
    /// 命中刚发布的快照，而不是再解析一遍。
    last_saved_stamp: Mutex<String>,
}

impl GoalsHandle
{
    /// 写路径一律走 copy-on-write：读快照可能还持着同一棵树（`Arc` 引用计数 > 1），
    /// 直接改会破坏快照；`Arc::make_mut` 只在别人还持着时深拷贝一次。
    fn goals_mut(&mut self) -> &mut Vec<Goal>
    {
        Arc::make_mut(&mut self.goals)
    }

    /// 变更操作后自动保存到加载时的文件（每次操作后保存）。
    ///
    /// **只写**：不顺手扫媒体目录（ADR-0083）。附件清扫见 [`Self::cleanup_unreferenced`]。
    fn save(&self) -> Result<(), String>
    {
        self.save_to(&self.path)
    }

    fn save_to(&self, path: &Path) -> Result<(), String>
    {
        let json = storage::goals_json(&self.goals)?;
        storage::write_goals_text(path, &json)?;
        let stamp = publish_goals_snapshot(path, &json, Arc::clone(&self.goals));
        *self
            .last_saved_stamp
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner()) = stamp;
        Ok(())
    }

    /// 一次用户动作的提交边界：`load → apply（纯函数）→ 校验 → save → swap`。
    ///
    /// 调用方在**树的副本**上应用变更，把 goals 与可选的 sessions 一起交给这里；两份文本
    /// 都序列化成功后走 [`storage::commit_texts`]（写临时文件 → 改名 → 失败回滚）。只有
    /// 全部写完，才把句柄里的树换成新树并发布读快照。写失败时句柄仍指向旧树，读快照也
    /// 不会多出这一代——与闹钟的 `AlarmsHandle::transaction` 同一形状。
    ///
    /// `sessions` 为 `Some` 时表示这次动作**确实改了**会话记录（改名同步、删目标善后、
    /// 追加一条计时）；没有改动就不重写 sessions.json。
    fn commit(
        &mut self,
        goals: Vec<Goal>,
        sessions: Option<(PathBuf, Vec<SessionRecord>)>,
    ) -> Result<(), String>
    {
        let goals_text = storage::goals_json(&goals)?;
        let sessions_text = match &sessions {
            Some((_, records)) => Some(storage::sessions_json(records)?),
            None => None,
        };
        let mut files: Vec<(&Path, &str)> = Vec::with_capacity(2);
        files.push((self.path.as_path(), goals_text.as_str()));
        if let (Some((path, _)), Some(text)) = (&sessions, &sessions_text) {
            files.push((path.as_path(), text.as_str()));
        }
        storage::commit_texts(&files)?;

        let goals = Arc::new(goals);
        let stamp = publish_goals_snapshot(&self.path, &goals_text, Arc::clone(&goals));
        *self
            .last_saved_stamp
            .lock()
            .unwrap_or_else(|poisoned| poisoned.into_inner()) = stamp;
        self.goals = goals;
        Ok(())
    }

    /// 记录一次计时（写会话版本）：在**树的副本**上追加时间线，与 sessions 一起提交，
    /// 全部成功后才换掉句柄里的树并发布读快照。
    ///
    /// 顺序与 [`recorder::record_session`] 一致：`elapsed_seconds <= 0` 静默成功、
    /// 目标不存在失败；差别是 goals 与 sessions 现在处在**同一个提交边界**里——任何一份
    /// 写失败都会回滚另一份，不会留下"时长加了、会话没记上"。
    fn record_session_in(
        &mut self,
        sessions_path: &Path,
        goal_id: &str,
        elapsed_seconds: i32,
        timer_type: TimerSessionType,
        is_stop_record: bool,
    ) -> Result<(), String>
    {
        if elapsed_seconds <= 0 {
            return Ok(());
        }
        let mut goals = (*self.goals).clone();
        let (goal_id_owned, goal_title) = recorder::append_timeline_entry(
            &mut goals,
            goal_id,
            elapsed_seconds,
            timer_type,
            is_stop_record,
        )?;

        // 先把整份 sessions 在内存里准备好；读失败也在写 goals 之前返回。
        let mut sessions = storage::load_sessions(sessions_path)?;
        sessions.push(recorder::new_session_record(
            &goal_id_owned,
            &goal_title,
            elapsed_seconds,
            timer_type,
        ));
        self.commit(goals, Some((sessions_path.to_path_buf(), sessions)))
    }

    /// 清掉数据目录里已无人引用的自产附件（ADR-0083）。
    ///
    /// 保存不再顺手做这件事：它要 `read_dir` + 每个文件一次 `stat`，代价跟着媒体库大小走。
    /// 调用点是“真的产生垃圾”的时机（删目标之后）与启动维护。
    fn cleanup_unreferenced(&self) -> usize
    {
        match self.path.parent() {
            Some(data_dir) => jiwei_core::attachments::cleanup_unreferenced(&self.goals, data_dir),
            None => 0,
        }
    }
}

fn load_goals_handle(path: *const c_char, stamp: Option<&str>) -> *mut GoalsHandle
{
    let result = (|| -> Result<(Arc<Vec<Goal>>, PathBuf, String), String> {
        // SAFETY: path 按约定指向 NUL 结尾字符串，path_from_c 内部做空指针检查
        let path = unsafe { path_from_c(path) }?;
        let goals = match stamp {
            Some(stamp) if !stamp.is_empty() => load_goals_snapshot(&path, stamp)?,
            // 没有指纹：保持 ADR-0001 的「每次读都整份解析」，测试/外部调用方不受缓存影响。
            _ => Arc::new(storage::load_goals(&path)?),
        };
        Ok((goals, path, stamp.unwrap_or("").to_string()))
    })();
    match result {
        Ok((goals, path, last_saved_stamp)) => Box::into_raw(Box::new(GoalsHandle {
            goals,
            path,
            last_saved_stamp: Mutex::new(last_saved_stamp),
        })),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 加载 goals.json（自动兼容历史 Preserve 格式）。文件不存在返回空集合。失败返回 NULL。
///
/// **总是重新解析**：这条没有指纹参数，绝不进读快照（ADR-0151）。界面请用
/// [`jiwei_goals_load_stamped`]；把指纹带上，同一代内容只解析一次。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_load(path: *const c_char) -> *mut GoalsHandle
{
    load_goals_handle(path, None)
}

/// 带内容指纹加载 goals.json：`(路径, 指纹)` 命中进程内读快照时直接复用解析结果。
///
/// `content_stamp_utf8` 来自 C++ `Watcher::contentStamp`（FNV-1a 64 小写十六进制）；
/// NULL 或空串 = 没有可用指纹，等价于 [`jiwei_goals_load`]（总是重新解析，不进缓存）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_load_stamped(
    path: *const c_char,
    content_stamp_utf8: *const c_char,
) -> *mut GoalsHandle
{
    let stamp = if content_stamp_utf8.is_null() {
        None
    } else {
        // SAFETY: 指纹按约定指向 NUL 结尾 UTF-8 字符串
        Some(unsafe { c_to_string(content_stamp_utf8) })
    };
    load_goals_handle(path, stamp.as_deref())
}

/// 根目标数量；句柄无效返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_count(handle: *const GoalsHandle) -> i32
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    match unsafe { handle.as_ref() } {
        Some(handle) => handle.goals.len() as i32,
        None => -1,
    }
}

/// 返回第 index 个根目标的标题（需用 jiwei_string_free 释放）；失败返回 NULL。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_root_title(handle: *const GoalsHandle, index: i32) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return std::ptr::null_mut();
    };
    let Some(goal) = handle.goals.get(index.max(0) as usize) else {
        return std::ptr::null_mut();
    };
    string_to_c(&goal.title)
}

/// 返回第 index 个根目标的累计秒数；失败返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_total_elapsed_seconds(handle: *const GoalsHandle, index: i32) -> i32
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return -1;
    };
    handle
        .goals
        .get(index.max(0) as usize)
        .map_or(-1, |goal| goal.total_elapsed_seconds)
}

/// 保存为新版格式；成功返回 1，失败返回 0。
///
/// 成功后把**写出的字节**发布进读快照（ADR-0151）：下一次带同一指纹的读直接复用这棵树，
/// 不必等 Watcher 从磁盘再解析一遍。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_save(handle: *const GoalsHandle, path: *const c_char) -> i32
{
    ffi_action! {
        // SAFETY: 句柄由 jiwei_goals_load 创建
        let handle = unsafe { handle.as_ref() }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: path 按约定指向 NUL 结尾字符串
        let path = unsafe { path_from_c(path) }?;
        handle.save_to(&path)
    }
}

/// 最近一次加载/保存对应的内容指纹（需用 `jiwei_string_free` 释放；句柄为空返回 NULL）。
///
/// 写会话结束后 C++ 取走它放进 `AppContext::goalsStamp`（ADR-0151）：Watcher 稍后发出的
/// 自写回声会让读者命中刚发布的快照。没有写过时返回加载时的指纹（无指纹加载为空串）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_last_saved_stamp(handle: *const GoalsHandle) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return std::ptr::null_mut();
    };
    let stamp = handle
        .last_saved_stamp
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner())
        .clone();
    string_to_c(&stamp)
}

/// 清掉数据目录里**已无人引用**的自产附件（启动维护；ADR-0083）。
///
/// 保存路径不再顺手扫媒体目录：每多一个文件就多一次 `stat`，代价跟着媒体库大小走。
/// 这个入口让“什么时候扫”由调用方决定——启动维护一次，删目标之后一次。
/// 返回删掉的文件数；句柄为空返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_cleanup_attachments(handle: *const GoalsHandle) -> i32
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    match unsafe { handle.as_ref() } {
        Some(handle) => handle.cleanup_unreferenced() as i32,
        None => -1,
    }
}

/// 释放句柄（NULL 安全）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_free(handle: *mut GoalsHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_goals_load 创建，且只会被释放一次
        drop(unsafe { Box::from_raw(handle) });
    }
}

// ---- 目标扁平枚举（供目标选择菜单与目标页卡片）----

struct FlatGoal
{
    id: String,
    title: String,
    created_epoch: i64,
    status: i32,
    goal_type: i32,
    depth: i32,
    elapsed_seconds: i32,
    elapsed_with_children: i32,
    /// 重名去重后的显示名（目标显示名逻辑；核心计算，C++ 只渲染）
    display_title: String,
    /// "隶属于"标签用的父目标显示名（flatten 不填——扁平行不参与状态 tab 的独立展示）
    parent_title: String,
    show_parent_ref: bool,
    parent_id: Option<String>,
    has_children: bool,
    is_recurring: bool,
    recurring_completion_count: i32,
}

pub struct FlatGoalsHandle
{
    items: Vec<FlatGoal>,
    /// 批次接口的行存储；首次调用 `jiwei_flat_goals_batch` 时装配（惰性）。
    /// 换成 `jiwei_flat_free` 时随句柄一起释放（`BatchRows::drop` 回收那 5 个 C 串）。
    batch: Option<BatchRows<FlatGoalRow>>,
}

fn flatten_into(
    goals: &[Goal],
    depth: i32,
    display_names: &std::collections::HashMap<String, String>,
    out: &mut Vec<FlatGoal>,
)
{
    for goal in goals {
        out.push(FlatGoal {
            id: goal.id.clone(),
            title: goal.title.clone(),
            created_epoch: goal.created_at.timestamp(),
            status: goal.status as i32,
            goal_type: goal.goal_type as i32,
            depth,
            elapsed_seconds: goal.total_elapsed_seconds,
            elapsed_with_children: goal.total_duration_including_children(),
            display_title: display_names
                .get(&goal.id)
                .cloned()
                .unwrap_or_else(|| goal.title.clone()),
            parent_title: String::new(),
            show_parent_ref: false,
            parent_id: None,
            has_children: !goal.children.is_empty(),
            is_recurring: goal.goal_type == jiwei_core::model::GoalType::Recurring,
            recurring_completion_count: goal.recurring_completion_count,
        });
        flatten_into(&goal.children, depth + 1, display_names, out);
    }
}

/// 深度优先展开目标树。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_flatten(handle: *const GoalsHandle) -> *mut FlatGoalsHandle
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    match unsafe { handle.as_ref() } {
        Some(handle) => {
            let display_names = jiwei_core::query::display_titles(&handle.goals);
            let mut items = Vec::new();
            flatten_into(&handle.goals, 0, &display_names, &mut items);
            Box::into_raw(Box::new(FlatGoalsHandle { items, batch: None }))
        }
        None => std::ptr::null_mut(),
    }
}

/// 目标展示管线：tab/搜索/排序 → 卡片行。
/// tab: -1=全部，0..=3=对应状态；sort_by: 0=更新时间 1=创建时间；order: 0=升序 1=降序。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_query(
    handle: *const GoalsHandle,
    tab: i32,
    search: *const c_char,
    sort_by: i32,
    order: i32,
) -> *mut FlatGoalsHandle
{
    // SAFETY: 句柄由 jiwei_goals_load 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return std::ptr::null_mut();
    };
    let search = if search.is_null() {
        String::new()
    } else {
        // SAFETY: search 按约定指向 NUL 结尾字符串
        unsafe { c_to_string(search) }
    };
    let goals_tab = if tab == -1 {
        jiwei_core::GoalsTab::All
    } else {
        match jiwei_core::model::GoalStatus::from_ffi(tab) {
            Some(status) => jiwei_core::GoalsTab::Status(status),
            None => return std::ptr::null_mut(),
        }
    };
    let sort = if sort_by == 0 {
        jiwei_core::SortBy::UpdatedAt
    } else {
        jiwei_core::SortBy::CreatedAt
    };
    let order = if order == 0 {
        jiwei_core::SortOrder::Ascending
    } else {
        jiwei_core::SortOrder::Descending
    };

    let items = jiwei_core::query::query(&handle.goals, goals_tab, &search, sort, order)
        .into_iter()
        .map(|row| FlatGoal {
            id: row.id,
            title: row.title,
            created_epoch: row.created_epoch,
            status: row.status as i32,
            goal_type: row.goal_type as i32,
            depth: row.depth,
            elapsed_seconds: row.elapsed_seconds,
            elapsed_with_children: row.elapsed_with_children,
            display_title: row.display_title,
            parent_title: row.parent_title,
            show_parent_ref: row.show_parent_ref,
            parent_id: row.parent_id,
            has_children: row.has_children,
            is_recurring: row.is_recurring,
            recurring_completion_count: row.recurring_completion_count,
        })
        .collect();
    Box::into_raw(Box::new(FlatGoalsHandle { items, batch: None }))
}

// `jiwei_flat_count` 已删除：行数就是 `jiwei_flat_goals_batch(handle, NULL, 0)` 的返回值，
// 留着是与批次接口重复的第二条读法（见测试 `every_export_has_a_caller_or_is_reserved`）。

/// 一个扁平行（`GoalRow` 在 ABI 上的形状）。
///
/// 此前这 15 个字段各有一条 getter（`jiwei_flat_id` / `_title` / `_status` …），
/// 消费方要么写 15 次调用、要么写段装配循环；`jiwei_flat_goals_batch` 把两者都收掉。
///
/// 字符串字段是**借用指针**（指向句柄自身持有的 String），生命周期与 `jiwei_flat_goals_handle`
/// 相同——与那些旧 getter 的调用约定一致，只是**不要**对它们调 `jiwei_string_free`。
#[repr(C)]
pub struct FlatGoalRow
{
    pub id: *const c_char,
    pub title: *const c_char,
    pub created_epoch: i64,
    pub status: i32,
    pub goal_type: i32,
    pub depth: i32,
    pub elapsed_seconds: i32,
    pub elapsed_with_children: i32,
    /// 重名去重后的显示名（核心计算，见 ADR-0003）。
    pub display_title: *const c_char,
    /// "隶属于"标签用的父目标显示名；非该场景为空串。
    pub parent_title: *const c_char,
    pub show_parent_ref: i32,
    pub parent_id: *const c_char,
    pub has_children: i32,
    pub is_recurring: i32,
    pub recurring_count: i32,
}

/// 装配一个扁平行。
///
/// 字符串用 `c_string_ref`（`CString::into_raw`，所有权交给调用方；`jiwei_flat_free` 会
/// 逐个回收）。**返回的是值**：`BatchRows` 把它放进 `Vec`，等整批装配完才在 `fill` 里交出
/// 元素地址——那时 `Vec` 已经不再增长，地址稳定。
fn flat_goal_row(item: &FlatGoal) -> FlatGoalRow
{
    FlatGoalRow {
        id: c_string_ref(&item.id),
        title: c_string_ref(&item.title),
        created_epoch: item.created_epoch,
        status: item.status,
        goal_type: item.goal_type,
        depth: item.depth,
        elapsed_seconds: item.elapsed_seconds,
        elapsed_with_children: item.elapsed_with_children,
        display_title: c_string_ref(&item.display_title),
        parent_title: c_string_ref(&item.parent_title),
        show_parent_ref: i32::from(item.show_parent_ref),
        parent_id: item
            .parent_id
            .as_ref()
            .map_or(std::ptr::null(), |id| c_string_ref(id)),
        has_children: i32::from(item.has_children),
        is_recurring: i32::from(item.is_recurring),
        recurring_count: item.recurring_completion_count,
    }
}

/// 扁平行里哪些字段是 `c_string_ref` 分配的。与 `flat_goal_row` 逐字段对应。
impl FreeBatchRow for FlatGoalRow
{
    type Source = FlatGoal;

    unsafe fn free_owned_strings(&self)
    {
        // SAFETY: 这些指针都由 c_string_ref（CString::into_raw）产生，且只回收一次
        unsafe {
            for ptr in [self.id, self.title, self.display_title, self.parent_title, self.parent_id] {
                free_c_string(ptr);
            }
        }
    }
}

/// 批次行存储：行直接放在 `Vec<R>` 里（不再每行一个 `Box`）。
///
/// 批次装配完成后不再增删，所以 `Vec` 不会重分配，元素的地址稳定——`fill` 交出去的
/// `*const R` 因此在句柄存活期间有效。四族批次接口（扁平行 / 报表行 / 热力图 / 今日活动 /
/// 时间线）共用它，省掉各写一份"装箱 + 逐字段回收 C 串"的样板。`R: FreeBatchRow` 负责说清
/// "行里哪些指针是 `c_string_ref` 分配的"。
struct BatchRows<R: FreeBatchRow>
{
    rows: Vec<R>,
}

impl<R: FreeBatchRow> BatchRows<R>
{
    fn build<F>(items: &[R::Source], make: F) -> Self
    where
        F: Fn(&R::Source) -> R,
    {
        Self {
            rows: items.iter().map(make).collect(),
        }
    }

    /// 已经装配好的一批行（下标由调用方自己带，例如时间线要的 `index`）。
    fn from_rows(rows: Vec<R>) -> Self
    {
        Self { rows }
    }


    /// 把行指针写进调用方数组，返回**总行数**（容量不足时只写前 capacity 项；
    /// `rows` 为空指针或 capacity<=0 时只返回总行数）。
    fn fill(&self, rows: *mut *const R, capacity: i32) -> i32
    {
        let total = self.rows.len() as i32;
        if rows.is_null() || capacity <= 0 {
            return total;
        }
        // SAFETY: 调用方按约定提供可写 capacity 个指针的数组
        let out = unsafe { std::slice::from_raw_parts_mut(rows, capacity as usize) };
        let count = self.rows.len().min(capacity as usize);
        for (slot, row) in out.iter_mut().zip(self.rows.iter()).take(count) {
            *slot = row as *const R;
        }
        total
    }
}

impl<R: FreeBatchRow> Drop for BatchRows<R>
{
    fn drop(&mut self)
    {
        for row in &self.rows {
            // SAFETY: 行里的串由对应 make 函数用 c_string_ref 分配，此处是唯一回收点
            unsafe { row.free_owned_strings() };
        }
    }
}

/// 说清一个批次行里**哪些**字段是 `c_string_ref` 分配的（供 `BatchRows::drop` 回收）。
///
/// 加字段时实现方要一起改——这是批次接口唯一需要人肉对齐的地方，所以收在一个 trait 里，
/// 而不是散在各族各自的 Drop 实现里。
trait FreeBatchRow
{
    /// 装配该行所消费的源结构（如 `FlatGoal` / `stats::GoalActivity`）。
    type Source;

    /// 回收本行里由 `c_string_ref` 分配的 C 串。**只能回收一次**。
    ///
    /// # Safety
    /// 调用方保证本行由对应装配函数产生、且尚未回收过。
    unsafe fn free_owned_strings(&self);
}

/// 回收一个 `c_string_ref` 指针（NULL 安全）。
///
/// # Safety
/// 指针必须由 `c_string_ref`（`CString::into_raw`）产生且未被回收过。
unsafe fn free_c_string(ptr: *const c_char)
{
    if !ptr.is_null() {
        // SAFETY: 由调用方保证来源与唯一性
        unsafe { drop(CString::from_raw(ptr.cast_mut())) };
    }
}

/// 把全部扁平行取回调用方提供的数组（一次调用取回整批），返回**总行数**。
///
/// `rows` 可空或 `capacity` 为 0：此时只返回总行数（用于先问大小）。
/// 容量不足时写入前 `capacity` 项、仍返回总行数，调用方据此判断是否要扩容。
///
/// 写入的是 `FlatGoalRow` 的**指针数组**（每项 8 字节），不是行结构的值数组——
/// 行结构的地址由装箱固定，调用方拿到的指针因此不会因为句柄内部变动而失效。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_flat_goals_batch(
    handle: *mut FlatGoalsHandle,
    rows: *mut *const FlatGoalRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_goals_flatten/query 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    // 首次调用时装配（只做一次：字符串是 into_raw 的，重复装配会泄漏）
    if handle.batch.is_none() {
        handle.batch = Some(BatchRows::build(&handle.items, flat_goal_row));
    }
    handle.batch.as_ref().expect("刚装配过").fill(rows, capacity)
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_flat_free(handle: *mut FlatGoalsHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_goals_flatten/query 创建。
        // BatchRows::drop 会回收批次行里那些 c_string_ref 分配出的 C 串。
        drop(unsafe { Box::from_raw(handle) });
    }
}

// ---- 闹钟（读路径；写操作在票 03）----

/// 闹钟文档句柄。
///
/// **坏文件不是硬失败**：`jiwei_alarms_load` 仍返回可用句柄，里面是默认文档，
/// 原因在 `load_error`；只有路径非法 / 分配失败才返回 NULL。
pub struct AlarmsHandle
{
    doc: AlarmsDocument,
    path: PathBuf,
    load_error: String,
    pages_batch: Option<BatchRows<AlarmPageRow>>,
    /// 每页的闹钟批次（页数很少；首次取某页时装配，保存后清空）。
    alarms_batches: Vec<(String, BatchRows<AlarmRow>)>,
}

/// 加载 `alarms.json`。缺文件 / 解析失败 / 版本不支持都返回可用句柄。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_load(path: *const c_char) -> *mut AlarmsHandle
{
    ffi_boxed!(AlarmsHandle, {
        // SAFETY: path 按约定指向 NUL 结尾字符串
        let path = unsafe { path_from_c(path) }?;
        let load = storage::load_alarms(&path);
        Ok(AlarmsHandle {
            doc: load.doc,
            path,
            load_error: load.error.unwrap_or_default(),
            pages_batch: None,
            alarms_batches: Vec::new(),
        })
    })
}

/// 释放句柄（NULL 安全）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_free(handle: *mut AlarmsHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_alarms_load 创建，且只会被释放一次。
        // BatchRows::drop 会回收批次行里的 C 串。
        drop(unsafe { Box::from_raw(handle) });
    }
}

value_getter!(
    /// 读失败原因（空串 = 正常）。需用 `jiwei_string_free` 释放。
    jiwei_alarms_load_error, AlarmsHandle, *mut c_char, std::ptr::null_mut(),
    |handle| string_to_c(&handle.load_error)
);

value_getter!(
    /// 当前选中页 id。需用 `jiwei_string_free` 释放。
    jiwei_alarms_selected_page, AlarmsHandle, *mut c_char, std::ptr::null_mut(),
    |handle| string_to_c(&handle.doc.selected_page_id)
);

/// 只读快照 JSON（探针 / 测试 / 诊断；**不是**写入口）。需用 `jiwei_string_free` 释放。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_snapshot_json(handle: *const AlarmsHandle) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_alarms_load 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return std::ptr::null_mut();
    };
    match serde_json::to_string_pretty(&handle.doc) {
        Ok(text) => string_to_c(&text),
        Err(_) => std::ptr::null_mut(),
    }
}

impl AlarmsHandle
{
    /// 写事务：**重读磁盘最新内容 → 应用一笔变更 → 保存 → 把句柄对齐到写后的文档**。
    ///
    /// 这对应票 02 的写口径（每次编辑读最新再写，last-writer-wins）；写入成功后才换掉
    /// 句柄里的 `doc`，失败的变更不会让句柄的半成品泄漏到下一次读。外部坏文件在第一次
    /// 覆盖前仍走 `.bak` 备份（与坏文件第一次保存同一条规矩）。
    fn transaction<T>(
        &mut self,
        apply: impl FnOnce(&mut AlarmsDocument) -> Result<T, String>,
    ) -> Result<T, String>
    {
        let load = storage::load_alarms(&self.path);
        let mut doc = load.doc;
        let needs_backup = load.error.is_some() && self.path.exists();
        let value = apply(&mut doc)?;
        if needs_backup {
            storage::backup_alarms(&self.path)?;
        }
        storage::save_alarms(&self.path, &mut doc)?;
        self.doc = doc;
        self.load_error.clear();
        self.pages_batch = None;
        self.alarms_batches.clear();
        Ok(value)
    }
}

/// 选中页。成功返回 1；失败返回 0，原因走 `jiwei_last_error`。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_set_selected_page(
    handle: *mut AlarmsHandle,
    page_id: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: page_id 按约定指向 NUL 结尾字符串
        let page_id = unsafe { c_to_string(page_id) };
        handle.transaction(|doc| jiwei_core::alarms::set_selected_page(doc, &page_id))?;
        Ok(())
    }
}

/// 新增页（立即成为选中页），返回新页 id（需 `jiwei_string_free`）；失败 NULL。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_add_page(
    handle: *mut AlarmsHandle,
    name: *const c_char,
) -> *mut c_char
{
    let result = (|| -> Result<String, String> {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        let name = if name.is_null() {
            String::new()
        } else {
            // SAFETY: name 按约定指向 NUL 结尾字符串
            unsafe { c_to_string(name) }
        };
        handle.transaction(|doc| jiwei_core::alarms::add_page(doc, &name))
    })();
    match result {
        Ok(id) => string_to_c(&id),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 页改名。成功返回 1；失败 0，原因走 `jiwei_last_error`。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_rename_page(
    handle: *mut AlarmsHandle,
    page_id: *const c_char,
    name: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定指向 NUL 结尾
        let page_id = unsafe { c_to_string(page_id) };
        let name = unsafe { c_to_string(name) };
        handle.transaction(|doc| jiwei_core::alarms::rename_page(doc, &page_id, &name))?;
        Ok(())
    }
}

/// 页总开关。成功返回 1；失败 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_set_page_enabled(
    handle: *mut AlarmsHandle,
    page_id: *const c_char,
    enabled: i32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: page_id 按约定指向 NUL 结尾字符串
        let page_id = unsafe { c_to_string(page_id) };
        handle.transaction(|doc| {
            jiwei_core::alarms::set_page_enabled(doc, &page_id, enabled != 0)
        })?;
        Ok(())
    }
}

/// 删除页：最后一页拒绝；删选中页时选相邻页（右优先，删最后一页则左）。
/// 成功返回 1；失败 0，原因走 `jiwei_last_error`。调用方随后重读 `selected_page`。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_delete_page(
    handle: *mut AlarmsHandle,
    page_id: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: page_id 按约定指向 NUL 结尾字符串
        let page_id = unsafe { c_to_string(page_id) };
        handle.transaction(|doc| jiwei_core::alarms::delete_page(doc, &page_id))?;
        Ok(())
    }
}

/// 新增闹钟（默认启用），返回新 id（需 `jiwei_string_free`）；失败 NULL。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_add_alarm(
    handle: *mut AlarmsHandle,
    page_id: *const c_char,
    time: *const c_char,
    label: *const c_char,
    sound: *const c_char,
    enabled: i32,
) -> *mut c_char
{
    let result = (|| -> Result<String, String> {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: page_id / time 按约定指向 NUL 结尾字符串
        let page_id = unsafe { c_to_string(page_id) };
        let time = unsafe { c_to_string(time) };
        let label = if label.is_null() {
            String::new()
        } else {
            // SAFETY: 同上
            unsafe { c_to_string(label) }
        };
        let sound = if sound.is_null() {
            jiwei_core::alarms::FALLBACK_SOUND.to_string()
        } else {
            // SAFETY: 同上
            unsafe { c_to_string(sound) }
        };
        handle.transaction(|doc| {
            jiwei_core::alarms::add_alarm(doc, &page_id, &time, &label, &sound, enabled != 0)
        })
    })();
    match result {
        Ok(id) => string_to_c(&id),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 更新闹钟的时间 / 文本 / 音效（id、页、单条启用不变）。成功 1；失败 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_update_alarm(
    handle: *mut AlarmsHandle,
    alarm_id: *const c_char,
    time: *const c_char,
    label: *const c_char,
    sound: *const c_char,
    enabled: i32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定指向 NUL 结尾
        let alarm_id = unsafe { c_to_string(alarm_id) };
        let time = unsafe { c_to_string(time) };
        let label = if label.is_null() { String::new() } else { unsafe { c_to_string(label) } };
        let sound = if sound.is_null() {
            jiwei_core::alarms::FALLBACK_SOUND.to_string()
        } else {
            unsafe { c_to_string(sound) }
        };
        handle.transaction(|doc| {
            jiwei_core::alarms::update_alarm(
                doc, &alarm_id, &time, &label, &sound, enabled != 0,
            )
        })?;
        Ok(())
    }
}

/// 单条启用。成功 1；失败 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_set_alarm_enabled(
    handle: *mut AlarmsHandle,
    alarm_id: *const c_char,
    enabled: i32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: alarm_id 按约定指向 NUL 结尾字符串
        let alarm_id = unsafe { c_to_string(alarm_id) };
        handle.transaction(|doc| {
            jiwei_core::alarms::set_alarm_enabled(doc, &alarm_id, enabled != 0)
        })?;
        Ok(())
    }
}

/// 删除闹钟（连同它的 LastFired 标记）。成功 1；失败 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_delete_alarm(
    handle: *mut AlarmsHandle,
    alarm_id: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: alarm_id 按约定指向 NUL 结尾字符串
        let alarm_id = unsafe { c_to_string(alarm_id) };
        handle.transaction(|doc| jiwei_core::alarms::delete_alarm(doc, &alarm_id))?;
        Ok(())
    }
}

/// 一次写入一组「闹钟 id + 应响日 + 应响时分」的 `LastFired` 标记。
///
/// `ids` / `dates` / `times` 是三条平行的 C 字符串数组（长度 `count`）；一组合并响铃
/// 可以跨应响分钟，所以每条带自己的 `date` / `time`。整组是一次 `load → 改 → save`
/// 事务：任何一条 id 不存在、日期 / 时分不合法，整组不写。成功返回 1；失败 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_mark_fired_many(
    handle: *mut AlarmsHandle,
    ids: *const *const c_char,
    dates: *const *const c_char,
    times: *const *const c_char,
    count: i32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        if count <= 0 {
            return Ok(());
        }
        if ids.is_null() || dates.is_null() || times.is_null() {
            return Err("标记列表为空".to_string());
        }
        let count = count as usize;
        // SAFETY: 调用方保证三条数组各至少 count 个元素，且指针在调用期间有效。
        let ids = unsafe { std::slice::from_raw_parts(ids, count) };
        // SAFETY: 同上
        let dates = unsafe { std::slice::from_raw_parts(dates, count) };
        // SAFETY: 同上
        let times = unsafe { std::slice::from_raw_parts(times, count) };
        let mut marks = Vec::with_capacity(count);
        for index in 0..count {
            if ids[index].is_null() || dates[index].is_null() || times[index].is_null() {
                return Err("标记列表为空".to_string());
            }
            // SAFETY: 三个指针按约定指向 NUL 结尾字符串
            let alarm_id = unsafe { c_to_string(ids[index]) };
            // SAFETY: 同上
            let date = unsafe { c_to_string(dates[index]) };
            // SAFETY: 同上
            let time = unsafe { c_to_string(times[index]) };
            marks.push((alarm_id, date, time));
        }
        handle.transaction(|doc| jiwei_core::alarms::mark_fired_many(doc, &marks))?;
        Ok(())
    }
}

/// 一行闹钟页（`id` / `name` 借用句柄，不 `jiwei_string_free`）。
#[repr(C)]
pub struct AlarmPageRow
{
    pub id: *const c_char,
    pub name: *const c_char,
    pub enabled: i32,
    pub alarm_count: i32,
}

/// 一行闹钟（字符串借用句柄；没有 LastFired 时是空串，不是 NULL）。
#[repr(C)]
pub struct AlarmRow
{
    pub id: *const c_char,
    pub page_id: *const c_char,
    pub time: *const c_char,
    pub time_valid: i32,
    pub label: *const c_char,
    pub sound: *const c_char,
    pub enabled: i32,
    pub last_fired_date: *const c_char,
    pub last_fired_time: *const c_char,
}

fn alarm_page_row(page: &AlarmPage) -> AlarmPageRow
{
    AlarmPageRow {
        id: c_string_ref(&page.id),
        name: c_string_ref(&page.name),
        enabled: i32::from(page.enabled),
        alarm_count: page.alarms.len() as i32,
    }
}

impl FreeBatchRow for AlarmPageRow
{
    type Source = AlarmPage;

    unsafe fn free_owned_strings(&self)
    {
        // SAFETY: 这些指针都由 c_string_ref 分配，且只回收一次
        unsafe {
            free_c_string(self.id);
            free_c_string(self.name);
        }
    }
}

/// 组装 `AlarmRow` 的中间行：排序后的闹钟加上页 id 与该条自己的 LastFired。
struct AlarmBatchItem
{
    id: String,
    page_id: String,
    time: String,
    time_valid: bool,
    label: String,
    sound: String,
    enabled: bool,
    last_fired_date: String,
    last_fired_time: String,
}

fn alarm_row(item: &AlarmBatchItem) -> AlarmRow
{
    AlarmRow {
        id: c_string_ref(&item.id),
        page_id: c_string_ref(&item.page_id),
        time: c_string_ref(&item.time),
        time_valid: i32::from(item.time_valid),
        label: c_string_ref(&item.label),
        sound: c_string_ref(&item.sound),
        enabled: i32::from(item.enabled),
        last_fired_date: c_string_ref(&item.last_fired_date),
        last_fired_time: c_string_ref(&item.last_fired_time),
    }
}

impl FreeBatchRow for AlarmRow
{
    type Source = AlarmBatchItem;

    unsafe fn free_owned_strings(&self)
    {
        // SAFETY: 这些指针都由 c_string_ref 分配，且只回收一次
        unsafe {
            for ptr in [
                self.id,
                self.page_id,
                self.time,
                self.label,
                self.sound,
                self.last_fired_date,
                self.last_fired_time,
            ] {
                free_c_string(ptr);
            }
        }
    }
}

/// 整批取回页（id / 名称 / 总开关 / 条数），返回总行数；`capacity <= 0` 只问大小。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_pages_batch(
    handle: *mut AlarmsHandle,
    rows: *mut *const AlarmPageRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_alarms_load 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    if handle.pages_batch.is_none() {
        handle.pages_batch = Some(BatchRows::build(&handle.doc.pages, alarm_page_row));
    }
    handle.pages_batch.as_ref().expect("刚装配过").fill(rows, capacity)
}

/// 整批取回某一页的闹钟（按 HH:mm / 文本 / id 排序）。返回总行数；页不存在返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_alarms_alarms_batch(
    handle: *mut AlarmsHandle,
    page_id: *const c_char,
    rows: *mut *const AlarmRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_alarms_load 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    // SAFETY: page_id 按约定指向 NUL 结尾字符串
    let page_id = unsafe { c_to_string(page_id) };
    let Some(page) = handle.doc.pages.iter().find(|page| page.id == page_id) else {
        set_last_error(format!("闹钟页不存在: {page_id}"));
        return -1;
    };

    if !handle.alarms_batches.iter().any(|(id, _)| id == &page_id) {
        let items: Vec<AlarmBatchItem> = jiwei_core::alarms::sorted_alarms(page)
            .into_iter()
            .map(|alarm: &Alarm| {
                let fired = handle.doc.last_fired.get(&alarm.id);
                AlarmBatchItem {
                    id: alarm.id.clone(),
                    page_id: page_id.clone(),
                    time: alarm.time.clone(),
                    time_valid: alarm.time_valid(),
                    label: alarm.label.clone(),
                    sound: alarm.sound.clone(),
                    enabled: alarm.enabled,
                    last_fired_date: fired.map_or_else(String::new, |mark| mark.date.clone()),
                    last_fired_time: fired.map_or_else(String::new, |mark| mark.time.clone()),
                }
            })
            .collect();
        handle.alarms_batches.push((page_id.clone(), BatchRows::build(&items, alarm_row)));
    }
    handle
        .alarms_batches
        .iter()
        .find(|(id, _)| id == &page_id)
        .expect("刚装配过")
        .1
        .fill(rows, capacity)
}

// ---- 呈现文案：时长格式化（口径与测试在 jiwei-core::format，这里只过接缝）----

/// 卡片短文案（短时长文案；≤0 返回空串；"⏱ "前缀由视图拼接）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_format_duration_short(total_seconds: i32) -> *mut c_char
{
    string_to_c(&jiwei_core::format::format_duration_short(total_seconds))
}

/// 详情窗长文案（目标详情窗时长文案；非零段逐级拼接，全零 "0s"）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_format_duration_long(total_seconds: i32) -> *mut c_char
{
    string_to_c(&jiwei_core::format::format_duration_long(total_seconds))
}

// ---- 目标变更操作（M5，自动保存到加载时的文件）----

unsafe fn goals_mut<'a>(handle: *const GoalsHandle) -> Option<&'a mut GoalsHandle>
{
    // SAFETY: 句柄由 jiwei_goals_load 创建；C++ 侧保证无并发调用
    unsafe { mut_ref(handle) }
}

/// 状态动作号（0=完成 1=失败 2=搁置 3=重新开始）→ 核心的动作枚举。
///
/// **这几个整数就是 ABI 契约**，两侧各有一条测试钉住它：这里
/// （`status_action_ffi_values_are_the_contract`）与 C++ 的 `GoalStatusSlotsTest`。
/// 单独抽出来只为"能测"——它以前是这个函数体里的一个内联 match。
pub(crate) fn status_action_from_ffi(action: i32) -> Option<jiwei_core::goals_ops::StatusAction>
{
    use jiwei_core::goals_ops::StatusAction;
    match action {
        0 => Some(StatusAction::Complete),
        1 => Some(StatusAction::Fail),
        2 => Some(StatusAction::Pending),
        3 => Some(StatusAction::Reactivate),
        _ => None,
    }
}

/// 状态流转：action 0=完成 1=失败 2=搁置 3=重新开始。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_change_status(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    action: i32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        let action = status_action_from_ffi(action)
            .ok_or_else(|| format!("未知状态动作 {action}"))?;
        jiwei_core::goals_ops::change_status(handle.goals_mut(), &id, action, jiwei_core::goals_ops::now())?;
        handle.save()
    }
}

/// 新建根目标，返回新目标 ID（需用 jiwei_string_free 释放）；失败返回 NULL。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_add_root(
    handle: *const GoalsHandle,
    title: *const c_char,
    description: *const c_char,
    goal_type: i32,
) -> *mut c_char
{
    let result = (|| -> Result<String, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定指向 NUL 结尾
        let title = unsafe { c_to_string(title) };
        let description = if description.is_null() {
            String::new()
        } else {
            // SAFETY: 同上
            unsafe { c_to_string(description) }
        };
        let goal_type = jiwei_core::model::GoalType::from_ffi(goal_type)
            .ok_or_else(|| format!("未知目标类型 {goal_type}"))?;
        let goal = jiwei_core::goals_ops::new_goal(&title, &description, goal_type, jiwei_core::goals_ops::now());
        let id = goal.id.clone();
        jiwei_core::goals_ops::add_root(handle.goals_mut(), goal);
        handle.save()?;
        Ok(id)
    })();
    match result {
        Ok(id) => string_to_c(&id),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 添加子目标，返回新目标 ID；失败返回 NULL。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_add_child(
    handle: *const GoalsHandle,
    parent_id: *const c_char,
    title: *const c_char,
    description: *const c_char,
    goal_type: i32,
) -> *mut c_char
{
    let result = (|| -> Result<String, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定指向 NUL 结尾
        let parent_id = unsafe { c_to_string(parent_id) };
        let title = unsafe { c_to_string(title) };
        let description = if description.is_null() {
            String::new()
        } else {
            // SAFETY: 同上
            unsafe { c_to_string(description) }
        };
        let goal_type = jiwei_core::model::GoalType::from_ffi(goal_type)
            .ok_or_else(|| format!("未知目标类型 {goal_type}"))?;
        let child = jiwei_core::goals_ops::new_goal(&title, &description, goal_type, jiwei_core::goals_ops::now());
        let id = child.id.clone();
        jiwei_core::goals_ops::add_child(handle.goals_mut(), &parent_id, child, jiwei_core::goals_ops::now())?;
        handle.save()?;
        Ok(id)
    })();
    match result {
        Ok(id) => string_to_c(&id),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 更新目标字段（标题变化时同步会话记录标题）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_update_fields(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    title: *const c_char,
    description: *const c_char,
    process_analysis: *const c_char,
    result_feedback: *const c_char,
    goal_type: i32,
    sessions_path: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定指向 NUL 结尾
        let id = unsafe { c_to_string(goal_id) };
        let title = unsafe { c_to_string(title) };
        let description = unsafe { c_to_string(description) };
        let process = unsafe { c_to_string(process_analysis) };
        let result_feedback = unsafe { c_to_string(result_feedback) };
        let goal_type = jiwei_core::model::GoalType::from_ffi(goal_type)
            .ok_or_else(|| format!("未知目标类型 {goal_type}"))?;

        // 与 record_session_in / remove 同一形状：在副本上改，sessions 也先准备好，
        // 两份都写完才换掉句柄里的树。这样"标题已改、会话标题没跟上"不会发生在一个
        // 返回失败的调用里。
        let mut goals = (*handle.goals).clone();
        let outcome = jiwei_core::goals_ops::update_fields(
            &mut goals, &id, &title, &description, &process, &result_feedback, goal_type,
            jiwei_core::goals_ops::now(),
        )?;
        // 五个字段一个都没变（空保存）：**不落盘**——因此也不会触发数据变更通知、不会让
        // 各窗口白刷一轮；但保存本身仍然算成功（界面行为不变）。
        if !outcome.changed {
            return Ok(());
        }
        commit_field_update(handle, goals, &id, outcome.renamed, sessions_path)
    }
}

/// 详情窗的 masked 更新：只改 `mask` 置位的字段（位见 `jiwei-core::goals_ops::fields`）。
///
/// **未置位字段保留磁盘上的最新值**：函数先重新读一份 goals.json 再合并，而不是拿句柄
/// 打开时那份快照整组写回。两个详情窗/另一个页面刚写过的字段因此不会被这次保存打回旧值
/// （ADR-0164）。mask 为 0 是 no-op，不读盘也不落盘。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_update_fields_masked(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    title: *const c_char,
    description: *const c_char,
    process_analysis: *const c_char,
    result_feedback: *const c_char,
    goal_type: i32,
    sessions_path: *const c_char,
    mask: u32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        if mask == 0 {
            return Ok(());
        }
        // SAFETY: goal_id 按约定指向 NUL 结尾
        let id = unsafe { c_to_string(goal_id) };
        // 未置位的字符串参数根本不读：调用方可以传 NULL/空串，语义都只是"不改这一格"。
        let read_text = |ptr: *const c_char, bit: u32, name: &str| -> Result<String, String> {
            if mask & bit == 0 {
                return Ok(String::new());
            }
            if ptr.is_null() {
                return Err(format!("{name}为空指针"));
            }
            // SAFETY: 置位时按约定指向 NUL 结尾
            Ok(unsafe { c_to_string(ptr) })
        };
        let title = read_text(title, jiwei_core::goals_ops::fields::TITLE, "标题")?;
        let description = read_text(
            description,
            jiwei_core::goals_ops::fields::DESCRIPTION,
            "描述",
        )?;
        let process = read_text(
            process_analysis,
            jiwei_core::goals_ops::fields::PROCESS_ANALYSIS,
            "过程分析",
        )?;
        let result_feedback = read_text(
            result_feedback,
            jiwei_core::goals_ops::fields::RESULT_FEEDBACK,
            "结果反馈",
        )?;
        // 类型位未置位时不校验 `goal_type`：它不参与这次写，坏值也不该让保存失败。
        let goal_type = if mask & jiwei_core::goals_ops::fields::GOAL_TYPE != 0 {
            jiwei_core::model::GoalType::from_ffi(goal_type)
                .ok_or_else(|| format!("未知目标类型 {goal_type}"))?
        } else {
            jiwei_core::model::GoalType::LongTerm
        };

        // 读回磁盘最新：句柄打开后别处可能已经写过未置位的字段。合并的是磁盘那一份，
        // 不是句柄里的快照——这是"只改置位字段"在磁盘上的实际含义。
        let mut goals = storage::load_goals(&handle.path)?;
        let outcome = jiwei_core::goals_ops::update_fields_masked(
            &mut goals, &id, &title, &description, &process, &result_feedback, goal_type, mask,
            jiwei_core::goals_ops::now(),
        )?;
        if !outcome.changed {
            return Ok(());
        }
        commit_field_update(handle, goals, &id, outcome.renamed, sessions_path)
    }
}

/// 字段更新与 sessions 同步的公共收尾：会话先在内存里准备好，两份一起提交。
/// 调用方已完成"树副本上 apply + 校验"，且只在 `changed` 时进来。
fn commit_field_update(
    handle: &mut GoalsHandle,
    goals: Vec<Goal>,
    goal_id: &str,
    renamed: Option<(String, String)>,
    sessions_path: *const c_char,
) -> Result<(), String>
{
    let mut sessions_update = None;
    if let Some((_old, new_title)) = renamed {
        // NULL 路径沿用头文件的约定：跳过同步（不是失败）。
        if !sessions_path.is_null() {
            // SAFETY: sessions_path 按约定指向 NUL 结尾字符串
            let sessions_path = unsafe { path_from_c(sessions_path) }?;
            if sessions_path.exists() {
                let mut sessions = storage::load_sessions(&sessions_path)?;
                if jiwei_core::sessions::sync_titles_in(&mut sessions, goal_id, &new_title) {
                    sessions_update = Some((sessions_path, sessions));
                }
            }
        }
    }
    handle.commit(goals, sessions_update)
}

/// 删除目标（级联删除其子孙与会话记录）。成功返回被删子树全部目标 ID
/// （'\n' 分隔，需用 jiwei_string_free 释放；调用方用于清理计时器引用）；失败返回 NULL。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_remove(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    sessions_path: *const c_char,
) -> *mut c_char
{
    let result = (|| -> Result<Vec<String>, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        // SAFETY: sessions_path 按约定指向 NUL 结尾字符串（先解析路径：路径不合法时
        // 连 goals 都不该动）
        let sessions_path = unsafe { path_from_c(sessions_path) }?;

        // 在副本上摘子树；sessions 的删改也先在内存里算好，两份一起提交。
        let mut goals = (*handle.goals).clone();
        // 父目标的时间线照旧记"移除了子目标「X」"——真删除与归属变更在这一层不分家（ADR-0030）
        let removed = jiwei_core::goals_ops::remove_from_tree(
            &mut goals,
            &id,
            jiwei_core::goals_ops::now(),
        )?;

        let sessions_update = if sessions_path.exists() {
            let sessions = storage::load_sessions(&sessions_path)?;
            let (kept, removed_count) =
                jiwei_core::sessions::retain_sessions_for_goal(sessions, &removed);
            (removed_count > 0).then_some((sessions_path, kept))
        } else {
            None
        };

        handle.commit(goals, sessions_update)?;
        // 这一下真的删掉了整棵子树：它的附件成了孤儿，当场清一次（ADR-0083）。
        // 时间线条目的删除不走这里——那边的清单由界面当场删。
        handle.cleanup_unreferenced();
        Ok(jiwei_core::model::subtree_ids(&removed))
    })();
    match result {
        Ok(ids) => string_to_c(&ids.join("\n")),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 重复目标"完成一次"，返回新的完成次数；失败返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_increment_recurring(handle: *const GoalsHandle, goal_id: *const c_char) -> i32
{
    let result = (|| -> Result<i32, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        let count = jiwei_core::goals_ops::increment_recurring(handle.goals_mut(), &id, jiwei_core::goals_ops::now())?;
        handle.save()?;
        Ok(count)
    })();
    match result {
        Ok(count) => count,
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

/// 挂靠到新父目标（new_parent_id 为 NULL 表示置顶）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_set_parent(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    new_parent_id: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        let new_parent = if new_parent_id.is_null() {
            None
        } else {
            // SAFETY: 同上
            Some(unsafe { c_to_string(new_parent_id) })
        };
        jiwei_core::goals_ops::set_parent(handle.goals_mut(), &id, new_parent.as_deref(), jiwei_core::goals_ops::now())?;
        handle.save()
    }
}

/// 读取目标单个字段：field 0=标题 1=描述 2=过程分析 3=结果反馈（需用 jiwei_string_free 释放）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_get_field(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    field: i32,
) -> *mut c_char
{
    let result = (|| -> Result<String, String> {
        // SAFETY: 句柄由 jiwei_goals_load 创建
        let handle = unsafe { handle.as_ref() }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        let goal = jiwei_core::model::find_goal(&handle.goals, &id)
            .ok_or_else(|| format!("目标 {id} 不存在"))?;
        Ok(match field {
            0 => goal.title.clone(),
            1 => goal.description.clone(),
            2 => goal.process_analysis.clone(),
            3 => goal.result_feedback.clone(),
            _ => return Err(format!("未知字段 {field}")),
        })
    })();
    match result {
        Ok(text) => string_to_c(&text),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

// ---- 目标窄查询（自加载：调用方不持句柄，单目标读取）----

/// 单目标时长：找到返回 1 并写出（本目标累计秒数, 含子孙累计秒数）；
/// 不存在返回 0；失败返回 -1。out 参数可为 NULL（不关心该项）。
/// 典型调用是周期轮询（详情窗时长标签每秒刷新、秒表从目标累计起步），
/// 因此把 load/查找/释放全部收在这一个调用里。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goal_durations(
    path: *const c_char,
    goal_id: *const c_char,
    out_elapsed: *mut i32,
    out_elapsed_with_children: *mut i32,
) -> i32
{
    let result = (|| -> Result<bool, String> {
        // SAFETY: path / goal_id 按约定指向 NUL 结尾字符串，path_from_c 内部做空指针检查
        let path = unsafe { path_from_c(path) }?;
        // SAFETY: goal_id 同上
        let id = unsafe { c_to_string(goal_id) };
        let goals = jiwei_core::storage::load_goals(&path)?;
        let Some(goal) = jiwei_core::model::find_goal(&goals, &id) else {
            return Ok(false);
        };
        if !out_elapsed.is_null() {
            // SAFETY: 调用方保证指针可写
            unsafe { *out_elapsed = goal.total_elapsed_seconds };
        }
        if !out_elapsed_with_children.is_null() {
            // SAFETY: 同上
            unsafe { *out_elapsed_with_children = goal.total_duration_including_children() };
        }
        Ok(true)
    })();
    match result {
        Ok(found) => i32::from(found),
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

/// 目标标题（自加载）。找到返回标题（jiwei_string_free 释放）；
/// 不存在或失败返回 NULL（用 jiwei_last_error 区分）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goal_title(path: *const c_char, goal_id: *const c_char) -> *mut c_char
{
    let result = (|| -> Result<Option<String>, String> {
        // SAFETY: path / goal_id 按约定指向 NUL 结尾字符串，path_from_c 内部做空指针检查
        let path = unsafe { path_from_c(path) }?;
        // SAFETY: goal_id 同上
        let id = unsafe { c_to_string(goal_id) };
        let goals = jiwei_core::storage::load_goals(&path)?;
        Ok(jiwei_core::model::find_goal(&goals, &id).map(|goal| goal.title.clone()))
    })();
    match result {
        Ok(Some(title)) => string_to_c(&title),
        Ok(None) => std::ptr::null_mut(),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

// ---- 全局目标与时间线（M6）----

/// 修复空 ID 目标（早期实现 NewGoal 缺陷遗留）；有修复时落盘。返回修复数量，失败返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_repair_ids(handle: *const GoalsHandle) -> i32
{
    let result = (|| -> Result<usize, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        let fixed = jiwei_core::goals_ops::repair_missing_ids(handle.goals_mut());
        if fixed > 0 {
            handle.save()?;
        }
        Ok(fixed)
    })();
    match result {
        Ok(fixed) => fixed as i32,
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

/// 旧时间线分类一次性迁移（ADR-0018）：旧想法(1)/旧问题(2) 一起归入记录(1)。
///
/// 返回**改动的条目数**（0 = 没有需要改的，没写盘），失败返回 -1。
///
/// **只在设置里的 `migrated_legacy_timeline_kinds` 还是 0 时调**，成功之后调用方负责把它置 1。
/// 本函数**不自己判断该不该迁**：两代编号重号（旧 2=问题 / 新 2=思考），数据形状答不了
/// "这条 2 是旧问题还是新思考"——从内容推断的判据必然在某个真实数据上翻车（踩过）。
///
/// 为什么是独立入口、而不是塞进 `jiwei_goals_load`：`load_goals` 是纯读，读路径不该写盘。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_migrate_timeline_kinds(handle: *const GoalsHandle) -> i32
{
    let result = (|| -> Result<usize, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        let before: usize = handle.goals.iter().map(count_legacy_kinds).sum();
        if !jiwei_core::storage::migrate_legacy_kinds(handle.goals_mut()) {
            return Ok(0);
        }
        handle.save()?;
        // 改动数 = 迁移前旧"问题"的数量。用迁移前的计数、而不是迁移后"记录"的个数：
        // 后者会把本来就在的记录一起算进去，调用方拿到的数字就没意义了。
        let changed = before;
        Ok(changed)
    })();
    match result {
        Ok(changed) => changed as i32,
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

/// 统计一棵目标树里"旧问题"(2) 的条数（迁移会改动的正是这些）。递归含子孙。
fn count_legacy_kinds(goal: &jiwei_core::model::Goal) -> usize
{
    let own = goal
        .timeline
        .iter()
        .filter(|e| e.entry_type == jiwei_core::model::TimelineEntryType::Thought)
        .count();
    own + goal.children.iter().map(count_legacy_kinds).sum::<usize>()
}

/// 确保全局目标存在并落盘：新建返回 1，已存在返回 0，失败返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_goals_ensure_global(handle: *const GoalsHandle) -> i32
{
    let result = (|| -> Result<bool, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        let created = timeline::ensure_global_goal(handle.goals_mut(), jiwei_core::goals_ops::now());
        if created {
            handle.save()?;
        }
        Ok(created)
    })();
    match result {
        Ok(created) => created.into(),
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

/// 目标时间线的**借用视图**（不透明句柄）。
///
/// `entries` 指向 `jiwei_timeline_query` 那个目标句柄里的 `Goal::timeline`：
/// **寿命 = 目标句柄**，且期间不得通过那个句柄改写目标树（`Vec` 可能重分配）。
/// C ABI 抹掉了生命周期，所以这条约定写在 `jiwei_ffi.h` 的 `jiwei_timeline_query` 上。
///
/// 以前这里持有 `Vec<TimelineEntryRow>`（content / attachments 全 clone）：打开一次时间线，
/// 同一条内容在 Rust 快照、C 串、Qt 值里各活一份。现在只剩 Qt 那一份。
pub struct TimelineHandle
{
    entries: *const TimelineEntry,
    len: usize,
    /// 批次接口的行存储；首次调用 `jiwei_timeline_rows` 时装配（惰性）。
    /// 行里不再有需要回收的 C 串（content 是借用视图），`BatchRows::drop` 只释放行本身。
    batch: Option<BatchRows<TimelineRow>>,
    /// 附件列的批次存储；首次调用 `jiwei_timeline_attachment_rows` 时逐行编码一次（惰性）。
    /// 下标与时间线条目一一对应；空附件指向共享的空串哨兵，非空项的所有权在
    /// `attachment_strings`（缓冲区就是借用指针的落点）。
    attachment_batch: Option<Vec<*const c_char>>,
    /// 非空附件编码文本的持有者；`attachment_batch` 里的指针指向这里。
    attachment_strings: Vec<CString>,
}

/// 空附件文本的共享哨兵：批次数组约定不发 NULL；空串只占这一个字节。
static EMPTY_ATTACHMENT_TEXT: [u8; 1] = [0];

impl TimelineHandle
{
    /// # Safety
    /// 目标句柄仍活着，且目标树自 `jiwei_timeline_query` 之后没有被改写。
    unsafe fn entries(&self) -> &[TimelineEntry]
    {
        if self.entries.is_null() || self.len == 0 {
            return &[];
        }
        // SAFETY: 由调用方按句柄约定保证
        unsafe { std::slice::from_raw_parts(self.entries, self.len) }
    }
}

/// 取目标时间线的**借用视图**（编辑/删除使用条目在 timeline 中的原始下标）；失败返回 NULL。
///
/// # Safety（调用方约定）
/// 返回的句柄只在 `handle` 活着、且目标树未被改写期间有效；必须先
/// `jiwei_timeline_free`，再 `jiwei_goals_free`。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_query(handle: *const GoalsHandle, goal_id: *const c_char) -> *mut TimelineHandle
{
    let result = (|| -> Result<(*const TimelineEntry, usize), String> {
        // SAFETY: 句柄由 jiwei_goals_load 创建
        let handle = unsafe { handle.as_ref() }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        let entries = timeline::entries(&handle.goals, &id)?;
        Ok((entries.as_ptr(), entries.len()))
    })();
    match result {
        Ok((entries, len)) => Box::into_raw(Box::new(TimelineHandle {
            entries,
            len,
            batch: None,
            attachment_batch: None,
            attachment_strings: Vec::new(),
        })),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 一个时间线条目（`TimelineEntry` 在 ABI 上的形状）。
///
/// 此前是 6 条逐字段 getter（`jiwei_timeline_{timestamp,type,index,content,image_count,
/// image_path}`，外加 `_count`）；`jiwei_timeline_rows` 一次取回整批。
///
/// **附件不在这里**：一行的附件是变长列表，放进定宽结构就得引入"指针 + 长度 + 池"那套。
/// 附件列改走 `jiwei_timeline_attachment_rows`：一次调用取回整列编码文本的**借用指针**，
/// 行结构因此保持严格定宽，泛型 `BatchRows` 不必为这一族破例。单行读法
/// `jiwei_timeline_attachments` 仍在（测试/探针）。
///
/// `content` 指向目标句柄里的 Rust `String` 字节，`content_len` 是它的长度（**不是** NUL 结尾）：
/// 生命周期与 `jiwei_timeline_query` 的目标句柄相同，**不要**对它调 `jiwei_string_free`。
#[repr(C)]
pub struct TimelineRow
{
    /// 条目在目标 timeline 中的原始下标（编辑/删除用）。
    pub index: i32,
    /// epoch 秒。
    pub timestamp: i64,
    /// 0=系统 1=记录 2=思考 3=决策。
    pub entry_type: i32,
    /// UTF-8 字节，长度见 `content_len`；借用，不释放。
    pub content: *const c_char,
    /// `content` 的字节数（i32：一条时间线不可能到 2 GB）。
    pub content_len: i32,
    /// 稳定身份（分析板活引用用）；借用，不释放。
    pub id: *const c_char,
    /// `id` 的字节数。
    pub id_len: i32,
}

impl FreeBatchRow for TimelineRow
{
    type Source = TimelineEntry;

    unsafe fn free_owned_strings(&self)
    {
        // content 是目标句柄里的借用视图：这里没有本行拥有的 C 串。
    }
}

fn timeline_row(index: usize, entry: &TimelineEntry) -> TimelineRow
{
    TimelineRow {
        index: index as i32,
        timestamp: entry.timestamp.timestamp(),
        entry_type: entry.entry_type as i32,
        content: entry.content.as_ptr().cast(),
        content_len: entry.content.len() as i32,
        id: entry.id.as_ptr().cast(),
        id_len: entry.id.len() as i32,
    }
}

/// 一次调用取回整批时间线条目：把行指针写进调用方数组，返回**总行数**。
/// `rows` 为 NULL 或 `capacity<=0` 时只返回总行数（先问大小）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_rows(
    handle: *mut TimelineHandle,
    rows: *mut *const TimelineRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_timeline_query 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    if handle.batch.is_none() {
        // SAFETY: 句柄约定：目标句柄活着、目标树未改写
        let entries = unsafe { handle.entries() };
        let rows = entries
            .iter()
            .enumerate()
            .map(|(index, entry)| timeline_row(index, entry))
            .collect();
        handle.batch = Some(BatchRows::from_rows(rows));
    }
    handle.batch.as_ref().expect("刚装配过").fill(rows, capacity)
}

/// 附件项里"类别号"与"路径"之间的分隔符。
///
/// 解析**只按第一个分隔符切**（`split_once`），所以路径里出现同一个字符也不会被切错——
/// 旧的"换行连接的裸路径"编码正是因此不敷使用（ADR-0031 / 规格第 11 条）。
const ATTACHMENT_FIELD_SEPARATOR: char = ',';

/// 附件列表 → FFI 文本：每项 `类别号,路径`，项与项之间 `'\n'` 连接。
fn encode_attachments(attachments: &[Attachment]) -> String
{
    attachments
        .iter()
        .map(|attachment| {
            format!(
                "{}{}{}",
                attachment.kind.to_ffi(),
                ATTACHMENT_FIELD_SEPARATOR,
                attachment.path
            )
        })
        .collect::<Vec<_>>()
        .join("\n")
}

/// 一次调用取回整批时间线条目的附件文本：把**借用指针**写进调用方数组，返回**总行数**。
///
/// 下标与 `jiwei_timeline_rows` 返回的行一一对应；每项是单行 getter
/// `jiwei_timeline_attachments` 的同一段编码文本（`类别号,路径`，`'\n'` 连接），
/// **空附件写空串**（不是 NULL）。指针指向句柄内部的 `CString`，生命周期 = 句柄，
/// 调用方**不得** `jiwei_string_free`。
///
/// 首次调用时逐行编码一次并缓存，之后复用；`rows` 为 NULL 或 `capacity<=0` 时只返回
/// 总行数（先问大小）。容量不足时写入前 `capacity` 项，仍返回总行数。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_attachment_rows(
    handle: *mut TimelineHandle,
    rows: *mut *const c_char,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_timeline_query 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    // 首次调用时装配（只做一次：之后复用同一批借用指针）
    if handle.attachment_batch.is_none() {
        // SAFETY: 句柄约定：目标句柄活着、目标树未改写
        let entries = unsafe { handle.entries() };
        let mut batch: Vec<*const c_char> = Vec::with_capacity(entries.len());
        let mut strings: Vec<CString> = Vec::new();
        for entry in entries {
            if entry.attachments.is_empty() {
                // 空附件占多数时不再逐行分配：所有空行共用同一个空串哨兵
                batch.push(EMPTY_ATTACHMENT_TEXT.as_ptr().cast());
            } else {
                // 批次数组约定不发 NULL；极端的含内嵌 NUL 文本退化成空串
                let text = CString::new(encode_attachments(&entry.attachments)).unwrap_or_default();
                batch.push(text.as_ptr());
                strings.push(text);
            }
        }
        handle.attachment_batch = Some(batch);
        handle.attachment_strings = strings;
    }
    let batch = handle.attachment_batch.as_ref().expect("刚装配过");
    let total = batch.len() as i32;
    if rows.is_null() || capacity <= 0 {
        return total;
    }
    // SAFETY: 调用方按约定提供可写 capacity 个指针的数组
    let out = unsafe { std::slice::from_raw_parts_mut(rows, capacity as usize) };
    let count = batch.len().min(capacity as usize);
    for (slot, text) in out.iter_mut().zip(batch.iter()).take(count) {
        *slot = *text;
    }
    total
}

/// 一项 `类别号,路径` → 附件。类别号不认识、缺分隔符、缺路径都**报错**（写入时拒绝）。
fn parse_attachment(item: &str) -> Result<Attachment, String>
{
    let (kind_text, path) = item
        .split_once(ATTACHMENT_FIELD_SEPARATOR)
        .ok_or_else(|| format!("附件项缺少分隔符（应为“类别号,路径”）：{item}"))?;
    let number: i32 = kind_text
        .trim()
        .parse()
        .map_err(|_| format!("附件类别不是数字：{item}"))?;
    let kind = AttachmentKind::from_ffi(number)
        .ok_or_else(|| format!("未知附件类别 {number}（只能是 0=图片 1=视频 2=语音 3=其它文件）"))?;
    if path.is_empty() {
        return Err(format!("附件项没有路径：{item}"));
    }
    Ok(Attachment {
        kind,
        path: path.to_string(),
    })
}

/// FFI 文本 → 附件列表。空串/NULL 表示"没有附件"（与"越界返回 NULL"可区分）。
unsafe fn decode_attachments(text: *const c_char) -> Result<Vec<Attachment>, String>
{
    if text.is_null() {
        return Ok(Vec::new());
    }
    // SAFETY: text 按约定指向 NUL 结尾字符串
    let raw = unsafe { c_to_string(text) };
    raw.split('\n')
        .filter(|item| !item.is_empty())
        .map(parse_attachment)
        .collect()
}

/// 从条目里摘下来的这些附件里，界面**可以删的文件**（判据在
/// `jiwei_core::attachments::cleanable_files`）：自产，而且整棵树里再没有别的附件指着同一个位置。
/// 数据目录取自句柄加载时那个文件——自产附件记的相对路径就是相对它解析的。
fn cleanable_files(handle: &GoalsHandle, removed: &[Attachment]) -> Vec<Attachment>
{
    match handle.path.parent() {
        Some(data_dir) => jiwei_core::attachments::cleanable_files(&handle.goals, data_dir, removed),
        None => Vec::new(),
    }
}

/// 这个路径的文件是不是**应用自己产出的**（自产 = 数据目录内的相对路径，ADR-0032）：
/// 1 = 自产（应用可以删），0 = 引用型或判不准（**永远不删**）。空 / NULL 路径按引用处理。
///
/// 判据只有一份实现（`jiwei_core::attachments`）。界面问它"移除这个附件要不要确认"
/// ——自产的会连带删文件所以要问，引用型只是摘引用所以不问。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_attachment_is_self_produced(path: *const c_char) -> i32
{
    if path.is_null() {
        return 0;
    }
    // SAFETY: path 按约定指向 NUL 结尾字符串
    let path = unsafe { c_to_string(path) };
    i32::from(jiwei_core::attachments::is_self_produced(&path))
}

/// 这个路径**形状上**是不是指向数据目录之外（盘符开头 / 根开头 / UNC）：
/// 1 = 绝对形状（"文件在哪"就照它自己），0 = 相对形状（要拼上数据目录才找得到）。
/// 空 / NULL 路径返回 0（判不准，与 `source_of` 同一条"按相对处理"的取向）。
///
/// 与 `jiwei_attachment_is_self_produced` **不是同一个问题**：前者答"文件在哪"、后者答
/// "应用能不能删"。`../outside/x.png` 的形状是相对的（拼数据目录），来源却是引用（不删）。
/// 界面拼附件的真实位置用它（见 `timeline_images::attachmentFullPath`）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_attachment_is_absolute_path(path: *const c_char) -> i32
{
    if path.is_null() {
        return 0;
    }
    // SAFETY: path 按约定指向 NUL 结尾字符串
    let path = unsafe { c_to_string(path) };
    i32::from(jiwei_core::attachments::is_absolute_shape(&path))
}

/// 某条目全部附件的编码文本（每项 `类别号,路径`，`'\n'` 连接；需用 `jiwei_string_free` 释放）。
/// 越界返回 NULL；空字符串表示该条目没有附件。
///
/// 整列读取请用 `jiwei_timeline_attachment_rows`（一次编码、借用指针）；这条单行接口
/// 留给旧调用点与测试，每次调用都会重新编码并转移所有权。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_attachments(
    handle: *const TimelineHandle,
    index: i32,
) -> *mut c_char
{
    // SAFETY: 句柄由 jiwei_timeline_query 创建；寿命约定见该函数
    unsafe { handle.as_ref() }
        .and_then(|h| unsafe { h.entries() }.get(index.max(0) as usize))
        .map_or(std::ptr::null_mut(), |entry| {
            string_to_c(&encode_attachments(&entry.attachments))
        })
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_free(handle: *mut TimelineHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_timeline_query 创建
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// 添加时间线条目（entry_type 见 `TimelineEntryType`：0=系统 1=记录 2=思考 3=决策；
/// attachments 为 `'\n'` 连接的 `类别号,路径`，可 NULL）。成功返回 1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_add(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    content: *const c_char,
    entry_type: i32,
    attachments: *const c_char,
) -> i32
{
    ffi_action! {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定指向 NUL 结尾
        let id = unsafe { c_to_string(goal_id) };
        let content = unsafe { c_to_string(content) };
        let entry_type = jiwei_core::model::TimelineEntryType::from_ffi(entry_type)
            .ok_or_else(|| format!("未知时间线分类 {entry_type}"))?;
        let attachments = unsafe { decode_attachments(attachments) }?;
        timeline::add_entry(
            handle.goals_mut(),
            &id,
            &content,
            entry_type,
            attachments,
            jiwei_core::goals_ops::now(),
        )?;
        handle.save()
    }
}

/// 更新时间线条目（覆盖内容与附件列表）。返回**这个条目不再引用、而且整棵树里再没人指着**的
/// 自产附件（`'\n'` 连接的 `类别号,路径`，调用方据此清理物理文件；需用 `jiwei_string_free`
/// 释放）。失败返回 NULL。
///
/// 引用型附件**不交回**：磁盘上那是用户自己的文件，条目里摘掉引用就够了（ADR-0032）。
/// "要清哪些文件"因此不必让界面自己去判来源。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_update(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    index: i32,
    content: *const c_char,
    attachments: *const c_char,
) -> *mut c_char
{
    let result = (|| -> Result<Vec<Attachment>, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 字符串参数按约定约定指向 NUL 结尾
        let id = unsafe { c_to_string(goal_id) };
        let content = unsafe { c_to_string(content) };
        let attachments = unsafe { decode_attachments(attachments) }?;
        let removed = timeline::update_entry(
            handle.goals_mut(),
            &id,
            index.max(0) as usize,
            &content,
            attachments,
            jiwei_core::goals_ops::now(),
        )?;
        handle.save()?;
        Ok(cleanable_files(&handle, &removed))
    })();
    match result {
        Ok(removed) => string_to_c(&encode_attachments(&removed)),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 删除时间线条目，返回被删条目**不再被任何人引用**的自产附件（`'\n'` 连接的 `类别号,路径`，
/// 调用方据此清理物理文件；需用 `jiwei_string_free` 释放）。失败返回 NULL。
///
/// 引用型附件**不交回**（同上）：它们不是应用产出的文件，界面拿到的东西里因此只含自产。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timeline_delete(
    handle: *const GoalsHandle,
    goal_id: *const c_char,
    index: i32,
) -> *mut c_char
{
    let result = (|| -> Result<Vec<Attachment>, String> {
        let handle = unsafe { goals_mut(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: goal_id 按约定指向 NUL 结尾字符串
        let id = unsafe { c_to_string(goal_id) };
        let entry = timeline::remove_entry(handle.goals_mut(), &id, index.max(0) as usize)?;
        handle.save()?;
        Ok(cleanable_files(&handle, &entry.attachments))
    })();
    match result {
        Ok(attachments) => string_to_c(&encode_attachments(&attachments)),
        Err(e) => {
            set_last_error(e);
            std::ptr::null_mut()
        }
    }
}

/// 清理引用已删除目标的孤立会话记录（
/// 清理孤立会话）。成功返回删除条数（可能为 0），失败返回 -1。
///
/// **按路径的入口**：自己先把 goals.json 整份加载一遍。启动写会话已经有那棵树，
/// 应该走 [`jiwei_sessions_cleanup_orphaned_in`]；这一条留给外部消费方与对照测试。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_sessions_cleanup_orphaned(
    sessions_path: *const c_char,
    goals_path: *const c_char,
) -> i32
{
    let result = (|| -> Result<usize, String> {
        // SAFETY: 路径按约定指向 NUL 结尾字符串
        let sessions_path = unsafe { path_from_c(sessions_path) }?;
        // SAFETY: 同上
        let goals_path = unsafe { path_from_c(goals_path) }?;
        let goals = storage::load_goals(&goals_path)?;
        jiwei_core::sessions::cleanup_orphaned_sessions(&sessions_path, &goals)
    })();
    match result {
        Ok(removed) => removed as i32,
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

/// 用**已经打开的目标句柄**清理孤立会话记录。
///
/// 判据与 [`jiwei_sessions_cleanup_orphaned`] 逐字相同
/// （`sessions::cleanup_orphaned_sessions`：id **或**标题任一命中现存目标就保留），
/// 并且只在真的删掉东西时落盘。区别只在目标树从哪来：这里直接用句柄里那棵，
/// 不再读一遍 goals.json——启动写会话（`GoalRepository::Edit`）本来就开着它。
///
/// 成功返回删除条数（可能为 0），失败返回 -1。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_sessions_cleanup_orphaned_in(
    handle: *const GoalsHandle,
    sessions_path: *const c_char,
) -> i32
{
    let result = (|| -> Result<usize, String> {
        // SAFETY: 句柄由 jiwei_goals_load 创建
        let handle = unsafe { handle.as_ref() }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 路径按约定指向 NUL 结尾字符串
        let sessions_path = unsafe { path_from_c(sessions_path) }?;
        jiwei_core::sessions::cleanup_orphaned_sessions(&sessions_path, &handle.goals)
    })();
    match result {
        Ok(removed) => removed as i32,
        Err(e) => {
            set_last_error(e);
            -1
        }
    }
}

// ---- 统计与报表（M7）----

unsafe fn load_sessions_and_goals(
    sessions_path: *const c_char,
    goals_path: *const c_char,
    goals_stamp: Option<&str>,
) -> Result<(Vec<jiwei_core::SessionRecord>, Arc<Vec<Goal>>), String>
{
    // SAFETY: 路径按约定指向 NUL 结尾字符串
    let sessions_path = unsafe { path_from_c(sessions_path) }?;
    let sessions = storage::load_sessions(&sessions_path)?;
    let goals = if goals_path.is_null() {
        Arc::new(Vec::new())
    } else {
        // SAFETY: 同上
        let goals_path = unsafe { path_from_c(goals_path) }?;
        match goals_stamp {
            Some(stamp) if !stamp.is_empty() => load_goals_snapshot(&goals_path, stamp)?,
            _ => Arc::new(storage::load_goals(&goals_path)?),
        }
    };
    Ok((sessions, goals))
}

fn epoch_day(date: chrono::NaiveDate) -> i64
{
    date
        .signed_duration_since(chrono::NaiveDate::from_ymd_opt(1970, 1, 1).unwrap())
        .num_days()
}

/// 统计快照（统计页一次取全量；不透明句柄）。
pub struct StatsHandle
{
    today_stats: DayStats,
    yesterday_stats: DayStats,
    weekly: Vec<DayStats>,
    monthly: DayStats,
    total: DayStats,
    streak_days: i32,
    active_days: i32,
    activity: Vec<stats::GoalActivity>,
    heatmap: Vec<DayStats>,
    /// 批次接口的行存储；首次调用对应的 `_rows` 时装配（惰性）。
    /// 随句柄释放（`BatchRows::drop` 回收行里的 C 串）。
    activity_batch: Option<BatchRows<StatsActivityRow>>,
    heat_batch: Option<BatchRows<StatsHeatRow>>,
}

/// 一次加载统计页全部数据（口径按当前设计）；失败返回 NULL。
///
/// 这条**没有指纹参数**，goals.json 总是重新解析（测试 / 外部调用方用）。界面走
/// [`jiwei_stats_load_stamped`]，让统计页与目标页共用同一份读快照（ADR-0151）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_stats_load(
    sessions_path: *const c_char,
    goals_path: *const c_char,
) -> *mut StatsHandle
{
    stats_load_impl(sessions_path, goals_path, None)
}

/// 带内容指纹的统计加载：sessions 照常读，goals 走读快照（`(路径, 指纹)` 命中即复用）。
///
/// `goals_content_stamp_utf8` 来自 C++ `Watcher::contentStamp`；NULL 或空串等价于
/// [`jiwei_stats_load`]。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_stats_load_stamped(
    sessions_path: *const c_char,
    goals_path: *const c_char,
    goals_content_stamp_utf8: *const c_char,
) -> *mut StatsHandle
{
    let stamp = if goals_content_stamp_utf8.is_null() {
        None
    } else {
        // SAFETY: 指纹按约定指向 NUL 结尾 UTF-8 字符串
        Some(unsafe { c_to_string(goals_content_stamp_utf8) })
    };
    stats_load_impl(sessions_path, goals_path, stamp.as_deref())
}

fn stats_load_impl(
    sessions_path: *const c_char,
    goals_path: *const c_char,
    goals_stamp: Option<&str>,
) -> *mut StatsHandle
{
    ffi_boxed!(StatsHandle,
            // SAFETY: 路径按约定指向 NUL 结尾字符串
            let (sessions, goals) = unsafe { load_sessions_and_goals(sessions_path, goals_path, goals_stamp) }?;
            let today = chrono::Local::now().date_naive();
            // 一次会话遍历 + 一次目标遍历：此前这里是八次独立调用（sessions 被扫十五遍、
            // 热力图还为 84 个日期各扫一遍 goals）。口径全在 `stats::dashboard` 里。
            let dashboard = stats::dashboard(&sessions, &goals, today);
            Ok(StatsHandle {
                today_stats: dashboard.today,
                yesterday_stats: dashboard.yesterday,
                weekly: dashboard.weekly,
                monthly: dashboard.monthly,
                total: dashboard.total,
                streak_days: dashboard.streak_days,
                active_days: dashboard.active_days,
                activity: dashboard.activity,
                heatmap: dashboard.heatmap,
                activity_batch: None,
                heat_batch: None,
            })
    )
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_stats_free(handle: *mut StatsHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_stats_load 创建
        drop(unsafe { Box::from_raw(handle) });
    }
}

value_getter!(jiwei_stats_today_focus_sessions, StatsHandle, i32, 0, |h| h.today_stats.focus_sessions);
value_getter!(jiwei_stats_today_focus_seconds, StatsHandle, i32, 0, |h| h.today_stats.total_focus_seconds);
value_getter!(jiwei_stats_today_fragment_sessions, StatsHandle, i32, 0, |h| h.today_stats.fragment_sessions);
value_getter!(jiwei_stats_today_fragment_seconds, StatsHandle, i32, 0, |h| h.today_stats.total_fragment_seconds);
value_getter!(jiwei_stats_yesterday_focus_sessions, StatsHandle, i32, 0, |h| h.yesterday_stats.focus_sessions);
value_getter!(jiwei_stats_yesterday_focus_seconds, StatsHandle, i32, 0, |h| h.yesterday_stats.total_focus_seconds);
value_getter!(jiwei_stats_yesterday_fragment_sessions, StatsHandle, i32, 0, |h| h.yesterday_stats.fragment_sessions);
value_getter!(jiwei_stats_yesterday_fragment_seconds, StatsHandle, i32, 0, |h| h.yesterday_stats.total_fragment_seconds);

value_getter!(jiwei_stats_month_focus_seconds, StatsHandle, i32, 0, |h| h.monthly.total_focus_seconds);
value_getter!(jiwei_stats_month_fragment_seconds, StatsHandle, i32, 0, |h| h.monthly.total_fragment_seconds);
value_getter!(jiwei_stats_total_focus_sessions, StatsHandle, i32, 0, |h| h.total.focus_sessions);
value_getter!(jiwei_stats_total_focus_seconds, StatsHandle, i32, 0, |h| h.total.total_focus_seconds);
value_getter!(jiwei_stats_total_fragment_sessions, StatsHandle, i32, 0, |h| h.total.fragment_sessions);
value_getter!(jiwei_stats_total_fragment_seconds, StatsHandle, i32, 0, |h| h.total.total_fragment_seconds);

value_getter!(
    /// 连续专注天数；句柄无效返回 0。
    jiwei_stats_streak_days, StatsHandle, i32, 0, |h| h.streak_days);

value_getter!(
    /// 总活跃天数；句柄无效返回 0。
    jiwei_stats_active_days, StatsHandle, i32, 0, |h| h.active_days);

index_getter!(
    /// 本周第 i 天（0=周日）的番茄专注秒数。
    jiwei_stats_week_focus_seconds, StatsHandle, weekly, i32, 0, |d| d.total_focus_seconds);

// `jiwei_stats_week_focus_sessions`（本周第 i 天的番茄**次数**）已删除：次数与秒数是同一份
// 日行的两个字段，C++ 侧报表只走 `jiwei_report_*`，这一条全仓零引用。

index_getter!(
    /// 本周第 i 天（0=周日）的碎片秒数。
    jiwei_stats_week_fragment_seconds, StatsHandle, weekly, i32, 0, |d| d.total_fragment_seconds);

/// 一行今日目标活动（`GoalActivity` 在 ABI 上的形状）。
///
/// 此前是 3 条 index getter + 1 条 count；`jiwei_stats_activity_rows` 一次取回整批。
/// `goal_title` 指向句柄内部持有的 C 串（借用）：生命周期与 `jiwei_stats_handle` 相同，
/// **不要**对它调 `jiwei_string_free`。
#[repr(C)]
pub struct StatsActivityRow
{
    pub goal_title: *const c_char,
    pub pomodoro_count: i32,
    pub fragment_count: i32,
}

impl FreeBatchRow for StatsActivityRow
{
    type Source = stats::GoalActivity;

    unsafe fn free_owned_strings(&self)
    {
        // SAFETY: 该指针由 c_string_ref（CString::into_raw）产生，只回收一次
        unsafe { free_c_string(self.goal_title) };
    }
}

fn stats_activity_row(activity: &stats::GoalActivity) -> StatsActivityRow
{
    StatsActivityRow {
        goal_title: c_string_ref(&activity.goal_title),
        pomodoro_count: activity.pomodoro_count,
        fragment_count: activity.fragment_count,
    }
}

/// 一次调用取回整批今日目标活动：把行指针写进调用方数组，返回**总行数**。
/// `rows` 为 NULL 或 `capacity<=0` 时只返回总行数（先问大小）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_stats_activity_rows(
    handle: *mut StatsHandle,
    rows: *mut *const StatsActivityRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_stats_load 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    if handle.activity_batch.is_none() {
        handle.activity_batch = Some(BatchRows::build(&handle.activity, stats_activity_row));
    }
    handle
        .activity_batch
        .as_ref()
        .expect("刚装配过")
        .fill(rows, capacity)
}

/// 一个热力图单元格（`DayStats` 在 ABI 上的形状；无字符串字段）。
///
/// 此前是 6 条 index getter + 1 条 count；`jiwei_stats_heat_rows` 一次取回整批。
#[repr(C)]
pub struct StatsHeatRow
{
    /// Unix 纪元天数（与 `QDate(1970,1,1).addDays(n)` 对应）。
    pub epoch_day: i64,
    pub focus_sessions: i32,
    pub focus_seconds: i32,
    pub fragment_sessions: i32,
    pub fragment_seconds: i32,
    pub completed_goals: i32,
}

impl FreeBatchRow for StatsHeatRow
{
    type Source = DayStats;

    unsafe fn free_owned_strings(&self)
    {
        // 热力图行没有字符串字段：无需回收。
    }
}

fn stats_heat_row(day: &DayStats) -> StatsHeatRow
{
    StatsHeatRow {
        epoch_day: epoch_day(day.date),
        focus_sessions: day.focus_sessions,
        focus_seconds: day.total_focus_seconds,
        fragment_sessions: day.fragment_sessions,
        fragment_seconds: day.total_fragment_seconds,
        completed_goals: day.completed_goals,
    }
}

/// 一次调用取回整批热力图格子：把行指针写进调用方数组，返回**总行数**。
/// `rows` 为 NULL 或 `capacity<=0` 时只返回总行数（先问大小）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_stats_heat_rows(
    handle: *mut StatsHandle,
    rows: *mut *const StatsHeatRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_stats_load 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    if handle.heat_batch.is_none() {
        handle.heat_batch = Some(BatchRows::build(&handle.heatmap, stats_heat_row));
    }
    handle
        .heat_batch
        .as_ref()
        .expect("刚装配过")
        .fill(rows, capacity)
}

/// 报表快照（不透明句柄）。
pub struct ReportHandle
{
    report: ReportStats,
    overview_pomodoro_count: i32,
    overview_pomodoro_seconds: i32,
    overview_fragment_count: i32,
    overview_fragment_seconds: i32,
    overview_total_seconds: i32,
    /// 批次接口的行存储；首次调用 `jiwei_report_goal_rows` 时装配（惰性）。
    /// 随句柄释放（`ReportGoalRows::drop` 回收行里的 C 串）。
    batch: Option<BatchRows<ReportGoalRow>>,
}

/// 加载日期区间报表（含目标状态富集；日期为 y/m/d 本地日历日）；失败返回 NULL。
///
/// 这条**没有指纹参数**，goals.json 总是重新解析（测试 / 外部调用方用）。界面走
/// [`jiwei_report_load_stamped`]，让报表与统计页/目标页共用同一份读快照（ADR-0151）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_report_load(
    sessions_path: *const c_char,
    goals_path: *const c_char,
    start_year: i32,
    start_month: i32,
    start_day: i32,
    end_year: i32,
    end_month: i32,
    end_day: i32,
) -> *mut ReportHandle
{
    report_load_impl(
        sessions_path,
        goals_path,
        start_year,
        start_month,
        start_day,
        end_year,
        end_month,
        end_day,
        None,
    )
}

/// 带内容指纹的报表加载：sessions 照常读，goals 走读快照（`(路径, 指纹)` 命中即复用）。
///
/// `goals_content_stamp_utf8` 来自 C++ `Watcher::contentStamp`；NULL 或空串等价于
/// [`jiwei_report_load`]。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_report_load_stamped(
    sessions_path: *const c_char,
    goals_path: *const c_char,
    start_year: i32,
    start_month: i32,
    start_day: i32,
    end_year: i32,
    end_month: i32,
    end_day: i32,
    goals_content_stamp_utf8: *const c_char,
) -> *mut ReportHandle
{
    let stamp = if goals_content_stamp_utf8.is_null() {
        None
    } else {
        // SAFETY: 指纹按约定指向 NUL 结尾 UTF-8 字符串
        Some(unsafe { c_to_string(goals_content_stamp_utf8) })
    };
    report_load_impl(
        sessions_path,
        goals_path,
        start_year,
        start_month,
        start_day,
        end_year,
        end_month,
        end_day,
        stamp.as_deref(),
    )
}

#[allow(clippy::too_many_arguments)]
fn report_load_impl(
    sessions_path: *const c_char,
    goals_path: *const c_char,
    start_year: i32,
    start_month: i32,
    start_day: i32,
    end_year: i32,
    end_month: i32,
    end_day: i32,
    goals_stamp: Option<&str>,
) -> *mut ReportHandle
{
    ffi_boxed!(ReportHandle,
            let (sessions, goals) = unsafe { load_sessions_and_goals(sessions_path, goals_path, goals_stamp) }?;
            let start = chrono::NaiveDate::from_ymd_opt(start_year, start_month.max(1) as u32, start_day.max(1) as u32)
                .ok_or_else(|| format!("非法开始日期 {start_year}-{start_month}-{start_day}"))?;
            let end = chrono::NaiveDate::from_ymd_opt(end_year, end_month.max(1) as u32, end_day.max(1) as u32)
                .ok_or_else(|| format!("非法结束日期 {end_year}-{end_month}-{end_day}"))?;
            let report = stats::report_stats(&sessions, &goals, start, end);
            // 总览数据从目标统计汇总
            let overview_pomodoro_count = report.goals.iter().map(|g| g.pomodoro_count).sum();
            let overview_pomodoro_seconds = report.goals.iter().map(|g| g.pomodoro_focus_seconds).sum();
            let overview_fragment_count = report.goals.iter().map(|g| g.fragment_count).sum();
            let overview_fragment_seconds = report
                .goals
                .iter()
                .map(|g| g.stopwatch_seconds + g.countdown_seconds)
                .sum();
            let overview_total_seconds = report.goals.iter().map(|g| g.total_seconds).sum();
            Ok(ReportHandle {
                report,
                overview_pomodoro_count,
                overview_pomodoro_seconds,
                overview_fragment_count,
                overview_fragment_seconds,
                overview_total_seconds,
                batch: None,
            })
    )
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_report_free(handle: *mut ReportHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_report_load 创建
        drop(unsafe { Box::from_raw(handle) });
    }
}

value_getter!(jiwei_report_pomodoro_count, ReportHandle, i32, 0, |h| h.overview_pomodoro_count);

value_getter!(jiwei_report_pomodoro_seconds, ReportHandle, i32, 0, |h| h.overview_pomodoro_seconds);

value_getter!(jiwei_report_fragment_count, ReportHandle, i32, 0, |h| h.overview_fragment_count);

value_getter!(jiwei_report_fragment_seconds, ReportHandle, i32, 0, |h| h.overview_fragment_seconds);

value_getter!(jiwei_report_total_seconds, ReportHandle, i32, 0, |h| h.overview_total_seconds);

value_getter!(jiwei_report_active_goal_count, ReportHandle, i32, 0, |h| h.report.active_goal_count);

value_getter!(jiwei_report_completed_goal_count, ReportHandle, i32, 0, |h| h.report.completed_goal_count);

/// 一行报表目标统计（`GoalReportStat` 在 ABI 上的形状）。
///
/// 此前这 14 个字段各有一条 getter（`jiwei_report_goal_title` / `_focus_sessions` /
/// `_is_completed` …），`ReportWindow::loadReport` 里是一段 12 次调用的装配循环；
/// `jiwei_report_goal_rows` 把接口和那段循环一起收掉。
///
/// `goal_title` 指向句柄内部持有的 C 串（借用），生命周期与 `jiwei_report_handle` 相同，
/// **不要**对它调 `jiwei_string_free`。
#[repr(C)]
pub struct ReportGoalRow
{
    pub goal_title: *const c_char,
    pub focus_sessions: i32,
    pub total_seconds: i32,
    pub pomodoro_focus_seconds: i32,
    pub pomodoro_break_seconds: i32,
    pub stopwatch_seconds: i32,
    pub countdown_seconds: i32,
    pub pomodoro_count: i32,
    pub fragment_count: i32,
    pub is_completed: i32,
    pub is_failed: i32,
    pub is_pending: i32,
    pub is_recurring: i32,
    pub recurring_completions: i32,
}

/// 装配一行报表目标统计。字符串走 `c_string_ref`（所有权交给调用方，由
/// `ReportHandle` 的 `batch` 在释放时回收）。**返回值不装箱**：`BatchRows` 把整批放进
/// `Vec`，装配完才交出元素地址——那时 `Vec` 不再增长，地址稳定（与扁平族同一理由）。
fn report_goal_row(stat: &stats::GoalReportStat) -> ReportGoalRow
{
    ReportGoalRow {
        goal_title: c_string_ref(&stat.goal_title),
        focus_sessions: stat.focus_sessions,
        total_seconds: stat.total_seconds,
        pomodoro_focus_seconds: stat.pomodoro_focus_seconds,
        pomodoro_break_seconds: stat.pomodoro_break_seconds,
        stopwatch_seconds: stat.stopwatch_seconds,
        countdown_seconds: stat.countdown_seconds,
        pomodoro_count: stat.pomodoro_count,
        fragment_count: stat.fragment_count,
        is_completed: i32::from(stat.is_completed),
        is_failed: i32::from(stat.is_failed),
        is_pending: i32::from(stat.is_pending),
        is_recurring: i32::from(stat.is_recurring),
        recurring_completions: stat.recurring_completions,
    }
}

/// 报表行里哪个字段是 `c_string_ref` 分配的。与 `report_goal_row` 逐字段对应。
impl FreeBatchRow for ReportGoalRow
{
    type Source = stats::GoalReportStat;

    unsafe fn free_owned_strings(&self)
    {
        // SAFETY: 该指针由 c_string_ref（CString::into_raw）产生，只回收一次
        unsafe { free_c_string(self.goal_title) };
    }
}

/// 一次调用取回整批报表行：把行指针写进调用方数组，返回**总行数**。
///
/// `rows` 为 NULL 或 `capacity<=0` 时只返回总行数（先问大小）；容量不足时写入前
/// `capacity` 项、仍返回总行数。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_report_goal_rows(
    handle: *mut ReportHandle,
    rows: *mut *const ReportGoalRow,
    capacity: i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_report_load 创建
    let Some(handle) = (unsafe { mut_ref(handle) }) else {
        return -1;
    };
    // 首次调用时装配（只做一次：字符串是 into_raw 的，重复装配会泄漏）
    if handle.batch.is_none() {
        handle.batch = Some(BatchRows::build(&handle.report.goals, report_goal_row));
    }
    handle.batch.as_ref().expect("刚装配过").fill(rows, capacity)
}

// ---- 会话记录 ----

/// 记录一次计时（会话记录语义）；成功返回 1，失败返回 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_record_session(
    goals_path: *const c_char,
    sessions_path: *const c_char,
    goal_id: *const c_char,
    elapsed_seconds: i32,
    timer_type: i32,
    is_stop_record: i32,
) -> i32
{
    ffi_action! {
        // SAFETY: 路径按约定指向 NUL 结尾字符串
        let goals_path = unsafe { path_from_c(goals_path) }?;
        // SAFETY: 同上
        let sessions_path = unsafe { path_from_c(sessions_path) }?;
        // SAFETY: 同上
        let goal_id = unsafe { path_from_c(goal_id) }?; // 复用 UTF-8 → String
        let timer_type = TimerSessionType::from_ffi(timer_type)
            .ok_or_else(|| format!("未知计时器类型 {timer_type}"))?;
        recorder::record_session(
            &goals_path,
            &sessions_path,
            &goal_id.to_string_lossy(),
            elapsed_seconds,
            timer_type,
            is_stop_record != 0,
        )
    }
}

/// 记录一次计时（写会话入口）：用调用方已经打开的 `goals` 句柄，不再按路径整份解析。
///
/// 句柄由 `jiwei_goals_load_stamped` 打开时本函数与 `jiwei_record_session` 写出的
/// **内容逐字段一致**；成功时 `save_to` 会发布新快照（ADR-0151），下一次带指纹的读命中。
/// goals 与 sessions 仍是两次写（不做事务）；`elapsed_seconds <= 0` / 目标不存在 /
/// 写失败的行为与旧入口相同。成功返回 1，失败返回 0。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_record_session_in(
    handle: *mut GoalsHandle,
    sessions_path: *const c_char,
    goal_id: *const c_char,
    elapsed_seconds: i32,
    timer_type: i32,
    is_stop_record: i32,
) -> i32
{
    ffi_action! {
        let handle = unsafe { mut_ref(handle) }.ok_or_else(|| "句柄为空".to_string())?;
        // SAFETY: 路径 / id 按约定指向 NUL 结尾字符串
        let sessions_path = unsafe { path_from_c(sessions_path) }?;
        if goal_id.is_null() {
            return Err("目标 id 为空".to_string());
        }
        // SAFETY: 同上
        let goal_id = unsafe { c_to_string(goal_id) };
        let timer_type = TimerSessionType::from_ffi(timer_type)
            .ok_or_else(|| format!("未知计时器类型 {timer_type}"))?;
        handle.record_session_in(
            &sessions_path,
            &goal_id,
            elapsed_seconds,
            timer_type,
            is_stop_record != 0,
        )
    }
}

// ---- 番茄钟 ----

pub struct PomodoroHandle
{
    timer: PomodoroTimer,
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_new(
    work_minutes: i32,
    break_minutes: i32,
    long_break_minutes: i32,
    sessions_before_long_break: i32,
) -> *mut PomodoroHandle
{
    Box::into_raw(Box::new(PomodoroHandle {
        timer: PomodoroTimer::new(
            work_minutes,
            break_minutes,
            long_break_minutes,
            sessions_before_long_break,
        ),
    }))
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_free(handle: *mut PomodoroHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_pomodoro_new 创建
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// 空闲时原地应用新设置（
/// 运行中不打断当前会话）。句柄地址不变，宿主可长期持有。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_update_settings(
    handle: *const PomodoroHandle,
    work_minutes: i32,
    break_minutes: i32,
    long_break_minutes: i32,
    sessions_before_long_break: i32,
)
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建；C++ 侧保证无并发调用
    if let Some(handle) = unsafe { mut_ref(handle) } {
            handle.timer.update_settings(
                work_minutes,
                break_minutes,
                long_break_minutes,
                sessions_before_long_break,
            )
    }
}

/// 每秒调用。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_tick(handle: *const PomodoroHandle)
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.tick();
    }
}

value_getter!(jiwei_pomodoro_is_active, PomodoroHandle, i32, 0, |h| h.timer.is_active().into());

value_getter!(jiwei_pomodoro_is_work_session, PomodoroHandle, i32, 0, |h| h.timer.is_work_session().into());

// `jiwei_pomodoro_completed_sessions` 已删除：完成次数经 `jiwei_pomodoro_progress` 的出参读
// （C++ 走的就是它），这一条全仓零引用。

value_getter!(jiwei_pomodoro_minutes, PomodoroHandle, i32, 0, |h| h.timer.minutes());

value_getter!(jiwei_pomodoro_seconds, PomodoroHandle, i32, 0, |h| h.timer.seconds());

value_getter!(jiwei_pomodoro_progress, PomodoroHandle, f64, 0.0, |h| h.timer.progress());

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_toggle_play_pause(handle: *const PomodoroHandle)
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.toggle_play_pause();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_switch_to_work(handle: *const PomodoroHandle)
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.switch_to_work();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_switch_to_break(handle: *const PomodoroHandle)
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.switch_to_break();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_reset(handle: *const PomodoroHandle)
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.reset();
    }
}

/// 取走自然完成事件：返回 1 时写出 (完整时长秒数, 是否工作会话)。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_take_completed(
    handle: *const PomodoroHandle,
    out_duration_seconds: *mut i32,
    out_was_work: *mut i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return 0;
    };
    let handle = unsafe { mut_ref(handle) }.expect("句柄已判空");
    let Some(completion) = handle.timer.take_completion() else {
        return 0;
    };
    if !out_duration_seconds.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_duration_seconds = completion.duration_seconds };
    }
    if !out_was_work.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_was_work = completion.was_work.into() };
    }
    1
}

/// 手动停止：返回实际完成秒数（<=0 表示无需记录）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_pomodoro_take_stop_elapsed(handle: *const PomodoroHandle) -> i32
{
    // SAFETY: 句柄由 jiwei_pomodoro_new 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return 0;
    };
    let handle = unsafe { mut_ref(handle) }.expect("句柄已判空");
    handle.timer.take_stop_elapsed().map_or(0, |(elapsed, _)| elapsed)
}

// ---- 秒表 / 倒计时 ----

pub struct TimerHandle
{
    timer: GeneralTimer,
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_new(
    countdown_days: i32,
    countdown_hours: i32,
    countdown_minutes: i32,
    countdown_seconds: i32,
) -> *mut TimerHandle
{
    Box::into_raw(Box::new(TimerHandle {
        timer: GeneralTimer::new(
            countdown_days,
            countdown_hours,
            countdown_minutes,
            countdown_seconds,
        ),
    }))
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_free(handle: *mut TimerHandle)
{
    if !handle.is_null() {
        // SAFETY: 句柄由 jiwei_timer_new 创建
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// 原地应用倒计时默认时长设置（
/// 秒表模式或运行中只更新默认值，不倒推显示）。句柄地址不变。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_update_settings(
    handle: *const TimerHandle,
    countdown_days: i32,
    countdown_hours: i32,
    countdown_minutes: i32,
    countdown_seconds: i32,
)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建；C++ 侧保证无并发调用
    if let Some(handle) = unsafe { mut_ref(handle) } {
            handle
                .timer
                .update_countdown_settings(countdown_days, countdown_hours, countdown_minutes, countdown_seconds)
    }
}

/// 每秒调用。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_tick(handle: *const TimerHandle)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.tick();
    }
}

value_getter!(jiwei_timer_is_active, TimerHandle, i32, 0, |h| h.timer.is_active().into());

value_getter!(
    /// 是否存在进行中的会话（暂停也算；数字编辑条件按当前设计：活跃或会话中不可编辑）。
    jiwei_timer_is_session_started, TimerHandle, i32, 0, |h| h.timer.is_session_started().into());

value_getter!(jiwei_timer_is_stopwatch, TimerHandle, i32, 0, |h| h.timer.is_stopwatch_mode().into());

// `jiwei_timer_total_seconds` 已删除：它与 `jiwei_timer_parts`（D/H/M/S 四个出参）读的是
// 同一个值的两条路（`total_seconds()` 就是 `to_total(display)`），C++ 侧一直用的后者。

/// 一次取回 D/H/M/S 显示值。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_parts(
    handle: *const TimerHandle,
    out_days: *mut i32,
    out_hours: *mut i32,
    out_minutes: *mut i32,
    out_seconds: *mut i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return 0;
    };
    let (days, hours, minutes, seconds) = handle.timer.time_parts();
    if !out_days.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_days = days };
    }
    if !out_hours.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_hours = hours };
    }
    if !out_minutes.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_minutes = minutes };
    }
    if !out_seconds.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_seconds = seconds };
    }
    1
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_toggle_play_pause(handle: *const TimerHandle)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.toggle_play_pause();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_reset(handle: *const TimerHandle)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.reset();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_switch_to_stopwatch(handle: *const TimerHandle, seed_seconds: i32)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        let seed = (seed_seconds > 0).then_some(seed_seconds);
        handle.timer.switch_to_stopwatch(seed);
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_switch_to_countdown(handle: *const TimerHandle)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.switch_to_countdown();
    }
}

/// 选定目标时同步秒表显示（非活跃 + 秒表模式时生效）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_seed_from_seconds(handle: *const TimerHandle, total_seconds: i32)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.seed_from_total_seconds(total_seconds);
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_set_countdown_time(
    handle: *const TimerHandle,
    days: i32,
    hours: i32,
    minutes: i32,
    seconds: i32,
)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.set_countdown_time(days, hours, minutes, seconds);
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_set_current_time(
    handle: *const TimerHandle,
    days: i32,
    hours: i32,
    minutes: i32,
    seconds: i32,
)
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    if let Some(handle) = unsafe { mut_ref(handle) } {
        handle.timer.set_current_time(days, hours, minutes, seconds);
    }
}

/// 取走倒计时自然完成事件：返回 1 时写出完成秒数。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_take_completed(handle: *const TimerHandle, out_elapsed: *mut i32) -> i32
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return 0;
    };
    let handle = unsafe { mut_ref(handle) }.expect("句柄已判空");
    let Some(completion) = handle.timer.take_completion() else {
        return 0;
    };
    if !out_elapsed.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_elapsed = completion.elapsed_seconds };
    }
    1
}

/// 手动停止：返回实际完成秒数（<=0 表示无需记录），并写出对应的 TimerSessionType 数值。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_timer_take_stop_elapsed(
    handle: *const TimerHandle,
    out_timer_type: *mut i32,
) -> i32
{
    // SAFETY: 句柄由 jiwei_timer_new 创建
    let Some(handle) = (unsafe { handle.as_ref() }) else {
        return 0;
    };
    let handle = unsafe { mut_ref(handle) }.expect("句柄已判空");
    let Some((elapsed, timer_type)) = handle.timer.take_stop_elapsed() else {
        return 0;
    };
    if !out_timer_type.is_null() {
        // SAFETY: 调用方保证指针有效
        unsafe { *out_timer_type = timer_type as i32 };
    }
    elapsed
}

/// 释放本库返回的字符串（NULL 安全）。
#[unsafe(no_mangle)]
pub extern "C" fn jiwei_string_free(string: *mut c_char)
{
    if !string.is_null() {
        // SAFETY: 指针由 CString::into_raw 产生
        drop(unsafe { CString::from_raw(string) });
    }
}

#[cfg(test)]
mod tests
{
    use super::*;
    use chrono::Datelike;

    /// 扫出 lib.rs 里所有导出名。
    ///
    /// 从源码文本里扫 `pub extern "C" fn jiwei_`，以及宏生成的导出
    /// （`value_getter!` / `index_getter!` / `settings_int_setter!` 等）——宏的名字出现在
    /// 调用实参里，单行直接抓，多行跳过注释抓第一个实参。
    ///
    /// 两个测试共用（头文件同步检查 + 无调用方检查），所以抽成函数：扫描逻辑只能有一份，
    /// 否则两个测试会对"什么算导出"给出不同答案。
    fn exported_symbols() -> Vec<String> {
        const LIB_RS: &str = include_str!("lib.rs");
        let name_of = |text: &str| -> Option<String> {
            let candidate = text.trim().strip_prefix('(').unwrap_or(text.trim());
            let rest = candidate.strip_prefix("jiwei_")?;
            let name: String = format!("jiwei_{rest}")
                .chars()
                .take_while(|c| c.is_ascii_alphanumeric() || *c == '_')
                .collect();
            Some(name)
        };
        let mut exported: Vec<String> = Vec::new();
        for line in LIB_RS.lines() {
            let line = line.trim();
            if let Some(rest) = line.strip_prefix("pub extern \"C\" fn ") {
                if let Some(name) = name_of(rest) {
                    exported.push(name);
                }
                continue;
            }
            // 任意宏调用：抓 `xxx!(` 之后的第一个 jiwei_ 名字（同行或跨行）
            if let Some(bang) = line.find("!(") {
                let after = &line[bang + 2..];
                if let Some(name) = name_of(after) {
                    exported.push(name);
                }
            }
        }
        // 多行宏调用：`xxx!(` 换行后跟 /// 注释与名字
        let mut lines = LIB_RS.lines().peekable();
        while let Some(line) = lines.next() {
            let t = line.trim();
            if t.ends_with("!(") {
                while let Some(next) = lines.peek() {
                    let nt = next.trim();
                    if nt.starts_with("///") {
                        lines.next();
                        continue;
                    }
                    if let Some(name) = name_of(nt) {
                        exported.push(name);
                    }
                    break;
                }
            }
        }
        exported.sort();
        exported.dedup();
        exported
    }

    /// 头文件与导出同步检查：避免"接口增多后忘了写头文件"的静默漂移。
    /// 之所以不用 cbindgen：头文件里的中文注释是给人读的，cbindgen 会丢；
    /// 这里只做双向集合核对——每个导出都在头文件里有声明，且头文件不留死声明。
    #[test]
    fn header_declares_every_export()
    {
        const HEADER: &str = include_str!("../include/jiwei_ffi.h");

        let exported = exported_symbols();
        assert!(exported.len() > 100, "只扫到 {} 个导出，检查扫描逻辑", exported.len());

        for name in &exported {
            assert!(
                HEADER.contains(name.as_str()),
                "导出 {name} 未在 include/jiwei_ffi.h 中声明（头文件需手工同步）"
            );
        }

        // 反向：头文件里的 jiwei_* 声明都应是真实导出（防死声明）
        let mut header_names: Vec<String> = Vec::new();
        for line in HEADER.lines() {
            let line = line.trim();
            for prefix in ["char *", "int32_t ", "int64_t ", "double ", "void ", "const char *"] {
                let candidate = line.strip_prefix(prefix).unwrap_or(line);
                if let Some(rest) = candidate.strip_prefix("jiwei_") {
                    let name: String = rest
                        .chars()
                        .take_while(|c| c.is_ascii_alphanumeric() || *c == '_')
                        .collect();
                    if !name.is_empty() && (line.starts_with(prefix) || line.starts_with("jiwei_")) {
                        header_names.push(format!("jiwei_{name}"));
                    }
                }
            }
        }
        header_names.sort();
        header_names.dedup();
        for name in &header_names {
            // 类型名不是函数声明：句柄 typedef（`jiwei_*_handle`）与值结构体 typedef
            // （`jiwei_*_t`）。它们的名字同样以 `jiwei_` 开头，会被上面这段扫到。
            if name.contains("handle") || name.ends_with("_t") {
                continue;
            }
            assert!(
                exported.contains(name),
                "头文件声明了 {name}，但 lib.rs 没有对应导出（死声明）"
            );
        }
    }

    /// 每个导出都**必须有人用**，或者在这里留名说明留给谁。
    ///
    /// 为什么要有这条：设置曾经有 23 个逐字段窄 getter，与 `jiwei_settings_snapshot`
    /// 并存——同一批值的两条读法，其中一条早就没人调了，却因为"A 与快照并存"而看不出
    /// 该走哪条路。它们没有任何测试或调用点会失败，只是静静躺在头文件里误导人。
    /// 于是约定：**导出但全仓无调用方 ⇒ 要么删掉，要么列进下面这张表并注明理由**。
    ///
    /// 头文件里同一句话写在 `jiwei_settings_theme` 上方，改约定时两处一起改。
    #[test]
    fn every_export_has_a_caller_or_is_reserved()
    {
        /// 保留清单：**每一行都要写明留给谁、为什么**。加进来之前先问"能不能删"。
        const RESERVED: &[(&str, &str)] = &[
            (
                "jiwei_settings_theme",
                "外部消费方/自检读设置连不连得上（C++ 走 jiwei_settings_snapshot 的 theme_is_dark）",
            ),
            (
                "jiwei_settings_data_path",
                "外部消费方（C++ 走 jiwei_settings_snapshot_text 的数据目录那一档）",
            ),
            (
                "jiwei_settings_notification_name",
                "外部消费方（C++ 走 jiwei_settings_snapshot_text 的提示音名那一档）",
            ),
            (
                "jiwei_settings_white_noise_states",
                "快照的字符串档覆盖不到白噪音状态；留给外部消费方",
            ),
            (
                "jiwei_settings_refresh",
                "非 Qt 消费方按指纹惰性重读（C++ 改由 data/DataChange 的监视器驱动 reload）",
            ),
        ];

        // 从 crate 目录往上找仓库根：**认 `rust/` 这一层**而不是数代数。
        // （数代数错过一次：`crates/jiwei-ffi-c` 往上两级是 `rust/` 而不是仓库根，
        // 于是扫描只覆盖了 rust/，每个导出都被误判成"没人用"。）
        let manifest_dir = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
        let root = manifest_dir
            .ancestors()
            .find(|dir| dir.join("rust").is_dir() && dir.join("app").is_dir())
            .unwrap_or_else(|| panic!("找不到仓库根（应同时含 app/ 与 rust/）：{}", manifest_dir.display()));

        // 仓库内所有"可能引用某个符号"的**代码**。
        //
        // 逐行扫、跳过导入区与注释行，理由有三个（都踩过）：
        //   1. 本仓的 C++ 源码不是 UTF-8（含 GBK 中文），`read_to_string` 会静默失败——
        //      于是整个 `app/` 被跳过、每个导出都判成"没人用"。所以按字节读。
        //   2. 有 UTF-16LE 编码的文件（ASCII 字符之间夹 NUL），按字节找 ASCII 名字找不到。
        //      所以丢掉 NUL 字节。
        //   3. **注释里提到不算调用方**：`jiwei_settings_refresh` 只在 `Settings.h` 的一句
        //      注释里出现，按"整文件包含"判定会被当成有人用。所以只收非注释行。
        //      `.md` 不计（文档不是调用方）。
        let mut haystack: Vec<u8> = Vec::new();
        let mut stack = vec![root.to_path_buf()];
        while let Some(dir) = stack.pop() {
            let Ok(entries) = std::fs::read_dir(&dir) else { continue };
            for entry in entries.flatten() {
                let path = entry.path();
                let name = entry.file_name().to_string_lossy().into_owned();
                if path.is_dir() {
                    // 构建产物与依赖不扫：build/ 里是编译输出，target/ 是 cargo 的，.git 是历史
                    if matches!(name.as_str(), "build" | "target" | ".git" | "node_modules") {
                        continue;
                    }
                    stack.push(path);
                    continue;
                }
                let ext = path.extension().and_then(|e| e.to_str()).unwrap_or("");
                let is_relevant = matches!(ext, "rs" | "cpp" | "h" | "py" | "ps1");
                // 头文件只声明（不算调用方）；`lib.rs` 是**定义所在**，也要排除
                if !is_relevant || name == "jiwei_ffi.h" || name == "lib.rs" {
                    continue;
                }
                let Ok(bytes) = std::fs::read(&path) else { continue };
                let text: String = bytes
                    .iter()
                    .filter(|byte| **byte != 0)
                    .map(|byte| *byte as char)
                    .collect();
                let mut in_imports = true;
                for line in text.lines() {
                    let trimmed = line.trim_start();
                    if in_imports {
                        if trimmed.starts_with("import ") || trimmed.starts_with("#include") {
                            continue;
                        }
                        in_imports = false;
                    }
                    if trimmed.starts_with("//") || trimmed.starts_with('#') {
                        continue;
                    }
                    haystack.extend_from_slice(line.as_bytes());
                    haystack.push(b'\n');
                }
            }
        }

        let count_in = |haystack: &[u8], needle: &str| -> usize {
            haystack
                .windows(needle.len())
                .filter(|window| *window == needle.as_bytes())
                .count()
        };

        let mut missing = Vec::new();
        let mut checked = 0usize;
        for name in exported_symbols() {
            checked += 1;
            if RESERVED.iter().any(|(reserved, _)| *reserved == name) {
                continue;
            }
            // 除自己那份实现之外还有没有别处提到。
            //
            // 判据是"**别的文件里出现过**"，不能写成"haystack 里比 self_source 里多"——
            // `lib.rs` 自己的测试模块也会调用这些函数，那个计数往往更高（这个坑踩过一次）。
            let outside_self = count_in(&haystack, &name) > 0;
            if !outside_self {
                missing.push(name);
            }
        }
        assert!(checked > 100, "只扫到 {checked} 个导出，检查扫描逻辑");
        assert!(
            haystack.len() > 500_000,
            "只收到 {} 字节源码（root={}），说明仓库根算错了、或遍历/读取被跳过",
            haystack.len(),
            root.display()
        );
        // 抽查两个"确定有调用方"的符号，确认遍历真的覆盖到了 app/ 与 rust/ 下的源码
        // （读文件的方式一旦再变回"只认 UTF-8"，这条会立刻失败，而不是静默误报一堆）
        for probe in ["jiwei_goals_load", "jiwei_version"] {
            assert!(
                count_in(&haystack, probe) > 0,
                "抽查失败：{probe} 在仓库其它文件里没找到，扫描范围不对"
            );
        }
        assert!(
            missing.is_empty(),
            "这些导出全仓没有调用方，也没有列进 RESERVED：{missing:?}\n\
             要么删掉（它很可能与某个批次/快照接口重复），要么加进 RESERVED 并写明留给谁"
        );
    }

    #[test]
    fn version_message_is_nul_terminated()    {
        assert!(VERSION_MESSAGE.ends_with('\0'));
        assert!(VERSION_MESSAGE.contains("jiwei-core"));
    }

    #[test]
    fn add_works()
    {
        assert_eq!(jiwei_add(2, 3), 5);
    }

    /// 设置项只影响自己控制的部分：长期持有的旧句柄写回时，不能把别的句柄后写的字段
    /// 回退掉（小组件位置被设置页保存还原，就是这条的现场表现）。
    #[test]
    fn settings_save_only_touches_the_changed_field()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-merge-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();

        // 两个句柄同时存在：A 先加载（模拟设置页长期持有的快照），B 后加载
        let a = jiwei_settings_load(path_c.as_ptr());
        let b = jiwei_settings_load(path_c.as_ptr());
        assert!(!a.is_null() && !b.is_null());

        // B 改了主题（模拟另一个窗口/另一个句柄写入）
        let dark = CString::new("Dark").unwrap();
        assert_eq!(jiwei_settings_set_theme(b, dark.as_ptr()), 1);
        // B 又存了小组件位置
        assert_eq!(jiwei_settings_set_widget_position(b, 970.0, 641.0), 1);

        // A（快照里主题还是 Light、位置还是 -1）改提示音音量
        assert_eq!(jiwei_settings_set_sounds(a, 1, 42, std::ptr::null()), 1);

        // 回读：A 改的音量生效，B 写的主题与位置必须原样保留。
        //
        // 这里刻意用**快照**接口（`jiwei_settings_snapshot` / `_snapshot_text`）而不是旧的
        // 逐字段 getter：C++ 侧早就在走快照，测试跟着走同一条路才代表生产行为
        //（那些窄 getter 因此成了"C++ 零引用"，已删除）。
        let check = jiwei_settings_load(path_c.as_ptr());
        assert!(!check.is_null());
        let snapshot = jiwei_settings_snapshot(check);
        assert_eq!(snapshot.theme_is_dark, 1, "主题被旧句柄写回时回退了");
        assert_eq!(snapshot.notification_sound_volume, 42);
        assert_eq!(snapshot.widget_window_left, 970.0, "小组件位置被回退了");
        assert_eq!(snapshot.widget_window_top, 641.0);

        jiwei_settings_free(a);
        jiwei_settings_free(b);
        jiwei_settings_free(check);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 写完盘后，本句柄的内存快照必须与磁盘一致——包括**别的句柄写过的字段**。
    ///
    /// 这是"设置页长期持有句柄、却拿旧值当当前已保存值"的根因：`update()` 过去只把改动
    /// 应用到内存里那一个字段，其余字段停在加载时的值上。设置页会拿这些旧值回退非法输入，
    /// 下次保存还会按旧值写回。
    #[test]
    fn update_aligns_handle_with_disk_after_write()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-align-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();

        // A 先加载并长期持有；B 后写主题与小组件位置
        let a = jiwei_settings_load(path_c.as_ptr());
        let b = jiwei_settings_load(path_c.as_ptr());
        let dark = CString::new("Dark").unwrap();
        assert_eq!(jiwei_settings_set_theme(b, dark.as_ptr()), 1);
        assert_eq!(jiwei_settings_set_widget_position(b, 970.0, 641.0), 1);

        // A 写一个完全无关的字段
        assert_eq!(jiwei_settings_set_sounds(a, 1, 42, std::ptr::null()), 1);

        // A 自己的快照此时必须已经能看到 B 写的主题与位置（不再停在加载时的旧值）
        let snapshot = jiwei_settings_snapshot(a);
        assert_eq!(snapshot.theme_is_dark, 1, "写盘后本句柄仍停在旧的主题上");
        assert_eq!(snapshot.widget_window_left, 970.0, "写盘后本句柄仍停在旧的小组件位置上");
        assert_eq!(snapshot.widget_window_top, 641.0);
        assert_eq!(snapshot.notification_sound_volume, 42, "本次改动本身应生效");

        jiwei_settings_free(a);
        jiwei_settings_free(b);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// **首次运行**：`normalize` 把默认设置写成文件——"打开程序、什么都不改"之后，
    /// settings.json 里就有一份完整默认值，之后每次启动只是加载它（ADR-0027）。
    #[test]
    fn normalize_writes_the_defaults_on_the_first_run()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-firstrun-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        assert!(!settings_path.exists(), "前提：文件不存在");

        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_settings_load(path_c.as_ptr()); // 文件不存在 → 默认设置
        assert!(!handle.is_null());
        assert_eq!(jiwei_settings_normalize(handle), 1);
        assert!(settings_path.exists(), "首次运行应当把默认值写出来");

        // 文件里是一份完整默认值：标量、数据目录（fixup 过）、以及初始形态的七个 `SoundSources` 项
        let reopen = jiwei_settings_load(path_c.as_ptr());
        let snapshot = jiwei_settings_snapshot(reopen);
        assert_eq!(snapshot.work_duration, 25);
        assert_eq!(snapshot.notification_sound_volume, 80);
        let path_text = jiwei_settings_snapshot_text(reopen, SETTINGS_TEXT_DATA_STORAGE_PATH);
        assert!(
            !unsafe { CStr::from_ptr(path_text) }.to_str().unwrap().is_empty(),
            "数据目录应当已被 fixup 成默认目录"
        );
        jiwei_string_free(path_text);
        let sources = jiwei_settings_snapshot_text(reopen, SETTINGS_TEXT_SOUND_SOURCES);
        assert_eq!(
            unsafe { CStr::from_ptr(sources) }.to_str().unwrap(),
            jiwei_core::model::default_sound_sources().join("\n")
        );
        jiwei_string_free(sources);

        // 幂等：文件在之后，再启动一次一个字节都不写
        let before = std::fs::read(&settings_path).unwrap();
        assert_eq!(jiwei_settings_normalize(reopen), 1);
        assert_eq!(std::fs::read(&settings_path).unwrap(), before);

        jiwei_settings_free(handle);
        jiwei_settings_free(reopen);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 文件**已经存在**时 `normalize` 一个字节都不动——它只负责"首次运行把默认值写出来"，
    /// 不是"每次启动把设置补齐到当前形态"。所以手写的 `SoundSources` 不可能被它改掉。
    #[test]
    fn normalize_leaves_an_existing_file_alone()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-keep-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        std::fs::write(&settings_path, r#"{"SoundSources":["fail,my-bell.mp3"]}"#).unwrap();

        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_settings_load(path_c.as_ptr());
        let before = std::fs::read(&settings_path).unwrap();
        assert_eq!(jiwei_settings_normalize(handle), 1);
        assert_eq!(
            std::fs::read(&settings_path).unwrap(),
            before,
            "已存在的文件一个字节都不该动"
        );
        let kept = jiwei_settings_snapshot_text(handle, SETTINGS_TEXT_SOUND_SOURCES);
        assert_eq!(
            unsafe { CStr::from_ptr(kept) }.to_str().unwrap(),
            "fail,my-bell.mp3"
        );
        jiwei_string_free(kept);

        jiwei_settings_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// `SoundSources` 是**用户手写、程序只读**的字段（ADR-0021 / ADR-0022）：手写进文件后能经
    /// FFI 读到（文本档是 `'\n'` 连接的），而写提示音设置（开关/音量/预设名）**一个字节都不碰它**。
    #[test]
    fn sound_sources_are_hand_written_and_never_written_by_us()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-sounds-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");

        // 用户手写（数组形状，ADR-0022）：完成静音、失败用自己的文件；顺带一条别的版本写的
        // `preset:` 项（现在是死词汇，核心照样原样存着——"怎么解析"是 C++ 那一侧的事）
        std::fs::write(
            &settings_path,
            r#"{"SoundSources":["complete,none","fail,my-bell.mp3","pending,preset:音效二"]}"#,
        )
        .unwrap();

        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_settings_load(path_c.as_ptr());
        assert!(!handle.is_null());
        let hand_written = jiwei_settings_snapshot_text(handle, SETTINGS_TEXT_SOUND_SOURCES);
        assert_eq!(
            unsafe { CStr::from_ptr(hand_written) }.to_str().unwrap(),
            "complete,none\nfail,my-bell.mp3\npending,preset:音效二"
        );
        jiwei_string_free(hand_written);

        // 写提示音设置：开关/音量/预设名照写，手写的那几项原样不动
        let name = CString::new("音效二").unwrap();
        assert_eq!(jiwei_settings_set_sounds(handle, 1, 55, name.as_ptr()), 1);

        let snapshot = jiwei_settings_snapshot(handle);
        assert_eq!(
            (snapshot.notification_sound_enabled, snapshot.notification_sound_volume),
            (1, 55)
        );
        let kept = jiwei_settings_snapshot_text(handle, SETTINGS_TEXT_SOUND_SOURCES);
        assert_eq!(
            unsafe { CStr::from_ptr(kept) }.to_str().unwrap(),
            "complete,none\nfail,my-bell.mp3\npending,preset:音效二",
            "写提示音设置把手写的 SoundSources 抹掉了"
        );
        jiwei_string_free(kept);

        // 重开句柄：确认磁盘上也是原样（不是只在内存里保住了）
        let reopen = jiwei_settings_load(path_c.as_ptr());
        assert!(!reopen.is_null());
        let persisted = jiwei_settings_snapshot_text(reopen, SETTINGS_TEXT_SOUND_SOURCES);
        assert_eq!(
            unsafe { CStr::from_ptr(persisted) }.to_str().unwrap(),
            "complete,none\nfail,my-bell.mp3\npending,preset:音效二"
        );
        jiwei_string_free(persisted);

        jiwei_settings_free(handle);
        jiwei_settings_free(reopen);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// `jiwei_settings_refresh`：别处改了文件才重读；没改则一次都不重读。
    #[test]
    fn refresh_reloads_only_when_the_file_changed()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-refresh-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();

        let handle = jiwei_settings_load(path_c.as_ptr());
        assert_eq!(jiwei_settings_snapshot(handle).work_duration, 25, "默认工作时长为 25");

        // 文件没动：不该重读（返回 0）
        assert_eq!(jiwei_settings_refresh(handle), 0, "文件未变却重读了");

        // 模拟别的写入者（客户端 / 另一个句柄）直接改磁盘内容
        let other = jiwei_settings_load(path_c.as_ptr());
        assert_eq!(jiwei_settings_set_work_minutes(other, 40), 1);
        jiwei_settings_free(other);

        // 现在该重读，且快照看到新值
        assert_eq!(jiwei_settings_refresh(handle), 1, "文件变了却没重读");
        assert_eq!(jiwei_settings_snapshot(handle).work_duration, 40);
        // 重读后指纹已对齐：再来一次不该重读
        assert_eq!(jiwei_settings_refresh(handle), 0);

        jiwei_settings_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 快照与字符串访问器覆盖全部 20 个字段，且随改动立即变化。
    #[test]
    fn snapshot_covers_all_scalar_fields_and_text()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-snapshot-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();

        let handle = jiwei_settings_load(path_c.as_ptr());
        assert!(!handle.is_null());

        // 默认值：与 AppSettings::default() 一致
        let s = jiwei_settings_snapshot(handle);
        assert_eq!(s.theme_is_dark, 0);
        assert_eq!((s.work_duration, s.break_duration, s.long_break_duration), (25, 5, 15));
        assert_eq!(s.sessions_before_long_break, 4);
        assert_eq!(
            (s.countdown_default_days, s.countdown_default_hours,
             s.countdown_default_minutes, s.countdown_default_seconds),
            (0, 0, 5, 0)
        );
        assert_eq!((s.notification_sound_enabled, s.notification_sound_volume), (1, 80));
        assert_eq!(s.white_noise_enabled, 0);
        assert_eq!((s.widget_window_enabled, s.widget_window_topmost), (1, 0));
        assert_eq!(s.auto_show_widget_on_minimize, 1);
        assert_eq!((s.widget_window_left, s.widget_window_top), (-1.0, -1.0));

        // 字符串字段：提示音名与数据目录（后者空值时由 fixup 回落到默认数据目录，故非空）
        let name = jiwei_settings_snapshot_text(handle, SETTINGS_TEXT_NOTIFICATION_NAME);
        assert_eq!(unsafe { CStr::from_ptr(name) }.to_str().unwrap(), "音效一");
        jiwei_string_free(name);
        let data_path = jiwei_settings_snapshot_text(handle, SETTINGS_TEXT_DATA_STORAGE_PATH);
        assert!(!unsafe { CStr::from_ptr(data_path) }.to_str().unwrap().is_empty());
        jiwei_string_free(data_path);
        assert!(jiwei_settings_snapshot_text(handle, 999).is_null(), "非法字段应返回 NULL");

        // 改动后快照立即反映（bool → i32 与字符串 → 布尔两条转换都要对）
        assert_eq!(jiwei_settings_set_white_noise(handle, 1, std::ptr::null()), 1);
        assert_eq!(jiwei_settings_set_countdown_defaults(handle, 1, 2, 3, 4), 1);
        let dark = CString::new("Dark").unwrap();
        assert_eq!(jiwei_settings_set_theme(handle, dark.as_ptr()), 1);
        let s = jiwei_settings_snapshot(handle);
        assert_eq!(s.white_noise_enabled, 1);
        assert_eq!(
            (s.countdown_default_days, s.countdown_default_hours,
             s.countdown_default_minutes, s.countdown_default_seconds),
            (1, 2, 3, 4)
        );
        assert_eq!(s.theme_is_dark, 1, "theme 字符串应判成布尔");

        // NULL 句柄返回全零，不崩
        let null_snapshot = jiwei_settings_snapshot(std::ptr::null());
        assert_eq!(null_snapshot.work_duration, 0);
        assert!(jiwei_settings_snapshot_text(std::ptr::null(), 0).is_null());

        jiwei_settings_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 设置页与应用生命周期的新字段：默认、宽松反序列化、setter 往返与负值 clamp。
    #[test]
    fn lifecycle_settings_fields_round_trip_and_tolerate_old_values()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-lifecycle-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();

        // 旧文件没有新字段：默认 = Tray / 自启关 / 提示未显示 / 自动检查开 / 时间戳 0 / 跳过空。
        std::fs::write(&settings_path, r#"{"WorkDuration":30}"#).unwrap();
        let handle = jiwei_settings_load(path_c.as_ptr());
        let s = jiwei_settings_snapshot(handle);
        assert_eq!(s.work_duration, 30);
        assert_eq!(s.close_behavior, 0, "旧文件缺字段应回落 Tray");
        assert_eq!(s.autostart_enabled, 0);
        assert_eq!(s.tray_hint_shown, 0);
        assert_eq!(s.auto_check_updates, 1, "旧用户自动检查也默认开");
        assert_eq!((s.last_update_attempt_at, s.last_update_success_at), (0, 0));
        let skipped = jiwei_settings_snapshot_text(handle, SETTINGS_TEXT_SKIPPED_UPDATE_VERSION);
        assert_eq!(unsafe { CStr::from_ptr(skipped) }.to_str().unwrap(), "");
        jiwei_string_free(skipped);

        // 未知 CloseBehavior（数字 / 未知字符串）与数字 SkippedUpdateVersion 不让整份设置回落。
        std::fs::write(
            &settings_path,
            r#"{"WorkDuration":31,"CloseBehavior":3,"SkippedUpdateVersion":42}"#,
        )
        .unwrap();
        let reopened = jiwei_settings_load(path_c.as_ptr());
        let s = jiwei_settings_snapshot(reopened);
        assert_eq!(s.work_duration, 31, "未知 CloseBehavior 不该让整份设置重置");
        assert_eq!(s.close_behavior, 0);
        let skipped = jiwei_settings_snapshot_text(reopened, SETTINGS_TEXT_SKIPPED_UPDATE_VERSION);
        assert_eq!(unsafe { CStr::from_ptr(skipped) }.to_str().unwrap(), "");
        jiwei_string_free(skipped);

        // setter 往返：关闭 / 自启 / 提示 / 自动检查 / 两个时间戳 / 跳过版本。
        assert_eq!(jiwei_settings_set_close_behavior(reopened, 1), 1);
        assert_eq!(jiwei_settings_set_autostart_enabled(reopened, 1), 1);
        assert_eq!(jiwei_settings_set_tray_hint_shown(reopened, 1), 1);
        assert_eq!(jiwei_settings_set_auto_check_updates(reopened, 0), 1);
        assert_eq!(jiwei_settings_set_last_update_attempt_at(reopened, 1_700_000_000), 1);
        assert_eq!(jiwei_settings_set_last_update_success_at(reopened, -5), 1);
        let version = CString::new("0.2.0").unwrap();
        assert_eq!(jiwei_settings_set_skipped_update_version(reopened, version.as_ptr()), 1);

        let s = jiwei_settings_snapshot(reopened);
        assert_eq!(s.close_behavior, 1);
        assert_eq!(s.autostart_enabled, 1);
        assert_eq!(s.tray_hint_shown, 1);
        assert_eq!(s.auto_check_updates, 0);
        assert_eq!(s.last_update_attempt_at, 1_700_000_000);
        assert_eq!(s.last_update_success_at, 0, "负值应 clamp 到 0");
        let skipped = jiwei_settings_snapshot_text(reopened, SETTINGS_TEXT_SKIPPED_UPDATE_VERSION);
        assert_eq!(unsafe { CStr::from_ptr(skipped) }.to_str().unwrap(), "0.2.0");
        jiwei_string_free(skipped);

        // NULL = 不变；空串 = 清空。
        assert_eq!(jiwei_settings_set_skipped_update_version(reopened, std::ptr::null()), 1);
        let still = jiwei_settings_snapshot_text(reopened, SETTINGS_TEXT_SKIPPED_UPDATE_VERSION);
        assert_eq!(unsafe { CStr::from_ptr(still) }.to_str().unwrap(), "0.2.0");
        jiwei_string_free(still);
        let empty = CString::new("").unwrap();
        assert_eq!(jiwei_settings_set_skipped_update_version(reopened, empty.as_ptr()), 1);
        let cleared = jiwei_settings_snapshot_text(reopened, SETTINGS_TEXT_SKIPPED_UPDATE_VERSION);
        assert_eq!(unsafe { CStr::from_ptr(cleared) }.to_str().unwrap(), "");
        jiwei_string_free(cleared);

        // 听写模型选择：空 = 目录默认；NULL = 不变；空串 = 清空。
        let asr = jiwei_settings_snapshot_text(reopened, SETTINGS_TEXT_ASR_MODEL_ID);
        assert_eq!(unsafe { CStr::from_ptr(asr) }.to_str().unwrap(), "");
        jiwei_string_free(asr);
        let model_id = CString::new("qwen3-asr-0.6b-int8-2026-03-25").unwrap();
        assert_eq!(jiwei_settings_set_asr_model_id(reopened, model_id.as_ptr()), 1);
        assert_eq!(jiwei_settings_set_asr_model_id(reopened, std::ptr::null()), 1);
        let selected = jiwei_settings_snapshot_text(reopened, SETTINGS_TEXT_ASR_MODEL_ID);
        assert_eq!(
            unsafe { CStr::from_ptr(selected) }.to_str().unwrap(),
            "qwen3-asr-0.6b-int8-2026-03-25"
        );
        jiwei_string_free(selected);

        // 重新打开仍在（落盘了，不是只改内存）。
        jiwei_settings_free(reopened);
        let again = jiwei_settings_load(path_c.as_ptr());
        let s = jiwei_settings_snapshot(again);
        assert_eq!(s.close_behavior, 1);
        assert_eq!(s.last_update_attempt_at, 1_700_000_000);

        jiwei_settings_free(handle);
        jiwei_settings_free(again);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 旧版回退的代理测试：核心不认识的新字段在下一次保存后消失（ADR-0020 的已知行为）。
    #[test]
    fn unknown_fields_disappear_after_save()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-settings-unknown-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        std::fs::write(
            &settings_path,
            r#"{"WorkDuration":25,"FutureField":42,"CloseBehavior":"Exit"}"#,
        )
        .unwrap();
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_settings_load(path_c.as_ptr());
        assert_eq!(jiwei_settings_snapshot(handle).close_behavior, 1);
        assert_eq!(jiwei_settings_set_work_minutes(handle, 30), 1);
        let text = std::fs::read_to_string(&settings_path).unwrap();
        assert!(!text.contains("FutureField"), "未知字段应在下次保存后消失");
        assert!(text.contains("\"CloseBehavior\": \"Exit\""), "已知的新字段应保留");
        jiwei_settings_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 报表行批次接口：一条调用取回整批，字段逐项对得上；空区间返回 0 行。
    #[test]
    fn report_goal_rows_batch_mirrors_fields()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-report-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let sessions_path = dir.join("sessions.json");
        let goals_path = dir.join("goals.json"); // 不存在 → 核心按空目标集处理

        // 造一条会话：番茄专注，便于核对会话数/秒数归类。
        // 时间戳按 model.rs 的 ISO 8601 约定（带本地偏移）手工拼——本 crate 没有 serde_json 依赖。
        let day = chrono::Local::now().date_naive();
        let offset = chrono::Local::now().offset().local_minus_utc();
        let sign = if offset < 0 { '-' } else { '+' };
        let abs = offset.abs();
        let stamp = |hour: u32, minute: u32| {
            format!(
                "{day}T{hour:02}:{minute:02}:00.0000000{sign}{:02}:{:02}",
                abs / 3600,
                (abs % 3600) / 60
            )
        };
        let sessions = format!(
            r#"[{{
  "Id": "s1",
  "StartTime": "{}",
  "EndTime": "{}",
  "DurationSeconds": 1500,
  "Type": 0,
  "TimerType": 0,
  "GoalId": "goal-x",
  "GoalTitle": "写文档"
}}]"#,
            stamp(9, 0),
            stamp(9, 25)
        );
        std::fs::write(&sessions_path, sessions).unwrap();

        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_report_load(
            sessions_c.as_ptr(),
            goals_c.as_ptr(),
            day.year(),
            day.month() as i32,
            day.day() as i32,
            day.year(),
            day.month() as i32,
            day.day() as i32,
        );
        assert!(!handle.is_null(), "报表加载失败");

        // 先问大小
        let total = jiwei_report_goal_rows(handle, std::ptr::null_mut(), 0);
        assert_eq!(total, 1, "应有一条目标统计");
        let mut rows: Vec<*const ReportGoalRow> = vec![std::ptr::null(); total as usize];
        assert_eq!(jiwei_report_goal_rows(handle, rows.as_mut_ptr(), total), 1);

        let row = unsafe { &*rows[0] };
        assert!(!row.goal_title.is_null());
        assert_eq!(unsafe { CStr::from_ptr(row.goal_title) }.to_str().unwrap(), "写文档");
        assert_eq!(row.focus_sessions, 1);
        assert_eq!(row.total_seconds, 1500);
        assert_eq!(row.pomodoro_focus_seconds, 1500);
        assert_eq!(row.pomodoro_count, 1);
        assert_eq!(row.fragment_count, 0);
        assert_eq!(row.stopwatch_seconds, 0);
        assert_eq!(row.countdown_seconds, 0);
        // 目标集为空 → 状态富集全为 false
        assert_eq!(row.is_completed, 0);
        assert_eq!(row.is_failed, 0);
        assert_eq!(row.is_pending, 0);
        assert_eq!(row.is_recurring, 0);
        assert_eq!(row.recurring_completions, 0);

        // 容量不足：写入前 capacity 项、仍返回总行数
        let mut one: Vec<*const ReportGoalRow> = vec![std::ptr::null(); 1];
        assert_eq!(jiwei_report_goal_rows(handle, one.as_mut_ptr(), 1), 1);
        assert!(!one[0].is_null());

        // 区间之外：一行都没有（同一句柄上换区间的情形由 C++ 侧换句柄处理）
        let other = day - chrono::Duration::days(30);
        let handle2 = jiwei_report_load(
            sessions_c.as_ptr(),
            goals_c.as_ptr(),
            other.year(),
            other.month() as i32,
            other.day() as i32,
            other.year(),
            other.month() as i32,
            other.day() as i32,
        );
        assert!(!handle2.is_null());
        assert_eq!(jiwei_report_goal_rows(handle2, std::ptr::null_mut(), 0), 0);

        jiwei_report_free(handle);
        jiwei_report_free(handle2);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 带指纹的报表：同一代 goals 只解析一次；第二份报表直接命中读快照，行/状态不变。
    /// 无指纹入口仍每次重新解析，且不碰快照计数器（测试 / 外部调用方语义不变）。
    #[test]
    fn stamped_report_reuses_goals_snapshot_and_keeps_rows()
    {
        let _guard = SNAPSHOT_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-report-stamped-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let sessions_path = dir.join("sessions.json");
        let goals_path = dir.join("goals.json");

        let day = chrono::Local::now().date_naive();
        let offset = chrono::Local::now().offset().local_minus_utc();
        let sign = if offset < 0 { '-' } else { '+' };
        let abs = offset.abs();
        let stamp = |hour: u32, minute: u32| {
            format!(
                "{day}T{hour:02}:{minute:02}:00.0000000{sign}{:02}:{:02}",
                abs / 3600,
                (abs % 3600) / 60
            )
        };
        let sessions = format!(
            r#"[{{"Id":"s1","StartTime":"{}","EndTime":"{}","DurationSeconds":1500,
                 "Type":0,"TimerType":0,"GoalId":"goal-x","GoalTitle":"写文档"}}]"#,
            stamp(9, 0),
            stamp(9, 25)
        );
        let goals = format!(
            r#"[{{"Id":"goal-x","Title":"写文档","Children":[],"Timeline":[],
                 "StatusHistory":[{{"Status":1,"Timestamp":"{}","IsFinalCompletion":false}}]}}]"#,
            stamp(10, 0)
        );
        std::fs::write(&sessions_path, sessions).unwrap();
        std::fs::write(&goals_path, goals.clone()).unwrap();

        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let stamp_c = CString::new(goals_content_stamp(goals.as_bytes())).unwrap();
        let load = |stamped: bool| {
            if stamped {
                jiwei_report_load_stamped(
                    sessions_c.as_ptr(),
                    goals_c.as_ptr(),
                    day.year(),
                    day.month() as i32,
                    day.day() as i32,
                    day.year(),
                    day.month() as i32,
                    day.day() as i32,
                    stamp_c.as_ptr(),
                )
            } else {
                jiwei_report_load(
                    sessions_c.as_ptr(),
                    goals_c.as_ptr(),
                    day.year(),
                    day.month() as i32,
                    day.day() as i32,
                    day.year(),
                    day.month() as i32,
                    day.day() as i32,
                )
            }
        };
        let counts = || {
            let (mut hits, mut misses, mut entries) = (0u64, 0u64, 0u64);
            jiwei_goals_snapshot_stats(&mut hits, &mut misses, &mut entries);
            (hits, misses, entries)
        };

        jiwei_goals_snapshot_reset();
        let first = load(true);
        assert!(!first.is_null(), "带指纹报表加载失败");
        // `entries` 是**进程全局**的：同进程里别的测试调 `jiwei_goals_save` /
        // `jiwei_record_session` 也会发布快照条目（它们不拿这把测试锁），所以这里不能断言
        // 绝对条目数；只钉住"这一次未命中、第二份命中、命中不再新建条目"。
        let (hits_first, misses_first, entries_first) = counts();
        assert_eq!((hits_first, misses_first), (0, 1), "第一份带指纹报表应当是未命中");
        assert!(entries_first >= 1, "第一份报表应当留下快照条目");

        let second = load(true);
        assert!(!second.is_null());
        let (hits_second, misses_second, entries_second) = counts();
        assert_eq!(hits_second, hits_first + 1, "同一代 goals 第二次报表应命中读快照");
        assert_eq!(misses_second, misses_first, "同一代 goals 第二次报表不该再解析");
        assert_eq!(entries_second, entries_first, "命中时不该新建快照条目");

        let total = jiwei_report_goal_rows(second, std::ptr::null_mut(), 0);
        assert_eq!(total, 1);
        let mut rows: Vec<*const ReportGoalRow> = vec![std::ptr::null(); total as usize];
        assert_eq!(jiwei_report_goal_rows(second, rows.as_mut_ptr(), total), 1);
        let row = unsafe { &*rows[0] };
        assert_eq!(unsafe { CStr::from_ptr(row.goal_title) }.to_str().unwrap(), "写文档");
        assert_eq!(row.focus_sessions, 1);
        assert_eq!(row.is_completed, 1, "状态富集必须和改前一致");

        // 无指纹入口仍然整份解析，且不参与读快照计数器。
        let plain = load(false);
        assert!(!plain.is_null());
        let (hits_plain, misses_plain, _) = counts();
        assert_eq!((hits_plain, misses_plain), (hits_second, misses_second),
                   "无指纹入口不应改变快照计数");

        jiwei_report_free(first);
        jiwei_report_free(second);
        jiwei_report_free(plain);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 统计两族批次接口：热力图格子（无字符串字段）与今日活动（借用字符串），
    /// 覆盖"先问大小 / 容量不足仍返回总行数 / 字段对得上"。
    #[test]
    fn stats_rows_batches_mirror_fields()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-stats-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let sessions_path = dir.join("sessions.json");
        let goals_path = dir.join("goals.json"); // 不存在 → 空目标集

        // 今天两条会话（两个目标），另加昨天一条让热力图有两个着色格子
        let today = chrono::Local::now().date_naive();
        let yesterday = today - chrono::Duration::days(1);
        let offset = chrono::Local::now().offset().local_minus_utc();
        let sign = if offset < 0 { '-' } else { '+' };
        let abs = offset.abs();
        let stamp = |day: chrono::NaiveDate, hour: u32| {
            format!(
                "{day}T{hour:02}:00:00.0000000{sign}{:02}:{:02}",
                abs / 3600,
                (abs % 3600) / 60
            )
        };
        // TimerType: 0=番茄专注 3=倒计时（Focus+倒计时/秒表 → 碎片）
        let record = |id: &str,
                      day: chrono::NaiveDate,
                      hour: u32,
                      secs: i32,
                      timer: i32,
                      goal: &str,
                      title: &str| {
            format!(
                r#"{{"Id":"{id}","StartTime":"{s}","EndTime":"{e}","DurationSeconds":{secs},"Type":0,"TimerType":{timer},"GoalId":"{goal}","GoalTitle":"{title}"}}"#,
                s = stamp(day, hour),
                e = stamp(day, hour + 1)
            )
        };
        let sessions = format!(
            "[{},{},{}]",
            record("s1", today, 9, 1500, 0, "goal-qt", "写文档"),
            record("s2", today, 11, 900, 3, "goal-rust", "学 Rust"),
            record("s3", yesterday, 9, 1500, 0, "goal-qt", "写文档"),
        );
        std::fs::write(&sessions_path, sessions).unwrap();

        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_stats_load(sessions_c.as_ptr(), goals_c.as_ptr());
        assert!(!handle.is_null(), "统计加载失败");

        // ---- 热力图：84 格，日期升序 ----
        let heat_total = jiwei_stats_heat_rows(handle, std::ptr::null_mut(), 0);
        assert_eq!(heat_total, 84, "热力图应为 12 周 × 7 天");
        let mut heat: Vec<*const StatsHeatRow> = vec![std::ptr::null(); heat_total as usize];
        assert_eq!(jiwei_stats_heat_rows(handle, heat.as_mut_ptr(), heat_total), 84);
        // 与核心 epoch_day 同口径：**日历天数**差，不走时间戳（+08:00 下 UTC 时间戳会差一天）
        let epoch_of = |d: chrono::NaiveDate| {
            d.signed_duration_since(chrono::NaiveDate::from_ymd_opt(1970, 1, 1).unwrap())
                .num_days()
        };
        let today_row = heat
            .iter()
            .map(|p| unsafe { &**p })
            .find(|r| r.epoch_day == epoch_of(today))
            .expect("热力图应含今天");
        // 番茄专注（PomodoroFocus）与碎片（Focus+Countdown）各归各位
        assert_eq!(today_row.focus_sessions, 1);
        assert_eq!(today_row.focus_seconds, 1500);
        assert_eq!(today_row.fragment_sessions, 1);
        assert_eq!(today_row.fragment_seconds, 900);
        // 容量不足：写入前 capacity 项、仍返回总行数
        let mut few: Vec<*const StatsHeatRow> = vec![std::ptr::null(); 3];
        assert_eq!(jiwei_stats_heat_rows(handle, few.as_mut_ptr(), 3), 84);
        assert!(few.iter().all(|p| !p.is_null()));

        // ---- 今日活动：两个目标 ----
        let act_total = jiwei_stats_activity_rows(handle, std::ptr::null_mut(), 0);
        assert_eq!(act_total, 2, "今天两个目标各有一条活动");
        let mut act: Vec<*const StatsActivityRow> = vec![std::ptr::null(); act_total as usize];
        assert_eq!(jiwei_stats_activity_rows(handle, act.as_mut_ptr(), act_total), 2);
        let titles: Vec<String> = act
            .iter()
            .map(|p| {
                let row = unsafe { &**p };
                assert!(!row.goal_title.is_null());
                unsafe { CStr::from_ptr(row.goal_title) }.to_string_lossy().into_owned()
            })
            .collect();
        assert!(titles.contains(&"写文档".to_string()), "{titles:?}");
        assert!(titles.contains(&"学 Rust".to_string()), "{titles:?}");
        let doc = act
            .iter()
            .map(|p| unsafe { &**p })
            .find(|r| unsafe { CStr::from_ptr(r.goal_title) }.to_string_lossy() == "写文档")
            .unwrap();
        assert_eq!(doc.pomodoro_count, 1);
        assert_eq!(doc.fragment_count, 0);

        jiwei_stats_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 时间线批次接口：行字段逐项对得上，附件走"每行一次编码文本"，且**顺序保持**。
    ///
    /// 数据用的是**老形状**（只有 `ImagePathList`）：读出来必须是"类别=图片"的附件——
    /// 这正是 ADR-0031 那条"旧字段只读"的迁移路径。
    #[test]
    fn timeline_rows_batch_and_attachment_text()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-timeline-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");

        // 一条目标带三条时间线条目：两张图 / 一张图 / 无图
        let goals = r#"[{"Id":"goal-x","Title":"目标","Description":"","ProcessAnalysis":"",
"ResultFeedback":"","Status":0,"Type":0,"TotalElapsedSeconds":0,"RecurringCompletionCount":0,
"Children":[],
"Timeline":[
 {"Timestamp":"2026-10-08T09:15:00+08:00","Content":"两张图","Type":1,
  "ImagePathList":["images/a.png","images/b.png"]},
 {"Timestamp":"2026-10-08T11:30:00+08:00","Content":"一张图","Type":2,
  "ImagePathList":["images/b.png"]},
 {"Timestamp":"2026-10-08T14:00:00+08:00","Content":"没有图","Type":0,"ImagePathList":[]}
]}]"#;
        std::fs::write(&goals_path, goals).unwrap();

        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let goal_id = CString::new("goal-x").unwrap();
        let goals_handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!goals_handle.is_null());
        let handle = jiwei_timeline_query(goals_handle, goal_id.as_ptr());
        assert!(!handle.is_null());

        // 先问大小
        let total = jiwei_timeline_rows(handle, std::ptr::null_mut(), 0);
        assert_eq!(total, 3);
        let mut rows: Vec<*const TimelineRow> = vec![std::ptr::null(); total as usize];
        assert_eq!(jiwei_timeline_rows(handle, rows.as_mut_ptr(), total), 3);

        // 附件列批次：先问总数
        let attachment_total = jiwei_timeline_attachment_rows(handle, std::ptr::null_mut(), 0);
        assert_eq!(attachment_total, 3);
        // 容量不足：写入前 capacity 项、仍返回总数
        let mut few_attachments: Vec<*const c_char> = vec![std::ptr::null(); 2];
        assert_eq!(
            jiwei_timeline_attachment_rows(handle, few_attachments.as_mut_ptr(), 2),
            3
        );
        assert!(few_attachments.iter().all(|p| !p.is_null()));
        // 整列：借用指针（不 free），下标与行一一对应
        let mut attachment_rows: Vec<*const c_char> =
            vec![std::ptr::null(); attachment_total as usize];
        assert_eq!(
            jiwei_timeline_attachment_rows(
                handle,
                attachment_rows.as_mut_ptr(),
                attachment_total
            ),
            3
        );
        assert!(
            attachment_rows.iter().all(|p| !p.is_null()),
            "空附件应是空串而不是 NULL"
        );
        // 再取一次：复用同一批 CString，借用指针不该变
        let mut again: Vec<*const c_char> = vec![std::ptr::null(); attachment_total as usize];
        assert_eq!(
            jiwei_timeline_attachment_rows(handle, again.as_mut_ptr(), attachment_total),
            3
        );
        assert_eq!(again, attachment_rows);

        // 行 0：两张图（老字段读成"类别=图片"）+ 内容 + 类型 + 下标
        let first = unsafe { &*rows[0] };
        let first_content = unsafe {
            std::slice::from_raw_parts(first.content.cast::<u8>(), first.content_len as usize)
        };
        assert_eq!(std::str::from_utf8(first_content).unwrap(), "两张图");
        let first_id = unsafe {
            std::slice::from_raw_parts(first.id.cast::<u8>(), first.id_len as usize)
        };
        assert!(!first_id.is_empty(), "旧条目读入后也要有稳定 id");
        assert_eq!(first.entry_type, 1);
        assert_eq!(first.index, 0);
        let attachments = jiwei_timeline_attachments(handle, 0);
        assert!(!attachments.is_null());
        assert_eq!(
            unsafe { CStr::from_ptr(attachments) }.to_string_lossy(),
            "0,images/a.png\n0,images/b.png"
        );
        assert_eq!(
            unsafe { CStr::from_ptr(attachment_rows[0]) }.to_string_lossy(),
            unsafe { CStr::from_ptr(attachments) }.to_string_lossy(),
            "批次路径应与单行 getter 一致"
        );
        jiwei_string_free(attachments);

        // 行 1：一张图
        let second = unsafe { &*rows[1] };
        let second_content = unsafe {
            std::slice::from_raw_parts(second.content.cast::<u8>(), second.content_len as usize)
        };
        assert_eq!(std::str::from_utf8(second_content).unwrap(), "一张图");
        assert_eq!(second.entry_type, 2);
        let one = jiwei_timeline_attachments(handle, 1);
        assert_eq!(unsafe { CStr::from_ptr(one) }.to_string_lossy(), "0,images/b.png");
        assert_eq!(
            unsafe { CStr::from_ptr(attachment_rows[1]) }.to_string_lossy(),
            unsafe { CStr::from_ptr(one) }.to_string_lossy()
        );
        jiwei_string_free(one);

        // 行 2：无附件 → 空串（与"越界返回 NULL"可区分）
        let none = jiwei_timeline_attachments(handle, 2);
        assert!(!none.is_null(), "无附件应返回空串而不是 NULL");
        assert!(unsafe { CStr::from_ptr(none) }.to_string_lossy().is_empty());
        assert!(unsafe { CStr::from_ptr(attachment_rows[2]) }.to_string_lossy().is_empty());
        jiwei_string_free(none);

        // 越界 → NULL
        assert!(jiwei_timeline_attachments(handle, 99).is_null());

        // 容量不足：写入前 capacity 项、仍返回总行数
        let mut few: Vec<*const TimelineRow> = vec![std::ptr::null(); 2];
        assert_eq!(jiwei_timeline_rows(handle, few.as_mut_ptr(), 2), 3);
        assert!(few.iter().all(|p| !p.is_null()));

        jiwei_timeline_free(handle);
        jiwei_goals_free(goals_handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 附件编码的往返：**路径里带分隔符**（逗号）也不能被切错——这正是新编码要挡的情形。
    /// 解析只按**第一个**分隔符切，所以 `0,a,b.png` 的路径是 `a,b.png`。
    #[test]
    fn timeline_attachment_text_round_trips_paths_with_the_separator()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-attach-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        std::fs::write(
            &goals_path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[]}]"#,
        )
        .unwrap();

        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());
        let goal = CString::new("g1").unwrap();
        let text = CString::new("带分隔符的路径").unwrap();

        // 一项：类别=其它文件(3)，路径里带逗号
        let written = CString::new("3,C:/我的文件/报告,终版.docx").unwrap();
        assert_eq!(
            jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 1, written.as_ptr()),
            1,
            "写入失败：{}",
            unsafe { CStr::from_ptr(jiwei_last_error()) }.to_string_lossy()
        );

        let timeline = jiwei_timeline_query(handle, goal.as_ptr());
        let read = jiwei_timeline_attachments(timeline, 0);
        assert_eq!(
            unsafe { CStr::from_ptr(read) }.to_string_lossy(),
            "3,C:/我的文件/报告,终版.docx",
            "路径里的逗号必须原样往返"
        );
        jiwei_string_free(read);

        // 混着多类多张：顺序 = 写入顺序，编码逐项还原。被换下来的那一项是**引用型**
        // （绝对路径），所以交回来的"要清哪些文件"是**空的**——磁盘上那是用户自己的文件，
        // 条目里摘掉引用就够了（ADR-0032）。
        let mixed = CString::new("0,images/a.png\n2,recordings/v.m4a\n3,D:/x,y.pdf").unwrap();
        let removed = jiwei_timeline_update(handle, goal.as_ptr(), 0, text.as_ptr(), mixed.as_ptr());
        assert!(
            !removed.is_null(),
            "更新失败：{}",
            unsafe { CStr::from_ptr(jiwei_last_error()) }.to_string_lossy()
        );
        assert!(
            unsafe { CStr::from_ptr(removed) }.to_string_lossy().is_empty(),
            "引用型附件不该交回来让调用方去删"
        );
        jiwei_string_free(removed);
        // 一次**没动附件**的保存（只改内容）：没有任何文件"没人要了"，交回空串。
        // 这条钉住的是"一次普通保存把仍被引用的图片删掉"那个缺陷（端到端实测过）。
        let again = jiwei_timeline_update(handle, goal.as_ptr(), 0, text.as_ptr(), mixed.as_ptr());
        assert!(!again.is_null());
        assert!(
            unsafe { CStr::from_ptr(again) }.to_string_lossy().is_empty(),
            "没动附件的保存不该交回任何文件"
        );
        jiwei_string_free(again);
        // 句柄是**某一刻的快照**：改完要重新 query 才看得到（C++ 侧每轮刷新就是这么做的）
        jiwei_timeline_free(timeline);
        let timeline = jiwei_timeline_query(handle, goal.as_ptr());
        let read = jiwei_timeline_attachments(timeline, 0);
        assert_eq!(
            unsafe { CStr::from_ptr(read) }.to_string_lossy(),
            "0,images/a.png\n2,recordings/v.m4a\n3,D:/x,y.pdf"
        );
        jiwei_string_free(read);

        // 删除条目时只把**自产**的附件交回来（调用方据此清理物理文件）；引用型不交回
        let removed = jiwei_timeline_delete(handle, goal.as_ptr(), 0);
        assert_eq!(
            unsafe { CStr::from_ptr(removed) }.to_string_lossy(),
            "0,images/a.png\n2,recordings/v.m4a"
        );
        jiwei_string_free(removed);

        jiwei_timeline_free(timeline);
        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 删除条目时只交回**整棵树里再没人指着**的自产附件：同一条 `images/shared.png` 还被另一个
    /// 目标引着，就不能交回去让界面删（"已无人引用"是清理与交回共用的口径）。
    #[test]
    fn timeline_delete_hands_back_only_files_nobody_else_references()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-shared-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        std::fs::write(
            &goals_path,
            r#"[{"Id":"g1","Title":"目标一","Children":[],"Timeline":[
                    {"Timestamp":"2026-05-28T09:00:00.0000000+08:00","Content":"两条","Type":1,
                     "Attachments":[{"Kind":0,"Path":"images/shared.png"},
                                    {"Kind":0,"Path":"images/only.png"}]}
                ]},
                {"Id":"g2","Title":"目标二","Children":[],"Timeline":[
                    {"Timestamp":"2026-05-28T10:00:00.0000000+08:00","Content":"也挂着","Type":1,
                     "Attachments":[{"Kind":0,"Path":"images/shared.png"}]}
                ]}]"#,
        )
        .unwrap();

        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());
        let goal = CString::new("g1").unwrap();

        let removed = jiwei_timeline_delete(handle, goal.as_ptr(), 0);
        assert_eq!(
            unsafe { CStr::from_ptr(removed) }.to_string_lossy(),
            "0,images/only.png",
            "还被别的目标引着的那个文件不能交回去删"
        );
        jiwei_string_free(removed);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 来源判据过 FFI 边界：自产 1、引用（含判不准与空）0。
    /// 界面拿它决定"移除这个附件要不要确认"——自产的会连带删文件。
    #[test]
    fn attachment_source_crosses_the_ffi_boundary()
    {
        for (path, expected) in [
            ("images/a.png", 1),
            ("images\\a.png", 1),
            ("recordings/v.m4a", 1),
            ("C:\\图片\\a.png", 0),
            ("D:/x.pdf", 0),
            ("../outside/a.png", 0),
            ("", 0),
        ] {
            let text = CString::new(path).unwrap();
            assert_eq!(
                jiwei_attachment_is_self_produced(text.as_ptr()),
                expected,
                "`{path}` 的来源判错了"
            );
        }
        assert_eq!(
            jiwei_attachment_is_self_produced(std::ptr::null()),
            0,
            "NULL 路径按引用处理"
        );
    }

    /// 路径**形状**（"文件在哪"）跨过 FFI：与来源那一对刻意分开——`../outside/a.png` 的形状是
    /// 相对的（界面要拼数据目录才找得到它），来源却是引用（不删）。
    #[test]
    fn attachment_path_shape_crosses_the_ffi_boundary()
    {
        for (path, expected) in [
            ("images/a.png", 0),
            ("images\\a.png", 0),
            ("../outside/a.png", 0),
            ("C:\\图片\\a.png", 1),
            ("D:/x.pdf", 1),
            ("C:relative.png", 1),
            ("\\\\server\\share\\a.png", 1),
            ("\\rooted.png", 1),
            ("/rooted.png", 1),
            ("", 0),
        ] {
            let text = CString::new(path).unwrap();
            assert_eq!(
                jiwei_attachment_is_absolute_path(text.as_ptr()),
                expected,
                "`{path}` 的形状判错了"
            );
        }
        assert_eq!(
            jiwei_attachment_is_absolute_path(std::ptr::null()),
            0,
            "NULL 按相对形状处理"
        );
    }

    /// 写入口的编码解析：空串 = 没有附件；**只给类别不给路径**、未知类别号都要**被拒且不落盘**
    /// （与既有"未知条目分类"同一手法）。
    #[test]
    fn timeline_attachment_write_rejects_bad_items()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-attach-bad-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        std::fs::write(
            &goals_path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[]}]"#,
        )
        .unwrap();

        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());
        let goal = CString::new("g1").unwrap();
        let text = CString::new("条目").unwrap();

        // 空串 / NULL：合法，表示没有附件
        assert_eq!(
            jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 1, std::ptr::null()),
            1
        );
        let empty = CString::new("").unwrap();
        assert_eq!(
            jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 1, empty.as_ptr()),
            1
        );

        // 只给类别不给路径（`0` 与 `0,`）→ 拒绝
        for bad in ["0", "0,", "1"] {
            let item = CString::new(bad).unwrap();
            assert_eq!(
                jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 1, item.as_ptr()),
                0,
                "`{bad}` 应当被拒绝"
            );
            assert!(!unsafe { CStr::from_ptr(jiwei_last_error()) }.to_string_lossy().is_empty());
        }
        // 未知类别号 → 拒绝（4 是下一个可用编号，现在还不存在）
        let unknown = CString::new("4,images/a.png").unwrap();
        assert_eq!(
            jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 1, unknown.as_ptr()),
            0
        );
        // 类别不是数字 → 拒绝
        let not_a_number = CString::new("图片,images/a.png").unwrap();
        assert_eq!(
            jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 1, not_a_number.as_ptr()),
            0
        );

        // 以上失败一个都没落盘：时间线里只有前两条空附件的条目
        let timeline = jiwei_timeline_query(handle, goal.as_ptr());
        let mut rows: Vec<*const TimelineRow> = vec![std::ptr::null(); 8];
        assert_eq!(jiwei_timeline_rows(timeline, rows.as_mut_ptr(), 8), 2, "失败项不该写进去");
        let attachments = jiwei_timeline_attachments(timeline, 0);
        assert!(unsafe { CStr::from_ptr(attachments) }.to_string_lossy().is_empty());
        jiwei_string_free(attachments);

        jiwei_timeline_free(timeline);
        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn add_root_returns_nonempty_guid_id()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-add-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let title = CString::new("测试目标").unwrap();

        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());
        let id_ptr = jiwei_goals_add_root(handle, title.as_ptr(), std::ptr::null(), 0);
        assert!(!id_ptr.is_null(), "新建目标应返回 ID");
        let id = unsafe { c_to_string(id_ptr) };
        jiwei_string_free(id_ptr);
        jiwei_goals_free(handle);

        assert!(!id.is_empty(), "ID 不应为空字符串");
        assert_eq!(id.len(), 36, "ID 应为 GUID 形态：{id}");
        assert_eq!(id.chars().filter(|c| *c == '-').count(), 4);

        // 落盘数据可回读且 Id 与返回值一致
        let reloaded = jiwei_goals_load(path_c.as_ptr());
        assert!(!reloaded.is_null());
        let title_ptr = jiwei_goals_get_field(reloaded, CString::new(id.as_bytes()).unwrap().as_ptr(), 0);
        assert!(!title_ptr.is_null());
        let read_title = unsafe { c_to_string(title_ptr) };
        jiwei_string_free(title_ptr);
        jiwei_goals_free(reloaded);
        assert_eq!(read_title, "测试目标");

        std::fs::remove_dir_all(&dir).ok();
    }

    /// 写会话入口记录一次计时：不再按路径解析 goals，写后可命中新发布的快照。
    ///
    /// 同时钉住与旧入口相同的三条边界：`elapsed_seconds <= 0` 静默成功、目标不存在失败、
    /// goals 与 sessions 各写一次（内容逐字段一致）。
    #[test]
    fn record_session_in_reuses_the_write_session_and_publishes_a_snapshot()
    {
        let _guard = SNAPSHOT_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        jiwei_goals_snapshot_reset();

        let dir = std::env::temp_dir().join(format!("jiwei-record-in-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let sessions_path = dir.join("sessions.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();

        // 造一个目标（add_root 已写盘并发布快照），再走写会话记录。
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("记录目标").unwrap().as_ptr(),
            std::ptr::null(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();
        assert_eq!(jiwei_record_session_in(handle, sessions_c.as_ptr(), goal_c.as_ptr(), 90, 3, 0), 1);

        // 同一次记录已写 goals 与 sessions（各一次写入，字段与旧入口一致）。
        // 新建目标自带一条「目标已创建」，记录追加在它后面。
        let goals = storage::load_goals(&goals_path).unwrap();
        assert_eq!(goals.len(), 1);
        assert_eq!(goals[0].total_elapsed_seconds, 90);
        assert_eq!(goals[0].timeline.len(), 2);
        assert_eq!(goals[0].timeline[1].content, "完成了一次倒计时，时长：1分钟30秒");
        let sessions = storage::load_sessions(&sessions_path).unwrap();
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].duration_seconds, 90);
        assert_eq!(sessions[0].goal_title.as_deref(), Some("记录目标"));

        // 写成功发布了新快照：拿句柄交回的指纹再读一次应命中，不再解析。
        let saved = jiwei_goals_last_saved_stamp(handle);
        assert!(!saved.is_null());
        let stamp = unsafe { c_to_string(saved) };
        jiwei_string_free(saved);
        let stamp_c = CString::new(stamp.as_bytes()).unwrap();
        let (hits_before, misses_before, _) = snapshot_counters();
        let reread = jiwei_goals_load_stamped(goals_c.as_ptr(), stamp_c.as_ptr());
        assert!(!reread.is_null());
        jiwei_goals_free(reread);
        let (hits_after, misses_after, _) = snapshot_counters();
        assert_eq!((hits_after - hits_before, misses_after - misses_before), (1, 0));

        // 边界 1：<= 0 静默成功，不新增时间线条目 / 会话。
        assert_eq!(jiwei_record_session_in(handle, sessions_c.as_ptr(), goal_c.as_ptr(), 0, 3, 0), 1);
        assert_eq!(storage::load_sessions(&sessions_path).unwrap().len(), 1);
        assert_eq!(storage::load_goals(&goals_path).unwrap()[0].timeline.len(), 2);

        // 边界 2：目标不存在 → 0，且没有多写会话。
        let missing = CString::new("no-such-goal").unwrap();
        assert_eq!(
            jiwei_record_session_in(handle, sessions_c.as_ptr(), missing.as_ptr(), 30, 3, 0),
            0
        );
        assert_eq!(storage::load_sessions(&sessions_path).unwrap().len(), 1);

        jiwei_goals_free(handle);
        jiwei_goals_snapshot_reset();
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// sessions 写不进去时，goals 也不能落盘：一次计时要么两边都记上，要么都保持原样。
    ///
    /// 失败点在 sessions 的落盘阶段（父路径是个普通文件，`create_dir_all` 必然失败），
    /// 此时 goals 文本已经准备好——没有提交边界就会留下"时长加了、会话没记上"。
    #[test]
    fn record_session_in_failure_leaves_goals_untouched()
    {
        let _guard = SNAPSHOT_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        jiwei_goals_snapshot_reset();

        let dir = std::env::temp_dir().join(format!("jiwei-record-fail-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();

        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("目标").unwrap().as_ptr(),
            std::ptr::null(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();

        // 父路径是个文件 → sessions 的临时文件写不进去。
        let blocker = dir.join("blocker");
        std::fs::write(&blocker, "not a directory").unwrap();
        let sessions_c =
            CString::new(blocker.join("sessions.json").to_string_lossy().as_bytes()).unwrap();

        let goals_before = std::fs::read(&goals_path).unwrap();
        let stamp_before = {
            let stamp = jiwei_goals_last_saved_stamp(handle);
            assert!(!stamp.is_null());
            let text = unsafe { c_to_string(stamp) };
            jiwei_string_free(stamp);
            text
        };

        assert_eq!(
            jiwei_record_session_in(handle, sessions_c.as_ptr(), goal_c.as_ptr(), 90, 3, 0),
            0,
            "sessions 写不进去时整次记录应失败"
        );

        assert_eq!(std::fs::read(&goals_path).unwrap(), goals_before, "goals 一个字节都不能变");
        assert_eq!(
            jiwei_goals_total_elapsed_seconds(handle, 0),
            0,
            "句柄里的树也不能留下这一次的时长"
        );
        let stamp_after = {
            let stamp = jiwei_goals_last_saved_stamp(handle);
            assert!(!stamp.is_null());
            let text = unsafe { c_to_string(stamp) };
            jiwei_string_free(stamp);
            text
        };
        assert_eq!(stamp_after, stamp_before, "失败的写不发布新读快照");

        jiwei_goals_free(handle);
        jiwei_goals_snapshot_reset();
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 删目标时会话善后失败：goals 不能已经少了一棵子树（否则调用方跳过 purge /
    /// closeBoard / 附件清理，用户看到的是"操作没有生效"但目标已经没了）。
    #[test]
    fn goals_remove_failure_leaves_the_tree_untouched()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-remove-fail-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();

        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("要删的目标").unwrap().as_ptr(),
            std::ptr::null(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();

        // 目录冒充 sessions.json：读取阶段就失败，提交不会开始。
        let sessions_path = dir.join("sessions.json");
        std::fs::create_dir_all(&sessions_path).unwrap();
        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();

        let goals_before = std::fs::read(&goals_path).unwrap();
        let removed = jiwei_goals_remove(handle, goal_c.as_ptr(), sessions_c.as_ptr());
        assert!(removed.is_null(), "会话善后失败时整次删除应失败");
        assert!(!unsafe { CStr::from_ptr(jiwei_last_error()) }
            .to_string_lossy()
            .is_empty());
        assert_eq!(std::fs::read(&goals_path).unwrap(), goals_before, "goals 不能被写掉");
        assert_eq!(jiwei_goals_count(handle), 1, "句柄里的目标也必须还在");

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 改名同步会话失败：标题不能先落盘（返回失败但目标已改是同一个半次动作）。
    #[test]
    fn update_fields_failure_leaves_the_title_untouched()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-rename-fail-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();

        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("旧名字").unwrap().as_ptr(),
            std::ptr::null(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();

        let sessions_path = dir.join("sessions.json");
        std::fs::create_dir_all(&sessions_path).unwrap();
        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();
        let goals_before = std::fs::read(&goals_path).unwrap();

        let rc = jiwei_goals_update_fields(
            handle,
            goal_c.as_ptr(),
            CString::new("新名字").unwrap().as_ptr(),
            CString::new("").unwrap().as_ptr(),
            CString::new("").unwrap().as_ptr(),
            CString::new("").unwrap().as_ptr(),
            0,
            sessions_c.as_ptr(),
        );
        assert_eq!(rc, 0, "会话同步失败时整次保存应失败");
        assert_eq!(std::fs::read(&goals_path).unwrap(), goals_before, "标题不能先落盘");
        let title = jiwei_goals_get_field(handle, goal_c.as_ptr(), 0);
        assert_eq!(unsafe { CStr::from_ptr(title) }.to_string_lossy(), "旧名字");
        jiwei_string_free(title);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// masked 更新（ADR-0164）：只有置位的字段被改写。未置位的类型参数即便是个坏值
    /// 也不该让这次保存失败（它不参与这次写）。
    #[test]
    fn masked_update_changes_only_the_set_fields()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-masked-fields-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());

        let root = jiwei_goals_add_root(
            handle,
            CString::new("旧标题").unwrap().as_ptr(),
            CString::new("旧描述").unwrap().as_ptr(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();
        assert_eq!(
            jiwei_goals_update_fields(
                handle,
                goal_c.as_ptr(),
                CString::new("旧标题").unwrap().as_ptr(),
                CString::new("旧描述").unwrap().as_ptr(),
                CString::new("旧过程").unwrap().as_ptr(),
                CString::new("旧结果").unwrap().as_ptr(),
                0,
                std::ptr::null(),
            ),
            1
        );

        let rc = jiwei_goals_update_fields_masked(
            handle,
            goal_c.as_ptr(),
            CString::new("新标题").unwrap().as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            std::ptr::null(),
            99, // 类型位没置位：坏值必须被忽略
            std::ptr::null(),
            jiwei_core::goals_ops::fields::TITLE,
        );
        assert_eq!(rc, 1);

        let field = |index: i32| -> String {
            let text = jiwei_goals_get_field(handle, goal_c.as_ptr(), index);
            assert!(!text.is_null());
            let value = unsafe { CStr::from_ptr(text) }.to_string_lossy().into_owned();
            jiwei_string_free(text);
            value
        };
        assert_eq!(field(0), "新标题");
        assert_eq!(field(1), "旧描述");
        assert_eq!(field(2), "旧过程");
        assert_eq!(field(3), "旧结果");

        let flat = jiwei_goals_flatten(handle);
        let mut rows: Vec<*const FlatGoalRow> = vec![std::ptr::null(); 1];
        assert_eq!(jiwei_flat_goals_batch(flat, rows.as_mut_ptr(), 1), 1);
        assert_eq!(unsafe { &*rows[0] }.goal_type, 0, "未置位的类型保持原值");
        jiwei_flat_free(flat);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 未置位字段保留**磁盘上最新值**：句柄打开后另一个写入者改了描述/过程/结果/类型，
    /// 本次 masked 只写标题，不能把别处刚写的四格打回句柄里的旧快照。
    #[test]
    fn masked_update_keeps_external_values_for_unset_fields()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-masked-external-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();

        // 第一份句柄：打开之后就不再重读，模拟详情窗的"打开时快照"。
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("旧标题").unwrap().as_ptr(),
            CString::new("旧描述").unwrap().as_ptr(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();

        // 第二个写入者（另一个句柄）改掉未置位的四格。
        let external = jiwei_goals_load(goals_c.as_ptr());
        assert!(!external.is_null());
        assert_eq!(
            jiwei_goals_update_fields(
                external,
                goal_c.as_ptr(),
                CString::new("旧标题").unwrap().as_ptr(),
                CString::new("外部描述").unwrap().as_ptr(),
                CString::new("外部过程").unwrap().as_ptr(),
                CString::new("外部结果").unwrap().as_ptr(),
                2,
                std::ptr::null(),
            ),
            1
        );
        jiwei_goals_free(external);

        let rc = jiwei_goals_update_fields_masked(
            handle,
            goal_c.as_ptr(),
            CString::new("新标题").unwrap().as_ptr(),
            CString::new("打开时旧描述").unwrap().as_ptr(),
            CString::new("打开时旧过程").unwrap().as_ptr(),
            CString::new("打开时旧结果").unwrap().as_ptr(),
            0,
            std::ptr::null(),
            jiwei_core::goals_ops::fields::TITLE,
        );
        assert_eq!(rc, 1);

        let field = |index: i32| -> String {
            let text = jiwei_goals_get_field(handle, goal_c.as_ptr(), index);
            assert!(!text.is_null());
            let value = unsafe { CStr::from_ptr(text) }.to_string_lossy().into_owned();
            jiwei_string_free(text);
            value
        };
        assert_eq!(field(0), "新标题");
        assert_eq!(field(1), "外部描述", "未置位字段必须保留磁盘上的最新值");
        assert_eq!(field(2), "外部过程");
        assert_eq!(field(3), "外部结果");

        let flat = jiwei_goals_flatten(handle);
        let mut rows: Vec<*const FlatGoalRow> = vec![std::ptr::null(); 1];
        assert_eq!(jiwei_flat_goals_batch(flat, rows.as_mut_ptr(), 1), 1);
        assert_eq!(unsafe { &*rows[0] }.goal_type, 2, "外部写的类型也不能被打回");
        jiwei_flat_free(flat);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 空 mask 是 no-op：不读盘、不落盘，文件一个字节都不变。
    #[test]
    fn masked_update_with_empty_mask_is_a_noop()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-masked-empty-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("原标题").unwrap().as_ptr(),
            std::ptr::null(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();
        let before = std::fs::read(&goals_path).unwrap();

        let rc = jiwei_goals_update_fields_masked(
            handle,
            goal_c.as_ptr(),
            CString::new("不该写入的标题").unwrap().as_ptr(),
            CString::new("不该写入的描述").unwrap().as_ptr(),
            CString::new("不该写入的过程").unwrap().as_ptr(),
            CString::new("不该写入的结果").unwrap().as_ptr(),
            99,
            std::ptr::null(),
            0,
        );
        assert_eq!(rc, 1, "空 mask 仍然算成功");
        assert_eq!(std::fs::read(&goals_path).unwrap(), before, "空 mask 不该落盘");

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 校验失败不落盘：置位的类型是坏值 → 返回失败，文件与句柄树都不动。
    #[test]
    fn masked_update_validation_failure_does_not_write()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-masked-invalid-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root = jiwei_goals_add_root(
            handle,
            CString::new("原标题").unwrap().as_ptr(),
            std::ptr::null(),
            0,
        );
        assert!(!root.is_null());
        let goal_id = unsafe { c_to_string(root) };
        jiwei_string_free(root);
        let goal_c = CString::new(goal_id.as_bytes()).unwrap();
        let before = std::fs::read(&goals_path).unwrap();

        let rc = jiwei_goals_update_fields_masked(
            handle,
            goal_c.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            std::ptr::null(),
            std::ptr::null(),
            99,
            std::ptr::null(),
            jiwei_core::goals_ops::fields::GOAL_TYPE,
        );
        assert_eq!(rc, 0, "未知类型应失败");
        assert!(!unsafe { CStr::from_ptr(jiwei_last_error()) }
            .to_string_lossy()
            .is_empty());
        assert_eq!(std::fs::read(&goals_path).unwrap(), before, "失败不能落盘");
        let title = jiwei_goals_get_field(handle, goal_c.as_ptr(), 0);
        assert_eq!(unsafe { CStr::from_ptr(title) }.to_string_lossy(), "原标题");
        jiwei_string_free(title);

        // 目标不存在同样在加载后的校验阶段失败，不写任何一份文件。
        let missing = jiwei_goals_update_fields_masked(
            handle,
            CString::new("no-such-goal").unwrap().as_ptr(),
            CString::new("新标题").unwrap().as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            std::ptr::null(),
            0,
            std::ptr::null(),
            jiwei_core::goals_ops::fields::TITLE,
        );
        assert_eq!(missing, 0);
        assert_eq!(std::fs::read(&goals_path).unwrap(), before);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 带指纹的读路径也要吃 BOM：指纹按**原始字节**算（与 C++ Watcher 同一口径），
    /// 解析前再把开头的 U+FEFF 剥掉。
    #[test]
    fn stamped_load_strips_utf8_bom_from_goals()
    {
        let _guard = SNAPSHOT_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        jiwei_goals_snapshot_reset();

        let dir = std::env::temp_dir().join(format!("jiwei-bom-stamped-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let json = r#"[{"Id":"g1","Title":"BOM 目标","Children":[],"Timeline":[]}]"#;
        let mut bytes = vec![0xEF, 0xBB, 0xBF];
        bytes.extend_from_slice(json.as_bytes());
        std::fs::write(&goals_path, &bytes).unwrap();
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let stamp = goals_content_stamp(&bytes);
        let stamp_c = CString::new(stamp.as_bytes()).unwrap();

        let handle = jiwei_goals_load_stamped(goals_c.as_ptr(), stamp_c.as_ptr());
        assert!(!handle.is_null(), "带 BOM 的目标应能读");
        assert_eq!(jiwei_goals_count(handle), 1);
        let title = jiwei_goals_get_field(handle, CString::new("g1").unwrap().as_ptr(), 0);
        assert_eq!(unsafe { CStr::from_ptr(title) }.to_string_lossy(), "BOM 目标");
        jiwei_string_free(title);

        jiwei_goals_free(handle);
        jiwei_goals_snapshot_reset();
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 窄查询（自加载）读单目标：时长（含子孙累计）与标题；不存在的目标返回 0/NULL。
    /// 详情窗的每秒时长刷新、秒表起步秒数走的就是这两个导出。
    #[test]
    fn goal_narrow_queries_read_single_goal()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-narrow-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let sessions_path = dir.join("sessions.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let sessions_c = CString::new(sessions_path.to_string_lossy().as_bytes()).unwrap();

        // 根目标 + 子目标，各记录一段时长
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        let root_ptr = jiwei_goals_add_root(handle, CString::new("根目标").unwrap().as_ptr(), std::ptr::null(), 0);
        let child_ptr = jiwei_goals_add_child(
            handle,
            root_ptr,
            CString::new("子目标").unwrap().as_ptr(),
            CString::new("").unwrap().as_ptr(),
            0,
        );
        assert!(!root_ptr.is_null() && !child_ptr.is_null());
        let root_id = unsafe { c_to_string(root_ptr) };
        let child_id = unsafe { c_to_string(child_ptr) };
        jiwei_string_free(root_ptr);
        jiwei_string_free(child_ptr);
        jiwei_goals_free(handle);

        let root_c = CString::new(root_id.as_bytes()).unwrap();
        let child_c = CString::new(child_id.as_bytes()).unwrap();
        assert_eq!(
            jiwei_record_session(goals_c.as_ptr(), sessions_c.as_ptr(), root_c.as_ptr(), 100, 0, 0),
            1
        );
        assert_eq!(
            jiwei_record_session(goals_c.as_ptr(), sessions_c.as_ptr(), child_c.as_ptr(), 50, 0, 0),
            1
        );

        // 时长窄查询：根 (100, 150)，子 (50, 50)
        let mut elapsed = 0i32;
        let mut with_children = 0i32;
        assert_eq!(
            jiwei_goal_durations(goals_c.as_ptr(), root_c.as_ptr(), &mut elapsed, &mut with_children),
            1
        );
        assert_eq!((elapsed, with_children), (100, 150), "根目标应含子孙累计");
        assert_eq!(
            jiwei_goal_durations(goals_c.as_ptr(), child_c.as_ptr(), &mut elapsed, &mut with_children),
            1
        );
        assert_eq!((elapsed, with_children), (50, 50));
        // out 参数允许 NULL（不关心该项）
        assert_eq!(jiwei_goal_durations(goals_c.as_ptr(), root_c.as_ptr(), std::ptr::null_mut(), std::ptr::null_mut()), 1);

        // 标题窄查询 + 不存在的目标
        let title_ptr = jiwei_goal_title(goals_c.as_ptr(), child_c.as_ptr());
        assert!(!title_ptr.is_null());
        assert_eq!(unsafe { CStr::from_ptr(title_ptr) }.to_string_lossy(), "子目标");
        jiwei_string_free(title_ptr);
        let missing = CString::new("no-such-goal").unwrap();
        assert_eq!(
            jiwei_goal_durations(goals_c.as_ptr(), missing.as_ptr(), &mut elapsed, &mut with_children),
            0,
            "不存在的目标应返回 0 而非 -1"
        );
        assert!(jiwei_goal_title(goals_c.as_ptr(), missing.as_ptr()).is_null());

        std::fs::remove_dir_all(&dir).ok();
    }

    /// 呈现文案过接缝：时长三种口径（短/长）与扁平行携带的显示名。
    #[test]
    fn duration_text_and_display_title_cross_the_seam()
    {
        // 短格式取最高两个非零段；长格式逐级拼接；≤0 短为空、长为 "0s"
        let cases_short: [(i32, &str); 5] = [
            (31_536_000 + 2 * 86_400, "1y 2d"),
            (86_400 + 7_200, "1d 2h"),
            (3_600 + 60, "1h 1m"),
            (59, "59s"),
            (0, ""),
        ];
        for (seconds, expected) in cases_short {
            let text = jiwei_format_duration_short(seconds);
            assert!(!text.is_null());
            assert_eq!(unsafe { CStr::from_ptr(text) }.to_string_lossy(), expected);
            jiwei_string_free(text);
        }
        let long_text = jiwei_format_duration_long(3_661);
        assert_eq!(unsafe { CStr::from_ptr(long_text) }.to_string_lossy(), "1h 1m 1s");
        jiwei_string_free(long_text);

        // 两个同标题目标 → 扁平行的 display_title 附加创建时间；不同标题保持原样
        let dir = std::env::temp_dir().join(format!("jiwei-ffi-display-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        let goals_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(goals_c.as_ptr());
        assert!(!handle.is_null());
        for title in ["阅读", "阅读", "唯一"] {
            let id_ptr = jiwei_goals_add_root(handle, CString::new(title).unwrap().as_ptr(), std::ptr::null(), 0);
            assert!(!id_ptr.is_null());
            jiwei_string_free(id_ptr);
        }
        let flat = jiwei_goals_flatten(handle);
        assert!(!flat.is_null());
        // 行数经批次接口问：`rows=NULL` 返回总行数（`jiwei_flat_count` 因此删掉了——
        // 它与这一条是同一件事的两条读法）
        assert_eq!(jiwei_flat_goals_batch(flat, std::ptr::null_mut(), 0), 3);
        // 批次接口：先问大小（rows=NULL），再按大小取回整批
        let total = jiwei_flat_goals_batch(flat, std::ptr::null_mut(), 0);
        assert_eq!(total, 3);
        let mut rows: Vec<*const FlatGoalRow> = vec![std::ptr::null(); total as usize];
        assert_eq!(jiwei_flat_goals_batch(flat, rows.as_mut_ptr(), total), 3);
        let mut duplicated = 0;
        let mut plain = 0;
        for ptr in &rows {
            assert!(!ptr.is_null());
            // 字符串字段是借用指针：只读，不能 free
            let row = unsafe { &**ptr };
            let display = unsafe { CStr::from_ptr(row.display_title) }.to_string_lossy().into_owned();
            if display.starts_with("阅读 (") {
                duplicated += 1;
            } else if display == "唯一" {
                plain += 1;
            }
        }
        assert_eq!(duplicated, 2, "两个重名目标都应带创建时间");
        assert_eq!(plain, 1);
        // "隶属于"标签在扁平结果里恒为空（扁平行不参与状态 tab 独立展示）
        let first = unsafe { &*rows[0] };
        let parent_title = unsafe { CStr::from_ptr(first.parent_title) }.to_string_lossy();
        assert!(parent_title.is_empty());
        // 容量不足时写入前 capacity 项、仍返回总行数
        let mut one: Vec<*const FlatGoalRow> = vec![std::ptr::null(); 1];
        assert_eq!(jiwei_flat_goals_batch(flat, one.as_mut_ptr(), 1), 3);
        assert!(!one[0].is_null());
        jiwei_flat_free(flat);
        jiwei_goals_free(handle);
        std::fs::remove_dir_all(&dir).ok();
    }

    #[test]
    fn update_settings_keeps_handle_and_applies_when_idle()
    {
        let handle = jiwei_pomodoro_new(25, 5, 15, 4);
        assert!(!handle.is_null());
        assert_eq!(jiwei_pomodoro_minutes(handle), 25);
        // 空闲：原地应用新时长，句柄地址不变
        jiwei_pomodoro_update_settings(handle, 30, 6, 20, 3);
        assert_eq!(jiwei_pomodoro_minutes(handle), 30);
        // 运行中：不打断当前会话
        jiwei_pomodoro_toggle_play_pause(handle);
        assert_eq!(jiwei_pomodoro_is_active(handle), 1);
        let before = jiwei_pomodoro_minutes(handle);
        jiwei_pomodoro_update_settings(handle, 50, 6, 20, 3);
        assert_eq!(jiwei_pomodoro_minutes(handle), before, "运行中不应重排当前会话");
        jiwei_pomodoro_toggle_play_pause(handle);
        jiwei_pomodoro_free(handle);

        let timer = jiwei_timer_new(0, 0, 15, 0);
        assert!(!timer.is_null());
        jiwei_timer_update_settings(timer, 0, 1, 30, 0);
        // 总秒数经 `jiwei_timer_parts` 读（它把 D/H/M/S 写进四个出参，与句柄内部的
        // `to_total(display)` 是同一份分解）——`jiwei_timer_total_seconds` 因此删掉了：
        // 它是同一个值的第二条读法。
        let total = |handle: *const TimerHandle| {
            let (mut d, mut h, mut m, mut s) = (0, 0, 0, 0);
            assert_eq!(jiwei_timer_parts(handle, &mut d, &mut h, &mut m, &mut s), 1);
            d * 86400 + h * 3600 + m * 60 + s
        };
        assert_eq!(total(timer), 0, "秒表模式不倒推显示");
        jiwei_timer_switch_to_countdown(timer);
        assert_eq!(total(timer), 5400);
        jiwei_timer_free(timer);
    }

    /// 状态动作号（0=完成 1=失败 2=搁置 3=重新开始）的整数口径只有一份
    ///（`status_action_from_ffi`）：四个值各自落到四个不同的动作，边界外的值报错而不是猜一个。
    ///
    /// 它和 C++ 的 `GoalStatusSlotsTest::statusActionValuesAreTheAbiContract` 是**一对**：
    /// 两边钉住同一份 ABI 契约（此前那四个数字只以注释的形式散在五处，没有任何测试）。
    #[test]
    fn status_action_ffi_values_are_the_contract()
    {
        use jiwei_core::goals_ops::StatusAction;
        for (value, action) in [
            (0, StatusAction::Complete),
            (1, StatusAction::Fail),
            (2, StatusAction::Pending),
            (3, StatusAction::Reactivate),
        ] {
            assert_eq!(status_action_from_ffi(value), Some(action), "动作号 {value} 映射错了");
        }
        assert_eq!(status_action_from_ffi(4), None);
        assert_eq!(status_action_from_ffi(-1), None);
    }

    /// 时间线四类的整数口径在 FFI 边界上只有一份（`TimelineEntryType::from_ffi`）：
    /// 0/1/2/3 必须各自落到四个不同的分类，边界外的值必须报错而不是静默落成默认值。
    #[test]
    fn timeline_kinds_map_across_the_ffi_boundary()
    {
        use jiwei_core::model::TimelineEntryType;
        for (value, kind) in [
            (0, TimelineEntryType::System),
            (1, TimelineEntryType::Record),
            (2, TimelineEntryType::Thought),
            (3, TimelineEntryType::Decision),
        ] {
            assert_eq!(TimelineEntryType::from_ffi(value), Some(kind), "编号 {value} 映射错了");
            assert_eq!(kind.to_ffi(), value);
        }
        // 4 是下一个可用的新编号，现在还不存在——必须报错，否则会静默写出界外值
        assert_eq!(TimelineEntryType::from_ffi(4), None);
        assert_eq!(TimelineEntryType::from_ffi(-1), None);

        // 经 jiwei_timeline_add 真写一次：未知分类返回 0 且不落盘
        let dir = std::env::temp_dir().join(format!("jiwei-timeline-kind-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        std::fs::write(
            &goals_path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[]}]"#,
        )
        .unwrap();
        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null(), "加载失败：{}", unsafe { CStr::from_ptr(jiwei_last_error()) }.to_string_lossy());

        let goal = CString::new("g1").unwrap();
        let text = CString::new("一条决策").unwrap();
        assert_eq!(jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 3, std::ptr::null()), 1);
        // 未知分类：不写、报错
        assert_eq!(jiwei_timeline_add(handle, goal.as_ptr(), text.as_ptr(), 9, std::ptr::null()), 0);
        assert!(!unsafe { CStr::from_ptr(jiwei_last_error()) }.to_string_lossy().is_empty());

        let timeline = jiwei_timeline_query(handle, goal.as_ptr());
        let mut rows: Vec<*const TimelineRow> = vec![std::ptr::null(); 4];
        assert_eq!(jiwei_timeline_rows(timeline, rows.as_mut_ptr(), 4), 1, "未知分类不该写进去");
        assert_eq!(unsafe { (*rows[0]).entry_type }, 3);
        jiwei_timeline_free(timeline);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 迁移入口：旧问题(2) 归入记录(1)，返回改动条数；数据里已经没有 `2` 时是 0（不写盘）。
    #[test]
    fn migrate_timeline_kinds_reports_then_settles()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-migrate-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        // 旧文件：0=操作 1=想法 2=问题
        std::fs::write(
            &goals_path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[
                {"Timestamp":"2026-05-28T09:00:00.0000000+08:00","Content":"计时","Type":0},
                {"Timestamp":"2026-05-28T09:10:00.0000000+08:00","Content":"旧想法","Type":1},
                {"Timestamp":"2026-05-28T09:20:00.0000000+08:00","Content":"旧问题","Type":2}
            ]}]"#,
        )
        .unwrap();
        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());

        // 旧想法(1) 与新记录(1) 同号同义，只有旧问题(2) 会被改 → 改动数 1
        assert_eq!(jiwei_goals_migrate_timeline_kinds(handle), 1);

        let goal = CString::new("g1").unwrap();
        let timeline = jiwei_timeline_query(handle, goal.as_ptr());
        let mut rows: Vec<*const TimelineRow> = vec![std::ptr::null(); 4];
        assert_eq!(jiwei_timeline_rows(timeline, rows.as_mut_ptr(), 4), 3);
        assert_eq!(unsafe { (*rows[0]).entry_type }, 0, "系统条目不该被动");
        assert_eq!(unsafe { (*rows[1]).entry_type }, 1, "旧想法应保持 1");
        assert_eq!(unsafe { (*rows[2]).entry_type }, 1, "旧问题应归入记录(1)");
        jiwei_timeline_free(timeline);

        // 再调一次：数据里已经没有 `2` 了，所以是"无事可做"的 0
        assert_eq!(jiwei_goals_migrate_timeline_kinds(handle), 0);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// **钉住 ADR-0018 修掉的那个缺陷**：旧数据里本来就有一条决策(3) 时，迁移**必须照跑**。
    ///
    /// 曾经拿"文件里出现过 3 就说明已经是新版"当判据 → 这类数据整个被跳过，旧问题原样留成
    /// `2`，界面上跑到"思考"那一档（用户报的"切 tab 分类不对"）。判据现在只在设置里
    /// （`migrated_legacy_timeline_kinds`），不由数据形状推断。
    #[test]
    fn migration_runs_even_when_a_decision_already_exists()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-migrate-mixed-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let goals_path = dir.join("goals.json");
        // 旧编号 0/1/2 + 一条决策(3)
        std::fs::write(
            &goals_path,
            r#"[{"Id":"g1","Title":"目标","Children":[],"Timeline":[
                {"Timestamp":"2026-05-28T09:00:00.0000000+08:00","Content":"旧操作","Type":0},
                {"Timestamp":"2026-05-28T09:10:00.0000000+08:00","Content":"旧想法","Type":1},
                {"Timestamp":"2026-05-28T09:20:00.0000000+08:00","Content":"旧问题","Type":2},
                {"Timestamp":"2026-05-28T09:30:00.0000000+08:00","Content":"已有决策","Type":3}
            ]}]"#,
        )
        .unwrap();
        let path_c = CString::new(goals_path.to_string_lossy().as_bytes()).unwrap();
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());

        assert_eq!(
            jiwei_goals_migrate_timeline_kinds(handle),
            1,
            "有决策(3) 也不能挡住迁移——判据不在数据里"
        );

        let goal = CString::new("g1").unwrap();
        let timeline = jiwei_timeline_query(handle, goal.as_ptr());
        let mut rows: Vec<*const TimelineRow> = vec![std::ptr::null(); 4];
        assert_eq!(jiwei_timeline_rows(timeline, rows.as_mut_ptr(), 4), 4);
        assert_eq!(unsafe { (*rows[0]).entry_type }, 0);
        assert_eq!(unsafe { (*rows[1]).entry_type }, 1);
        assert_eq!(unsafe { (*rows[2]).entry_type }, 1, "旧问题必须归入记录(1)");
        assert_eq!(unsafe { (*rows[3]).entry_type }, 3, "决策必须原地不动");
        jiwei_timeline_free(timeline);

        jiwei_goals_free(handle);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 迁移标记：默认 0（未迁移），设成 1 之后快照里读得到，并且落盘后重载仍然是 1。
    /// 启动时"要不要跑迁移"就靠它，所以它必须真的持久化。
    #[test]
    fn migration_marker_round_trips_through_settings()
    {
        let dir = std::env::temp_dir().join(format!("jiwei-migrate-flag-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let settings_path = dir.join("settings.json");
        let path_c = CString::new(settings_path.to_string_lossy().as_bytes()).unwrap();

        let handle = jiwei_settings_load(path_c.as_ptr());
        assert!(!handle.is_null());
        assert_eq!(
            jiwei_settings_snapshot(handle).migrated_legacy_timeline_kinds,
            0,
            "默认必须是未迁移，否则老用户的数据永远不会被迁"
        );

        assert_eq!(jiwei_settings_set_migrated_legacy_timeline_kinds(handle, 1), 1);
        assert_eq!(jiwei_settings_snapshot(handle).migrated_legacy_timeline_kinds, 1);

        // 换个句柄重读：标记要真的在盘上（否则每次启动都会再迁一遍）
        jiwei_settings_free(handle);
        let reloaded = jiwei_settings_load(path_c.as_ptr());
        assert_eq!(
            jiwei_settings_snapshot(reloaded).migrated_legacy_timeline_kinds,
            1,
            "标记必须落盘"
        );
        jiwei_settings_free(reloaded);
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 读快照的计数器是进程全局的：这几条测试必须串行，否则会互相看到对方的命中/未命中。
    static SNAPSHOT_TEST_LOCK: Mutex<()> = Mutex::new(());

    /// 带指纹的读：同一代内容只解析一次；换了内容按**新读到的字节**重新记指纹。
    ///
    /// 最后那条（拿旧指纹读新文件）钉住的是失效窗口里的安全性：缓存不能把新内容
    /// 标成旧代，否则内容将来回到旧代时会拿到错误的一份。
    #[test]
    fn stamped_load_reuses_one_parse_per_content_generation()
    {
        let _guard = SNAPSHOT_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        jiwei_goals_snapshot_reset();

        let dir = std::env::temp_dir().join(format!("jiwei-snapshot-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("goals.json");
        let first = r#"[{"Id":"g1","Title":"第一代","Children":[],"Timeline":[]}]"#;
        std::fs::write(&path, first).unwrap();
        let first_stamp = goals_content_stamp(first.as_bytes());
        let path_c = CString::new(path.to_string_lossy().as_bytes()).unwrap();
        let stamp_c = CString::new(first_stamp.as_bytes()).unwrap();

        let one = jiwei_goals_load_stamped(path_c.as_ptr(), stamp_c.as_ptr());
        assert!(!one.is_null());
        assert_eq!(jiwei_goals_count(one), 1);
        jiwei_goals_free(one);

        // 同一代第二次：命中，不再解析。
        let two = jiwei_goals_load_stamped(path_c.as_ptr(), stamp_c.as_ptr());
        assert!(!two.is_null());
        let (hits, misses, entries) = snapshot_counters();
        assert_eq!((hits, misses), (1, 1), "同一代只解析一次");
        assert!(entries >= 1, "应至少留下这一条读快照");

        // 内容变了：新指纹未命中 → 重新解析；旧指纹再读也不能拿到新内容被标成旧代。
        let second = r#"[{"Id":"g1","Title":"第二代","Children":[],"Timeline":[]}]"#;
        std::fs::write(&path, second).unwrap();
        let second_stamp = goals_content_stamp(second.as_bytes());
        let second_c = CString::new(second_stamp.as_bytes()).unwrap();
        let three = jiwei_goals_load_stamped(path_c.as_ptr(), second_c.as_ptr());
        assert!(!three.is_null());
        assert_eq!(jiwei_goals_count(three), 1);
        jiwei_goals_free(three);
        let (hits, misses, _) = snapshot_counters();
        assert_eq!((hits, misses), (1, 2), "新内容解析一次");

        // 旧指纹（Watcher 还没追上的那一拍）读到的仍是当前内容，但会再解析一次：
        // 缓存按算出来的新指纹存，不把新内容挂到旧指纹上。
        let stale = jiwei_goals_load_stamped(path_c.as_ptr(), stamp_c.as_ptr());
        assert!(!stale.is_null());
        assert_eq!(jiwei_goals_count(stale), 1);
        jiwei_goals_free(stale);
        let (hits, misses, _) = snapshot_counters();
        assert_eq!((hits, misses), (1, 3), "旧指纹必须未命中，不能返回错代");

        // 无指纹的旧入口永远重新解析，且不参与命中/未命中计数。
        let uncached = jiwei_goals_load(path_c.as_ptr());
        assert!(!uncached.is_null());
        jiwei_goals_free(uncached);
        let (hits_after, misses_after, _) = snapshot_counters();
        assert_eq!((hits_after, misses_after), (hits, misses));

        jiwei_goals_snapshot_reset();
        let _ = std::fs::remove_dir_all(&dir);
    }

    /// 写成功后按**写出的字节**发布：下一次带同一指纹的读直接命中，不再解析。
    #[test]
    fn save_publishes_the_written_bytes_for_the_next_stamped_read()
    {
        let _guard = SNAPSHOT_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        jiwei_goals_snapshot_reset();

        let dir = std::env::temp_dir().join(format!("jiwei-snapshot-save-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("goals.json");
        std::fs::write(
            &path,
            r#"[{"Id":"g1","Title":"保存前","Children":[],"Timeline":[]}]"#,
        )
        .unwrap();
        let path_c = CString::new(path.to_string_lossy().as_bytes()).unwrap();

        // 无指纹加载（不进缓存），然后显式保存一次（写出普通 JSON 的缩进形状）。
        let handle = jiwei_goals_load(path_c.as_ptr());
        assert!(!handle.is_null());
        assert_eq!(jiwei_goals_save(handle, path_c.as_ptr()), 1);
        let saved = jiwei_goals_last_saved_stamp(handle);
        assert!(!saved.is_null());
        // SAFETY: 返回值是 NUL 结尾字符串
        let saved_stamp = unsafe { CStr::from_ptr(saved) }.to_string_lossy().into_owned();
        jiwei_string_free(saved);
        jiwei_goals_free(handle);

        // 写出文件的真实字节 → 指纹：带它读必须命中（发布条目与 C++ Watcher 的口径一致）。
        let written = std::fs::read(&path).unwrap();
        let stamp = goals_content_stamp(&written);
        assert_eq!(saved_stamp, stamp, "句柄交回的指纹必须就是写出字节的哈希");
        let stamp_c = CString::new(stamp.as_bytes()).unwrap();
        let read = jiwei_goals_load_stamped(path_c.as_ptr(), stamp_c.as_ptr());
        assert!(!read.is_null());
        assert_eq!(jiwei_goals_count(read), 1);
        jiwei_goals_free(read);

        let (hits, misses, entries) = snapshot_counters();
        assert_eq!((hits, misses), (1, 0), "写后第一次读应命中，不再解析");
        assert!(entries >= 1, "写后应至少留下这一条读快照");

        jiwei_goals_snapshot_reset();
        let _ = std::fs::remove_dir_all(&dir);
    }

    fn snapshot_counters() -> (u64, u64, u64)
    {
        let mut hits = 0u64;
        let mut misses = 0u64;
        let mut entries = 0u64;
        jiwei_goals_snapshot_stats(&mut hits, &mut misses, &mut entries);
        (hits, misses, entries)
    }
}
