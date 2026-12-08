// 搜索框去抖（`controls/SearchDebounce`，ADR-0066）的单测。
//
// 目标页此前每个 `textChanged` 都整份读 goals.json + 查询 + 重排；这层只回答
// "什么时候该刷一次"：
//   - 连续击键只留最后一次（200ms 单次定时器）；
//   - trim 后与上次已应用文本相同 → 不刷，并停掉挂起的表；
//   - 任何立即刷新（tab/排序/数据变化/写入后）先 `cancelPending()`，避免同一动作刷两遍。
// 页面接线只有 `setText` / `cancelPending` 两句，判据都在这里。
#include <QtTest>

#include "controls/SearchDebounce.h"

using namespace jiwei;

class SearchDebounceTest : public QObject
{
    Q_OBJECT

private slots:
    void fourKeystrokesCollapseIntoOneRefresh()
    {
        int refreshes = 0;
        SearchDebounce debounce([&]() { ++refreshes; }, 50);

        // 模拟连打四个字符：每次都只重启单次表，事件循环还没跑到点
        debounce.setText(QStringLiteral("j"));
        debounce.setText(QStringLiteral("ji"));
        debounce.setText(QStringLiteral("jiw"));
        debounce.setText(QStringLiteral("jiwe"));
        QCOMPARE(refreshes, 0);
        QVERIFY(debounce.isPending());

        QTest::qWait(150);
        QCOMPARE(refreshes, 1); // 停手后只刷一次
        QTest::qWait(120);
        QCOMPARE(refreshes, 1); // 不会再来第二次
        QVERIFY(!debounce.isPending());
    }

    void sameTrimmedTextDoesNotRefreshAgain()
    {
        int refreshes = 0;
        SearchDebounce debounce([&]() { ++refreshes; }, 40);

        // 初始已应用词是空串：只敲空格（trim 后仍为空）不该刷
        debounce.setText(QString());
        QVERIFY(!debounce.isPending());
        QTest::qWait(80);
        QCOMPARE(refreshes, 0);

        debounce.setText(QStringLiteral("abc"));
        QTest::qWait(100);
        QCOMPARE(refreshes, 1);

        // 首尾空格 trim 掉后与上次相同：不重启表、不再刷
        debounce.setText(QStringLiteral("  abc  ").trimmed());
        QVERIFY(!debounce.isPending());
        QTest::qWait(80);
        QCOMPARE(refreshes, 1);

        debounce.setText(QStringLiteral("abcd"));
        QTest::qWait(100);
        QCOMPARE(refreshes, 2);
    }

    void newKeystrokeRestartsTheSingleShot()
    {
        int refreshes = 0;
        SearchDebounce debounce([&]() { ++refreshes; }, 80);

        debounce.setText(QStringLiteral("a"));
        QTest::qWait(40); // 还没到点
        debounce.setText(QStringLiteral("ab"));
        QTest::qWait(40); // 第二键把表重新计时，仍未到点
        QCOMPARE(refreshes, 0);

        QTest::qWait(120);
        QCOMPARE(refreshes, 1);
    }

    void immediateRefreshCancelsPendingSearch()
    {
        int refreshes = 0;
        SearchDebounce debounce([&]() { ++refreshes; }, 40);

        debounce.setText(QStringLiteral("abc"));
        QVERIFY(debounce.isPending());

        // 模拟 tab/排序/数据变化/写入后进入 refresh()：先消费当前搜索词
        debounce.cancelPending(QStringLiteral("abc"));
        QVERIFY(!debounce.isPending());
        QTest::qWait(100);
        QCOMPARE(refreshes, 0); // 挂起的表已被停掉，不会补刷第二遍

        // 同一个词再进搜索框：已经应用过，不该刷
        debounce.setText(QStringLiteral("abc"));
        QTest::qWait(80);
        QCOMPARE(refreshes, 0);

        debounce.setText(QStringLiteral("abcd"));
        QTest::qWait(100);
        QCOMPARE(refreshes, 1);
    }

    void defaultIntervalMatchesTimelineSearchDebounce()
    {
        // 与 TimelineWindow::m_searchTimer 同一条：200ms、单次
        QCOMPARE(SearchDebounce::kDefaultIntervalMs, 200);
    }
};

QTEST_GUILESS_MAIN(SearchDebounceTest)

#include "SearchDebounceTest.moc"
