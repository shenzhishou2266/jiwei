// 时长展示文案：核心给"秒级复合时长"，这里给"小时数字 + 单位"，两处口径都只此一份。
//
// 一半在 Rust 核心（`jiwei-core::format`，含测试）：三种口径的分解与拼接，经 FFI 取回；
// 视图只负责前缀/配色等纯渲染。以前 GoalCard（短）与 GoalDetailWindow（长）各写一份分解逻辑，
// 现统一从核心取文案。
//
// 另一半是本文件（小时口径）：`formatHours` 曾在 `StatsPage.cpp` 与 `ReportWindow.cpp` 里
// **逐字重复两份**（16 个调用点），`"%1 h"` 的拼法又散在两处。零值显示 `"0"` 而不是 `"0.0"`
// 是既定口径（ADR-0014），这种"看起来能顺手改"的地方正需要单一出处 + 测试钉住。
#pragma once

#include <QString>

#include "core/Guard.h"
#include "jiwei_ffi.h"

namespace jiwei
{

/// 卡片短文案（短时长文案；调用方自行拼接 "⏱ " 前缀）。
/// 零时长返回**空串**（不是 "0s"）——调用方据此隐藏徽标。
inline QString formatDurationShort(int totalSeconds)
{
    return FfiString(jiwei_format_duration_short(totalSeconds)).value();
}

/// 详情窗长文案（目标详情窗时长文案；全零为 "0s"）。
inline QString formatDurationLong(int totalSeconds)
{
    return FfiString(jiwei_format_duration_long(totalSeconds)).value();
}

/// 小时数文案：**恰好** 0 显示 `"0"`，否则保留一位小数。
///
/// `"0"` 而不是 `"0.0"` 是有意的：统计页/报表的"0 小时"位置很密（月报、目标行），
/// 多一个小数点会明显变吵。**别顺手改成 `QString::number(hours, 'f', 1)`**——那会把
/// 所有零位置变成 `"0.0"`，而这条断言（`DurationTextTest`）就是为了拦住这种改动。
///
/// 注意"恰好 0"用的是 `== 0.0`：这不是精度判断，是"这一个数就是 0"的等值判断。
/// 调用方拿到的都是 `秒 / 3600.0` 这类换算结果，真正的零只会来自 `0 / 3600.0`。
QString formatHours(double hours);

/// `formatHours` + 单位：`"12.5 h"` / `"0 h"`（报表窗总览与目标行用的就是这一档）。
QString formatHoursWithUnit(double hours);

/// 秒换算成小时（各页面此前到处写 `x / 3600.0`；写在一处，免得哪天出现 `/ 3600`）。
inline double secondsToHours(int seconds)
{
    return double(seconds) / 3600.0;
}

/// 播放时间文案（`"0:06"` / `"1:05"` / `"1:02:03"`）：视频缩略图角上的时长徽标与播放窗的
/// "当前位置 / 总长"都用它。
///
/// 与上面两档的差别是**单位与进制**：这里是媒体播放器的 mm:ss（超过一小时才带小时），
/// 不是"12.5 h"那种口径——两件事都在本文件里，是因为"时长文案只此一份"这条约束
/// （ADR-0014）比"一档一个函数"更要紧；分散到两个模块才是真的会漂移。
///
/// `ms < 0` = **时长未知**（解码器还没报出来、或者这个文件根本不是视频），返回 `"--:--"`
/// 而不是 `"0:00"`：后者会被读成"这个视频长度为 0"，而它其实只是还没量出来。
QString formatMediaTime(qint64 milliseconds);

} // namespace jiwei
