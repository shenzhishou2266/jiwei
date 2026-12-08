// 报表目标行（`windows/ReportRows`，候选 15）的单测。
//
// 报表窗的搜索/排序原来每键都会复制整行、逐行 `toLower()`、重算五格文案。这里钉住
// 抽出来的纯口径：
//   - `prepare()` 的五格文案与原来逐行现算的结果逐字相同，小写标题与 `toLower()` 同口径；
//   - `visibleOrder()` 的过滤、六档降序、同键保持取回顺序（stable）都不变；
//   - 返回值只是下标，不复制行。
#include <QtTest>

#include "durationtext.h"
#include "windows/ReportRows.h"

using namespace jiwei;

namespace
{

ReportRow makeRow(const QString &title, int pomodoroCount, int pomodoroSeconds,
                  int fragmentCount, int stopwatchSeconds, int totalSeconds,
                  int focusSessions)
{
    ReportRow row;
    row.title = title;
    row.pomodoroCount = pomodoroCount;
    row.pomodoroFocusSeconds = pomodoroSeconds;
    row.fragmentCount = fragmentCount;
    row.stopwatchSeconds = stopwatchSeconds;
    row.countdownSeconds = 0;
    row.totalSeconds = totalSeconds;
    row.focusSessions = focusSessions;
    row.prepare();
    return row;
}

} // namespace

class ReportRowsTest : public QObject
{
    Q_OBJECT

private slots:
    void prepareKeepsTheSameFiveValues()
    {
        ReportRow row = makeRow(QStringLiteral("写作"), 7, 5400, 3, 1800, 9000, 11);
        QCOMPARE(row.values[0], QStringLiteral("7"));
        QCOMPARE(row.values[1], formatHoursWithUnit(secondsToHours(5400)));
        QCOMPARE(row.values[2], QStringLiteral("3"));
        QCOMPARE(row.values[3], formatHoursWithUnit(secondsToHours(1800)));
        QCOMPARE(row.values[4], formatHoursWithUnit(secondsToHours(9000)));
        // 零时长仍走同一条 `"0 h"`；不要在缓存里换一种写法。
        ReportRow zero = makeRow(QStringLiteral("零"), 0, 0, 0, 0, 0, 0);
        QCOMPARE(zero.values[1], QStringLiteral("0 h"));
        QCOMPARE(zero.values[3], QStringLiteral("0 h"));
        QCOMPARE(zero.values[4], QStringLiteral("0 h"));
    }

    void prepareUsesTheSameLowercaseSearchKey()
    {
        ReportRow row;
        row.title = QStringLiteral("Qwen3.6-27B · 季度复盘");
        row.prepare();
        QCOMPARE(row.lowerTitle, row.title.toLower());
        // 幂等：取数后重复 prepare 不改变任何输出。
        const QString lower = row.lowerTitle;
        const QString value = row.values[0];
        row.prepare();
        QCOMPARE(row.lowerTitle, lower);
        QCOMPARE(row.values[0], value);
    }

    void visibleOrderFiltersAndKeepsStableDescendingOrder()
    {
        const QVector<ReportRow> rows = {
            makeRow(QStringLiteral("Alpha"), 1, 10, 0, 0, 10, 1),
            makeRow(QStringLiteral("beta"), 3, 30, 0, 0, 30, 3),
            makeRow(QStringLiteral("Alpha Two"), 3, 20, 0, 0, 20, 2),
            makeRow(QStringLiteral("gamma"), 2, 20, 0, 0, 20, 2),
        };

        // 默认档（专注会话数）降序；同键保持取回顺序：beta(3) 在 Alpha Two(3) 前。
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 5), QVector<int>({1, 2, 3, 0}));
        // 番茄钟+碎片是默认档（下标 5），与上面同。
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 5), QVector<int>({1, 2, 3, 0}));
        // 专注时间档：1(30) / 2(20) 与 3(20) 同键，仍按取回顺序。
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 1), QVector<int>({1, 2, 3, 0}));
        // 总计时间档：1(30) / 2(20) / 3(20) / 0(10)。
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 4), QVector<int>({1, 2, 3, 0}));

        // 搜索：调用方传入已经小写的词；只留下标题包含它的行，顺序仍是排序后的顺序。
        QCOMPARE(report_rows::visibleOrder(rows, QStringLiteral("alpha"), 0),
                 QVector<int>({2, 0}));
        QCOMPARE(report_rows::visibleOrder(rows, QStringLiteral("没有"), 5), QVector<int>());
    }

    void visibleOrderSortsAllSixKeys()
    {
        QVector<ReportRow> rows = {
            makeRow(QStringLiteral("a"), 5, 100, 1, 0, 500, 2),
            makeRow(QStringLiteral("b"), 2, 900, 9, 40, 100, 9),
        };
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 0), QVector<int>({0, 1}));
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 1), QVector<int>({1, 0}));
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 2), QVector<int>({1, 0}));
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 3), QVector<int>({1, 0}));
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 4), QVector<int>({0, 1}));
        QCOMPARE(report_rows::visibleOrder(rows, QString(), 5), QVector<int>({1, 0}));
    }

    void visibleOrderDoesNotTouchTheRows()
    {
        QVector<ReportRow> rows = {
            makeRow(QStringLiteral("b"), 2, 2, 2, 2, 2, 2),
            makeRow(QStringLiteral("a"), 1, 1, 1, 1, 1, 1),
        };
        const QVector<ReportRow> before = rows;
        Q_UNUSED(report_rows::visibleOrder(rows, QStringLiteral("a"), 0));
        QCOMPARE(rows.size(), before.size());
        for (int i = 0; i < rows.size(); ++i) {
            QCOMPARE(rows.at(i).title, before.at(i).title);
            QCOMPARE(rows.at(i).values[0], before.at(i).values[0]);
        }
    }
};

QTEST_GUILESS_MAIN(ReportRowsTest)

#include "ReportRowsTest.moc"
