// 目标页查询树（`pages/GoalQueryTree`）的单测。
//
// 这一层把 `GoalsPage::rebuildCards()` 里原来那段"DFS 栈校验父链 + 子索引 + 顶层索引"
// 搬成了纯数据：输入查询结果（DFS 序）与展开集合，输出行 / 父子下标 / 顶层下标 /
// 校验后的父 id。页面与卡片池都只读它，不再各写一份。
//
// 这里钉住五件事：DFS 父链、父不在结果链里、空 / 重复 id、折叠子树、顶层索引顺序。
#include <QtTest>

#include "pages/GoalQueryTree.h"

using namespace jiwei;

namespace
{
GoalRow makeRow(const QString &id, int depth, const QString &parentId = QString())
{
    GoalRow row;
    row.id = id;
    row.title = id;
    row.depth = depth;
    row.parentId = parentId;
    return row;
}
} // namespace

class GoalQueryTreeTest : public QObject
{
    Q_OBJECT

private slots:
    void dfsParentChainIsVerified()
    {
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.size(), 3);
        QCOMPARE(tree.at(0)->verifiedParentId, QString());
        QCOMPARE(tree.at(1)->verifiedParentId, QStringLiteral("a"));
        QCOMPARE(tree.at(2)->verifiedParentId, QStringLiteral("b"));
        QCOMPARE(tree.childIndexes(QStringLiteral("a")), QVector<int>{1});
        QCOMPARE(tree.childIndexes(QStringLiteral("b")), QVector<int>{2});
        QCOMPARE(tree.topLevelIndexes(), QVector<int>{0});
    }

    void parentOutsideResultChainFallsBackToTopLevel()
    {
        // "隶属于"独立行：父目标不在本轮结果里，父链不能串到别的行上。
        const QVector<GoalRow> rows{makeRow(QStringLiteral("b"), 1, QStringLiteral("missing"))};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.at(0)->verifiedParentId, QString());
        QCOMPARE(tree.topLevelIndexes(), QVector<int>{0});
        QVERIFY(tree.childRows().isEmpty());
    }

    void mismatchedDepthParentIsNotVerified()
    {
        // 栈上 depth-1 层是 b，不是 parentId 说的 a：宁回落顶层，也不串挂。
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 0),
                                    makeRow(QStringLiteral("c"), 1, QStringLiteral("a"))};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.at(2)->verifiedParentId, QString());
        QCOMPARE(tree.topLevelIndexes(), (QVector<int>{0, 1, 2}));
    }

    void depthJumpDoesNotVerifyAgainstEarlierRow()
    {
        // depth 跳层时，栈上新补出来的层必须是"没有父"（-1），不能默认指到第 0 行。
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 3, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 3, QStringLiteral("a"))};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.at(1)->verifiedParentId, QString());
        QCOMPARE(tree.at(2)->verifiedParentId, QString());
        QCOMPARE(tree.topLevelIndexes(), (QVector<int>{0, 1, 2}));
    }

    void emptyIdIsNotIndexedOrMaterializable()
    {
        const QVector<GoalRow> rows{makeRow(QString(), 0), makeRow(QStringLiteral("a"), 0)};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.size(), 2); // 诊断行仍留着
        QCOMPARE(tree.indexOf(QString()), -1);
        QVERIFY(!tree.isMaterializable(0));
        QVERIFY(tree.isMaterializable(1));
        QCOMPARE(tree.topLevelIndexes(), QVector<int>{1});
    }

    void duplicateIdKeepsFirstOccurrenceOnly()
    {
        const QVector<GoalRow> rows{makeRow(QStringLiteral("x"), 0),
                                    makeRow(QStringLiteral("x"), 0),
                                    makeRow(QStringLiteral("c"), 1, QStringLiteral("x"))};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.indexOf(QStringLiteral("x")), 0);
        QVERIFY(tree.isMaterializable(0));
        QVERIFY(!tree.isMaterializable(1));
        // c 的父是第二个同 id 行，不是 x 的首次出现：回落顶层，避免挂错卡。
        QCOMPARE(tree.at(2)->verifiedParentId, QString());
        QVERIFY(tree.childIndexes(QStringLiteral("x")).isEmpty());
        QCOMPARE(tree.topLevelIndexes(), (QVector<int>{0, 2}));
    }

    void collapsedSubtreeIsNotVisibleUntilExpanded()
    {
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};

        QCOMPARE(GoalQueryTree(rows, {}).visibleRowIndexes(), QVector<int>{0});
        QCOMPARE((GoalQueryTree(rows, {QStringLiteral("a")}).visibleRowIndexes()),
                 (QVector<int>{0, 1}));
        QCOMPARE((GoalQueryTree(rows, {QStringLiteral("a"), QStringLiteral("b")})
                      .visibleRowIndexes()),
                 (QVector<int>{0, 1, 2}));
        QCOMPARE((GoalQueryTree(rows, {}, true).visibleRowIndexes()),
                 (QVector<int>{0, 1, 2}));
    }

    void topLevelIndexesPreserveDfsOrder()
    {
        const QVector<GoalRow> rows{makeRow(QStringLiteral("r1"), 0),
                                    makeRow(QStringLiteral("c1"), 1, QStringLiteral("r1")),
                                    makeRow(QStringLiteral("r2"), 0),
                                    makeRow(QStringLiteral("r3"), 0)};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.topLevelIndexes(), (QVector<int>{0, 2, 3}));
    }

    void parentIdEmptyIsTopLevel()
    {
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 1, QString())};
        GoalQueryTree tree(rows, {});

        QCOMPARE(tree.at(0)->verifiedParentId, QString());
        QCOMPARE(tree.topLevelIndexes(), QVector<int>{0});
    }
};

QTEST_APPLESS_MAIN(GoalQueryTreeTest)

#include "GoalQueryTreeTest.moc"
