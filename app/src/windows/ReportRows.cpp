#include "windows/ReportRows.h"

#include "durationtext.h" // secondsToHours / formatHoursWithUnit：与报表窗原来同一处换算

#include <algorithm>

namespace jiwei
{

void ReportRow::prepare()
{
    lowerTitle = title.toLower();
    values[0] = QString::number(pomodoroCount);
    values[1] = formatHoursWithUnit(secondsToHours(pomodoroFocusSeconds));
    values[2] = QString::number(fragmentCount);
    values[3] = formatHoursWithUnit(secondsToHours(stopwatchSeconds + countdownSeconds));
    values[4] = formatHoursWithUnit(secondsToHours(totalSeconds));
}

qint64 ReportRow::sortKey(int sortIndex) const
{
    switch (sortIndex) {
    case 0: return pomodoroCount;
    case 1: return pomodoroFocusSeconds;
    case 2: return fragmentCount;
    case 3: return stopwatchSeconds + countdownSeconds;
    case 4: return totalSeconds;
    default: return focusSessions;
    }
}

namespace report_rows
{

QVector<int> visibleOrder(const QVector<ReportRow> &rows, const QString &searchLower,
                          int sortIndex)
{
    QVector<int> order;
    order.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        if (searchLower.isEmpty() || rows.at(i).lowerTitle.contains(searchLower)) {
            order.append(i);
        }
    }

    // 只排下标：`std::stable_sort` + 严格大于，与原来对整行 `stable_sort` 的
    // 「同键保持取回顺序」逐条一致；不再复制 QString，也不产生临时整行容器。
    std::stable_sort(order.begin(), order.end(), [&rows, sortIndex](int a, int b) {
        return rows.at(a).sortKey(sortIndex) > rows.at(b).sortKey(sortIndex);
    });
    return order;
}

} // namespace report_rows
} // namespace jiwei
