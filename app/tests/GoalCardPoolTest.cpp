// 目标页卡片池（`pages/GoalCardPool`）的单测。
//
// 池是"哪张卡还在、挂在哪、展开后该有谁"的唯一一本账。这里用假卡片（普通 struct，
// 不继承 QWidget、不建 GoalsPage），钉住五件事：
//   - 展开后建子卡、收起后子卡退役且池里没有悬空键；
//   - 父卡退役带走整棵子树（2026-11-07 闪退的不变量）；
//   - 切 tab 后别的 tab 的卡只隐藏、按 aliveIds 剪枝才退役；
//   - 折叠子树里的卡在下一轮 `setRows()` 退役；
//   - 搜索态收起只切面板、不退役。
#include <QtTest>

#include <memory>

#include "pages/GoalCardPool.h"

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

/// 池对卡片要求的最小面：建/更新/挂子/展开态/显隐/退役。普通 struct 就够，
/// 所以这条测试不需要 QApplication，也不需要 GoalCard。
struct FakeCard
{
    QString id;
    QVector<FakeCard *> children;
    bool expanded = false;
    bool visible = true;
    bool retired = false;
    int updates = 0;

    void addChildCard(FakeCard *child) { children.append(child); }
    void setExpanded(bool value) { expanded = value; }
    bool isExpanded() const { return expanded; }
    void updateRow(const GoalRow &row, const QString &)
    {
        id = row.id;
        ++updates;
    }
    void setVisible(bool value) { visible = value; }
    void hide() { visible = false; }
    void deleteLater() { retired = true; }
};

struct Harness
{
    QVector<FakeCard *> created;
    QVector<FakeCard *> topLevel;
    GoalCardPool<FakeCard> pool{GoalCardPool<FakeCard>::Hooks{
        [this](const GoalRow &row, const QString &) {
            auto *card = new FakeCard;
            card->id = row.id;
            created.append(card);
            return card;
        },
        [this](FakeCard *card) { topLevel.append(card); }}};

    ~Harness() { qDeleteAll(created); }
};
} // namespace

class GoalCardPoolTest : public QObject
{
    Q_OBJECT

private slots:
    void setRowsBuildsOnlyExpandedPath()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};

        h.pool.setRows(rows, false);
        QCOMPARE(h.pool.size(), 1);
        QVERIFY(h.pool.cardFor(QStringLiteral("a")) != nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) == nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) == nullptr);
        QVERIFY(h.pool.isMounted(QStringLiteral("a")));
        QCOMPARE(h.topLevel, QVector<FakeCard *>{h.pool.cardFor(QStringLiteral("a"))});

        h.pool.expand(QStringLiteral("a"));
        QCOMPARE(h.pool.size(), 2);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) != nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) == nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("a"))->children.contains(
            h.pool.cardFor(QStringLiteral("b"))));

        h.pool.expand(QStringLiteral("b"));
        QCOMPARE(h.pool.size(), 3);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) != nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("b"))->children.contains(
            h.pool.cardFor(QStringLiteral("c"))));
    }

    void collapseRetiresSubtreeAndLeavesNoDanglingKeys()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};
        h.pool.setRows(rows, false);
        h.pool.expand(QStringLiteral("a"));
        h.pool.expand(QStringLiteral("b"));
        FakeCard *c = h.pool.cardFor(QStringLiteral("c"));
        QVERIFY(c != nullptr);

        h.pool.collapse(QStringLiteral("b"));
        QCOMPARE(h.pool.size(), 2);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) == nullptr);
        QVERIFY(!h.pool.cards().contains(QStringLiteral("c")));
        QVERIFY(c->retired);
        QVERIFY(!h.pool.isMounted(QStringLiteral("c")));
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) != nullptr);
    }

    void retireSubtreesKeepsParent()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};
        h.pool.setRows(rows, false);
        h.pool.expand(QStringLiteral("a"));
        h.pool.expand(QStringLiteral("b"));

        h.pool.retireSubtrees(QStringLiteral("a"));
        QCOMPARE(h.pool.size(), 1);
        QVERIFY(h.pool.cardFor(QStringLiteral("a")) != nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) == nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) == nullptr);
    }

    void parentRetirementTakesDescendantKeysEvenIfAlive()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};
        h.pool.setRows(rows, false);
        h.pool.expand(QStringLiteral("a"));
        h.pool.expand(QStringLiteral("b"));
        FakeCard *b = h.pool.cardFor(QStringLiteral("b"));
        FakeCard *c = h.pool.cardFor(QStringLiteral("c"));

        // 父 a 已被删，但 b/c 的 id 还在 aliveIds 里：父卡一退役，QWidget 会带走子卡，
        // 池里的 b/c 键必须一起消失，否则下一次遍历就是悬空指针（2026-11-07 闪退）。
        h.pool.prune(QSet<QString>{QStringLiteral("b"), QStringLiteral("c")});
        QCOMPARE(h.pool.size(), 0);
        QVERIFY(h.pool.cards().isEmpty());
        QVERIFY(b->retired);
        QVERIFY(c->retired);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) == nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) == nullptr);
    }

    void tabSwitchKeepsOtherTabCardsHiddenUntilPruned()
    {
        Harness h;
        const QVector<GoalRow> tabA{makeRow(QStringLiteral("a"), 0)};
        const QVector<GoalRow> tabB{makeRow(QStringLiteral("b"), 0)};

        h.pool.setRows(tabA, false);
        FakeCard *a = h.pool.cardFor(QStringLiteral("a"));
        QVERIFY(a != nullptr);

        h.pool.setRows(tabB, false);
        QCOMPARE(h.pool.size(), 2);
        QVERIFY(a != nullptr);
        QVERIFY(!a->visible); // 别的 tab 的卡只隐藏，留着复用
        QVERIFY(!h.pool.isMounted(QStringLiteral("a")));
        QVERIFY(h.pool.cardFor(QStringLiteral("b"))->visible);
        QVERIFY(h.pool.isMounted(QStringLiteral("b")));

        h.pool.prune(QSet<QString>{QStringLiteral("b")});
        QCOMPARE(h.pool.size(), 1);
        QVERIFY(a->retired);
        QVERIFY(h.pool.cardFor(QStringLiteral("a")) == nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) != nullptr);
    }

    void collapsedSubtreeCardsAreRetiredOnNextSetRows()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a")),
                                    makeRow(QStringLiteral("c"), 2, QStringLiteral("b"))};
        h.pool.setRows(rows, false);
        h.pool.expand(QStringLiteral("a"));
        h.pool.expand(QStringLiteral("b"));
        FakeCard *b = h.pool.cardFor(QStringLiteral("b"));
        FakeCard *c = h.pool.cardFor(QStringLiteral("c"));

        h.pool.setExpandedIds({});
        h.pool.setRows(rows, false);

        QCOMPARE(h.pool.size(), 1);
        QVERIFY(h.pool.cardFor(QStringLiteral("a")) != nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) == nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("c")) == nullptr);
        QVERIFY(b->retired);
        QVERIFY(c->retired);
    }

    void searchModeCollapseOnlyTogglesPanel()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a"))};
        h.pool.setRows(rows, true); // 搜索态：命中链全展开
        QCOMPARE(h.pool.size(), 2);

        h.pool.collapse(QStringLiteral("a"));
        // 搜索态收起只是临时切面板：子卡不退役，下一次刷新还会全展开。
        QCOMPARE(h.pool.size(), 2);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) != nullptr);
        QVERIFY(!h.pool.cardFor(QStringLiteral("a"))->expanded);
    }

    void duplicateAndEmptyIdsCreateNoCards()
    {
        Harness h;
        const QVector<GoalRow> rows{makeRow(QString(), 0),
                                    makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("a"), 0),
                                    makeRow(QStringLiteral("b"), 1, QStringLiteral("a"))};
        h.pool.setRows(rows, true);

        QCOMPARE(h.pool.size(), 2);
        QVERIFY(h.pool.cardFor(QStringLiteral("a")) != nullptr);
        QVERIFY(h.pool.cardFor(QStringLiteral("b")) != nullptr);
        QVERIFY(h.pool.cardFor(QString()) == nullptr);
    }

    void reusedCardIsUpdatedInPlace()
    {
        Harness h;
        GoalRow row = makeRow(QStringLiteral("a"), 0);
        h.pool.setRows(QVector<GoalRow>{row}, false);
        FakeCard *card = h.pool.cardFor(QStringLiteral("a"));
        QVERIFY(card != nullptr);
        const int updatesBefore = card->updates;

        row.title = QStringLiteral("renamed");
        h.pool.setRows(QVector<GoalRow>{row}, false);
        QCOMPARE(h.pool.cardFor(QStringLiteral("a")), card);
        QVERIFY(card->updates > updatesBefore);
    }
};

QTEST_APPLESS_MAIN(GoalCardPoolTest)

#include "GoalCardPoolTest.moc"
