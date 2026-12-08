// 「与昨天相比」的文案与配色口径。
//
// 这一处此前在 StatsPage::loadData() 里写了四遍（今日番茄/专注时长/今日碎片/碎片时长）：
// 每份都是同样的六行——算差值、判正负、拼文案、再单独 setStyleSheet 换色，四份共 12 处
// 内联的 "color: %1;"。四份里任意一份的文案或配色漂移都不会有人发现。
//
// 现在它是一个纯函数：两个数进去、{文案, 颜色角色} 出来。颜色以 **ThemeColor 角色** 表达
// 而不是 QColor——与统计页既有的取色习惯一致，也让这里不依赖主题系统的实现细节。
//
// 「比昨天多 N 个」这类文案是**面向用户的字符串**，留在视图侧（不是核心的呈现口径）；
// 核心负责的是时长分解那类与数据模型绑定的口径，见 ADR-0003。
#pragma once

#include <QString>

#include "theme/Theme.h"

namespace jiwei
{

/// 差值文案的口径。四张卡片分两族：计数的说"个"，时长的说"h"（保留一位小数）。
enum class StatsDeltaKind
{
    Count, // 比昨天多 N 个 / 比昨天少 N 个
    Hours, // 较昨天 +N.Nh / 较昨天 -N.Nh
};

/// 与昨天相比的结果：给副标题用的文案 + 字色角色。
/// 差值本身按族分开存：计数族用 `count`，时长族用 `hours`——不要用一个字段兼两种语义。
struct StatsDelta
{
    int count = 0;                                 // Count 族：today - yesterday（个）
    double hours = 0.0;                            // Hours 族：today - yesterday（小时）
    QString text;                                  // 副标题文案
    ThemeColor role = ThemeColor::ChangePositive;  // 文案字色
};

/// 差值本身的排版（不含"比昨天多/少"这类外壳）。
QString formatDelta(StatsDeltaKind kind, int delta);
QString formatDeltaHours(double delta);

/// 文案外壳：正 → "比昨天多 N 个"/"较昨天 +N.Nh"，负 → 少 / -，零 → "与昨天持平"。
/// 零值时**不调用** formatter（"持平"文案四张卡片一致，也没有正负号要拼）。
/// 注意：整数重载的 Hours 族入参是**秒**（内部换算成小时），浮点重载的是**小时**——
/// 两条入口对同一个 kind 给出同一份文案。
StatsDelta statsDelta(int today, int yesterday, StatsDeltaKind kind);
/// 浮点版（时长卡片比的是小时数，不是秒）。
StatsDelta statsDelta(double today, double yesterday, StatsDeltaKind kind);

} // namespace jiwei
