// 报表目标行：显示文案、搜索键与排序键在**取回数据时算一次**，搜索/换排序只读缓存。
//
// 背景（候选 15）：`ReportWindow::rebuildGoalList()` 原来每按一次键（去抖后）都会
//   1. 把 `GoalRow` 整行复制进一个临时 `QList`（每行一份 QString 引用计数进出）；
//   2. 对每一行重算 `title.toLower()`，再造一次五个显示文案（`QString::number` +
//      `formatHoursWithUnit`）；
//   3. 对复制出来的整行做 `stable_sort`。
// 这些量只跟「取回的报表快照」有关，跟搜索词、排序序号无关；搜索/换排序只需要
// 「哪些下标可见、按什么顺序」。本模块把那两件事分开：
//   - `ReportRow::prepare()`：取数时算一次小写标题与五格文案；
//   - `report_rows::visibleOrder()`：只产出下标，排序只排 int，stable 语义不变。
//
// 口径保持不变：文案仍是 `pomodoroCount / 专注小时 / 碎片数 / 碎片小时 / 总小时`，
// 排序仍是六档降序（同值时保持取回顺序）。
#pragma once

#include <QString>
#include <QVector>

namespace jiwei
{

struct ReportRow
{
    QString title;
    /// 只给搜索用；大小写按 Qt 的 `QString::toLower()`，与原来的逐行 `toLower()` 同一口径。
    QString lowerTitle;
    /// 卡片上那五格文案（取数时算一次；搜索/排序不再重算）。
    QString values[5];

    int focusSessions = 0;
    int totalSeconds = 0;
    int pomodoroFocusSeconds = 0;
    int pomodoroCount = 0;
    int stopwatchSeconds = 0;
    int countdownSeconds = 0;
    int fragmentCount = 0;
    bool isCompleted = false;
    bool isFailed = false;
    bool isPending = false;
    bool isRecurring = false;
    int recurringCompletions = 0;

    /// 取数时调用一次：填 `lowerTitle` 与五格显示文案。重复调用是幂等的。
    void prepare();

    /// 排序键（排序目标，均为降序）。未知下标走默认档（专注会话数）。
    qint64 sortKey(int sortIndex) const;
};

namespace report_rows
{

/// 按搜索词过滤、按排序键稳定降序，返回 `rows` 的下标。`searchLower` 必须已经小写。
QVector<int> visibleOrder(const QVector<ReportRow> &rows, const QString &searchLower,
                          int sortIndex);

} // namespace report_rows
} // namespace jiwei
