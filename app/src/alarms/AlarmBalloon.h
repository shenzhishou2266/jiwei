// 托盘气泡的静态文案（ADR-0154）：只由 `AlarmRing` 值派生，不碰 QObject / Win32。
//
// 标题 / 正文的口径与响铃卡同源：第一条的应响时分 + 文本；多条时正文列前三条，
// 其余收成「等 N 条」。文案在这里截到 Win32 的 `szInfoTitle` / `szInfo` 上限之前，
// 调 `Shell_NotifyIconW` 的那一层只负责原样拷贝。
#pragma once

#include <QString>

#include "alarms/AlarmRing.h"

namespace jiwei
{

struct AlarmBalloonText
{
    QString title;
    QString body;
};

/// 一轮响铃的托盘气泡文案：标题是提醒文本（系统气泡会把它加粗、略大），
/// 正文只放应响时间；多条时标题补「等 N 条」，正文列去重后的时间。
AlarmBalloonText alarmBalloonText(const AlarmRing &ring);

} // namespace jiwei
