#include "data/SettingsForm.h"

#include <QtGlobal>

namespace jiwei
{

quint32 SettingsForm::groupMask(SettingsGroup group)
{
    quint32 mask = 0;
    for (int i = 0; i < static_cast<int>(SettingsField::Count); ++i) {
        const auto field = static_cast<SettingsField>(i);
        if (fieldInGroup(field, group)) {
            mask |= fieldBit(field);
        }
    }
    return mask;
}

bool SettingsForm::fieldInGroup(SettingsField field, SettingsGroup group)
{
    switch (group) {
    case SettingsGroup::Durations:
        return field == SettingsField::WorkMinutes || field == SettingsField::BreakMinutes
               || field == SettingsField::LongBreakMinutes
               || field == SettingsField::SessionsBeforeLongBreak;
    case SettingsGroup::Countdown:
        return field == SettingsField::CountdownDays || field == SettingsField::CountdownHours
               || field == SettingsField::CountdownMinutes
               || field == SettingsField::CountdownSeconds;
    case SettingsGroup::Sounds:
        return field == SettingsField::NotificationEnabled
               || field == SettingsField::NotificationVolume
               || field == SettingsField::NotificationPreset;
    case SettingsGroup::WhiteNoise:
        return field == SettingsField::WhiteNoiseEnabled
               || field == SettingsField::WhiteNoiseStates;
    case SettingsGroup::Widget:
        return field == SettingsField::WidgetEnabled || field == SettingsField::WidgetAutoShow
               || field == SettingsField::WidgetTopmost;
    case SettingsGroup::Appearance:
        return field == SettingsField::ThemeDark;
    case SettingsGroup::CloseBehavior:
        return field == SettingsField::CloseBehavior;
    case SettingsGroup::Autostart:
        return field == SettingsField::AutostartEnabled;
    case SettingsGroup::DataPath:
        return field == SettingsField::DataStoragePath;
    case SettingsGroup::About:
        return field == SettingsField::AutoCheckUpdates;
    case SettingsGroup::Count:
        break;
    }
    return false;
}

bool SettingsForm::isIntField(SettingsField field)
{
    switch (field) {
    case SettingsField::WorkMinutes:
    case SettingsField::BreakMinutes:
    case SettingsField::LongBreakMinutes:
    case SettingsField::SessionsBeforeLongBreak:
    case SettingsField::CountdownDays:
    case SettingsField::CountdownHours:
    case SettingsField::CountdownMinutes:
    case SettingsField::CountdownSeconds:
    case SettingsField::NotificationVolume:
        return true;
    default:
        return false;
    }
}

bool SettingsForm::isBoolField(SettingsField field)
{
    switch (field) {
    case SettingsField::NotificationEnabled:
    case SettingsField::WhiteNoiseEnabled:
    case SettingsField::WidgetEnabled:
    case SettingsField::WidgetAutoShow:
    case SettingsField::WidgetTopmost:
    case SettingsField::ThemeDark:
    case SettingsField::AutostartEnabled:
    case SettingsField::AutoCheckUpdates:
        return true;
    default:
        return false;
    }
}

bool SettingsForm::isTextField(SettingsField field)
{
    return field == SettingsField::NotificationPreset || field == SettingsField::WhiteNoiseStates
           || field == SettingsField::DataStoragePath;
}

bool SettingsForm::isCloseBehaviorField(SettingsField field)
{
    return field == SettingsField::CloseBehavior;
}

void SettingsForm::reset(const SettingsFormSnapshot &snapshot)
{
    m_values = snapshot.values;
    m_saved = snapshot.values;
    m_dirty = 0;
    m_editing = 0;
    m_revision = snapshot.revision;
}

bool SettingsForm::applyRevision(const SettingsFormSnapshot &snapshot)
{
    if (snapshot.revision == m_revision) {
        return false;
    }
    // 已保存值总是跟上磁盘：失败回退时该退到**最新**那份，而不是加载时那份旧值。
    m_saved = snapshot.values;
    // 干净字段整份换成磁盘值；脏字段与正在输入的字段保留用户手上的值。
    SettingsFormValues next = snapshot.values;
    for (int i = 0; i < static_cast<int>(SettingsField::Count); ++i) {
        const auto field = static_cast<SettingsField>(i);
        const quint32 bit = fieldBit(field);
        if ((m_dirty & bit) != 0 || (m_editing & bit) != 0) {
            copyField(next, m_values, field);
        }
    }
    m_values = next;
    m_revision = snapshot.revision;
    return true;
}

void SettingsForm::setInt(SettingsField field, int value)
{
    if (!isIntField(field)) {
        return;
    }
    switch (field) {
    case SettingsField::WorkMinutes:
        m_values.workMinutes = value;
        break;
    case SettingsField::BreakMinutes:
        m_values.breakMinutes = value;
        break;
    case SettingsField::LongBreakMinutes:
        m_values.longBreakMinutes = value;
        break;
    case SettingsField::SessionsBeforeLongBreak:
        m_values.sessionsBeforeLongBreak = value;
        break;
    case SettingsField::CountdownDays:
        m_values.countdownDays = value;
        break;
    case SettingsField::CountdownHours:
        m_values.countdownHours = value;
        break;
    case SettingsField::CountdownMinutes:
        m_values.countdownMinutes = value;
        break;
    case SettingsField::CountdownSeconds:
        m_values.countdownSeconds = value;
        break;
    case SettingsField::NotificationVolume:
        m_values.notificationVolume = value;
        break;
    default:
        return;
    }
    const quint32 bit = fieldBit(field);
    if (fieldEqualsSaved(field)) {
        m_dirty &= ~bit; // 用户又改回已保存值：这一格不再算脏
    } else {
        m_dirty |= bit;
    }
}

void SettingsForm::setBool(SettingsField field, bool value)
{
    if (!isBoolField(field)) {
        return;
    }
    switch (field) {
    case SettingsField::NotificationEnabled:
        m_values.notificationEnabled = value;
        break;
    case SettingsField::WhiteNoiseEnabled:
        m_values.whiteNoiseEnabled = value;
        break;
    case SettingsField::WidgetEnabled:
        m_values.widgetEnabled = value;
        break;
    case SettingsField::WidgetAutoShow:
        m_values.widgetAutoShow = value;
        break;
    case SettingsField::WidgetTopmost:
        m_values.widgetTopmost = value;
        break;
    case SettingsField::ThemeDark:
        m_values.themeDark = value;
        break;
    case SettingsField::AutostartEnabled:
        m_values.autostartEnabled = value;
        break;
    case SettingsField::AutoCheckUpdates:
        m_values.autoCheckUpdates = value;
        break;
    default:
        return;
    }
    const quint32 bit = fieldBit(field);
    if (fieldEqualsSaved(field)) {
        m_dirty &= ~bit;
    } else {
        m_dirty |= bit;
    }
}

void SettingsForm::setText(SettingsField field, const QString &value)
{
    if (!isTextField(field)) {
        return;
    }
    switch (field) {
    case SettingsField::NotificationPreset:
        m_values.notificationPreset = value;
        break;
    case SettingsField::WhiteNoiseStates:
        m_values.whiteNoiseStates = value;
        break;
    case SettingsField::DataStoragePath:
        m_values.dataStoragePath = value;
        break;
    default:
        return;
    }
    const quint32 bit = fieldBit(field);
    if (fieldEqualsSaved(field)) {
        m_dirty &= ~bit;
    } else {
        m_dirty |= bit;
    }
}

void SettingsForm::setCloseBehavior(CloseBehavior behavior)
{
    m_values.closeBehavior = behavior;
    const quint32 bit = fieldBit(SettingsField::CloseBehavior);
    if (fieldEqualsSaved(SettingsField::CloseBehavior)) {
        m_dirty &= ~bit;
    } else {
        m_dirty |= bit;
    }
}

void SettingsForm::setDraftInt(SettingsField field, int value)
{
    if (!isIntField(field)) {
        return;
    }
    // 先写值、再打「编辑中」：这一步刻意不碰脏标记，等 commitDraft()。
    setInt(field, value);
    m_dirty &= ~fieldBit(field); // setInt 顺手弄脏的那一下现在还不算已提交
    m_editing |= fieldBit(field);
}

void SettingsForm::setDraftText(SettingsField field, const QString &value)
{
    if (!isTextField(field)) {
        return;
    }
    setText(field, value);
    m_dirty &= ~fieldBit(field);
    m_editing |= fieldBit(field);
}

void SettingsForm::commitDraft(SettingsField field)
{
    const quint32 bit = fieldBit(field);
    if ((m_editing & bit) == 0) {
        return;
    }
    m_editing &= ~bit;
    if (!fieldEqualsSaved(field)) {
        m_dirty |= bit;
    }
}

void SettingsForm::revertField(SettingsField field)
{
    copyField(m_values, m_saved, field);
    const quint32 bit = fieldBit(field);
    m_editing &= ~bit;
    m_dirty &= ~bit;
}

bool SettingsForm::isDirty(SettingsField field) const
{
    return (m_dirty & fieldBit(field)) != 0;
}

bool SettingsForm::isEditing(SettingsField field) const
{
    return (m_editing & fieldBit(field)) != 0;
}

SettingsForm::CommitResult SettingsForm::commit(SettingsGroup group, const Writer &writer)
{
    const quint32 mask = dirtyMask(group);
    if (mask == 0) {
        return CommitResult::NoChanges;
    }
    if (!writer || !writer(m_values, mask)) {
        // 失败：显示值退回上次保存值，但**脏标记保留**——下一次提交/重试仍知道
        // 这一格没有成功落盘，`applyRevision` 也不会把它当成干净字段覆盖掉。
        for (int i = 0; i < static_cast<int>(SettingsField::Count); ++i) {
            const auto field = static_cast<SettingsField>(i);
            if ((mask & fieldBit(field)) != 0) {
                copyField(m_values, m_saved, field);
            }
        }
        return CommitResult::Failed;
    }
    for (int i = 0; i < static_cast<int>(SettingsField::Count); ++i) {
        const auto field = static_cast<SettingsField>(i);
        if ((mask & fieldBit(field)) != 0) {
            copyField(m_saved, m_values, field);
        }
    }
    m_dirty &= ~mask;
    return CommitResult::Saved;
}

bool SettingsForm::fieldEqualsSaved(SettingsField field) const
{
    switch (field) {
    case SettingsField::WorkMinutes:
        return m_values.workMinutes == m_saved.workMinutes;
    case SettingsField::BreakMinutes:
        return m_values.breakMinutes == m_saved.breakMinutes;
    case SettingsField::LongBreakMinutes:
        return m_values.longBreakMinutes == m_saved.longBreakMinutes;
    case SettingsField::SessionsBeforeLongBreak:
        return m_values.sessionsBeforeLongBreak == m_saved.sessionsBeforeLongBreak;
    case SettingsField::CountdownDays:
        return m_values.countdownDays == m_saved.countdownDays;
    case SettingsField::CountdownHours:
        return m_values.countdownHours == m_saved.countdownHours;
    case SettingsField::CountdownMinutes:
        return m_values.countdownMinutes == m_saved.countdownMinutes;
    case SettingsField::CountdownSeconds:
        return m_values.countdownSeconds == m_saved.countdownSeconds;
    case SettingsField::NotificationEnabled:
        return m_values.notificationEnabled == m_saved.notificationEnabled;
    case SettingsField::NotificationVolume:
        return m_values.notificationVolume == m_saved.notificationVolume;
    case SettingsField::NotificationPreset:
        return m_values.notificationPreset == m_saved.notificationPreset;
    case SettingsField::WhiteNoiseEnabled:
        return m_values.whiteNoiseEnabled == m_saved.whiteNoiseEnabled;
    case SettingsField::WhiteNoiseStates:
        return m_values.whiteNoiseStates == m_saved.whiteNoiseStates;
    case SettingsField::WidgetEnabled:
        return m_values.widgetEnabled == m_saved.widgetEnabled;
    case SettingsField::WidgetAutoShow:
        return m_values.widgetAutoShow == m_saved.widgetAutoShow;
    case SettingsField::WidgetTopmost:
        return m_values.widgetTopmost == m_saved.widgetTopmost;
    case SettingsField::ThemeDark:
        return m_values.themeDark == m_saved.themeDark;
    case SettingsField::CloseBehavior:
        return m_values.closeBehavior == m_saved.closeBehavior;
    case SettingsField::AutostartEnabled:
        return m_values.autostartEnabled == m_saved.autostartEnabled;
    case SettingsField::DataStoragePath:
        return m_values.dataStoragePath == m_saved.dataStoragePath;
    case SettingsField::AutoCheckUpdates:
        return m_values.autoCheckUpdates == m_saved.autoCheckUpdates;
    case SettingsField::Count:
        break;
    }
    return true;
}

void SettingsForm::copyField(SettingsFormValues &target, const SettingsFormValues &source,
                             SettingsField field) const
{
    switch (field) {
    case SettingsField::WorkMinutes:
        target.workMinutes = source.workMinutes;
        break;
    case SettingsField::BreakMinutes:
        target.breakMinutes = source.breakMinutes;
        break;
    case SettingsField::LongBreakMinutes:
        target.longBreakMinutes = source.longBreakMinutes;
        break;
    case SettingsField::SessionsBeforeLongBreak:
        target.sessionsBeforeLongBreak = source.sessionsBeforeLongBreak;
        break;
    case SettingsField::CountdownDays:
        target.countdownDays = source.countdownDays;
        break;
    case SettingsField::CountdownHours:
        target.countdownHours = source.countdownHours;
        break;
    case SettingsField::CountdownMinutes:
        target.countdownMinutes = source.countdownMinutes;
        break;
    case SettingsField::CountdownSeconds:
        target.countdownSeconds = source.countdownSeconds;
        break;
    case SettingsField::NotificationEnabled:
        target.notificationEnabled = source.notificationEnabled;
        break;
    case SettingsField::NotificationVolume:
        target.notificationVolume = source.notificationVolume;
        break;
    case SettingsField::NotificationPreset:
        target.notificationPreset = source.notificationPreset;
        break;
    case SettingsField::WhiteNoiseEnabled:
        target.whiteNoiseEnabled = source.whiteNoiseEnabled;
        break;
    case SettingsField::WhiteNoiseStates:
        target.whiteNoiseStates = source.whiteNoiseStates;
        break;
    case SettingsField::WidgetEnabled:
        target.widgetEnabled = source.widgetEnabled;
        break;
    case SettingsField::WidgetAutoShow:
        target.widgetAutoShow = source.widgetAutoShow;
        break;
    case SettingsField::WidgetTopmost:
        target.widgetTopmost = source.widgetTopmost;
        break;
    case SettingsField::ThemeDark:
        target.themeDark = source.themeDark;
        break;
    case SettingsField::CloseBehavior:
        target.closeBehavior = source.closeBehavior;
        break;
    case SettingsField::AutostartEnabled:
        target.autostartEnabled = source.autostartEnabled;
        break;
    case SettingsField::DataStoragePath:
        target.dataStoragePath = source.dataStoragePath;
        break;
    case SettingsField::AutoCheckUpdates:
        target.autoCheckUpdates = source.autoCheckUpdates;
        break;
    case SettingsField::Count:
        break;
    }
}

} // namespace jiwei
