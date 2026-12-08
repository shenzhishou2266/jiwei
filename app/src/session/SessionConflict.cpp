#include "session/SessionConflict.h"

namespace jiwei
{

QString sessionConflictMessage(TimerKind starting, bool otherActive, const QString &goalId,
                               const QString &otherGoalId, TimerKind other)
{
    if (!otherActive) {
        return QString();
    }
    // 全局目标（以及空 id）不参与互斥：它不属于任何一个具体目标
    if (goalId.isEmpty() || goalId == QStringLiteral("global-goal")) {
        return QString();
    }
    if (otherGoalId != goalId) {
        return QString(); // 两边计的不是同一个目标，各记各的
    }
    // 提示里说清"是谁在挡着我"，用户才知道该去停哪个
    const bool blockedByPomodoro = other == TimerKind::Pomodoro;
    Q_UNUSED(starting);
    return blockedByPomodoro
               ? QStringLiteral("番茄钟正在为同一目标计时，请先停止番茄钟后再开始计时器。")
               : QStringLiteral("计时器正在为同一目标计时，请先停止计时器后再开始番茄钟。");
}

} // namespace jiwei
