// `windows/RowWindow.h` 的测试：窗口该覆盖哪几行、上下空档各多高。
//
// 这一层守的是**滚动范围**：空档算错一点，用户滚到一半就会发现内容与滚动条对不上
// （"明明还能往下滚，却什么都没有"或"还有内容但滚不动了"）。所以每个用例都断言一件事：
//
//   **上下空档 + 建出来的那些行 + 行距 = 整列都建出来时的总高**
//
// 这比"空档等于某个数"强：它是这条口径**唯一**要保证的性质，改了公式也照样能测。
#include "windows/RowWindow.h"

#include <QtTest>

using namespace jiwei;

namespace
{

/// 布局视角的总高。**Qt 不在空档旁边加行距**（实测：一个空档在场少 4px、两个在场少 8px），
/// 所以这里只在**相邻两行**之间加行距——空档不该占一个行距的额度。
int laidOutHeight(const QList<int> &heights, const row_window::Window &window, int gap)
{
    int total = 0;
    if (window.topSpacer > 0) {
        total += window.topSpacer;
    }
    for (int i = window.first; i <= window.last; ++i) {
        if (i > window.first) {
            total += gap;
        }
        total += heights.at(i);
    }
    if (window.bottomSpacer > 0) {
        total += window.bottomSpacer;
    }
    return total;
}

/// 整列都建出来时的总高（口径的定义）。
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

QList<int> repeat(int value, int count)
{
    QList<int> list;
    for (int i = 0; i < count; ++i) {
        list.append(value);
    }
    return list;
}

/// `heights` → 前缀和 `tops` 与总高（与 `TimelineWindow::ensureRowTops` 同一条形状）。
QVector<int> topsFrom(const QList<int> &heights, int gap, int *total)
{
    QVector<int> tops;
    int y = 0;
    for (int i = 0; i < heights.size(); ++i) {
        tops.append(y);
        y += heights.at(i) + gap;
    }
    *total = heights.isEmpty() ? 0 : y - gap;
    return tops;
}

} // namespace

class RowWindowTest : public QObject
{
    Q_OBJECT

private slots:
    /// 短列表（一屏装得下）：整列都建，没有空档——**这一档让现有行为一点不变**
    /// （夹具只有几条记录时，探针看到的行数与几何照旧）。
    void shortListRealisesEverything()
    {
        const QList<int> heights = repeat(200, 3);
        const row_window::Window window = row_window::compute(heights, 4, 0, 600, 80);
        QCOMPARE(window.first, 0);
        QCOMPARE(window.last, 2);
        QCOMPARE(window.topSpacer, 0);
        QCOMPARE(window.bottomSpacer, 0);
    }

    /// 长列表滚到中段：只建看得见的那几行，上下各留一个空档，**总高不变**。
    void longListBuildsOnlyTheWindowAndKeepsTheTotalHeight()
    {
        const QList<int> heights = repeat(100, 100); // 100 行 × 100 高，行距 4
        const int gap = 4;
        const int viewport = 500;
        const int margin = 100;
        const int offset = 3000; // 第 30 行附近

        const row_window::Window window = row_window::compute(heights, gap, offset, viewport, margin);
        QVERIFY(window.last >= window.first);
        QVERIFY(window.first > 0);             // 上面的收起来了
        QVERIFY(window.last < heights.size() - 1); // 下面的也收起来了
        QVERIFY(window.topSpacer > 0);
        QVERIFY(window.bottomSpacer > 0);
        // 建出来的行数远小于全部
        QVERIFY(window.last - window.first + 1 < 20);
        QCOMPARE(laidOutHeight(heights, window, gap), fullHeight(heights, gap));
    }

    /// **行高不一样**时也要逐像素相等——附件很多的卡片（几百高）与纯文本卡（93）混在一列里，
    /// 空档的算术不能假设等高。
    void mixedHeightsKeepTheTotalHeightExact()
    {
        const QList<int> heights = {93, 630, 93, 221, 1410, 93, 630, 221, 93, 1410, 93, 221};
        const int gap = 4;
        for (int offset = 0; offset <= fullHeight(heights, gap); offset += 137) {
            const row_window::Window window =
                row_window::compute(heights, gap, offset, 591, 120);
            QCOMPARE(laidOutHeight(heights, window, gap), fullHeight(heights, gap));
        }
    }

    /// 顶 / 底两端：不摆多余的空档（0 高的档会白白多出一个行距）。
    void edgesHaveNoEmptySpacers()
    {
        const QList<int> heights = repeat(100, 100);
        const int gap = 4;

        const row_window::Window top = row_window::compute(heights, gap, 0, 500, 100);
        QCOMPARE(top.first, 0);
        QCOMPARE(top.topSpacer, 0);

        const row_window::Window bottom =
            row_window::compute(heights, gap, fullHeight(heights, gap) - 500, 500, 100);
        QCOMPARE(bottom.last, heights.size() - 1);
        QCOMPARE(bottom.bottomSpacer, 0);
        QCOMPARE(laidOutHeight(heights, bottom, gap), fullHeight(heights, gap));
    }

    /// 视口整个落在列表**上方**（列表前面还有标题/筛选那些，滚到最上面时列顶在视口之下）
    /// 与**下方**（滚过界）：两种都不建行，用一个空档把整列占住，总高照旧。
    void viewportEntirelyOutsideTheListStillKeepsTheTotalHeight()
    {
        const QList<int> heights = repeat(100, 100);
        const int gap = 4;
        const int total = fullHeight(heights, gap);

        const row_window::Window above = row_window::compute(heights, gap, -700, 591, 0);
        QVERIFY(above.isEmpty());
        QCOMPARE(above.topSpacer, 0);
        QCOMPARE(above.bottomSpacer, total);
        QCOMPARE(laidOutHeight(heights, above, gap), total);

        const row_window::Window below = row_window::compute(heights, gap, total + 500, 591, 0);
        QVERIFY(below.isEmpty());
        QCOMPARE(below.topSpacer, total);
        QCOMPARE(below.bottomSpacer, 0);
        QCOMPARE(laidOutHeight(heights, below, gap), total);
    }

    /// 视口正好落在两行之间的**行距**里：**至少留一行**（那一行是"离视口最近的那一个"）——
    /// 两个空档相邻时 Qt 会在它们之间加一个行距，总高因此多 4px；留一行既避开它，也让
    /// "滚到哪儿都有东西可看"成立。
    void viewportInsideTheGapBetweenRows()
    {
        const QList<int> heights = {100, 100, 100};
        const int gap = 10;
        // 第 0 行占 [0,100]，行距 [100,110]，第 1 行占 [110,210]
        const row_window::Window window = row_window::compute(heights, gap, 102, 6, 0);
        QCOMPARE(window.first, 0); // 视口上沿之上那一行
        QCOMPARE(window.last, 0);
        QCOMPARE(window.topSpacer, 0);
        QCOMPARE(laidOutHeight(heights, window, gap), fullHeight(heights, gap));
    }

    /// 边界：空列表、以及**最矮的行**（1 像素）——口径不该在这两端算崩。
    ///
    /// 高度 0 的行**不在口径的范围内**（真实的条目行最矮 59：时间戳 + 内边距 + 阴影余量），
    /// 所以这里取 1 像素当"下界"，而不是 0——0 会让"空档高度为 0 就不摆"这条简化失去意义
    /// （那时它该摆一个 0 高的档、靠它自己的行距把总高补齐）。
    void degenerateInputs()
    {
        QVERIFY(row_window::compute({}, 4, 0, 600, 80).isEmpty());
        QCOMPARE(row_window::compute({}, 4, 0, 600, 80).topSpacer, 0);
        QCOMPARE(row_window::compute({}, 4, 0, 600, 80).bottomSpacer, 0);
        const QList<int> tiny = {1, 1, 1};
        const int total = fullHeight(tiny, 4);
        for (int offset = -5; offset <= total + 5; ++offset) {
            const row_window::Window window = row_window::compute(tiny, 4, offset, 20, 0);
            QCOMPARE(laidOutHeight(tiny, window, 4), total);
        }
    }

    /// 前缀和版本必须与"一遍扫描"版本**逐字段相同**：它是滚动时用的快路径，差一个下标就会
    /// 让可见行或空档变样。覆盖列表顶/底、行距里、以及一个混合高度的中段。
    void topsVersionMatchesTheScan()
    {
        const QList<int> heights = {93, 67, 221, 140, 93, 67, 630, 221};
        int total = 0;
        const QVector<int> tops = topsFrom(heights, 4, &total);
        for (int offset = -100; offset <= total + 100; offset += 37) {
            const row_window::Window scanned = row_window::compute(heights, 4, offset, 591, 591);
            const row_window::Window fast =
                row_window::computeFromTops(tops, total, 4, offset, 591, 591);
            QCOMPARE(fast.first, scanned.first);
            QCOMPARE(fast.last, scanned.last);
            QCOMPARE(fast.topSpacer, scanned.topSpacer);
            QCOMPARE(fast.bottomSpacer, scanned.bottomSpacer);
        }
    }
};

QTEST_MAIN(RowWindowTest)
#include "RowWindowTest.moc"
