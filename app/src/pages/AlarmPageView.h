// 闹钟页的**派生显示值**（ADR-0137）：只回答“页面该显示什么”，不建控件、不读文件、
// 不 include Theme.h，也不碰对话框。
//
// 一个纯函数 + 一个结果值：`computeAlarmPageView(input)`。规则全在 implementation 里，
// 页面只把 Tabs / Content / Rows / Ring 绑到控件。颜色只说语义 tone，由 widget 映射到
// ThemeColor；100 ms 的响铃进度不在这里，仍由 `ringProgressPermille(ring, now)` 单独算。
#pragma once

#include <QString>
#include <QVector>

#include "alarms/AlarmRing.h"
#include "data/Alarms.h"

namespace jiwei
{

/// 行文本的语义色：widget 负责映射到主题色。
enum class AlarmTone
{
    Normal,
    Muted,
    Error,
};

struct AlarmPageViewInput
{
    AlarmsSnapshot snapshot;
    /// 用户点过「知道了」的那条读文件错误（空 = 没关过任何一条）。
    QString dismissedError;
    AlarmRing ring;
};

struct AlarmTabView
{
    QString pageId;
    QString text;
    bool checked = false;

    bool operator==(const AlarmTabView &other) const
    {
        return pageId == other.pageId && text == other.text && checked == other.checked;
    }
    bool operator!=(const AlarmTabView &other) const { return !(*this == other); }
};

struct AlarmRowView
{
    QString alarmId;
    QString timeText;
    QString labelText;
    QString subText;
    AlarmTone timeTone = AlarmTone::Normal;
    AlarmTone labelTone = AlarmTone::Normal;
    AlarmTone subTone = AlarmTone::Muted;
    bool switchChecked = true;
    bool switchEnabled = true;
    QString switchTooltip;

    bool operator==(const AlarmRowView &other) const
    {
        return alarmId == other.alarmId && timeText == other.timeText
               && labelText == other.labelText && subText == other.subText
               && timeTone == other.timeTone && labelTone == other.labelTone
               && subTone == other.subTone && switchChecked == other.switchChecked
               && switchEnabled == other.switchEnabled
               && switchTooltip == other.switchTooltip;
    }
    bool operator!=(const AlarmRowView &other) const { return !(*this == other); }
};

struct AlarmRingView
{
    bool visible = false;
    QString title;
    QVector<QString> items;
    bool soundOffVisible = false;
};

/// 页面上所有可派生的显示值。`Content::currentPageId` 是页面唯一该信的“当前页”；
/// 对话框要的页名 / 条数 / canDelete 由页面拿它从 snapshot 取，不进这个值。
struct AlarmPageView
{
    struct Tabs
    {
        QVector<AlarmTabView> items;
        bool addPageEnabled = true;
        QString addPageTooltip;
        bool pageSwitchChecked = true;
        bool pageSwitchEnabled = false;

        bool operator==(const Tabs &other) const
        {
            return items == other.items && addPageEnabled == other.addPageEnabled
                   && addPageTooltip == other.addPageTooltip
                   && pageSwitchChecked == other.pageSwitchChecked
                   && pageSwitchEnabled == other.pageSwitchEnabled;
        }
        bool operator!=(const Tabs &other) const { return !(*this == other); }
    };

    struct Content
    {
        QString currentPageId;
        bool empty = true;
        QString emptySubtitle;
        bool offHintVisible = false;
        QString offHintText;
        bool bannerVisible = false;
        QString bannerText;
        bool addAlarmEnabled = true;
        QString addAlarmTooltip;
    };

    Tabs tabs;
    Content content;
    QVector<AlarmRowView> rows;
    AlarmRingView ring;
};

inline AlarmPageView computeAlarmPageView(const AlarmPageViewInput &input)
{
    AlarmPageView view;
    const AlarmsSnapshot &snapshot = input.snapshot;

    // 选中页是唯一事实；它指向的页不在了（坏文件 / 手改）才回落到第一页。
    const AlarmPage *page = snapshot.page(snapshot.selectedPageId);
    if (page == nullptr && !snapshot.pages.isEmpty()) {
        page = &snapshot.pages.first();
    }
    view.content.currentPageId = page != nullptr ? page->id : QString();

    // ---- 页签行 + 页总开关 ----
    view.tabs.items.reserve(snapshot.pages.size());
    for (const AlarmPage &candidate : snapshot.pages) {
        AlarmTabView tab;
        tab.pageId = candidate.id;
        tab.text = candidate.enabled ? candidate.name : candidate.name + QStringLiteral(" ·");
        tab.checked = page != nullptr && candidate.id == page->id;
        view.tabs.items.append(tab);
    }
    const bool pageLimitReached = snapshot.pages.size() >= kMaxAlarmPages;
    view.tabs.addPageEnabled = !pageLimitReached;
    view.tabs.addPageTooltip = pageLimitReached ? QStringLiteral("最多 8 个闹钟页")
                                                : QStringLiteral("新增闹钟页");
    view.tabs.pageSwitchChecked = page == nullptr || page->enabled;
    view.tabs.pageSwitchEnabled = page != nullptr;

    // ---- 坏文件横幅（不阻塞页面）----
    view.content.bannerVisible = !snapshot.loadError.isEmpty()
                                 && snapshot.loadError != input.dismissedError;
    if (view.content.bannerVisible) {
        view.content.bannerText =
            QStringLiteral("alarms.json 读不出来，已用一份空白「日常」；原文件未动，"
                           "第一次保存前会备份为 alarms.json.bak。\n%1")
                .arg(snapshot.loadError);
    }

    // ---- 空页 / 页总开关关闭的说明 / 添加闹钟上限 ----
    const bool empty = page == nullptr || page->alarms.isEmpty();
    view.content.empty = empty;
    if (empty) {
        view.content.emptySubtitle = snapshot.allPagesEmpty()
                                         ? QStringLiteral("所有页都还空着，先从这一页开始。")
                                         : QStringLiteral("每天按固定时刻提醒你。");
    }
    if (page != nullptr && !page->enabled) {
        view.content.offHintVisible = true;
        view.content.offHintText =
            QStringLiteral("本页已关闭，页内 %1 条闹钟不会响").arg(page->alarms.size());
    }

    const bool alarmLimitReached =
        page != nullptr && page->alarms.size() >= kMaxAlarmsPerPage;
    view.content.addAlarmEnabled = !alarmLimitReached;
    view.content.addAlarmTooltip =
        alarmLimitReached ? QStringLiteral("每页最多 20 条") : QStringLiteral("添加闹钟");

    // ---- 列表行（顺序照抄 snapshot；核心已经按 HH:mm / 文本 / id 排过）----
    if (page != nullptr) {
        const bool pageOff = !page->enabled;
        view.rows.reserve(page->alarms.size());
        for (const Alarm &alarm : page->alarms) {
            AlarmRowView row;
            row.alarmId = alarm.id;
            row.timeText = alarm.time.isEmpty() ? QStringLiteral("--:--") : alarm.time;
            row.labelText = alarmDisplayLabel(alarm);
            row.subText = alarm.timeValid ? alarm.sound : QStringLiteral("时间无效");
            row.timeTone = !alarm.timeValid
                               ? AlarmTone::Error
                               : (pageOff ? AlarmTone::Muted : AlarmTone::Normal);
            row.labelTone = pageOff ? AlarmTone::Muted : AlarmTone::Normal;
            row.subTone = alarm.timeValid ? AlarmTone::Muted : AlarmTone::Error;
            row.switchChecked = alarm.enabled;
            row.switchEnabled = alarm.timeValid;
            row.switchTooltip =
                alarm.timeValid ? QStringLiteral("单条启用") : QStringLiteral("先修正时间");
            view.rows.append(row);
        }
    }

    // ---- 响铃卡（只静态内容；进度由 ringProgressPermille 单独算）----
    if (input.ring.isRinging()) {
        view.ring.visible = true;
        view.ring.title = QStringLiteral("%1 · %2 个闹钟")
                              .arg(input.ring.pageName)
                              .arg(input.ring.items.size());
        view.ring.items.reserve(input.ring.items.size());
        for (const AlarmRingItem &item : input.ring.items) {
            const QString label = item.label.trimmed().isEmpty()
                                      ? QStringLiteral("未命名闹钟")
                                      : item.label;
            view.ring.items.append(QStringLiteral("%1 · %2")
                                       .arg(item.dueTime.toString(QStringLiteral("HH:mm")),
                                            label));
        }
        view.ring.soundOffVisible = !input.ring.soundEnabled;
    }

    return view;
}

} // namespace jiwei
