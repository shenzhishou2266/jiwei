// 右栏 feed（ADR-0120）：筛选、可见计数与五组内容只在这里算一次。
//
// 这里钉住的是“只算变了的”这件事本身：没有卡变化时不扫卡；一张卡变化时只扫一张；
// 角色变化只把这一张从一个组挪到另一个组，别的组不脏；换搜索条件才整份重算。
#include "windows/BoardInspectorFeed.h"

#include <QTest>

using namespace jiwei;

namespace
{

BoardCard noteCard(const QString &id, BoardCardRole role, const QString &text)
{
    BoardCard card;
    card.id = id;
    card.kind = BoardCardKind::Note;
    card.role = role;
    card.text = text;
    return card;
}

BoardCard sourceCard(const QString &id, const QString &text)
{
    BoardCard card;
    card.id = id;
    card.kind = BoardCardKind::Entry;
    card.role = BoardCardRole::Note;
    card.text = text;
    card.snapshot.title = text;
    return card;
}

BoardInspectorFilter filterWithSearch(const QString &search, BoardRoleMask roleMask = 0)
{
    BoardInspectorFilter filter;
    filter.search = search;
    filter.roleMask = roleMask;
    return filter;
}

} // namespace

class BoardInspectorFeedTest : public QObject
{
    Q_OBJECT

private slots:
    void fullBuildGroupsAndCounts();
    void unchangedUpdateDoesNothing();
    void incrementalCardOnlyScansOne();
    void geometryOnlyUpdateDoesNotDirtyTheGroup();
    void roleChangeMovesBetweenGroups();
    void searchFilterRebuilds();
    void searchTextIsCachedUntilTheCardChanges();
    void roleFilterKeepsReferencesOut();
};

void BoardInspectorFeedTest::fullBuildGroupsAndCounts()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("alpha note")),
        sourceCard(QStringLiteral("e1"), QStringLiteral("reference alpha")),
        noteCard(QStringLiteral("n2"), BoardCardRole::Note, QStringLiteral("beta note")),
        noteCard(QStringLiteral("q1"), BoardCardRole::Question, QStringLiteral("alpha question")),
    };

    BoardInspectorFeed feed;
    QVERIFY(feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true));

    QCOMPARE(feed.counts().totalCards, 4);
    QCOMPARE(feed.counts().visibleCards, 4);
    QCOMPARE(feed.groupCount(BoardCardRole::Note), 2);
    QCOMPARE(feed.groupCount(BoardCardRole::Question), 1);
    QCOMPARE(feed.noteCount(), 3);
    QCOMPARE(feed.groupIndices(BoardCardRole::Note), (QVector<int>{0, 2}));
    QCOMPARE(feed.groupIndices(BoardCardRole::Question), (QVector<int>{3}));
    QVERIFY(feed.groupDirty(BoardCardRole::Note));
    QVERIFY(feed.groupDirty(BoardCardRole::Action));
    QVERIFY(feed.cardVisible(QStringLiteral("e1")));
}

void BoardInspectorFeedTest::unchangedUpdateDoesNothing()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("alpha")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);
    feed.debugResetStats();
    const quint64 revision = feed.revision();

    QVERIFY(!feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, false));
    QCOMPARE(feed.revision(), revision);
    QCOMPARE(feed.debugStats().scanCards, qint64(0));
    QCOMPARE(feed.debugStats().contentBuilds, qint64(0));
    QCOMPARE(feed.debugStats().cardsCopied, qint64(0));
}

void BoardInspectorFeedTest::incrementalCardOnlyScansOne()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("alpha")),
        sourceCard(QStringLiteral("e1"), QStringLiteral("reference")),
        noteCard(QStringLiteral("n2"), BoardCardRole::Note, QStringLiteral("beta")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);
    feed.debugResetStats();

    cards[0].text = QStringLiteral("alpha edited");
    QVERIFY(feed.update(cards, BoardInspectorFilter{}, QSet<QString>{QStringLiteral("n1")}, false));

    QCOMPARE(feed.debugStats().scanCards, qint64(1));
    QCOMPARE(feed.debugStats().contentBuilds, qint64(1));
    QCOMPARE(feed.debugStats().cardsCopied, qint64(0));
    QCOMPARE(feed.counts().visibleCards, 3);
    QVERIFY(feed.groupDirty(BoardCardRole::Note));
    QVERIFY(!feed.groupDirty(BoardCardRole::Question));

    // 真正要挂这一组的行时才复制这一组，不复制整份卡表。
    const QVector<BoardCard> group = feed.groupCards(BoardCardRole::Note);
    QCOMPARE(group.size(), 2);
    QCOMPARE(group.constFirst().text, QStringLiteral("alpha edited"));
    QCOMPARE(feed.debugStats().cardsCopied, qint64(2));
}

void BoardInspectorFeedTest::geometryOnlyUpdateDoesNotDirtyTheGroup()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("alpha")),
        noteCard(QStringLiteral("n2"), BoardCardRole::Note, QStringLiteral("beta")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);
    feed.clearDirty();
    feed.debugResetStats();

    // 只挪位置：右栏这一行的正文/角色/徽标都没变，不该让整组重挂。
    cards[0].rect.moveTo(240, 120);
    QVERIFY(!feed.update(cards, BoardInspectorFilter{},
                         QSet<QString>{QStringLiteral("n1")}, false));
    QVERIFY(!feed.groupDirty(BoardCardRole::Note));
    QCOMPARE(feed.debugStats().scanCards, qint64(1));

    // 正文真的变了：这一组才脏。
    cards[0].text = QStringLiteral("alpha edited");
    QVERIFY(feed.update(cards, BoardInspectorFilter{},
                        QSet<QString>{QStringLiteral("n1")}, false));
    QVERIFY(feed.groupDirty(BoardCardRole::Note));
}

void BoardInspectorFeedTest::roleChangeMovesBetweenGroups()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("first")),
        noteCard(QStringLiteral("n2"), BoardCardRole::Note, QStringLiteral("second")),
        noteCard(QStringLiteral("q1"), BoardCardRole::Question, QStringLiteral("question")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);

    cards[0].role = BoardCardRole::Conclusion;
    QVERIFY(feed.update(cards, BoardInspectorFilter{},
                        QSet<QString>{QStringLiteral("n1")}, false));

    QCOMPARE(feed.groupIndices(BoardCardRole::Note), (QVector<int>{1}));
    QCOMPARE(feed.groupIndices(BoardCardRole::Conclusion), (QVector<int>{0}));
    QVERIFY(feed.groupDirty(BoardCardRole::Note));
    QVERIFY(feed.groupDirty(BoardCardRole::Conclusion));
    QVERIFY(!feed.groupDirty(BoardCardRole::Question));
    QCOMPARE(feed.noteCount(), 3);
}

void BoardInspectorFeedTest::searchFilterRebuilds()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("alpha")),
        sourceCard(QStringLiteral("e1"), QStringLiteral("reference alpha")),
        noteCard(QStringLiteral("n2"), BoardCardRole::Note, QStringLiteral("beta")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);

    QVERIFY(feed.update(cards, filterWithSearch(QStringLiteral("alpha")), QSet<QString>{}, false));
    QCOMPARE(feed.counts().visibleCards, 2);
    QCOMPARE(feed.groupCount(BoardCardRole::Note), 1);
    QVERIFY(feed.cardVisible(QStringLiteral("n1")));
    QVERIFY(feed.cardVisible(QStringLiteral("e1")));
    QVERIFY(!feed.cardVisible(QStringLiteral("n2")));

    // 同一份筛选条件再交一次不重算；空变化集就是空转。
    feed.debugResetStats();
    QVERIFY(!feed.update(cards, filterWithSearch(QStringLiteral("alpha")), QSet<QString>{}, false));
    QCOMPARE(feed.debugStats().scanCards, qint64(0));

    // 改字以后不再匹配：增量只扫这一张，并把它移出可见集合/分组。
    cards[0].text = QStringLiteral("gamma");
    QVERIFY(feed.update(cards, filterWithSearch(QStringLiteral("alpha")),
                        QSet<QString>{QStringLiteral("n1")}, false));
    QCOMPARE(feed.debugStats().scanCards, qint64(1));
    QCOMPARE(feed.counts().visibleCards, 1);
    QCOMPARE(feed.groupCount(BoardCardRole::Note), 0);
    QVERIFY(!feed.cardVisible(QStringLiteral("n1")));
}

void BoardInspectorFeedTest::searchTextIsCachedUntilTheCardChanges()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("alpha note")),
        sourceCard(QStringLiteral("e1"), QStringLiteral("reference alpha")),
        noteCard(QStringLiteral("n2"), BoardCardRole::Note, QStringLiteral("beta note")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);

    // 第一次搜索：三张卡各拼一次可搜文本。
    feed.debugResetStats();
    QVERIFY(feed.update(cards, filterWithSearch(QStringLiteral("alpha")), QSet<QString>{}, false));
    QCOMPARE(feed.debugStats().searchTextBuilds, qint64(3));

    // 换一个搜索词：卡没变，只做 contains，不再拼整段字符串。
    feed.debugResetStats();
    QVERIFY(feed.update(cards, filterWithSearch(QStringLiteral("beta")), QSet<QString>{}, false));
    QCOMPARE(feed.debugStats().searchTextBuilds, qint64(0));
    QCOMPARE(feed.debugStats().searchTextHits, qint64(3));

    // 只改一张卡的正文：下一轮只有这一张的缓存失效。
    cards[2].text = QStringLiteral("gamma note");
    feed.debugResetStats();
    QVERIFY(feed.update(cards, filterWithSearch(QStringLiteral("gamma")), QSet<QString>{}, false));
    QCOMPARE(feed.debugStats().searchTextBuilds, qint64(1));
    QCOMPARE(feed.debugStats().searchTextHits, qint64(2));
    QVERIFY(feed.cardVisible(QStringLiteral("n2")));
}

void BoardInspectorFeedTest::roleFilterKeepsReferencesOut()
{
    QVector<BoardCard> cards{
        noteCard(QStringLiteral("n1"), BoardCardRole::Note, QStringLiteral("note")),
        noteCard(QStringLiteral("q1"), BoardCardRole::Question, QStringLiteral("question")),
        noteCard(QStringLiteral("c1"), BoardCardRole::Conclusion, QStringLiteral("conclusion")),
        noteCard(QStringLiteral("a1"), BoardCardRole::Action, QStringLiteral("action")),
        sourceCard(QStringLiteral("e1"), QStringLiteral("reference")),
    };
    BoardInspectorFeed feed;
    feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, true);

    // 单选：只有结论。
    QVERIFY(feed.update(cards, filterWithSearch(QString{}, boardRoleBit(BoardCardRole::Conclusion)),
                        QSet<QString>{}, false));
    QCOMPARE(feed.counts().visibleCards, 1);
    QCOMPARE(feed.groupCount(BoardCardRole::Conclusion), 1);
    QCOMPARE(feed.groupCount(BoardCardRole::Action), 0);
    QVERIFY(!feed.cardVisible(QStringLiteral("n1")));
    QVERIFY(!feed.cardVisible(QStringLiteral("q1")));
    QVERIFY(!feed.cardVisible(QStringLiteral("e1")));

    // 多选：问题 + 行动。
    QVERIFY(feed.update(cards,
                        filterWithSearch(QString{}, boardRoleBit(BoardCardRole::Question)
                                                       | boardRoleBit(BoardCardRole::Action)),
                        QSet<QString>{}, false));
    QCOMPARE(feed.counts().visibleCards, 2);
    QCOMPARE(feed.groupCount(BoardCardRole::Question), 1);
    QCOMPARE(feed.groupCount(BoardCardRole::Action), 1);
    QVERIFY(!feed.cardVisible(QStringLiteral("c1")));
    QVERIFY(!feed.cardVisible(QStringLiteral("e1")));

    // 清空位图 = 全部：引用卡回来。
    QVERIFY(feed.update(cards, BoardInspectorFilter{}, QSet<QString>{}, false));
    QCOMPARE(feed.counts().visibleCards, 5);
    QVERIFY(feed.cardVisible(QStringLiteral("e1")));
}

QTEST_MAIN(BoardInspectorFeedTest)
#include "BoardInspectorFeedTest.moc"
