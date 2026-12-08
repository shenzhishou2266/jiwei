#include "durationtext.h"

namespace jiwei
{

QString formatHours(double hours)
{
    if (hours == 0.0) {
        return QStringLiteral("0");
    }
    return QString::number(hours, 'f', 1);
}

QString formatHoursWithUnit(double hours)
{
    return formatHours(hours) + QStringLiteral(" h");
}

QString formatMediaTime(qint64 milliseconds)
{
    if (milliseconds < 0) {
        return QStringLiteral("--:--");
    }
    const qint64 totalSeconds = milliseconds / 1000;
    const qint64 hours = totalSeconds / 3600;
    const qint64 minutes = (totalSeconds / 60) % 60;
    const qint64 seconds = totalSeconds % 60;
    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours)
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2").arg(minutes).arg(seconds, 2, 10, QLatin1Char('0'));
}

} // namespace jiwei
