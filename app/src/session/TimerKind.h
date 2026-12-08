// 计时器种类：番茄钟 / 计时器（秒表-倒计时）。
#pragma once

#include <QMetaType>

namespace jiwei
{

enum class TimerKind
{
    Pomodoro,
    Timer
};

} // namespace jiwei

Q_DECLARE_METATYPE(jiwei::TimerKind)
