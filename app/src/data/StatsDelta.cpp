#include "data/StatsDelta.h"

#include "durationtext.h"

namespace jiwei
{
namespace
{
/// 零差值（"与昨天持平"）永远用正向色——四张卡片一致，是原有的行为。
constexpr ThemeColor kFlatRole = ThemeColor::ChangePositive;
constexpr ThemeColor kUpRole = ThemeColor::ChangePositive;
constexpr ThemeColor kDownRole = ThemeColor::StatusRed;
} // namespace

QString formatDelta(StatsDeltaKind kind, int delta)
{
    switch (kind) {
    case StatsDeltaKind::Count:
        return QString::number(delta);
    case StatsDeltaKind::Hours:
        return formatDeltaHours(delta);
    }
    return QString::number(delta);
}

QString formatDeltaHours(double delta)
{
    // 两位都保留一位小数：负号由调用方拼，这里拿绝对值。
    return QString::number(qAbs(delta), 'f', 1);
}

StatsDelta statsDelta(int today, int yesterday, StatsDeltaKind kind)
{
    if (kind == StatsDeltaKind::Hours) {
        // 整数入口的 Hours 族同样是**小时**（把秒换算掉），与浮点重载同一口径。
        // 否则同一个 StatsDeltaKind::Hours 会因入参类型不同而给出两种文案。
        // 换算走 `secondsToHours`（与页面的小时文案同一处），别再写 `/ 3600.0`。
        return statsDelta(secondsToHours(today), secondsToHours(yesterday), kind);
    }
    const int delta = today - yesterday;
    StatsDelta result;
    result.count = delta;
    result.hours = delta;
    if (delta > 0) {
        result.text = QStringLiteral("比昨天多 %1 个").arg(formatDelta(kind, delta));
        result.role = kUpRole;
    } else if (delta < 0) {
        result.text = QStringLiteral("比昨天少 %1 个").arg(formatDelta(kind, -delta));
        result.role = kDownRole;
    } else {
        result.text = QStringLiteral("与昨天持平");
        result.role = kFlatRole;
    }
    return result;
}

StatsDelta statsDelta(double today, double yesterday, StatsDeltaKind kind)
{
    const double delta = today - yesterday;
    StatsDelta result;
    result.hours = delta;
    if (delta > 0.0) {
        result.text = QStringLiteral("较昨天 +%1h").arg(formatDeltaHours(delta));
        result.role = kUpRole;
    } else if (delta < 0.0) {
        result.text = QStringLiteral("较昨天 -%1h").arg(formatDeltaHours(delta));
        result.role = kDownRole;
    } else {
        result.text = QStringLiteral("与昨天持平");
        result.role = kFlatRole;
    }
    return result;
}

} // namespace jiwei
