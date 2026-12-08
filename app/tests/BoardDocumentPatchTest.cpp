// 撤销补丁（ADR-0104）：只存变了的卡/线/区域，正反应用都能逐项还原。
#include "windows/BoardDocumentPatch.h"

#include <QTest>

namespace jiwei
{

namespace
{

BoardCard card(const QString &id, const QString &text, qreal x)
{
    BoardCard value;
    value.id = id;
    value.kind = BoardCardKind::Note;
    value.role = BoardCardRole::Note;
    value.text = text;
    value.rect = QRectF(x, 40, 220, 80);
    return value;
}

BoardLink link(const QString &id, const QString &from, const QString &to)
{
    BoardLink value;
    value.id = id;
    value.from = from;
    value.to = to;
    value.kind = BoardLinkKind::Supports;
    return value;
}

BoardFrame frame(const QString &id, const QString &title)
{
    BoardFrame value;
    value.id = id;
    value.title = title;
    value.rect = QRectF(0, 0, 600, 400);
    return value;
}

BoardDocument document(const QVector<BoardCard> &cards, const QVector<BoardLink> &links = {},
                       const QVector<BoardFrame> &frames = {})
{
    BoardDocument value;
    value.goalId = QStringLiteral("goal");
    value.cards = cards;
    value.links = links;
    value.frames = frames;
    return value;
}

void verifySame(const BoardDocument &left, const BoardDocument &right)
{
    QVERIFY(left.cards == right.cards);
    QVERIFY(left.links == right.links);
    QVERIFY(left.frames == right.frames);
}

} // namespace

class BoardDocumentPatchTest : public QObject
{
    Q_OBJECT

private slots:
    void identityDiffIsEmpty()
    {
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        const BoardDocumentPatch patch = boardDocumentDiff(before, before);
        QVERIFY(patch.isEmpty());
    }

    void aMovedCardStoresOnlyThatCard()
    {
        const BoardDocument before = document(
            {card(QStringLiteral("a"), QStringLiteral("A"), 0),
             card(QStringLiteral("b"), QStringLiteral("B"), 240),
             card(QStringLiteral("c"), QStringLiteral("C"), 480)});
        BoardDocument after = before;
        after.cards[1].rect.moveTo(300, 120);

        const BoardDocumentPatch patch = boardDocumentDiff(before, after);
        QCOMPARE(patch.cards.size(), 1);
        QCOMPARE(patch.cards.first().before.id, QStringLiteral("b"));
        QVERIFY(patch.links.isEmpty());
        QVERIFY(patch.frames.isEmpty());

        BoardDocument applied = before;
        boardApplyPatch(applied, patch);
        verifySame(applied, after);

        BoardDocument reverted = after;
        boardApplyPatch(reverted, boardDocumentInverse(patch));
        verifySame(reverted, before);
    }

    void addedAndRemovedCardsRoundTrip()
    {
        const BoardDocument before = document(
            {card(QStringLiteral("a"), QStringLiteral("A"), 0),
             card(QStringLiteral("b"), QStringLiteral("B"), 240),
             card(QStringLiteral("c"), QStringLiteral("C"), 480)});
        const BoardDocument after = document(
            {card(QStringLiteral("a"), QStringLiteral("A"), 0),
             card(QStringLiteral("c"), QStringLiteral("C"), 480),
             card(QStringLiteral("d"), QStringLiteral("D"), 720)});

        const BoardDocumentPatch patch = boardDocumentDiff(before, after);
        QCOMPARE(patch.cards.size(), 2);
        BoardDocument applied = before;
        boardApplyPatch(applied, patch);
        verifySame(applied, after);

        BoardDocument reverted = after;
        boardApplyPatch(reverted, boardDocumentInverse(patch));
        verifySame(reverted, before);
    }

    void insertedAndRemovedAtEdgesKeepOrder()
    {
        const BoardDocument before = document(
            {card(QStringLiteral("a"), QStringLiteral("A"), 0),
             card(QStringLiteral("b"), QStringLiteral("B"), 240)});
        const BoardDocument after = document(
            {card(QStringLiteral("x"), QStringLiteral("X"), -240),
             card(QStringLiteral("a"), QStringLiteral("A"), 0),
             card(QStringLiteral("b"), QStringLiteral("B"), 240),
             card(QStringLiteral("y"), QStringLiteral("Y"), 480)});

        const BoardDocumentPatch patch = boardDocumentDiff(before, after);
        BoardDocument applied = before;
        boardApplyPatch(applied, patch);
        verifySame(applied, after);

        BoardDocument reverted = after;
        boardApplyPatch(reverted, boardDocumentInverse(patch));
        verifySame(reverted, before);
    }

    void linksAndFramesRoundTrip()
    {
        const BoardDocument before = document(
            {card(QStringLiteral("a"), QStringLiteral("A"), 0),
             card(QStringLiteral("b"), QStringLiteral("B"), 240)},
            {link(QStringLiteral("l1"), QStringLiteral("a"), QStringLiteral("b"))},
            {frame(QStringLiteral("f1"), QStringLiteral("Why"))});

        BoardDocument after = before;
        after.links[0].kind = BoardLinkKind::Refutes;
        after.links.append(link(QStringLiteral("l2"), QStringLiteral("b"), QStringLiteral("a")));
        after.frames[0].title = QStringLiteral("So what");
        BoardFrame added = frame(QStringLiteral("f2"), QStringLiteral("Next"));
        added.rect = QRectF(700, 0, 400, 300);
        after.frames.append(added);

        const BoardDocumentPatch patch = boardDocumentDiff(before, after);
        QCOMPARE(patch.links.size(), 2);
        QCOMPARE(patch.frames.size(), 2);
        BoardDocument applied = before;
        boardApplyPatch(applied, patch);
        verifySame(applied, after);

        BoardDocument reverted = after;
        boardApplyPatch(reverted, boardDocumentInverse(patch));
        verifySame(reverted, before);
    }

    void writeBackCredentialIsCarriedByThePatch()
    {
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("A2");
        BoardDocumentPatch patch = boardDocumentDiff(before, after);

        BoardWriteBack writeBack;
        writeBack.kind = BoardWriteBackKind::Decision;
        writeBack.targetId = QStringLiteral("entry-1");
        writeBack.label = QStringLiteral("决策 · 10-02");
        writeBack.text = QStringLiteral("A2");
        boardPatchSetWriteBack(patch, QStringLiteral("a"), writeBack);

        BoardDocument applied = before;
        boardApplyPatch(applied, patch);
        QVERIFY(applied.cards[0].writeBack.kind == BoardWriteBackKind::Decision);

        BoardDocument reverted = after;
        boardApplyPatch(reverted, boardDocumentInverse(patch));
        QVERIFY(reverted.cards[0].writeBack.kind == BoardWriteBackKind::Decision);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardDocumentPatchTest)

#include "BoardDocumentPatchTest.moc"
