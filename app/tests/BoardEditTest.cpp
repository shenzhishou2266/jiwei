// 分析板的编辑意图：连带删除、区域归属、连线去重，以及一次选中删除只落一份补丁。
//
// 这里不建窗口、不建场景：`BoardDocument` 是纯值，补丁是纯值。
#include "windows/BoardEdit.h"

#include <QTest>

namespace jiwei
{

namespace
{

BoardFrame frameAt(const QString &id, const QRectF &rect)
{
    BoardFrame frame;
    frame.id = id;
    frame.title = id;
    frame.rect = rect;
    return frame;
}

BoardCard noteAt(const QString &id, const QRectF &rect)
{
    BoardCard card;
    card.id = id;
    card.kind = BoardCardKind::Note;
    card.text = id;
    card.rect = rect;
    return card;
}

} // namespace

class BoardEditTest : public QObject
{
    Q_OBJECT

private slots:
    void addCardAssignsTheFrameByCenter()
    {
        BoardDocument document;
        document.frames.append(frameAt(QStringLiteral("f1"), QRectF(0, 0, 400, 400)));

        const BoardEditResult result =
            boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(100, 100, 200, 100)));

        QVERIFY(result.changed());
        QCOMPARE(document.cards.size(), 1);
        QCOMPARE(document.cards.constFirst().id, QStringLiteral("c1"));
        QCOMPARE(document.cards.constFirst().frameId, QStringLiteral("f1"));
        QCOMPARE(result.patch.cards.size(), 1);
    }

    void addCardOutsideAnyFrameStaysFree()
    {
        BoardDocument document;
        document.frames.append(frameAt(QStringLiteral("f1"), QRectF(0, 0, 100, 100)));

        const BoardEditResult result =
            boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(900, 900, 200, 100)));

        QVERIFY(result.changed());
        QVERIFY(document.cards.constFirst().frameId.isEmpty());
    }

    void addCardRejectsDuplicateId()
    {
        BoardDocument document;
        QVERIFY(boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF())).ok);

        const BoardEditResult result =
            boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(10, 10, 200, 100)));

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("duplicate"));
        QCOMPARE(document.cards.size(), 1);
    }

    void updateCardReplacesInPlace()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100)));

        BoardCard changed = document.cards.constFirst();
        changed.role = BoardCardRole::Conclusion;
        const BoardEditResult result = boardUpdateCard(document, changed);

        QVERIFY(result.changed());
        QCOMPARE(result.patch.cards.size(), 1);
        QVERIFY(document.cards.constFirst().role == BoardCardRole::Conclusion);
    }

    void updateCardTextStyleProducesOneCardPatch()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100)));

        BoardCard styled = document.cards.constFirst();
        styled.textSize = 16;
        styled.textColor = QStringLiteral("#3b82f6");
        styled.textBold = true;
        styled.textItalic = true;
        styled.textAlign = BoardTextAlign::Right;
        const BoardEditResult result = boardUpdateCard(document, styled);

        QVERIFY(result.changed());
        QCOMPARE(result.patch.cards.size(), 1);
        QVERIFY(result.patch.cards.constFirst().before != result.patch.cards.constFirst().after);
        const BoardCard &stored = document.cards.constFirst();
        QCOMPARE(stored.textSize, 16);
        QCOMPARE(stored.textColor, QStringLiteral("#3b82f6"));
        QVERIFY(stored.textBold);
        QVERIFY(stored.textItalic);
        QCOMPARE(static_cast<int>(stored.textAlign), static_cast<int>(BoardTextAlign::Right));
    }

    void updateCardWithoutChangeIsNoChange()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100)));

        const BoardEditResult result = boardUpdateCard(document, document.cards.constFirst());

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("noChange"));
        QVERIFY(result.patch.isEmpty());
    }

    void updateCardReportsMissingId()
    {
        BoardDocument document;
        const BoardEditResult result =
            boardUpdateCard(document, noteAt(QStringLiteral("ghost"), QRectF()));

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("notFound"));
    }

    void deleteCardCascadesItsLinks()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 0, 200, 100)));
        QVERIFY(boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"),
                             BoardLinkKind::Supports)
                    .ok);

        const BoardEditResult result =
            boardDeleteCards(document, QSet<QString>{QStringLiteral("a")});

        QVERIFY(result.changed());
        QCOMPARE(document.cards.size(), 1);
        QVERIFY(document.links.isEmpty());
        // 一份补丁同时带回卡与线：撤销删卡时场景按「先加卡再加线」的顺序恢复。
        QCOMPARE(result.patch.cards.size(), 1);
        QCOMPARE(result.patch.links.size(), 1);
    }

    void deleteLinkIsIdempotentWhenMissing()
    {
        BoardDocument document;
        const BoardEditResult result =
            boardDeleteLinks(document, QSet<QString>{QStringLiteral("ghost")});

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("notFound"));
        QVERIFY(result.patch.isEmpty());
    }

    void addLinkRejectsSelfLoop()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));

        const BoardEditResult result = boardAddLink(document, QStringLiteral("a"),
                                                    QStringLiteral("a"), BoardLinkKind::Causes);

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("selfLink"));
        QVERIFY(document.links.isEmpty());
    }

    void addLinkRejectsDuplicatePairAndKind()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 0, 200, 100)));
        QVERIFY(boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"),
                             BoardLinkKind::Supports)
                    .ok);

        const BoardEditResult again = boardAddLink(document, QStringLiteral("a"),
                                                   QStringLiteral("b"), BoardLinkKind::Supports);
        QVERIFY(!again.ok);
        QCOMPARE(again.reason, QStringLiteral("duplicate"));

        // 另一种关系可以并存。
        QVERIFY(boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"),
                             BoardLinkKind::Refutes)
                    .ok);
        QCOMPARE(document.links.size(), 2);
    }

    void addLinkRejectsMissingEndpoint()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));

        const BoardEditResult result = boardAddLink(document, QStringLiteral("a"),
                                                    QStringLiteral("ghost"),
                                                    BoardLinkKind::Related);

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("notFound"));
    }

    void addLinkCarriesStyledDefaults()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 0, 200, 100)));
        QVERIFY(boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"),
                             BoardLinkKind::Supports, false, false, QStringLiteral("常规"),
                             QStringLiteral("#9ca3af"), 3.2, BoardLinkShape::Straight,
                             QStringLiteral("preset-normal"))
                    .ok);
        const BoardLink &link = document.links.constFirst();
        QVERIFY(!link.showText);
        QCOMPARE(link.text, QStringLiteral("常规"));
        QCOMPARE(link.color, QStringLiteral("#9ca3af"));
        QVERIFY(qAbs(link.width - 3.2) < 0.001);
        QCOMPARE(static_cast<int>(link.shape), static_cast<int>(BoardLinkShape::Straight));
        QCOMPARE(link.presetId, QStringLiteral("preset-normal"));
    }

    void updateLinkShapeProducesOneLinkPatch()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 0, 200, 100)));
        QVERIFY(boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"),
                             BoardLinkKind::Supports)
                    .ok);

        BoardLink edited = document.links.constFirst();
        edited.shape = BoardLinkShape::Manual;
        edited.bend = QPointF(24, -48);
        const BoardEditResult result = boardUpdateLink(document, edited);

        QVERIFY(result.changed());
        QCOMPARE(result.patch.links.size(), 1);
        QCOMPARE(result.patch.cards.size(), 0);
        QCOMPARE(static_cast<int>(document.links.constFirst().shape),
                 static_cast<int>(BoardLinkShape::Manual));
        QCOMPARE(document.links.constFirst().bend, QPointF(24, -48));

        const BoardEditResult again = boardUpdateLink(document, edited);
        QVERIFY(!again.ok);
        QCOMPARE(again.reason, QStringLiteral("noChange"));
        QVERIFY(again.patch.isEmpty());

        BoardLink ghost = edited;
        ghost.id = QStringLiteral("ghost");
        const BoardEditResult missing = boardUpdateLink(document, ghost);
        QVERIFY(!missing.ok);
        QCOMPARE(missing.reason, QStringLiteral("notFound"));
    }

    void updateLinkAppearanceProducesOneLinkPatch()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 0, 200, 100)));
        QVERIFY(boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"),
                             BoardLinkKind::Related, true)
                    .ok);
        QVERIFY(document.links.constFirst().bidirectional);

        BoardLink edited = document.links.constFirst();
        edited.text = QStringLiteral("自定义");
        edited.color = QStringLiteral("#3b82f6");
        edited.width = 3.6;
        edited.bidirectional = false;
        const BoardEditResult result = boardUpdateLink(document, edited);

        QVERIFY(result.changed());
        QCOMPARE(result.patch.links.size(), 1);
        QCOMPARE(document.links.constFirst().text, QStringLiteral("自定义"));
        QCOMPARE(document.links.constFirst().color, QStringLiteral("#3b82f6"));
        QVERIFY(qAbs(document.links.constFirst().width - 3.6) < 0.001);
        QVERIFY(!document.links.constFirst().bidirectional);
    }

    void deleteFrameClearsMembershipButKeepsCards()
    {
        BoardDocument document;
        document.frames.append(frameAt(QStringLiteral("f1"), QRectF(0, 0, 400, 400)));
        boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(100, 100, 200, 100)));
        QCOMPARE(document.cards.constFirst().frameId, QStringLiteral("f1"));

        const BoardEditResult result =
            boardDeleteFrames(document, QSet<QString>{QStringLiteral("f1")});

        QVERIFY(result.changed());
        QVERIFY(document.frames.isEmpty());
        QCOMPARE(document.cards.size(), 1);
        QVERIFY(document.cards.constFirst().frameId.isEmpty());
        QVERIFY(result.affectedCardIds.contains(QStringLiteral("c1")));
    }

    void deleteSelectionRemovesCardsLinksAndFramesInOnePatch()
    {
        BoardDocument document;
        document.frames.append(frameAt(QStringLiteral("f1"), QRectF(0, 0, 800, 800)));
        document.frames.append(frameAt(QStringLiteral("f2"), QRectF(900, 0, 400, 400)));
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(100, 100, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 100, 200, 100)));
        boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"), BoardLinkKind::Supports);

        const BoardEditResult result =
            boardDeleteSelection(document, QSet<QString>{QStringLiteral("a")},
                                 QSet<QString>{}, QSet<QString>{QStringLiteral("f2")});

        QVERIFY(result.changed());
        QCOMPARE(document.cards.size(), 1);
        QVERIFY(document.links.isEmpty());
        QCOMPARE(document.frames.size(), 1);
        // 补丁覆盖三类：卡、线、区域，撤销一次全部回来。
        QCOMPARE(result.patch.cards.size(), 1);
        QCOMPARE(result.patch.links.size(), 1);
        QCOMPARE(result.patch.frames.size(), 1);
    }

    void replaceDocumentProducesOnePatchAcrossKinds()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));

        BoardDocument next;
        next.frames.append(frameAt(QStringLiteral("f1"), QRectF(0, 0, 400, 400)));
        next.cards.append(noteAt(QStringLiteral("b"), QRectF(10, 10, 200, 100)));

        const BoardEditResult result = boardReplaceDocument(document, next);

        QVERIFY(result.changed());
        QCOMPARE(document.cards.size(), 1);
        QCOMPARE(document.cards.constFirst().id, QStringLiteral("b"));
        QCOMPARE(result.patch.cards.size(), 2); // 一张删、一张加
        QCOMPARE(result.patch.frames.size(), 1);
    }

    void replaceWithTheSameDocumentIsNoChange()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(0, 0, 200, 100)));

        const BoardEditResult result = boardReplaceDocument(document, document);

        QVERIFY(!result.ok);
        QCOMPARE(result.reason, QStringLiteral("noChange"));
        QVERIFY(result.patch.isEmpty());
    }

    void deleteSelectionWithoutItemsIsNotAnEdit()
    {
        BoardDocument document;
        const BoardEditResult result = boardDeleteSelection(document, {}, {}, {});

        QVERIFY(!result.ok);
        QVERIFY(result.patch.isEmpty());
    }

    void clearBoardRemovesEverythingButKeepsTheBoardIdentity()
    {
        BoardDocument document;
        document.goalId = QStringLiteral("goal");
        document.viewportCenter = QPointF(120, 80);
        document.zoom = 0.75;
        document.frames.append(frameAt(QStringLiteral("f1"), QRectF(0, 0, 800, 800)));
        boardAddCard(document, noteAt(QStringLiteral("a"), QRectF(100, 100, 200, 100)));
        boardAddCard(document, noteAt(QStringLiteral("b"), QRectF(400, 100, 200, 100)));
        boardAddLink(document, QStringLiteral("a"), QStringLiteral("b"), BoardLinkKind::Supports);

        const BoardEditResult result = boardClearBoard(document);

        QVERIFY(result.changed());
        QVERIFY(document.isEmpty());
        // 板还是同一块板：归属与视角不跟着内容一起清掉。
        QCOMPARE(document.goalId, QStringLiteral("goal"));
        QCOMPARE(document.viewportCenter, QPointF(120, 80));
        QCOMPARE(document.zoom, 0.75);
        // 一份补丁带回三类内容，撤销一次全部回来。
        QCOMPARE(result.patch.cards.size(), 2);
        QCOMPARE(result.patch.links.size(), 1);
        QCOMPARE(result.patch.frames.size(), 1);
        QCOMPARE(result.affectedCardIds.size(), 2);

        const BoardEditResult again = boardClearBoard(document);
        QVERIFY(!again.ok);
        QCOMPARE(again.reason, QStringLiteral("noChange"));
    }

    void clearBoardIsOneUndoStep()
    {
        BoardEdit edit;
        QVERIFY(edit.addCard(noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100))).changed());
        edit.history().clear();

        // 定向补丁自己入栈：不再需要 begin()/finish() 再算一遍差量。
        QVERIFY(edit.clearBoard().changed());
        QVERIFY(edit.document().isEmpty());
        QVERIFY(edit.history().canUndo());

        BoardDocumentPatch applied;
        QVERIFY(edit.history().undo(edit.document(), &applied));
        QCOMPARE(edit.document().cards.size(), 1);
        QCOMPARE(edit.document().cards.constFirst().id, QStringLiteral("c1"));
        QCOMPARE(applied.cards.size(), 1);
    }

    void thePortGetsOnePatchPerChangedEdit()
    {
        BoardEdit edit;
        int applies = 0;
        BoardDocumentPatch seen;
        BoardEditPort port;
        port.apply = [&](const BoardDocumentPatch &patch) {
            ++applies;
            seen = patch;
        };
        edit.setPort(std::move(port));

        // 没有变化（notFound / noChange）不进端口。
        QVERIFY(!edit.updateCard(noteAt(QStringLiteral("ghost"), QRectF())).ok);
        QCOMPARE(applies, 0);

        QVERIFY(edit.addCard(noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100))).changed());
        QCOMPARE(applies, 1);
        QCOMPARE(seen.cards.size(), 1);
        QCOMPARE(edit.document().cards.size(), 1);
    }

    void updateCardDoesNotCopyTheWholeVector()
    {
        BoardDocument document;
        for (int i = 0; i < 200; ++i) {
            document.cards.append(noteAt(QStringLiteral("c%1").arg(i), QRectF(i * 10, 0, 200, 100)));
        }
        const BoardCard *beforeData = document.cards.constData();

        BoardCard changed = document.cards.constFirst();
        changed.text = QStringLiteral("改过");
        QVERIFY(boardUpdateCard(document, changed).changed());

        // 定向补丁不再保留 before 副本：QVector 仍是同一块缓冲区，没有整表 detach。
        QCOMPARE(document.cards.constData(), beforeData);
    }

    void directCardEditKeepsBeforeAndAfterForUndo()
    {
        BoardDocument document;
        boardAddCard(document, noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100)));

        BoardCard changed = document.cards.constFirst();
        changed.role = BoardCardRole::Conclusion;
        const BoardEditResult result = boardUpdateCard(document, changed);

        QVERIFY(result.changed());
        QCOMPARE(result.patch.cards.size(), 1);
        QCOMPARE(static_cast<int>(result.patch.cards.constFirst().before.role),
                 static_cast<int>(BoardCardRole::Note));
        QCOMPARE(static_cast<int>(result.patch.cards.constFirst().after.role),
                 static_cast<int>(BoardCardRole::Conclusion));

        boardApplyPatch(document, boardDocumentInverse(result.patch));
        QCOMPARE(static_cast<int>(document.cards.constFirst().role),
                 static_cast<int>(BoardCardRole::Note));
    }

    void directEditDisarmsAPendingGestureStart()
    {
        BoardEdit edit;
        QVERIFY(edit.addCard(noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100))).changed());
        edit.history().clear();

        // 模拟“手势已经开始、还没结束”时来了一个结构化编辑：定向补丁应替代
        // 这次起点，不能随后再被 finish() 算成第二条历史。
        edit.history().begin(edit.document());
        BoardCard changed = edit.document().cards.constFirst();
        changed.text = QStringLiteral("改过");
        QVERIFY(edit.updateCard(changed).changed());
        QCOMPARE(edit.history().undoCount(), 1);
        QVERIFY(!edit.history().finish(edit.document()));
        QCOMPARE(edit.history().undoCount(), 1);
        QCOMPARE(edit.history().lastUndoCardCount(), 1);
    }

    void updateWithoutHistoryDoesNotEnterTheStack()
    {
        BoardEdit edit;
        QVERIFY(edit.addCard(noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100))).changed());
        edit.history().clear();

        BoardCard changed = edit.document().cards.constFirst();
        changed.writeBack.label = QStringLiteral("已写入 · 决策");
        QVERIFY(edit.updateCardWithoutHistory(changed).changed());
        QVERIFY(!edit.history().canUndo());
        QCOMPARE(edit.document().cards.constFirst().writeBack.label,
                 QStringLiteral("已写入 · 决策"));
    }

    void boardEditOwnsItsDocumentAndHistory()
    {
        BoardEdit edit;
        QVERIFY(edit.document().cards.isEmpty());

        const BoardEditResult result =
            edit.addCard(noteAt(QStringLiteral("c1"), QRectF(0, 0, 200, 100)));
        QVERIFY(result.changed());

        // 同一份文档：成员改完，document() 读得到。
        QCOMPARE(edit.document().cards.size(), 1);
        QCOMPARE(edit.document().cards.constFirst().id, QStringLiteral("c1"));

        // 方向编辑自己落一条补丁；无变化的编辑不落。
        QVERIFY(edit.history().canUndo());
        edit.history().clear();
        edit.updateCard(edit.document().cards.constFirst());
        QVERIFY(!edit.history().canUndo());
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardEditTest)

#include "BoardEditTest.moc"
