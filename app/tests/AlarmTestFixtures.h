// 闹钟测试共用的值夹具（AlarmDecisionTest / AlarmSchedulerTest / AlarmRingTest）。
//
// 只放“造值”的三件事：假时刻、一条闹钟、一份单页快照。判据仍各在各的测试里；
// 这里不藏断言、不碰 QTimer / 文件 / UI。
#pragma once

#include "data/Alarms.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QTimeZone>
#include <QVector>

namespace jiwei::alarmtest
{

/// 2026-11-DD HH:mm:ss（UTC；测试从不读真实墙钟）。
inline QDateTime at(int day, int hour, int minute, int second = 0)
{
    return QDateTime(QDate(2026, 11, day), QTime(hour, minute, second), QTimeZone::UTC);
}

inline QDateTime at(const QDate &date, int hour, int minute, int second = 0)
{
    return QDateTime(date, QTime(hour, minute, second), QTimeZone::UTC);
}

inline Alarm alarm(const QString &id, const QString &time,
                   const QString &label = QString(),
                   const QString &sound = QStringLiteral("音效一"), bool enabled = true,
                   bool timeValid = true)
{
    Alarm value;
    value.id = id;
    value.pageId = QStringLiteral("page-1");
    value.time = time;
    value.timeValid = timeValid;
    value.label = label;
    value.sound = sound;
    value.enabled = enabled;
    return value;
}

/// 带启用 / 合法时间开关的简写：`alarmSwitched(id, time, enabled, timeValid)`。
inline Alarm alarmSwitched(const QString &id, const QString &time, bool enabled,
                           bool timeValid = true)
{
    return alarm(id, time, QString(), QStringLiteral("音效一"), enabled, timeValid);
}

inline AlarmPage page(const QString &id, const QString &name, const QVector<Alarm> &alarms,
                      bool enabled = true)
{
    AlarmPage value;
    value.id = id;
    value.name = name;
    value.enabled = enabled;
    value.alarms = alarms;
    return value;
}

inline AlarmsSnapshot snapshotOf(const QVector<Alarm> &alarms, bool pageEnabled = true,
                                 const QString &selectedPageId = QStringLiteral("page-1"),
                                 const QVector<AlarmPage> &extraPages = {})
{
    AlarmsSnapshot snapshot;
    snapshot.selectedPageId = selectedPageId;
    snapshot.pages.append(page(QStringLiteral("page-1"), QStringLiteral("日常"), alarms,
                               pageEnabled));
    for (const AlarmPage &extra : extraPages) {
        snapshot.pages.append(extra);
    }
    return snapshot;
}

inline AlarmOccurrence occurrence(const QString &alarmId, int day, int hour, int minute)
{
    AlarmOccurrence value;
    value.alarmId = alarmId;
    value.dueDate = QDate(2026, 11, day);
    value.dueTime = QTime(hour, minute);
    return value;
}

inline QVector<QString> ids(const QVector<AlarmOccurrence> &occurrences)
{
    QVector<QString> result;
    result.reserve(occurrences.size());
    for (const AlarmOccurrence &occurrence : occurrences) {
        result.append(occurrence.alarmId);
    }
    return result;
}

} // namespace jiwei::alarmtest
