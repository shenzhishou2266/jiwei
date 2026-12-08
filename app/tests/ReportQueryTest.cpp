// 报表查询值对象（`data/ReportQuery`）的单元测试。
//
// 原先"起始日 | 结束日 | 加载日"被压进一个 qint64：加载日左移 48 位超过 2^63（有符号
// 左移是 UB），实际只剩低 16 位，还与 start 的高位重叠。这里钉住值对象本身：
//   - 三个字段全部参与相等与哈希，不再有"撞键"的位拼接；
//   - 不同 start / end / asOf 是不同身份；
//   - 区间完整且有序才可查询。
#include <QDate>
#include <QtTest>

#include "data/ReportQuery.h"

using namespace jiwei;

class ReportQueryTest : public QObject
{
    Q_OBJECT

private slots:
    void equalQueriesShareEqualityAndHash()
    {
        const QDate day(2026, 11, 8);
        const ReportQuery a{day, day.addDays(6), day};
        const ReportQuery b{day, day.addDays(6), day};
        QVERIFY(a == b);
        QVERIFY(!(a != b));
        QCOMPARE(qHash(a), qHash(b));
    }

    void allThreeFieldsTakePartInIdentity()
    {
        const QDate day(2026, 11, 8);
        const ReportQuery base{day, day.addDays(6), day};
        QVERIFY((base != ReportQuery{day.addDays(1), day.addDays(6), day}));
        QVERIFY((base != ReportQuery{day, day.addDays(7), day}));
        QVERIFY((base != ReportQuery{day, day.addDays(6), day.addDays(1)}));
    }

    void defaultQueryIsInvalid()
    {
        QVERIFY(!ReportQuery{}.isValid());
    }

    void completeOrderedRangeIsValid()
    {
        const QDate day(2026, 11, 8);
        QVERIFY((ReportQuery{day, day, day}).isValid());
        QVERIFY((ReportQuery{day, day.addDays(6), day}.isValid()));
    }

    void invertedRangeIsInvalid()
    {
        const QDate day(2026, 11, 8);
        QVERIFY(!(ReportQuery{day.addDays(1), day, day}).isValid());
    }

    void missingAsOfIsInvalid()
    {
        const QDate day(2026, 11, 8);
        QVERIFY(!(ReportQuery{day, day, QDate()}).isValid());
    }
};

QTEST_GUILESS_MAIN(ReportQueryTest)

#include "ReportQueryTest.moc"
