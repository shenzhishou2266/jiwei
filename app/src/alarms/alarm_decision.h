// 闹钟到点判定：调度器与探针共用的唯一真相（纯函数、不碰 QTimer / UI / 文件）。
//
// 输入是 `now`、一次快照、每条闹钟的 LastFired 与 `catchUpFrom`；输出是这一拍该响的
// 一组候选。边界口径见决策票 03：`[due, due + grace]`、跨日回看昨天同一 HH:mm、
// `due < catchUpFrom` 直接跳过（切页 / 事后变化不追溯）。排序只为了输出稳定：
// 应响日、应响时分、闹钟 id。
#pragma once

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QString>
#include <QTime>
#include <QVector>

#include "data/Alarms.h"

namespace jiwei
{

/// 一条候选：应响的是哪条闹钟、哪一天的哪个时分（不是实际响的墙钟时刻）。
struct AlarmOccurrence
{
    QString alarmId;
    QDate dueDate;
    QTime dueTime;

    bool operator==(const AlarmOccurrence &other) const
    {
        return alarmId == other.alarmId && dueDate == other.dueDate && dueTime == other.dueTime;
    }
};

/// 稳定键：`alarmId|yyyy-MM-dd|HH:mm`，用于 pending / 已解决集合。
QString alarmOccurrenceKey(const AlarmOccurrence &occurrence);

/// 这一拍该响哪一组。
///
/// 只考虑「选中页 + 页总开关开 + 单条 Enabled + TimeValid」的闹钟：
///   * 今天的 due 在 `[due, due + graceSeconds]` 内，且 LastFired 不是这一天的这个时分；
///   * 昨天同一 HH:mm 也在同一宽限内（00:00:30 补 23:59）；
///   * `due < catchUpFrom` 的候选跳过（切页 / 事后变化不追溯）。
QVector<AlarmOccurrence> dueAlarms(const QDateTime &nowLocal, const AlarmsSnapshot &snapshot,
                                   const QHash<QString, FiredMark> &lastFired,
                                   const QDateTime &catchUpFrom, int graceSeconds = 120);

} // namespace jiwei
