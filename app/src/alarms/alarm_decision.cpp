#include "alarms/alarm_decision.h"

#include <QTimeZone>

#include <algorithm>

namespace jiwei
{

namespace
{
QString dateText(const QDate &date)
{
    return date.toString(QStringLiteral("yyyy-MM-dd"));
}

QString timeText(const QTime &time)
{
    return time.toString(QStringLiteral("HH:mm"));
}

/// LastFired 比的是「应响日 + 应响时分」，不是实际响的墙钟时刻。
bool alreadyFired(const FiredMark &mark, const QDate &dueDate, const QTime &dueTime)
{
    return !mark.isEmpty() && mark.date == dateText(dueDate) && mark.time == timeText(dueTime);
}
} // namespace

QString alarmOccurrenceKey(const AlarmOccurrence &occurrence)
{
    return occurrence.alarmId + QLatin1Char('|') + dateText(occurrence.dueDate)
           + QLatin1Char('|') + timeText(occurrence.dueTime);
}

QVector<AlarmOccurrence> dueAlarms(const QDateTime &nowLocal, const AlarmsSnapshot &snapshot,
                                   const QHash<QString, FiredMark> &lastFired,
                                   const QDateTime &catchUpFrom, int graceSeconds)
{
    QVector<AlarmOccurrence> result;
    const AlarmPage *page = snapshot.selectedPage();
    if (page == nullptr || !page->enabled) {
        return result;
    }

    const QDate today = nowLocal.date();
    for (const Alarm &alarm : page->alarms) {
        if (!alarm.enabled || !alarm.timeValid) {
            continue;
        }
        const QTime dueTime = QTime::fromString(alarm.time, QStringLiteral("HH:mm"));
        if (!dueTime.isValid()) {
            continue;
        }

        const FiredMark mark = lastFired.value(alarm.id);
        // 今天与昨天：跨日补响要看昨天同一 HH:mm（00:00:30 补 23:59）。
        for (const int dayOffset : {-1, 0}) {
            const QDate dueDate = today.addDays(dayOffset);
            const QDateTime dueMoment(dueDate, dueTime, nowLocal.timeZone());
            if (!dueMoment.isValid()) {
                continue;
            }
            const qint64 elapsedSeconds = dueMoment.secsTo(nowLocal);
            if (elapsedSeconds < 0 || elapsedSeconds > graceSeconds) {
                continue;
            }
            if (catchUpFrom.isValid() && dueMoment < catchUpFrom) {
                continue;
            }
            if (alreadyFired(mark, dueDate, dueTime)) {
                continue;
            }
            result.append(AlarmOccurrence{alarm.id, dueDate, dueTime});
        }
    }

    // 稳定输出：应响日、应响时分、闹钟 id（同分钟多条是一组，顺序可预期）。
    std::sort(result.begin(), result.end(),
              [](const AlarmOccurrence &left, const AlarmOccurrence &right) {
                  if (left.dueDate != right.dueDate) {
                      return left.dueDate < right.dueDate;
                  }
                  if (left.dueTime != right.dueTime) {
                      return left.dueTime < right.dueTime;
                  }
                  return left.alarmId < right.alarmId;
              });
    return result;
}

} // namespace jiwei
