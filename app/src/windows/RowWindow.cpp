#include "windows/RowWindow.h"

#include <algorithm>

namespace jiwei
{
namespace row_window
{

namespace
{
/// 第 `index` 行的顶（列顶 = 0）：前 `index` 行的高度 + 它们之间的行距。
int rowTop(const QList<int> &heights, int gap, int index)
{
    int top = 0;
    for (int i = 0; i < index; ++i) {
        top += heights.at(i) + gap;
    }
    return top;
}

/// 整列的总高（所有行高 + 行与行之间的行距）。
int fullHeight(const QList<int> &heights, int gap)
{
    int total = 0;
    for (int i = 0; i < heights.size(); ++i) {
        if (i > 0) {
            total += gap;
        }
        total += heights.at(i);
    }
    return total;
}
} // namespace

Window compute(const QList<int> &heights, int gap, int offset, int viewport, int margin)
{
    Window window;
    const int count = heights.size();
    if (count <= 0) {
        return window;
    }
    gap = qMax(0, gap);
    viewport = qMax(0, viewport);
    margin = qMax(0, margin);

    const int total = fullHeight(heights, gap);
    // 视口覆盖的区间（上下各放 `margin` 的余量）。一行占 [top, top + height]。
    const int lookFrom = offset - margin;
    const int lookTo = offset + viewport + margin;

    // 一遍走完：拿到"第一行与视口相交的"与"最后一行顶还没超过视口下沿的"。
    int top = 0;
    int first = count; // 还没有
    int firstTop = 0;
    int last = -1;
    for (int i = 0; i < count; ++i) {
        const int bottom = top + qMax(0, heights.at(i));
        if (first == count && bottom > lookFrom) {
            first = i;
            firstTop = top;
        }
        if (top <= lookTo) {
            last = i;
        }
        top = bottom + gap;
    }

    // 整列都在视口**下方**（还没滚到列表）：一行都不建，全部交给下档占住。
    if (last < 0) {
        window.bottomSpacer = total;
        return window;
    }
    // 整列都在视口**上方**：对称。
    if (first >= count) {
        window.topSpacer = total;
        return window;
    }

    window.first = first;
    window.last = last;
    // 一个都不建的第三种情形：视口正好落在两行之间的**行距**里。**至少留一行**——
    // 两个空档相邻时 Qt 会在它们之间加一个行距（实测总高因此多 4px），而且"滚到哪儿都有
    // 东西可看"本来就更合理。
    if (window.last < window.first) {
        if (offset <= 0) {
            window.first = 0;
            window.last = 0;
        } else if (offset >= total) {
            window.first = count - 1;
            window.last = count - 1;
        } else {
            window.first = qBound(0, last, count - 1); // `last` = 视口上沿之上那一行
            window.last = window.first;
        }
    }

    // 空档的高度：让"布局总高"与"整列都建出来"的那个总高**逐像素相等**。
    //
    // **Qt 不在空档旁边加行距**（实测：一个空档在场少 4px、两个在场少 8px——
    // `--timeline-window-probe` 量出来的）。所以空档的高度就是"它替掉的那一段"本身：
    //   上档 = 第一行的顶（它之前的行 + 它们之间的行距）
    //   下档 = 总高 - 最后一行底
    // 于是第一行落在**它该在的位置**上，总高也一分不差。空档为 0 的那个不摆。
    window.topSpacer = window.first > 0 ? qMax(0, firstTop) : 0;
    const int keptBottom = rowTop(heights, gap, window.last) + qMax(0, heights.at(window.last));
    window.bottomSpacer = window.last + 1 < count ? qMax(0, total - keptBottom) : 0;
    return window;
}

Window computeFromTops(const QVector<int> &tops, int totalHeight, int gap, int offset, int viewport,
                       int margin)
{
    Window window;
    const int count = tops.size();
    if (count <= 0) {
        return window;
    }
    gap = qMax(0, gap);
    viewport = qMax(0, viewport);
    margin = qMax(0, margin);
    const int total = qMax(0, totalHeight);
    const int lookFrom = offset - margin;
    const int lookTo = offset + viewport + margin;

    // 第一行：顶 >= lookFrom 的那一行；若上一行的底（= 这一行的顶 - gap）还在视口余量里，
    // 就取上一行。二分之后只有 O(1) 的修正。
    int first = int(std::lower_bound(tops.begin(), tops.end(), lookFrom) - tops.begin());
    if (first > 0 && first < count && tops.at(first) - gap > lookFrom) {
        --first;
    }
    if (first >= count) {
        first = total > lookFrom ? count - 1 : count;
    }
    // 最后一行：顶 <= lookTo 的最后一行。
    int last = int(std::upper_bound(tops.begin(), tops.end(), lookTo) - tops.begin()) - 1;

    if (last < 0) {
        window.bottomSpacer = total; // 整列都在视口下方
        return window;
    }
    if (first >= count) {
        window.topSpacer = total; // 整列都在视口上方
        return window;
    }

    window.first = first;
    window.last = last;
    if (window.last < window.first) {
        if (offset <= 0) {
            window.first = 0;
            window.last = 0;
        } else if (offset >= total) {
            window.first = count - 1;
            window.last = count - 1;
        } else {
            window.first = qBound(0, last, count - 1);
            window.last = window.first;
        }
    }

    window.topSpacer = window.first > 0 ? qMax(0, tops.at(window.first)) : 0;
    // 最后一行底 = 下一行的顶 - 行距；最后一行就是总高。
    const int lastBottom = window.last + 1 < count ? tops.at(window.last + 1) - gap : total;
    window.bottomSpacer = window.last + 1 < count ? qMax(0, total - lastBottom) : 0;
    return window;
}

} // namespace row_window
} // namespace jiwei
