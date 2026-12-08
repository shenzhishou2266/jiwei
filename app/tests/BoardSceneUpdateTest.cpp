// 补丁 → 场景增量（ADR-0105）：撤销/重做只动变了的卡/线/区域，不整块重建。
#include "windows/BoardSceneUpdate.h"

#include <QTest>

namespace jiwei
{

namespace
{

BoardCard card(const QString &id, qreal x)
{
    BoardCard value;
    value.id = id;
    value.rect = QRectF(x, 20, 220, 80);
    return value;
}

BoardLink link(const QString &id, const QString &from, const QString &to)
{
    BoardLink value;
    value.id = id;
    value.from = from;
    value.to = to;
    return value;
}

BoardFrame frame(const QString &id, qreal x)
{
    BoardFrame value;
    value.id = id;
    value.rect = QRectF(x, 0, 320, 420);
    return value;
}

} // namespace

class BoardSceneUpdateTest : public QObject
{
    Q_OBJECT

private slots:
    void emptyPatchProducesNoWork()
    {
        const BoardSceneUpdate update = boardSceneUpdate(BoardDocumentPatch());
        QVERIFY(update.isEmpty());
        QVERIFY(update.removeLinkIds.isEmpty());
        QVERIFY(update.removeCardIds.isEmpty());
        QVERIFY(update.removeFrameIds.isEmpty());
        QVERIFY(update.upsertCards.isEmpty());
        QVERIFY(update.upsertFrames.isEmpty());
        QVERIFY(update.upsertLinks.isEmpty());
        QVERIFY(update.geometryCardIds.isEmpty());
    }

    void addedCardIsUpsertedWithoutGeometryRefresh()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0)};
        BoardDocument after = before;
        after.cards.append(card(QStringLiteral("b"), 240));

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QVERIFY(update.removeCardIds.isEmpty());
        QCOMPARE(update.upsertCards.size(), 1);
        QCOMPARE(update.upsertCards.constFirst().id, QStringLiteral("b"));
        // 新卡没有旧连线，不需要邻域刷新。
        QVERIFY(update.geometryCardIds.isEmpty());
    }

    void changedCardIsUpsertedAndRefreshesGeometry()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0), card(QStringLiteral("b"), 240)};
        BoardDocument after = before;
        after.cards[1].rect.moveTo(300, 120);

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.upsertCards.size(), 1);
        QCOMPARE(update.upsertCards.constFirst().id, QStringLiteral("b"));
        QCOMPARE(update.upsertCards.constFirst().rect, after.cards.at(1).rect);
        QCOMPARE(update.geometryCardIds, QStringList{QStringLiteral("b")});
    }

    void fixedCardContentChangeDoesNotRefreshGeometry()
    {
        BoardCard fixed = card(QStringLiteral("a"), 0);
        fixed.fixedSize = true;
        BoardDocument before;
        before.cards = {fixed};
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("改字");
        after.cards[0].role = BoardCardRole::Conclusion;
        after.cards[0].writeBack.label = QStringLiteral("已写入 · 决策");

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.upsertCards.size(), 1);
        // 固定尺寸卡的外框没变：正文/角色/徽标都画在框里，连线锚点不必重算。
        QVERIFY(update.geometryCardIds.isEmpty());
        QVERIFY(!update.frameHintsDirty);
    }

    void expandedFixedCardContentChangeStillRefreshesGeometry()
    {
        BoardCard fixed = card(QStringLiteral("a"), 0);
        fixed.fixedSize = true;
        fixed.expanded = true; // 展开态可以高过固定框
        BoardDocument before;
        before.cards = {fixed};
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("展开后比固定框更高的一段正文");

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.geometryCardIds, QStringList{QStringLiteral("a")});
    }

    void autoHeightCardContentChangeRefreshesGeometry()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0)}; // 默认随内容长高
        BoardDocument after = before;
        after.cards[0].text = QStringLiteral("一段会把卡片撑高的长正文");

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.geometryCardIds, QStringList{QStringLiteral("a")});
    }

    void frameTitleChangeDoesNotDirtyHintsButResizeDoes()
    {
        BoardDocument before;
        before.frames = {frame(QStringLiteral("f1"), 0)};
        BoardDocument renamed = before;
        renamed.frames[0].title = QStringLiteral("改名");
        QVERIFY(!boardSceneUpdate(boardDocumentDiff(before, renamed)).frameHintsDirty);

        BoardDocument resized = before;
        resized.frames[0].rect.setWidth(640);
        QVERIFY(boardSceneUpdate(boardDocumentDiff(before, resized)).frameHintsDirty);
    }

    void removedCardIsRemovedNotUpserted()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0), card(QStringLiteral("b"), 240)};
        BoardDocument after;
        after.cards = {card(QStringLiteral("a"), 0)};

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.removeCardIds, QStringList{QStringLiteral("b")});
        QVERIFY(update.upsertCards.isEmpty());
        QVERIFY(update.geometryCardIds.isEmpty());
    }

    void linksAreAddedChangedAndRemoved()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0), card(QStringLiteral("b"), 240),
                        card(QStringLiteral("c"), 480)};
        before.links = {link(QStringLiteral("keep"), QStringLiteral("a"), QStringLiteral("b")),
                        link(QStringLiteral("drop"), QStringLiteral("b"), QStringLiteral("c"))};
        BoardDocument after = before;
        after.links.removeAt(1);
        after.links[0].kind = BoardLinkKind::Causes;
        after.links.append(link(QStringLiteral("new"), QStringLiteral("a"), QStringLiteral("c")));

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.removeLinkIds, QStringList{QStringLiteral("drop")});
        QCOMPARE(update.upsertLinks.size(), 2);
        QCOMPARE(update.upsertLinks.at(0).id, QStringLiteral("keep"));
        QVERIFY(update.upsertLinks.at(0).kind == BoardLinkKind::Causes);
        QCOMPARE(update.upsertLinks.at(1).id, QStringLiteral("new"));
    }

    void framesAreUpsertedAndRemoved()
    {
        BoardDocument before;
        before.frames = {frame(QStringLiteral("f1"), 0), frame(QStringLiteral("f2"), 400)};
        BoardDocument after = before;
        after.frames.removeAt(1);
        after.frames[0].title = QStringLiteral("改名");
        after.frames.append(frame(QStringLiteral("f3"), 800));

        const BoardSceneUpdate update = boardSceneUpdate(boardDocumentDiff(before, after));
        QCOMPARE(update.removeFrameIds, QStringList{QStringLiteral("f2")});
        QCOMPARE(update.upsertFrames.size(), 2);
        QCOMPARE(update.upsertFrames.at(0).id, QStringLiteral("f1"));
        QCOMPARE(update.upsertFrames.at(0).title, QStringLiteral("改名"));
        QCOMPARE(update.upsertFrames.at(1).id, QStringLiteral("f3"));
    }

    void inverseOfRemovalPutsCardAndLinkBack()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0), card(QStringLiteral("b"), 240)};
        before.links = {link(QStringLiteral("ab"), QStringLiteral("a"), QStringLiteral("b"))};
        BoardDocument after;
        after.cards = {card(QStringLiteral("a"), 0)};

        const BoardDocumentPatch removed = boardDocumentDiff(before, after);
        const BoardSceneUpdate undoUpdate = boardSceneUpdate(boardDocumentInverse(removed));
        QVERIFY(undoUpdate.removeCardIds.isEmpty());
        QCOMPARE(undoUpdate.upsertCards.size(), 1);
        QCOMPARE(undoUpdate.upsertCards.constFirst().id, QStringLiteral("b"));
        QCOMPARE(undoUpdate.upsertLinks.size(), 1);
        QCOMPARE(undoUpdate.upsertLinks.constFirst().id, QStringLiteral("ab"));
        // 场景执行顺序是“卡先于线”，测试里也按这个顺序把文档补回去。
        QVERIFY(undoUpdate.geometryCardIds.isEmpty());

        BoardDocument restored = after;
        boardApplyPatch(restored, boardDocumentInverse(removed));
        QCOMPARE(restored.cards.size(), before.cards.size());
        QCOMPARE(restored.links.size(), before.links.size());
    }

    void sceneUpdateMatchesTheDocumentAfterApplyingThePatch()
    {
        BoardDocument before;
        before.cards = {card(QStringLiteral("a"), 0), card(QStringLiteral("b"), 240)};
        before.links = {link(QStringLiteral("ab"), QStringLiteral("a"), QStringLiteral("b"))};
        BoardDocument after = before;
        after.cards[0].rect.moveTo(40, 60);
        after.cards.append(card(QStringLiteral("c"), 480));
        after.links.removeAt(0);
        after.links.append(link(QStringLiteral("bc"), QStringLiteral("b"), QStringLiteral("c")));

        const BoardDocumentPatch patch = boardDocumentDiff(before, after);
        BoardDocument applied = before;
        boardApplyPatch(applied, patch);
        QCOMPARE(applied.cards.size(), after.cards.size());
        QCOMPARE(applied.links.size(), after.links.size());

        const BoardSceneUpdate update = boardSceneUpdate(patch);
        QCOMPARE(update.upsertCards.size(), 2);
        QCOMPARE(update.geometryCardIds, QStringList{QStringLiteral("a")});
        QCOMPARE(update.upsertLinks.size(), 1);
        QCOMPARE(update.upsertLinks.constFirst().id, QStringLiteral("bc"));
        QCOMPARE(update.removeLinkIds, QStringList{QStringLiteral("ab")});
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardSceneUpdateTest)

#include "BoardSceneUpdateTest.moc"
