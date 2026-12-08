// 积微 FFI（C ABI）接口声明。与 rust/crates/jiwei-ffi-c/src/lib.rs 的导出保持一致。
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 返回核心库版本描述串（UTF-8、NUL 结尾、静态存储期，调用方无需释放）。
const char *jiwei_version(void);

// FFI 链路自检：返回 a + b。
int32_t jiwei_add(int32_t a, int32_t b);

// ---- 设置 ----

typedef struct jiwei_settings_handle jiwei_settings_handle;

// 加载 settings.json；文件不存在返回默认设置。失败返回 NULL。
jiwei_settings_handle *jiwei_settings_load(const char *path_utf8);
void jiwei_settings_free(jiwei_settings_handle *handle);

// 惰性重读：settings.json 的指纹（mtime 纳秒 + 大小）与上次读到时不同才重新加载。
// 返回值表示是否真的重读了（0 = 未变）。每次取用设置前调一次即可——未变时只是
// 一次文件属性读，不解析 JSON。这是所有读取方看到"别处改了设置"的唯一途径
// （对应 TimelineWindow::dataStamp() 的口径）。
int32_t jiwei_settings_refresh(jiwei_settings_handle *handle);

// 设置快照：一次性取回全部标量字段。
//
// 为什么是宽值结构体而不是句柄：这些字段都是定宽标量，按值返回不需要任何所有权约定
// （没有东西要释放），C++ 侧也就不必新增 RAII 守卫。行为对标 GoalRepository 装配
// GoalRow 的那一层——把"逐个 getter 调 20 次"收成一次调用。
//
// 字符串字段（theme / 提示音名 / 数据目录）不在这里：它们是变长 UTF-8，按值放进结构体
// 就得引入所有权约定，改为经 jiwei_settings_snapshot_text 取。
// 各字段的默认值语义与同名逐字段 getter 一致。
typedef struct
{
    // theme == "Dark"；字符串比较留在核心（ADR-0003 呈现口径归核心）。
    int32_t theme_is_dark;
    int32_t work_duration;
    int32_t break_duration;
    int32_t long_break_duration;
    int32_t sessions_before_long_break;
    int32_t countdown_default_days;
    int32_t countdown_default_hours;
    int32_t countdown_default_minutes;
    int32_t countdown_default_seconds;
    int32_t notification_sound_enabled;
    int32_t notification_sound_volume;
    int32_t white_noise_enabled;
    int32_t widget_window_enabled;
    int32_t widget_window_topmost;
    int32_t auto_show_widget_on_minimize;
    // 旧时间线分类的一次性迁移跑过没有（ADR-0018）。调用方据此决定要不要调
    // jiwei_goals_migrate_timeline_kinds —— 判据只能来自这个标记，不能从 goals.json
    // 的形状推断（两代编号重号，数据答不了）。
    int32_t migrated_legacy_timeline_kinds;
    double widget_window_left;
    double widget_window_top;
    // 关闭窗口行为（0 = Tray，1 = Exit）与三个应用生命周期开关。
    int32_t close_behavior;
    int32_t autostart_enabled;
    int32_t tray_hint_shown;
    int32_t auto_check_updates;
    // 上次检查开始 / 成功的 UTC Unix 秒；0 = 从未。int64 放末尾，避免改动已有字段偏移。
    int64_t last_update_attempt_at;
    int64_t last_update_success_at;
} jiwei_settings_snapshot_t;

// 取快照。句柄为 NULL 时返回全零结构体。
jiwei_settings_snapshot_t jiwei_settings_snapshot(const jiwei_settings_handle *handle);

// jiwei_settings_snapshot_text 的字段编号。
#define JIWEI_SETTINGS_TEXT_NOTIFICATION_NAME 0
#define JIWEI_SETTINGS_TEXT_DATA_STORAGE_PATH 1
// 提示音**状态槽**来源（'\n' 连接的 "槽位,值"，见 ADR-0019 / ADR-0022；磁盘上是字符串数组，
// 这里按文本档交给 C++）。**只读**：字段由用户手写，没有任何导出函数能写它（ADR-0021）。
#define JIWEI_SETTINGS_TEXT_SOUND_SOURCES 2
// 用户跳过的更新版本号（空串 = 没跳过）。编号只追加，0–2 不动。
#define JIWEI_SETTINGS_TEXT_SKIPPED_UPDATE_VERSION 3
// 听写选中的 ASR 模型 id（空串 = 用模型目录的默认项）。编号只追加。
#define JIWEI_SETTINGS_TEXT_ASR_MODEL_ID 4

// 取快照里的字符串字段（field 用上面的 JIWEI_SETTINGS_TEXT_* 编号）。
// 返回 UTF-8、NUL 结尾的堆串；需用 jiwei_string_free 释放。句柄/字段非法返回 NULL。
char *jiwei_settings_snapshot_text(const jiwei_settings_handle *handle, int32_t field);

// 主题（"Light"/"Dark"，需用 jiwei_string_free 释放）。
//
// **本文件的一条约定（`jiwei-ffi-check` 与 `cargo test` 都盯着它）**：导出的函数要么
// 在本仓里有调用方（C++/工具/自检），要么在这里写明"保留给谁、为什么"。逐字段窄 getter
// 曾经与 `jiwei_settings_snapshot` 并存 20 个（同一批值的两条读法）——那属于第二种，
// 于是删掉了。下面 `jiwei_settings_theme` 这几个是第二种，理由见各自注释。
char *jiwei_settings_theme(const jiwei_settings_handle *handle);

// 数据存储目录（已回落默认值，需用 jiwei_string_free 释放）。
// 保留给外部消费方（C++ 侧走 `jiwei_settings_snapshot_text`）。
char *jiwei_settings_data_path(const jiwei_settings_handle *handle);

// ---- 设置读写（M8 设置页；每个 setter 变更后自动保存 settings.json）----
//
// 读出侧请用 `jiwei_settings_snapshot` / `jiwei_settings_snapshot_text`（一次调用拿回全部）。
// 下面两个字符串读法是**留给外部（非 Qt）消费方的窄读法**：白噪音状态是快照覆盖不到的
// （字符串档只有提示音名、状态槽来源、数据目录三档），提示音名则与其中一档同值。

char *jiwei_settings_notification_name(const jiwei_settings_handle *handle);   // jiwei_string_free
// 白噪音状态（"名称,启用,音量" 以 '\n' 连接，需用 jiwei_string_free 释放）。
char *jiwei_settings_white_noise_states(const jiwei_settings_handle *handle);

int32_t jiwei_settings_set_work_minutes(jiwei_settings_handle *handle, int32_t minutes);
int32_t jiwei_settings_set_break_minutes(jiwei_settings_handle *handle, int32_t minutes);
int32_t jiwei_settings_set_long_break_minutes(jiwei_settings_handle *handle, int32_t minutes);
int32_t jiwei_settings_set_sessions_before_long_break(jiwei_settings_handle *handle, int32_t count);
// 番茄钟时长组一次合并写回：mask 的 bit0..bit3 对应
// 专注 / 休息 / 长休息 / 长休息间隔，只改置位的字段。
// 设置页只提交用户真正改过的那几格，屏幕上的旧值不会覆盖别的实例刚写的字段。
int32_t jiwei_settings_set_durations(jiwei_settings_handle *handle, int32_t work_minutes,
                                     int32_t break_minutes, int32_t long_break_minutes,
                                     int32_t sessions_before_long_break, uint32_t mask);
// 标记"旧时间线分类的一次性迁移跑过了"（ADR-0018）。在 jiwei_goals_migrate_timeline_kinds
// 成功之后置位；置位后下次启动就不再调迁移。
int32_t jiwei_settings_set_migrated_legacy_timeline_kinds(jiwei_settings_handle *handle, int32_t value);
int32_t jiwei_settings_set_theme(jiwei_settings_handle *handle, const char *theme_utf8); // "Light"/"Dark"
int32_t jiwei_settings_set_countdown_defaults(jiwei_settings_handle *handle, int32_t days,
                                              int32_t hours, int32_t minutes, int32_t seconds);
// 同上的部分写：mask 的 bit0..bit3 对应 天 / 时 / 分 / 秒，只改置位的字段。
int32_t jiwei_settings_set_countdown_defaults_masked(jiwei_settings_handle *handle, int32_t days,
                                                      int32_t hours, int32_t minutes,
                                                      int32_t seconds, uint32_t mask);
// 提示音设置：开关 + 音量 + 计时槽预设名（NULL 表示该字段不变）。
// 一次写全（而不是拆成两个 setter），让一次用户保存只产生一次文件写入（ADR-0019）。
// **没有 sources 参数**：`SoundSources` 是用户手写、程序只读的字段，想写也没有地方写
//（ADR-0021 第 3、4 节）。读它请用 jiwei_settings_snapshot_text 的提示音来源那一档。
int32_t jiwei_settings_set_sounds(jiwei_settings_handle *handle, int32_t enabled, int32_t volume,
                                  const char *name_utf8);
// 同上的部分写：mask 的 bit0 = 开关、bit1 = 音量、bit2 = 预设名（NULL 仍表示该档不变）。
int32_t jiwei_settings_set_sounds_masked(jiwei_settings_handle *handle, int32_t enabled,
                                         int32_t volume, const char *name_utf8, uint32_t mask);
// **首次运行**把默认设置写出来（ADR-0027）：文件不存在 → 整份写出来，于是"第一次打开、什么都不
// 改"之后文件里就有一份完整默认值；**文件在就一个字节都不写**，所以它不是"每次启动重写一遍设置"，
// 也不是那个字段的 setter（没有调用方能指定一个值写进去）。启动时调一次（`main.cpp`）。
int32_t jiwei_settings_normalize(jiwei_settings_handle *handle);
// 白噪音设置（states 为 '\n' 连接的 "名称,启用,音量"，NULL 表示不变）。
int32_t jiwei_settings_set_white_noise(jiwei_settings_handle *handle, int32_t enabled,
                                       const char *states_utf8);
// 同上的部分写：mask 的 bit0 = 启用、bit1 = 状态文本（NULL 仍表示该档不变）。
int32_t jiwei_settings_set_white_noise_masked(jiwei_settings_handle *handle, int32_t enabled,
                                              const char *states_utf8, uint32_t mask);
// 小组件开关（-1 表示不变）。
int32_t jiwei_settings_set_widget(jiwei_settings_handle *handle, int32_t enabled,
                                  int32_t auto_show, int32_t topmost);
int32_t jiwei_settings_set_data_path(jiwei_settings_handle *handle, const char *path_utf8);
int32_t jiwei_settings_set_widget_position(jiwei_settings_handle *handle, double left, double top);
// ---- 设置页与应用生命周期（ADR-0142–0146）----
// 关闭窗口行为：1 = Exit，其它 = Tray。
int32_t jiwei_settings_set_close_behavior(jiwei_settings_handle *handle, int32_t value);
int32_t jiwei_settings_set_autostart_enabled(jiwei_settings_handle *handle, int32_t value);
int32_t jiwei_settings_set_tray_hint_shown(jiwei_settings_handle *handle, int32_t value);
int32_t jiwei_settings_set_auto_check_updates(jiwei_settings_handle *handle, int32_t value);
// 时间戳：UTC Unix 秒；负值 clamp 到 0。
int32_t jiwei_settings_set_last_update_attempt_at(jiwei_settings_handle *handle, int64_t value);
int32_t jiwei_settings_set_last_update_success_at(jiwei_settings_handle *handle, int64_t value);
// 跳过的版本号：NULL = 不变，空串 = 清空。
int32_t jiwei_settings_set_skipped_update_version(jiwei_settings_handle *handle,
                                                  const char *version_utf8);
// 听写选中的 ASR 模型 id：NULL = 不变，空串 = 回到目录默认项。
int32_t jiwei_settings_set_asr_model_id(jiwei_settings_handle *handle,
                                        const char *model_id_utf8);

// ---- 目标集合 ----

typedef struct jiwei_goals_handle jiwei_goals_handle;

// 加载 goals.json（自动兼容历史 Preserve 格式）。文件不存在返回空集合。失败返回 NULL。
//
// **总是重新解析**：这条没有指纹参数，绝不进读快照（ADR-0151）。界面请用
// jiwei_goals_load_stamped；把指纹带上，同一代内容只解析一次。
jiwei_goals_handle *jiwei_goals_load(const char *path_utf8);

// 带内容指纹加载 goals.json：`(路径, 指纹)` 命中进程内读快照时直接复用解析结果。
//
// content_stamp_utf8 来自 C++ `Watcher::contentStamp`（FNV-1a 64 小写十六进制）；
// NULL 或空串 = 没有可用指纹，等价于 jiwei_goals_load（总是重新解析，不进缓存）。
//
// 正确性代价（ADR-0151）：外部写入已发生、Watcher 还没检测到的窗口
//（约 100ms 去抖 + 一轮轮询）里可能拿到上一代。界面读取都由 dataChangedPaths 触发，
// 因此通常踩不到；这是相对「每次读都重新解析」的语义变化。
jiwei_goals_handle *jiwei_goals_load_stamped(const char *path_utf8,
                                             const char *content_stamp_utf8);

// 读快照计数器（测试 / --debug-page-timing 探针用）：
// hits 只统计带指纹且命中的读；misses 只统计带指纹、真正读盘解析的读；
// entries 是当前缓存条目数。任一指针可为 NULL。
void jiwei_goals_snapshot_stats(uint64_t *hits, uint64_t *misses, uint64_t *entries);

// 清空读快照与计数器（测试用；生产不需要）。
void jiwei_goals_snapshot_reset(void);

int32_t jiwei_goals_count(const jiwei_goals_handle *handle);
char *jiwei_goals_root_title(const jiwei_goals_handle *handle, int32_t index);
int32_t jiwei_goals_total_elapsed_seconds(const jiwei_goals_handle *handle, int32_t index);
int32_t jiwei_goals_save(const jiwei_goals_handle *handle, const char *path_utf8);

// 最近一次加载/保存对应的内容指纹（需用 jiwei_string_free 释放；句柄为空返回 NULL）。
// 写会话结束后 C++ 取走它放进 AppContext::goalsStamp（ADR-0151）：Watcher 稍后发出的
// 自写回声会让读者命中刚发布的快照。没有写过时返回加载时的指纹（无指纹加载为空串）。
char *jiwei_goals_last_saved_stamp(const jiwei_goals_handle *handle);
// 清掉数据目录里已无人引用的自产附件（启动维护；保存路径不再顺手扫盘，ADR-0083）。
// 返回删掉的文件数；句柄为空返回 -1。
int32_t jiwei_goals_cleanup_attachments(const jiwei_goals_handle *handle);
void jiwei_goals_free(jiwei_goals_handle *handle);

// 深度优先展开目标树（供目标选择菜单）。
typedef struct jiwei_flat_goals_handle jiwei_flat_goals_handle;

jiwei_flat_goals_handle *jiwei_goals_flatten(const jiwei_goals_handle *handle);

// 目标展示管线：tab -1=全部 0..3=对应状态；返回卡片行句柄。
jiwei_flat_goals_handle *jiwei_goals_query(const jiwei_goals_handle *handle, int32_t tab,
                                           const char *search_utf8, int32_t sort_by, int32_t order);

// 扁平行条数（jiwei_goals_flatten / jiwei_goals_query 的行数）。
// 另见 jiwei_flat_goals_batch —— 取行内容是那一条批次调用，没有逐字段 getter。

// 一个扁平行（GoalRow 在 ABI 上的形状）。
//
// 此前这 15 个字段各有一条 getter（jiwei_flat_id / _title / _status …），消费方要么写
// 15 次调用、要么写段装配循环；jiwei_flat_goals_batch 把两者都收掉。
//
// 字符串字段指向句柄内部持有的 C 串：生命周期与 jiwei_flat_goals_handle 相同，
// **不要**对它们调 jiwei_string_free（那会二次释放）。
// parent_id 无父时为 NULL。
typedef struct
{
    const char *id;
    const char *title;
    int64_t created_epoch; // 创建时间（epoch 秒；详情窗"创建于"展示用）
    int32_t status;        // 0=进行中 1=已完成 2=已失败 3=已搁置
    int32_t goal_type;     // 0=长期 1=短期 2=重复
    int32_t depth;         // 层级深度（根=0）
    int32_t elapsed_seconds;
    int32_t elapsed_with_children;
    const char *display_title; // 重名去重后的显示名（核心计算，见 ADR-0003）
    const char *parent_title;  // "隶属于"用的父目标显示名（非该场景为空串）
    int32_t show_parent_ref;
    const char *parent_id;
    int32_t has_children;
    int32_t is_recurring;
    int32_t recurring_count;
} jiwei_flat_goal_row_t;

// 一次调用取回整批扁平行：把行指针写进调用方数组，返回**总行数**。
//
// rows 为 NULL 或 capacity<=0 时只返回总行数（用于先问大小）。容量不足时写入前
// capacity 项、仍返回总行数，调用方据此判断是否要扩容。
// 写入的是行指针（每项 8 字节），行结构地址由核心固定，调用方存下来即可长期使用。
int32_t jiwei_flat_goals_batch(jiwei_flat_goals_handle *handle,
                               const jiwei_flat_goal_row_t **rows, int32_t capacity);

void jiwei_flat_free(jiwei_flat_goals_handle *handle);

// ---- 呈现文案：时长格式化（口径与测试在核心层，这里只过接缝）----

// 卡片短文案（短时长文案：最高一到两个非零段，如 "1d 2h"）；
// ≤0 返回空串；"⏱ " 前缀由视图拼接；jiwei_string_free 释放。
char *jiwei_format_duration_short(int32_t total_seconds);
// 详情窗长文案（时长文案：非零段逐级拼接，如 "1h 1m 1s"；全零 "0s"）。
char *jiwei_format_duration_long(int32_t total_seconds);

// ---- 目标变更操作（自动保存到加载时的文件）----

// 状态流转：action 0=完成 1=失败 2=搁置 3=重新开始。成功返回 1。
// **这四个值就是 ABI 契约**，两侧各有一条测试钉住它：C++ 侧是 `GoalStatusSlotsTest`
//（`GoalStatusAction` 的四个值），Rust 侧是 `status_action_ffi_values_are_the_contract`。
int32_t jiwei_goals_change_status(jiwei_goals_handle *handle, const char *goal_id_utf8, int32_t action);

// 新建根/子目标，返回新目标 ID（需用 jiwei_string_free 释放）；失败返回 NULL。
char *jiwei_goals_add_root(jiwei_goals_handle *handle, const char *title_utf8,
                           const char *description_utf8, int32_t goal_type);
char *jiwei_goals_add_child(jiwei_goals_handle *handle, const char *parent_id_utf8,
                            const char *title_utf8, const char *description_utf8, int32_t goal_type);

// 更新目标字段（标题变化时同步会话记录标题，sessions_path 可为 NULL 跳过同步）。成功返回 1。
// goals 与 sessions 一起提交：会话同步失败时标题也不会先落盘。
int32_t jiwei_goals_update_fields(jiwei_goals_handle *handle, const char *goal_id_utf8,
                                  const char *title_utf8, const char *description_utf8,
                                  const char *process_analysis_utf8, const char *result_feedback_utf8,
                                  int32_t goal_type, const char *sessions_path_utf8);

// 只更新 mask 置位的字段（ADR-0164）：bit0 标题 / bit1 描述 / bit2 过程分析 /
// bit3 结果反馈 / bit4 类型。未置位字段保留**磁盘上的最新值**（函数内部重新读盘再合并），
// 因此两个详情窗先后保存不会互相打回旧值。mask 为 0 是 no-op（不读盘、不落盘）。
// 置位的字符串参数必须非 NULL；未置位的参数不被读取（可传 NULL/空串）。
// 标题变化时同步会话记录标题，sessions_path 可为 NULL 跳过同步。成功返回 1。
int32_t jiwei_goals_update_fields_masked(jiwei_goals_handle *handle, const char *goal_id_utf8,
                                         const char *title_utf8, const char *description_utf8,
                                         const char *process_analysis_utf8,
                                         const char *result_feedback_utf8, int32_t goal_type,
                                         const char *sessions_path_utf8, uint32_t mask);

// 删除目标（级联删除其子孙与会话记录）。成功返回被删子树全部目标 ID
// （'\n' 分隔，需用 jiwei_string_free 释放；调用方用于清理计时器引用）；失败返回 NULL。
// 会话善后与 goals 一起提交：会话删不掉时整棵子树仍原样保留。
char *jiwei_goals_remove(jiwei_goals_handle *handle, const char *goal_id_utf8,
                         const char *sessions_path_utf8);

// 重复目标"完成一次"，返回新的完成次数；失败返回 -1。
int32_t jiwei_goals_increment_recurring(jiwei_goals_handle *handle, const char *goal_id_utf8);

// 挂靠到新父目标（new_parent_id 为 NULL 表示置顶）。成功返回 1。
int32_t jiwei_goals_set_parent(jiwei_goals_handle *handle, const char *goal_id_utf8,
                               const char *new_parent_id_utf8);

// 读取目标单个字段：field 0=标题 1=描述 2=过程分析 3=结果反馈（需用 jiwei_string_free 释放）。
char *jiwei_goals_get_field(const jiwei_goals_handle *handle, const char *goal_id_utf8, int32_t field);

// ---- 目标窄查询（自加载：调用方不持句柄，单目标读取）----

// 单目标时长：找到返回 1 并写出（本目标累计秒数, 含子孙累计秒数）；
// 不存在返回 0；失败返回 -1。out 参数可为 NULL（不关心该项）。
// 典型调用是周期轮询（详情窗时长标签每秒刷新、秒表从目标累计起步）。
int32_t jiwei_goal_durations(const char *goals_path_utf8, const char *goal_id_utf8,
                             int32_t *out_elapsed_seconds, int32_t *out_elapsed_with_children);

// 目标标题：找到返回（jiwei_string_free 释放）；
// 不存在或失败返回 NULL（用 jiwei_last_error 区分）。
char *jiwei_goal_title(const char *goals_path_utf8, const char *goal_id_utf8);

// ---- 全局目标与时间线 ----

// 确保全局目标（global-goal）存在并落盘：新建返回 1，已存在返回 0，失败返回 -1。
int32_t jiwei_goals_ensure_global(jiwei_goals_handle *handle);

// 修复空 ID 目标（早期实现缺陷遗留）；有修复时落盘。返回修复数量，失败返回 -1。
int32_t jiwei_goals_repair_ids(jiwei_goals_handle *handle);

// 旧时间线分类一次性迁移（ADR-0018）：旧想法(1)/旧问题(2) 一起归入记录(1)。
// 返回改动的条目数（0 = 没有需要改的，没写盘），失败返回 -1。
// 只在设置里的 migrated_legacy_timeline_kinds 还是 0 时调，成功后由调用方置 1；
// 本函数不自己判断该不该迁（两代编号重号，从数据形状推断必然在某个真实数据上翻车）。
int32_t jiwei_goals_migrate_timeline_kinds(jiwei_goals_handle *handle);

// 时间线条目的**借用视图**（供时间线窗浏览/编辑）。
//
// **寿命约定（要紧）**：返回的句柄借用 handle 里那个目标的 timeline，只在
//   - handle 还活着，且
//   - 期间没有通过 handle 改写目标树（Vec 可能重分配）
// 时有效。必须先 jiwei_timeline_free，再 jiwei_goals_free。
// 满足这条约定的调用点只有一个形状：加载 goals → 查时间线 → 读完 → 先还时间线、再还 goals。
typedef struct jiwei_timeline_handle jiwei_timeline_handle;

jiwei_timeline_handle *jiwei_timeline_query(const jiwei_goals_handle *handle, const char *goal_id_utf8);

// 一个时间线条目（TimelineEntry 在 ABI 上的形状）。
//
// 此前是 6 条逐字段 getter（jiwei_timeline_{timestamp,type,index,content,image_count,
// image_path}，外加 _count）；jiwei_timeline_rows 一次取回整批。
//
// **附件不在这里**：一行的附件是变长列表，放进定宽结构就得引入"指针 + 长度 + 池"那套。
// 附件列改走 jiwei_timeline_attachment_rows 一次取回整列借用指针——行结构因此保持严格定宽，
// 泛型 BatchRows 不必为这一族破例。单行读法 jiwei_timeline_attachments 仍在（测试/探针）。
//
// content 指向目标句柄里的 Rust String 字节，content_len 是它的长度（**不是** NUL 结尾）：
// 生命周期与 jiwei_timeline_query 的目标句柄相同，**不要**对它调 jiwei_string_free。
typedef struct
{
    int32_t index;      // 条目在目标 timeline 中的原始下标（编辑/删除时回传）
    int64_t timestamp;  // epoch 秒
    int32_t entry_type; // 0=系统 1=记录 2=思考 3=决策
    const char *content; // UTF-8 字节，借用；长度见 content_len
    int32_t content_len; // content 的字节数
    const char *id;      // 稳定身份（分析板活引用用）；借用，长度见 id_len
    int32_t id_len;      // id 的字节数
} jiwei_timeline_row_t;

// 一次调用取回整批时间线条目：把行指针写进调用方数组，返回**总行数**。
// rows 为 NULL 或 capacity<=0 时只返回总行数（先问大小）。
int32_t jiwei_timeline_rows(jiwei_timeline_handle *handle,
                            const jiwei_timeline_row_t **rows, int32_t capacity);

// 一次调用取回整列时间线附件文本（下标与 jiwei_timeline_rows 的行一一对应）：
// 把**借用指针**写进调用方数组，返回**总行数**。每项与 jiwei_timeline_attachments
// 的编码文本相同（"类别号,路径"，项之间 '\n' 连接）；**空附件写空串，不是 NULL**。
// 指针生命周期 = 句柄，调用方**不得** jiwei_string_free。
// rows 为 NULL 或 capacity<=0 时只返回总行数；容量不足时写前 capacity 项、仍返回总行数。
int32_t jiwei_timeline_attachment_rows(jiwei_timeline_handle *handle,
                                       const char **rows, int32_t capacity);

// 某条目全部附件的编码文本（每项 "类别号,路径"，项之间 '\n' 连接；与 jiwei_timeline_add
// 的 attachments 参数同一约定）；需用 jiwei_string_free 释放。越界返回 NULL；
// 空字符串表示没有附件。类别号 0=图片 1=视频 2=语音 3=其它文件（编号只增不改，ADR-0031）。
//
// 整列读取请用 jiwei_timeline_attachment_rows（一次编码、借用指针）；这条单行接口
// 留给旧调用点与测试，每次调用都会重新编码并转移所有权。
//
// 解析只按**第一个**分隔符切，所以路径里出现逗号也不会被切错。
char *jiwei_timeline_attachments(const jiwei_timeline_handle *handle, int32_t index);

void jiwei_timeline_free(jiwei_timeline_handle *handle);

// 添加时间线条目：entry_type 0=系统 1=记录 2=思考 3=决策；
// attachments 为 '\n' 分隔的 "类别号,路径"（可 NULL/空串 = 没有附件）。
// 类别号不认识、缺分隔符、缺路径一律**拒绝**（返回 0、错误经 jiwei_last_error），且不落盘。
int32_t jiwei_timeline_add(jiwei_goals_handle *handle, const char *goal_id_utf8,
                           const char *content_utf8, int32_t entry_type, const char *attachments_utf8);

// 这个路径的文件是不是**应用自己产出的**（自产 = 数据目录内的相对路径，ADR-0032）：
// 1 = 自产（应用可以删），0 = 引用型或判不准（永远不删）。空 / NULL 按引用处理。
// 界面拿它决定"移除这个附件要不要确认"（自产的会连带删文件，所以要问）。
int32_t jiwei_attachment_is_self_produced(const char *path_utf8);

// 这个路径**形状上**是不是指向数据目录之外（盘符开头 / 根开头 / UNC）：
// 1 = 绝对形状（"文件在哪"照它自己），0 = 相对形状（要拼上数据目录才找得到；空 / NULL 也是 0）。
// 与上面那条**不是同一个问题**：`../outside/x.png` 的形状是相对的，来源却是引用（不删）。
// 界面拼附件的真实位置用它（`timeline_images::attachmentFullPath`）。
int32_t jiwei_attachment_is_absolute_path(const char *path_utf8);

// 更新时间线条目（覆盖内容与附件列表）。返回**被换下来的自产附件**（'\n' 分隔的
// "类别号,路径"，调用方据此清理物理文件；需用 jiwei_string_free 释放）。失败返回 NULL；
// 空字符串表示没有要清的。引用型附件不交回（磁盘上那是用户自己的文件，ADR-0032）。
char *jiwei_timeline_update(jiwei_goals_handle *handle, const char *goal_id_utf8, int32_t index,
                            const char *content_utf8, const char *attachments_utf8);

// 删除时间线条目，返回被删条目**自产的**附件（'\n' 分隔的 "类别号,路径"，调用方据此清理
// 物理文件；需用 jiwei_string_free 释放）。失败返回 NULL。引用型附件不交回（同上）。
char *jiwei_timeline_delete(jiwei_goals_handle *handle, const char *goal_id_utf8, int32_t index);

// ---- 统计页 ----

typedef struct jiwei_stats_handle jiwei_stats_handle;

// 清理引用已删除目标的孤立会话记录。
// **不是**统计页读路径的一部分：由应用启动写会话调用一次（数据目录切换时可再调）。
// 返回删除条数（可能为 0），失败返回 -1。
//
// **按路径的入口**：自己先把 goals.json 整份加载一遍。启动写会话已经有那棵树，
// 应该走下面的 jiwei_sessions_cleanup_orphaned_in；这一条留给外部消费方与对照测试。
int32_t jiwei_sessions_cleanup_orphaned(const char *sessions_path_utf8,
                                        const char *goals_path_utf8);

// 用**已经打开的目标句柄**清理孤立会话记录：判据与上面那条逐字相同
// （id 或标题任一命中现存目标就保留），只在真删掉东西时落盘；只是不再重新解析
// goals.json（启动写会话本来就有这棵树）。成功返回删除条数（可能为 0），失败返回 -1。
int32_t jiwei_sessions_cleanup_orphaned_in(const jiwei_goals_handle *handle,
                                           const char *sessions_path_utf8);

// 一次加载统计页全部数据：一次会话遍历 + 一次目标遍历（口径与统计服务
// 一致，全局目标会话不计入）。失败返回 NULL。
//
// **没有指纹参数**：goals.json 总是重新解析（测试 / 外部调用方用）。界面走
// jiwei_stats_load_stamped，让统计页与目标页共用同一份读快照（ADR-0151）。
jiwei_stats_handle *jiwei_stats_load(const char *sessions_path_utf8, const char *goals_path_utf8);

// 带内容指纹的统计加载：sessions 照常读，goals 走读快照（(路径, 指纹) 命中即复用）。
// goals_content_stamp_utf8 来自 C++ `Watcher::contentStamp`；NULL 或空串等价于
// jiwei_stats_load。失效窗口与 jiwei_goals_load_stamped 相同（ADR-0151）。
jiwei_stats_handle *jiwei_stats_load_stamped(const char *sessions_path_utf8,
                                             const char *goals_path_utf8,
                                             const char *goals_content_stamp_utf8);
void jiwei_stats_free(jiwei_stats_handle *handle);

// 今日 / 昨日：番茄专注与碎片计数、秒数。
int32_t jiwei_stats_today_focus_sessions(const jiwei_stats_handle *handle);
int32_t jiwei_stats_today_focus_seconds(const jiwei_stats_handle *handle);
int32_t jiwei_stats_today_fragment_sessions(const jiwei_stats_handle *handle);
int32_t jiwei_stats_today_fragment_seconds(const jiwei_stats_handle *handle);
int32_t jiwei_stats_yesterday_focus_sessions(const jiwei_stats_handle *handle);
int32_t jiwei_stats_yesterday_focus_seconds(const jiwei_stats_handle *handle);
int32_t jiwei_stats_yesterday_fragment_sessions(const jiwei_stats_handle *handle);
int32_t jiwei_stats_yesterday_fragment_seconds(const jiwei_stats_handle *handle);

// 本周（0=周日..6=周六）。
int32_t jiwei_stats_week_focus_seconds(const jiwei_stats_handle *handle, int32_t index);
int32_t jiwei_stats_week_fragment_seconds(const jiwei_stats_handle *handle, int32_t index);

// 本月 / 累计。
int32_t jiwei_stats_month_focus_seconds(const jiwei_stats_handle *handle);
int32_t jiwei_stats_month_fragment_seconds(const jiwei_stats_handle *handle);
int32_t jiwei_stats_total_focus_sessions(const jiwei_stats_handle *handle);
int32_t jiwei_stats_total_focus_seconds(const jiwei_stats_handle *handle);
int32_t jiwei_stats_total_fragment_sessions(const jiwei_stats_handle *handle);
int32_t jiwei_stats_total_fragment_seconds(const jiwei_stats_handle *handle);

int32_t jiwei_stats_streak_days(const jiwei_stats_handle *handle);
int32_t jiwei_stats_active_days(const jiwei_stats_handle *handle);

// 今日目标活动（按总次数降序）。
//
// 一行今日目标活动（GoalActivity 在 ABI 上的形状）。此前是 3 条 index getter + 1 条 count；
// jiwei_stats_activity_rows 一次取回整批。
// goal_title 指向句柄内部持有的 C 串（借用）：生命周期与 jiwei_stats_handle 相同，
// **不要**对它调 jiwei_string_free。
typedef struct
{
    const char *goal_title;
    int32_t pomodoro_count;
    int32_t fragment_count;
} jiwei_stats_activity_row_t;

// 一次调用取回整批今日目标活动：把行指针写进调用方数组，返回**总行数**。
// rows 为 NULL 或 capacity<=0 时只返回总行数（先问大小）。
int32_t jiwei_stats_activity_rows(jiwei_stats_handle *handle,
                                  const jiwei_stats_activity_row_t **rows, int32_t capacity);

// 活动热力图（12 周 × 7 天 = 84 格，日期升序）。
//
// 一个热力图单元格（DayStats 在 ABI 上的形状；无字符串字段）。此前是 6 条 index getter
// + 1 条 count；jiwei_stats_heat_rows 一次取回整批。
typedef struct
{
    int64_t epoch_day; // Unix 纪元天数（对应 QDate(1970,1,1).addDays(n)）
    int32_t focus_sessions;
    int32_t focus_seconds;
    int32_t fragment_sessions;
    int32_t fragment_seconds;
    int32_t completed_goals;
} jiwei_stats_heat_row_t;

// 一次调用取回整批热力图格子：把行指针写进调用方数组，返回**总行数**。
// rows 为 NULL 或 capacity<=0 时只返回总行数（先问大小）。
int32_t jiwei_stats_heat_rows(jiwei_stats_handle *handle,
                              const jiwei_stats_heat_row_t **rows, int32_t capacity);

// ---- 报表 ----

typedef struct jiwei_report_handle jiwei_report_handle;

// 加载日期区间报表（含目标状态富集；日期为本地日历日 y/m/d）。失败返回 NULL。
//
// **没有指纹参数**：goals.json 总是重新解析（测试 / 外部调用方用）。界面走
// jiwei_report_load_stamped，让报表与统计页/目标页共用同一份读快照（ADR-0151）。
jiwei_report_handle *jiwei_report_load(const char *sessions_path_utf8, const char *goals_path_utf8,
                                       int32_t start_year, int32_t start_month, int32_t start_day,
                                       int32_t end_year, int32_t end_month, int32_t end_day);

// 带内容指纹的报表加载：sessions 照常读，goals 走读快照（(路径, 指纹) 命中即复用）。
// goals_content_stamp_utf8 来自 C++ `Watcher::contentStamp`；NULL 或空串等价于
// jiwei_report_load。失效窗口与 jiwei_goals_load_stamped 相同（ADR-0151）。
jiwei_report_handle *jiwei_report_load_stamped(
    const char *sessions_path_utf8, const char *goals_path_utf8, int32_t start_year,
    int32_t start_month, int32_t start_day, int32_t end_year, int32_t end_month, int32_t end_day,
    const char *goals_content_stamp_utf8);

void jiwei_report_free(jiwei_report_handle *handle);

// 总览（从目标统计汇总）。
int32_t jiwei_report_pomodoro_count(const jiwei_report_handle *handle);
int32_t jiwei_report_pomodoro_seconds(const jiwei_report_handle *handle);
int32_t jiwei_report_fragment_count(const jiwei_report_handle *handle);
int32_t jiwei_report_fragment_seconds(const jiwei_report_handle *handle);
int32_t jiwei_report_total_seconds(const jiwei_report_handle *handle);
int32_t jiwei_report_active_goal_count(const jiwei_report_handle *handle);
int32_t jiwei_report_completed_goal_count(const jiwei_report_handle *handle);

// 一行报表目标统计（GoalReportStat 在 ABI 上的形状）。
//
// 此前这 14 个字段各有一条 getter（jiwei_report_goal_title / _focus_sessions /
// _is_completed …），ReportWindow::loadReport 里是一段 12 次调用的装配循环；
// jiwei_report_goal_rows 把接口和那段循环一起收掉。
//
// goal_title 指向句柄内部持有的 C 串（借用）：生命周期与 jiwei_report_handle 相同，
// **不要**对它调 jiwei_string_free。
typedef struct
{
    const char *goal_title;
    int32_t focus_sessions;
    int32_t total_seconds;
    int32_t pomodoro_focus_seconds;
    int32_t pomodoro_break_seconds;
    int32_t stopwatch_seconds;
    int32_t countdown_seconds;
    int32_t pomodoro_count;
    int32_t fragment_count;
    // 状态富集标记（区间内最新非 Active 状态变更）。
    int32_t is_completed;
    int32_t is_failed;
    int32_t is_pending;
    int32_t is_recurring;
    int32_t recurring_completions;
} jiwei_report_goal_row_t;

// 一次调用取回整批报表行：把行指针写进调用方数组，返回**总行数**。
//
// rows 为 NULL 或 capacity<=0 时只返回总行数（先问大小）；容量不足时写入前 capacity 项、
// 仍返回总行数。写入的是行指针（每项 8 字节），行结构地址由核心固定，可长期持有。
int32_t jiwei_report_goal_rows(jiwei_report_handle *handle,
                               const jiwei_report_goal_row_t **rows, int32_t capacity);

// ---- 会话记录 ----

// 记录一次计时（会话记录语义）；timer_type: 0=番茄专注 1=番茄休息 2=秒表 3=倒计时。
// 成功返回 1，失败返回 0。
int32_t jiwei_record_session(const char *goals_path_utf8, const char *sessions_path_utf8,
                             const char *goal_id_utf8, int32_t elapsed_seconds,
                             int32_t timer_type, int32_t is_stop_record);

// 记录一次计时（写会话入口）：用调用方已经打开的 goals 句柄，不再按路径整份解析。
//
// 句柄由 jiwei_goals_load_stamped 打开时，本函数与 jiwei_record_session 写出的内容逐字段
// 一致；成功时 save_to 会发布新快照（ADR-0151），下一次带指纹的读命中。goals 与 sessions
// 在同一个提交边界里：任何一份写失败都会把另一份恢复成写前字节，句柄里的树也不换。
// elapsed_seconds <= 0 / 目标不存在 / 写失败的行为与旧入口相同。成功返回 1，失败返回 0。
int32_t jiwei_record_session_in(jiwei_goals_handle *handle, const char *sessions_path_utf8,
                                const char *goal_id_utf8, int32_t elapsed_seconds,
                                int32_t timer_type, int32_t is_stop_record);

// ---- 番茄钟 ----

typedef struct jiwei_pomodoro_handle jiwei_pomodoro_handle;

jiwei_pomodoro_handle *jiwei_pomodoro_new(int32_t work_minutes, int32_t break_minutes,
                                          int32_t long_break_minutes,
                                          int32_t sessions_before_long_break);
void jiwei_pomodoro_free(jiwei_pomodoro_handle *handle);

// 空闲时原地应用新设置（运行中不打断当前会话）。句柄地址不变。
void jiwei_pomodoro_update_settings(jiwei_pomodoro_handle *handle, int32_t work_minutes,
                                    int32_t break_minutes, int32_t long_break_minutes,
                                    int32_t sessions_before_long_break);

// 每秒调用。
void jiwei_pomodoro_tick(jiwei_pomodoro_handle *handle);

int32_t jiwei_pomodoro_is_active(const jiwei_pomodoro_handle *handle);
int32_t jiwei_pomodoro_is_work_session(const jiwei_pomodoro_handle *handle);
int32_t jiwei_pomodoro_minutes(const jiwei_pomodoro_handle *handle);
int32_t jiwei_pomodoro_seconds(const jiwei_pomodoro_handle *handle);
double jiwei_pomodoro_progress(const jiwei_pomodoro_handle *handle);

void jiwei_pomodoro_toggle_play_pause(jiwei_pomodoro_handle *handle);
// 切换专注 / 休息：**已经是该模式且会话进行中或暂停中时不动**；
// 空闲时仍重置为该模式的默认时长（自然完成的工作↔休息切换不走这里）。
void jiwei_pomodoro_switch_to_work(jiwei_pomodoro_handle *handle);
void jiwei_pomodoro_switch_to_break(jiwei_pomodoro_handle *handle);
void jiwei_pomodoro_reset(jiwei_pomodoro_handle *handle);

// 取走自然完成事件：返回 1 时写出 (完整时长秒数, 是否工作会话)。
int32_t jiwei_pomodoro_take_completed(jiwei_pomodoro_handle *handle,
                                      int32_t *out_duration_seconds, int32_t *out_was_work);

// 手动停止：返回实际完成秒数（<=0 表示无需记录）。
int32_t jiwei_pomodoro_take_stop_elapsed(jiwei_pomodoro_handle *handle);

// ---- 秒表 / 倒计时 ----

typedef struct jiwei_timer_handle jiwei_timer_handle;

jiwei_timer_handle *jiwei_timer_new(int32_t countdown_days, int32_t countdown_hours,
                                    int32_t countdown_minutes, int32_t countdown_seconds);
void jiwei_timer_free(jiwei_timer_handle *handle);

// 原地应用倒计时默认时长设置（秒表/运行中只更新默认值，不倒推显示）。句柄地址不变。
void jiwei_timer_update_settings(jiwei_timer_handle *handle, int32_t countdown_days,
                                 int32_t countdown_hours, int32_t countdown_minutes,
                                 int32_t countdown_seconds);

// 每秒调用。
void jiwei_timer_tick(jiwei_timer_handle *handle);

int32_t jiwei_timer_is_active(const jiwei_timer_handle *handle);
int32_t jiwei_timer_is_stopwatch(const jiwei_timer_handle *handle);
// 是否存在进行中的会话（暂停也算；数字编辑条件按当前设计）。
int32_t jiwei_timer_is_session_started(const jiwei_timer_handle *handle);

// 一次取回 D/H/M/S 显示值；返回 1 表示句柄有效。
int32_t jiwei_timer_parts(const jiwei_timer_handle *handle, int32_t *out_days,
                          int32_t *out_hours, int32_t *out_minutes, int32_t *out_seconds);

void jiwei_timer_toggle_play_pause(jiwei_timer_handle *handle);
void jiwei_timer_reset(jiwei_timer_handle *handle);
// 切换到秒表 / 倒计时：**已经处于该模式时不动**（点已选中的模式按钮不重排会话）。
void jiwei_timer_switch_to_stopwatch(jiwei_timer_handle *handle, int32_t seed_seconds);
void jiwei_timer_switch_to_countdown(jiwei_timer_handle *handle);
// 选定目标时同步秒表显示（空闲——无进行中的会话——且秒表模式时生效）。
void jiwei_timer_seed_from_seconds(jiwei_timer_handle *handle, int32_t total_seconds);
void jiwei_timer_set_countdown_time(jiwei_timer_handle *handle, int32_t days, int32_t hours,
                                    int32_t minutes, int32_t seconds);
void jiwei_timer_set_current_time(jiwei_timer_handle *handle, int32_t days, int32_t hours,
                                  int32_t minutes, int32_t seconds);

// 取走倒计时自然完成事件：返回 1 时写出完成秒数。
int32_t jiwei_timer_take_completed(jiwei_timer_handle *handle, int32_t *out_elapsed);

// 手动停止：返回实际完成秒数（<=0 表示无需记录），写出对应 timer_type 数值。
int32_t jiwei_timer_take_stop_elapsed(jiwei_timer_handle *handle, int32_t *out_timer_type);

// ---- 闹钟 ----

// 闹钟文档句柄。**坏文件不是硬失败**：jiwei_alarms_load 仍返回可用句柄（默认文档一页
// 「日常」），原因经 jiwei_alarms_load_error 取出；只有路径非法 / 分配失败才返回 NULL。
typedef struct jiwei_alarms_handle jiwei_alarms_handle;

// 加载 alarms.json（缺文件 / 解析失败 / 版本不支持都返回可用句柄）。
jiwei_alarms_handle *jiwei_alarms_load(const char *path_utf8);
void jiwei_alarms_free(jiwei_alarms_handle *handle);

// 读失败原因（空串 = 正常）。需用 jiwei_string_free 释放。
char *jiwei_alarms_load_error(const jiwei_alarms_handle *handle);
// 当前选中页 id（需用 jiwei_string_free 释放）。
char *jiwei_alarms_selected_page(const jiwei_alarms_handle *handle);
// 只读快照 JSON（探针 / 诊断；不是写入口）。需用 jiwei_string_free 释放。
char *jiwei_alarms_snapshot_json(const jiwei_alarms_handle *handle);

// 一行闹钟页（字符串借用句柄，不要 jiwei_string_free）。
typedef struct
{
    const char *id;
    const char *name;
    int32_t enabled;
    int32_t alarm_count;
} jiwei_alarm_page_row_t;

// 一行闹钟（字符串借用句柄，不要 jiwei_string_free；没有 LastFired 时是空串）。
typedef struct
{
    const char *id;
    const char *page_id;
    const char *time;
    int32_t time_valid; // 0 = 原串保留但不参与调度 / 界面标红
    const char *label;
    const char *sound;
    int32_t enabled;
    const char *last_fired_date; // "YYYY-MM-DD"，没有则空串
    const char *last_fired_time; // "HH:mm"，没有则空串
} jiwei_alarm_row_t;

// 整批取回页；rows 为 NULL / capacity<=0 时只返回总行数。
int32_t jiwei_alarms_pages_batch(jiwei_alarms_handle *handle,
                                 const jiwei_alarm_page_row_t **rows, int32_t capacity);
// 整批取回某一页的闹钟（已按 HH:mm / 文本 / id 排序）；页不存在返回 -1。
int32_t jiwei_alarms_alarms_batch(jiwei_alarms_handle *handle, const char *page_id_utf8,
                                  const jiwei_alarm_row_t **rows, int32_t capacity);

// ---- 写：每一笔都是一个事务（重读磁盘最新 → 应用 → 保存 → 对齐句柄）----
// int 返回 1/0，失败原因走 jiwei_last_error；add_* 返回新 id（需 jiwei_string_free），
// 失败返回 NULL。改名 / 时间 / 音效的校验在核心；写成功后调用方应重读快照。

// 选中页。页不存在 → 0。
int32_t jiwei_alarms_set_selected_page(jiwei_alarms_handle *handle, const char *page_id_utf8);
// 新增页并立即选中，返回新页 id。name 为 NULL 按空串处理。
char *jiwei_alarms_add_page(jiwei_alarms_handle *handle, const char *name_utf8);
// 页改名。页不存在 → 0。
int32_t jiwei_alarms_rename_page(jiwei_alarms_handle *handle, const char *page_id_utf8,
                                 const char *name_utf8);
// 页总开关。页不存在 → 0。
int32_t jiwei_alarms_set_page_enabled(jiwei_alarms_handle *handle, const char *page_id_utf8,
                                      int32_t enabled);
// 删除页。最后一页拒绝；删选中页时选相邻页（右优先，删最后一页则左）。
// 成功后调用方应重读 jiwei_alarms_selected_page。
int32_t jiwei_alarms_delete_page(jiwei_alarms_handle *handle, const char *page_id_utf8);
// 新增闹钟，返回新 id。label 为 NULL 按空串；sound 为 NULL 按「音效一」；
// enabled 为 0 时新闹钟保存为停用（对话框的启用开关）。
// time 必须是严格 HH:mm，sound 必须是三个预设之一，否则失败。
char *jiwei_alarms_add_alarm(jiwei_alarms_handle *handle, const char *page_id_utf8,
                             const char *time_utf8, const char *label_utf8,
                             const char *sound_utf8, int32_t enabled);
// 更新时间 / 文本 / 音效与单条启用（id、页不变）。
int32_t jiwei_alarms_update_alarm(jiwei_alarms_handle *handle, const char *alarm_id_utf8,
                                  const char *time_utf8, const char *label_utf8,
                                  const char *sound_utf8, int32_t enabled);
// 单条启用。
int32_t jiwei_alarms_set_alarm_enabled(jiwei_alarms_handle *handle, const char *alarm_id_utf8,
                                       int32_t enabled);
// 删除闹钟（连同它的 LastFired 标记）。
int32_t jiwei_alarms_delete_alarm(jiwei_alarms_handle *handle, const char *alarm_id_utf8);
// 一次写入一组 LastFired（ids / dates / times 三条平行数组，长度 count）。
// 每条带自己的应响日 "YYYY-MM-DD" 与应响时分 "HH:mm"（合并响铃可跨分钟）；
// 整组是一次写事务：任一 id 不存在 / 日期或时分不合法 → 整组不写。
// 成功 1 / 失败 0，原因走 jiwei_last_error。
int32_t jiwei_alarms_mark_fired_many(jiwei_alarms_handle *handle, const char **ids,
                                     const char **dates, const char **times, int32_t count);

// ---- 通用 ----

// 最近一次 FFI 错误详情（线程本地，下一次 FFI 调用前有效）。
const char *jiwei_last_error(void);

// 释放本库返回的字符串（NULL 安全）。
void jiwei_string_free(char *s);

#ifdef __cplusplus
}
#endif
