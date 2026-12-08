// 设置页的**表单模型**：把「用户改了哪一格」与「磁盘上已保存什么」分开记。
//
// 为什么需要它：设置页此前是「从控件整组取值 → 调一组 set_*」。另有一个实例改过
// 某个字段时，本页只改同组另一格也会把前者按屏幕上的旧值写回去；保存失败时控件
// 停在新值、`settingsSaved` 照发，主窗按旧快照应用。读侧（`data/Settings`）已经在
// ADR-0007/0012 收成一条路，缺的是写侧这一层「每个字段的基线 + 脏标记」。
//
// 这一层是**纯模型**：不碰 QWidget、不碰 FFI、不知道 `Settings::instance()`。
//   - `set*()` / `setDraft*()` 记的是用户这一次要的值；
//   - `commit(group, writer)` 只把该组的**脏字段**交给 writer（写盘仍走 ADR-0007 的
//     单字段合并写；同组多字段由核心一次写回，ADR-0019 的"一次动作一次落盘"）；
//   - `applyRevision(snapshot)` 只在修订号真的变了时覆盖**干净字段**，脏字段保持
//     用户正在改的值；
//   - 写失败时把该组字段的显示值退回上一次已保存值，但**保留脏标记**——下一次
//     提交/重试仍知道这一格没有成功落盘。
//
// 「编辑中 / 已提交」也在这里分开：`setDraft*()` 只记正在输入的值，`commitDraft()`
// 才把它变成脏字段。数据路径那种"浏览对话框会让输入框失焦"的入口因此不会把
// 半截路径当成已提交值。
#pragma once

#include <QString>

#include <functional>

#include "lifecycle/CloseBehavior.h"

namespace jiwei
{

/// 表单管理的字段。顺序就是位图顺序（`fieldBit()`），不要随手插到中间改已有编号。
enum class SettingsField : unsigned char
{
    WorkMinutes = 0,
    BreakMinutes,
    LongBreakMinutes,
    SessionsBeforeLongBreak,

    CountdownDays,
    CountdownHours,
    CountdownMinutes,
    CountdownSeconds,

    NotificationEnabled,
    NotificationVolume,
    NotificationPreset,

    WhiteNoiseEnabled,
    WhiteNoiseStates,

    WidgetEnabled,
    WidgetAutoShow,
    WidgetTopmost,

    ThemeDark,
    CloseBehavior,
    AutostartEnabled,
    DataStoragePath,
    AutoCheckUpdates,

    Count
};

/// 一次提交的范围。设置页的四个 tab 只按字段声明自己属于哪一组；保存与回退都走
/// `SettingsForm::commit(group, writer)`，不再各写一套。
enum class SettingsGroup : unsigned char
{
    Durations,
    Countdown,
    Sounds,
    WhiteNoise,
    Widget,
    Appearance,
    CloseBehavior,
    Autostart,
    DataPath,
    About,

    Count
};

/// 表单里的全部值。纯值类型，writer 从它取这次要写的内容。
struct SettingsFormValues
{
    int workMinutes = 25;
    int breakMinutes = 5;
    int longBreakMinutes = 15;
    int sessionsBeforeLongBreak = 4;

    int countdownDays = 0;
    int countdownHours = 0;
    int countdownMinutes = 5;
    int countdownSeconds = 0;

    bool notificationEnabled = true;
    int notificationVolume = 80;
    QString notificationPreset;

    bool whiteNoiseEnabled = false;
    QString whiteNoiseStates;

    bool widgetEnabled = true;
    bool widgetAutoShow = true;
    bool widgetTopmost = false;

    bool themeDark = false;
    CloseBehavior closeBehavior = CloseBehavior::Tray;
    bool autostartEnabled = false;
    QString dataStoragePath;
    bool autoCheckUpdates = true;
};

/// 一份磁盘快照：值 + 读侧修订号（`Settings::revision()`）。
/// 修订号只回答"这是不是同一份快照"，不参与字段比较。
struct SettingsFormSnapshot
{
    SettingsFormValues values;
    quint64 revision = 0;
};

class SettingsForm
{
public:
    /// writer 只该写 `dirtyMask` 里置位的字段；返回 false 表示这一次落盘失败。
    using Writer = std::function<bool(const SettingsFormValues &values, quint32 dirtyMask)>;

    enum class CommitResult
    {
        NoChanges, ///< 这一组没有脏字段：不调 writer、不写盘
        Saved,     ///< writer 成功：脏标记清掉，已保存值跟上
        Failed,    ///< writer 失败：显示值退回已保存值，**脏标记保留**
    };

    SettingsForm() = default;

    /// 首次装载：全部字段都当作已保存，脏/编辑中标记清空。
    void reset(const SettingsFormSnapshot &snapshot);

    /// 外部修订号变化时调用：覆盖干净字段，脏字段与正在编辑的字段保持用户的值。
    /// 返回 false 表示修订号没变（本次什么都没改）。
    bool applyRevision(const SettingsFormSnapshot &snapshot);

    quint64 revision() const { return m_revision; }

    const SettingsFormValues &values() const { return m_values; }
    const SettingsFormValues &savedValues() const { return m_saved; }

    // ---- 用户已经提交的修改（开关 / 滑杆 / 按钮）----

    void setInt(SettingsField field, int value);
    void setBool(SettingsField field, bool value);
    void setText(SettingsField field, const QString &value);
    void setCloseBehavior(CloseBehavior behavior);

    // ---- 正在输入、尚未提交的修改（文本框）----

    void setDraftInt(SettingsField field, int value);
    void setDraftText(SettingsField field, const QString &value);
    /// 把正在输入的值变成脏字段（值没有变化时不会新弄脏）。
    void commitDraft(SettingsField field);
    /// 丢掉正在输入的值并回到已保存值；同时清掉脏标记（校验失败/空路径用）。
    void revertField(SettingsField field);

    bool isDirty(SettingsField field) const;
    bool isEditing(SettingsField field) const;
    quint32 dirtyMask() const { return m_dirty; }
    quint32 dirtyMask(SettingsGroup group) const { return m_dirty & groupMask(group); }
    bool anyDirty(SettingsGroup group) const { return dirtyMask(group) != 0; }

    /// 只提交这一组里的脏字段。writer 为空或返回 false 都算失败。
    CommitResult commit(SettingsGroup group, const Writer &writer);

    static quint32 fieldBit(SettingsField field)
    {
        return 1u << static_cast<quint32>(field);
    }
    static quint32 groupMask(SettingsGroup group);

private:
    static bool fieldInGroup(SettingsField field, SettingsGroup group);
    static bool isIntField(SettingsField field);
    static bool isBoolField(SettingsField field);
    static bool isTextField(SettingsField field);
    static bool isCloseBehaviorField(SettingsField field);

    bool fieldEqualsSaved(SettingsField field) const;
    void copyField(SettingsFormValues &target, const SettingsFormValues &source,
                   SettingsField field) const;

    SettingsFormValues m_values;
    SettingsFormValues m_saved;
    quint32 m_dirty = 0;
    /// 正在输入（尚未 `commitDraft`）的字段。`applyRevision` 也不覆盖它们。
    quint32 m_editing = 0;
    quint64 m_revision = 0;
};

} // namespace jiwei
