// 分析板的连线邻域（ADR-0102）：一次几何变化只影响与这些卡相连的连线。
#include "windows/BoardLinkGraph.h"

#include <QTest>

namespace jiwei
{

class BoardLinkGraphTest : public QObject
{
    Q_OBJECT

private slots:
    void emptyGraphTouchesNothing()
    {
        BoardLinkGraph graph;
        QVERIFY(graph.linksTouching(QSet<QString>{QStringLiteral("card-a")}).isEmpty());
    }

    void oneLinkTouchesBothEndpoints()
    {
        BoardLink link;
        link.id = QStringLiteral("link-1");
        link.from = QStringLiteral("card-a");
        link.to = QStringLiteral("card-b");

        BoardLinkGraph graph;
        graph.build({link});

        QCOMPARE(graph.linksTouching(QSet<QString>{QStringLiteral("card-a")}),
                 QSet<QString>{QStringLiteral("link-1")});
        QCOMPARE(graph.linksTouching(QSet<QString>{QStringLiteral("card-b")}),
                 QSet<QString>{QStringLiteral("link-1")});
        QVERIFY(graph.linksTouching(QSet<QString>{QStringLiteral("card-c")}).isEmpty());
    }

    void returnsOnlyIncidentLinksOnceAndRebuilds()
    {
        BoardLink ab;
        ab.id = QStringLiteral("link-ab");
        ab.from = QStringLiteral("card-a");
        ab.to = QStringLiteral("card-b");
        BoardLink cd;
        cd.id = QStringLiteral("link-cd");
        cd.from = QStringLiteral("card-c");
        cd.to = QStringLiteral("card-d");
        BoardLink self;
        self.id = QStringLiteral("link-self");
        self.from = QStringLiteral("card-e");
        self.to = QStringLiteral("card-e");

        BoardLinkGraph graph;
        graph.build({ab, cd, self});

        // 两张被移动的卡共用一条线：只返回一次。
        QCOMPARE(graph.linksTouching(QSet<QString>{QStringLiteral("card-a"),
                                                   QStringLiteral("card-b")}),
                 QSet<QString>{QStringLiteral("link-ab")});
        // 只返回相邻的，不把别的线也带进来。
        QCOMPARE(graph.linksTouching(QSet<QString>{QStringLiteral("card-a"),
                                                   QStringLiteral("card-c")}),
                 (QSet<QString>{QStringLiteral("link-ab"), QStringLiteral("link-cd")}));
        // 自环也只返回一次。
        QCOMPARE(graph.linksTouching(QSet<QString>{QStringLiteral("card-e")}),
                 QSet<QString>{QStringLiteral("link-self")});
        QVERIFY(graph.linksTouching({}).isEmpty());

        // 重建后旧拓扑不留下。
        graph.build({cd});
        QVERIFY(graph.linksTouching(QSet<QString>{QStringLiteral("card-a")}).isEmpty());
        QCOMPARE(graph.linksTouching(QSet<QString>{QStringLiteral("card-d")}),
                 QSet<QString>{QStringLiteral("link-cd")});

        // 空 id / 空端点不进图：它们没有可刷新的身份。
        BoardLink nameless;
        nameless.from = QStringLiteral("card-a");
        nameless.to = QStringLiteral("card-b");
        BoardLink dangling;
        dangling.id = QStringLiteral("link-dangling");
        dangling.from = QStringLiteral("card-a");
        graph.build({nameless, dangling});
        QVERIFY(graph.linksTouching(QSet<QString>{QStringLiteral("card-a")}).isEmpty());
    }

    /// 补丁用的增量 add/remove 与整份 build 逐项等价（候选 04）。
    void incrementalAddRemoveMatchesBuild()
    {
        BoardLink ab;
        ab.id = QStringLiteral("link-ab");
        ab.from = QStringLiteral("card-a");
        ab.to = QStringLiteral("card-b");
        BoardLink bc;
        bc.id = QStringLiteral("link-bc");
        bc.from = QStringLiteral("card-b");
        bc.to = QStringLiteral("card-c");
        BoardLink self;
        self.id = QStringLiteral("link-self");
        self.from = QStringLiteral("card-d");
        self.to = QStringLiteral("card-d");

        BoardLinkGraph incremental;
        incremental.add(ab);
        incremental.add(bc);
        incremental.add(self);
        incremental.add(ab); // 同一 id 重复 add 不该被当成两条（调用方先 delete 再 insert）

        BoardLinkGraph rebuilt;
        rebuilt.build({ab, bc, self});
        // 重复 add 会多一条；先把重复的那条减掉，再与 build 对齐。
        incremental.remove(ab);
        incremental.add(ab);
        QVERIFY(incremental.sameTopology(rebuilt));

        incremental.remove(bc);
        rebuilt.build({ab, self});
        QVERIFY(incremental.sameTopology(rebuilt));

        incremental.remove(ab);
        incremental.remove(self);
        QVERIFY(incremental.byCard().isEmpty());

        incremental.clear();
        QVERIFY(incremental.byCard().isEmpty());
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardLinkGraphTest)

#include "BoardLinkGraphTest.moc"
