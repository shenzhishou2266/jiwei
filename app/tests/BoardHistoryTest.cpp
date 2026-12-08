// 历史栈（ADR-0104）：一次手势一条补丁、空白变化不入栈、撤销/重做逐项还原。
#include "windows/BoardHistory.h"

#include <QTest>

namespace jiwei
{

namespace
{

BoardCard card(const QString &id, const QString &text, qreal x)
{
    BoardCard value;
    value.id = id;
    value.text = text;
    value.rect = QRectF(x, 20, 220, 80);
    return value;
}

BoardDocument document(const QVector<BoardCard> &cards)
{
    BoardDocument value;
    value.goalId = QStringLiteral("goal");
    value.cards = cards;
    return value;
}

} // namespace

class BoardHistoryTest : public QObject
{
    Q_OBJECT

private slots:
    void aGestureStoresOnlyTheChangedCard()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0),
                                               card(QStringLiteral("b"), QStringLiteral("B"), 240)});
        BoardDocument after = before;
        after.cards[1].rect.moveTo(300, 120);

        history.begin(before);
        QVERIFY(history.finish(after));
        QCOMPARE(history.undoCount(), 1);
        QCOMPARE(history.lastUndoCardCount(), 1);
        QCOMPARE(history.lastUndoLinkCount(), 0);
        QVERIFY(history.canUndo());

        BoardDocument undone = after;
        QVERIFY(history.undo(undone));
        QCOMPARE(undone.cards.at(0).rect, before.cards.at(0).rect);
        QCOMPARE(undone.cards.at(1).rect, before.cards.at(1).rect);
        QVERIFY(history.canRedo());

        QVERIFY(history.redo(undone));
        QCOMPARE(undone.cards.at(1).rect, after.cards.at(1).rect);
        QCOMPARE(history.undoCount(), 1);
        QCOMPARE(history.redoCount(), 0);
    }

    void emptyChangeIsNotRecorded()
    {
        BoardHistory history;
        const BoardDocument current =
            document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        history.begin(current);
        QVERIFY(!history.finish(current));
        QVERIFY(!history.canUndo());
        QVERIFY(!history.canRedo());
    }

    void aNewChangeClearsRedo()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        BoardDocument moved = before;
        moved.cards[0].rect.moveTo(240, 20);
        history.begin(before);
        QVERIFY(history.finish(moved));

        BoardDocument undone = moved;
        QVERIFY(history.undo(undone));
        QVERIFY(history.canRedo());

        BoardDocument changed = undone;
        changed.cards[0].text = QStringLiteral("A2");
        history.begin(undone);
        QVERIFY(history.finish(changed));
        QVERIFY(!history.canRedo());
        QCOMPARE(history.undoCount(), 1);
    }

    void capKeepsTheNewestSteps()
    {
        BoardHistory history(3);
        BoardDocument current = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        for (int i = 0; i < 5; ++i) {
            BoardDocument next = current;
            next.cards[0].text = QStringLiteral("step-%1").arg(i);
            history.begin(current);
            QVERIFY(history.finish(next));
            current = next;
        }
        QCOMPARE(history.undoCount(), 3);
        BoardDocument undone = current;
        QVERIFY(history.undo(undone));
        QCOMPARE(undone.cards[0].text, QStringLiteral("step-3"));
        QVERIFY(history.undo(undone));
        QCOMPARE(undone.cards[0].text, QStringLiteral("step-2"));
        QVERIFY(history.undo(undone));
        QCOMPARE(undone.cards[0].text, QStringLiteral("step-1"));
        QVERIFY(!history.undo(undone));
    }

    void writeBackCredentialFollowsUndoAndRedo()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("A2");
        history.begin(before);
        QVERIFY(history.finish(after));

        BoardWriteBack writeBack;
        writeBack.kind = BoardWriteBackKind::Decision;
        writeBack.targetId = QStringLiteral("entry-1");
        writeBack.label = QStringLiteral("决策 · 10-02");
        history.updateWriteBack(QStringLiteral("a"), writeBack);

        BoardDocument undone = after;
        QVERIFY(history.undo(undone));
        QVERIFY(undone.cards[0].writeBack.kind == BoardWriteBackKind::Decision);
        QVERIFY(history.redo(undone));
        QVERIFY(undone.cards[0].writeBack.kind == BoardWriteBackKind::Decision);
    }

    void undoAndRedoReportThePatchThatChangedTheDocument()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0),
                                               card(QStringLiteral("b"), QStringLiteral("B"), 240)});
        BoardDocument after = before;
        after.cards[1].rect.moveTo(300, 120);
        history.begin(before);
        QVERIFY(history.finish(after));

        BoardDocument undone = after;
        BoardDocumentPatch undoPatch;
        QVERIFY(history.undo(undone, &undoPatch));
        // 撤销应用的是反向补丁：after 是“回到原位”，before 是“撤销前的值”。
        QCOMPARE(undoPatch.cards.size(), 1);
        QCOMPARE(undoPatch.cards.constFirst().after.rect, before.cards.at(1).rect);
        QCOMPARE(undoPatch.cards.constFirst().before.rect, after.cards.at(1).rect);
        BoardDocument fromUndoPatch = after;
        boardApplyPatch(fromUndoPatch, undoPatch);
        QCOMPARE(fromUndoPatch.cards.at(1).rect, undone.cards.at(1).rect);

        BoardDocument redone = undone;
        BoardDocumentPatch redoPatch;
        QVERIFY(history.redo(redone, &redoPatch));
        QCOMPARE(redoPatch.cards.size(), 1);
        QCOMPARE(redoPatch.cards.constFirst().after.rect, after.cards.at(1).rect);
        BoardDocument fromRedoPatch = undone;
        boardApplyPatch(fromRedoPatch, redoPatch);
        QCOMPARE(fromRedoPatch.cards.at(1).rect, redone.cards.at(1).rect);

        // 没有可撤销的步骤时不改调用方的补丁指针内容。
        QVERIFY(history.undo(redone));
        BoardDocumentPatch untouched;
        QVERIFY(!history.undo(redone, &untouched));
        QVERIFY(untouched.isEmpty());
    }

    void clearDropsPendingAndBothStacks()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("A2");
        history.begin(before);
        QVERIFY(history.finish(after));
        history.begin(after);
        history.clear();
        QVERIFY(!history.canUndo());
        QVERIFY(!history.canRedo());
        // clear 之后残留的 begin 不应再落栈。
        QVERIFY(!history.finish(after));
    }

    void undoFlushesThePendingChangeFirst()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("A2");
        history.begin(before);
        // 还没 finish 就按撤销：应先把这条挂起的变更落栈，再撤掉它。
        QVERIFY(history.undo(after));
        QCOMPARE(after.cards[0].text, QStringLiteral("A"));
        QVERIFY(history.canRedo());
    }

    void discardPendingLeavesStacksAlone()
    {
        BoardHistory history;
        const BoardDocument before = document({card(QStringLiteral("a"), QStringLiteral("A"), 0)});
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("A2");
        history.begin(before);
        QVERIFY(history.finish(after));
        QVERIFY(history.undo(after));
        QVERIFY(history.canRedo());

        // 编辑中的卡被撤销/删除：编辑起点丢掉，但不能吃掉已有的 undo/redo。
        history.begin(after);
        history.discardPending();
        QVERIFY(!history.canUndo());
        QVERIFY(history.canRedo());
        QVERIFY(!history.finish(after));
        QVERIFY(!history.canUndo());
        QVERIFY(history.canRedo());
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardHistoryTest)

#include "BoardHistoryTest.moc"
