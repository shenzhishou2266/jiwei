// 响铃的**纯值**：一轮 10 秒响铃的状态、卡片上的一条、进度条口径与排序。
//
// 这里不碰 QObject / QTimer / 音频 / UI：`AlarmRingController` 生产它，闹钟页与
// `AlarmPageView` 只读它。值头独立于 controller，是为了让页面的纯派生 module 不必
// include 一个 QObject 头（ADR-0137）。
#pragma once

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QTime>
#include <QVector>
#include <QtGlobal>

namespace jiwei
{

/// 卡片 / 状态里的一条：哪条闹钟、哪一天哪个应响时分、当时的文本。
struct AlarmRingItem
{
    QString alarmId;
    QString label;
    QDate dueDate;
    QTime dueTime;
};

/// 一轮 10 秒响铃的完整状态。`pageId` 为空 = Idle。
struct AlarmRing
{
    QString pageId;
    QString pageName;
    QVector<AlarmRingItem> items;
    QDateTime startedAt;
    QDateTime deadline;
    QString soundName;
    bool soundEnabled = false;

    bool isRinging() const { return !pageId.isEmpty() && !items.isEmpty(); }
};

/// 卡片排序：应响日、应响时分、文本、id（输出稳定）。
inline bool alarmRingItemLess(const AlarmRingItem &left, const AlarmRingItem &right)
{
    if (left.dueDate != right.dueDate) {
        return left.dueDate < right.dueDate;
    }
    if (left.dueTime != right.dueTime) {
        return left.dueTime < right.dueTime;
    }
    if (left.label != right.label) {
        return left.label < right.label;
    }
    return left.alarmId < right.alarmId;
}

/// 进度条的千分比：`startedAt → deadline` 是满格到零，夹在 0..1000。
/// 页面用**控制器同一个时钟**取 `now`（见 `AlarmPageWidget::setClock`），
/// 这样探针注入的假时钟不会让进度条与 10 秒状态各走一套时间。
inline int ringProgressPermille(const AlarmRing &ring, const QDateTime &now)
{
    const qint64 total = ring.startedAt.msecsTo(ring.deadline);
    if (total <= 0) {
        return 0;
    }
    const qint64 remaining = now.msecsTo(ring.deadline);
    return int(qBound<qint64>(0, remaining, total) * 1000 / total);
}

} // namespace jiwei

Q_DECLARE_METATYPE(jiwei::AlarmRing)
