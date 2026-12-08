// 来源栏的行几何：行高、chip 命中区、徽标只属于「已在板上」那一档。
#include "windows/BoardSourceRows.h"

#include <QTest>

namespace jiwei
{

class BoardSourceRowsTest : public QObject
{
    Q_OBJECT

private slots:
    void rowHeightAddsOneBadgeLine()
    {
        const BoardSourceRowMetrics metrics;
        QCOMPARE(boardSourceRowHeight(false, metrics), 44);
        QCOMPARE(boardSourceRowHeight(true, metrics), 58);
    }

    void layoutKeepsTextLeftOfTheChip()
    {
        const BoardSourceRowMetrics metrics;
        const QRect row(0, 0, 240, 58);
        const BoardSourceRowLayout layout = boardSourceRowLayout(row, false, metrics);
        QCOMPARE(layout.rowHeight, 44);
        QVERIFY(layout.title.left() >= row.left() + metrics.textLeft);
        QVERIFY(layout.title.right() < layout.chip.left() - metrics.chipGap + 1);
        QVERIFY(layout.meta.right() < layout.chip.left() - metrics.chipGap + 1);
        QVERIFY(row.contains(layout.chip));
        QVERIFY(layout.badge.isEmpty());
    }

    void layoutAddsBadgeOnlyWhenOnBoard()
    {
        const BoardSourceRowMetrics metrics;
        const QRect row(0, 0, 240, 58);
        const BoardSourceRowLayout layout = boardSourceRowLayout(row, true, metrics);
        QVERIFY(!layout.badge.isEmpty());
        QVERIFY(layout.badge.top() > layout.meta.bottom());
        QCOMPARE(layout.chip.width(), metrics.chipWidthLocate);
    }

    void narrowRowsClampTextInsteadOfGoingNegative()
    {
        const BoardSourceRowMetrics metrics;
        const QRect row(0, 0, 40, 44);
        const BoardSourceRowLayout layout = boardSourceRowLayout(row, false, metrics);
        QCOMPARE(layout.title.width(), 0);
        QCOMPARE(layout.meta.width(), 0);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardSourceRowsTest)

#include "BoardSourceRowsTest.moc"
