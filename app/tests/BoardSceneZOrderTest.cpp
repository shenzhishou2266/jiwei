// 分析板的叠放（2026-11）：区域 < 连线 < 卡片；卡片之间默认同层，
// 获得焦点（点击/选中/正在编辑）的那张抬到所有卡之上，更新卡面不会把它打回底层。
#include "windows/BoardScene.h"

#include <QCoreApplication>
#include <QGraphicsSceneMouseEvent>
#include <QSignalSpy>
#include <QTest>

#include "windows/BoardCardItem.h"
#include "windows/BoardDocumentPatch.h"
#include "windows/BoardLinkItem.h"
#include "windows/BoardSceneUpdate.h"

namespace jiwei
{

namespace
{

BoardCard note(const QString &id, qreal x = 0.0)
{
    BoardCard card;
    card.id = id;
    card.kind = BoardCardKind::Note;
    card.rect = QRectF(x, 0, 220, 80);
    card.text = QStringLiteral("正文");
    return card;
}

BoardDocument documentWith(const QVector<BoardCard> &cards)
{
    BoardDocument document;
    document.cards = cards;
    return document;
}

/// 抬卡现在延到下一拍（避免在鼠标按下分发中途改 z）；测试等那一拍。
void settleSelection()
{
    QCoreApplication::processEvents();
}

/// 把场景的受保护鼠标入口露出来：只验“点一下”这一下，不建 QGraphicsView。
class PressableScene : public BoardScene
{
public:
    using BoardScene::BoardScene;
    using BoardScene::mousePressEvent;
    using BoardScene::mouseReleaseEvent;
};

} // namespace

class BoardSceneZOrderTest : public QObject
{
    Q_OBJECT

private slots:
    void cardsShareTheSameBaseLevel()
    {
        const BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300),
                          note(QStringLiteral("c"), 600)});
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        BoardCardItem *c = scene.cardItem(QStringLiteral("c"));
        QVERIFY(a != nullptr && b != nullptr && c != nullptr);
        QCOMPARE(a->zValue(), b->zValue());
        QCOMPARE(b->zValue(), c->zValue());
        QVERIFY(a->zValue() > 0.0); // 仍在区域(-10)与连线(-5)之上
    }

    /// 场景级事实（候选 06 的最小切口）：几何变只发 geometryChanged(ids)，
    /// 补丁落场景再发 documentApplied(patch)；场景外宿主不必逐个订阅卡/线信号。
    void geometryAndDocumentPatchesEmitSceneFacts()
    {
        BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300)});
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        QSignalSpy geometry(&scene, &BoardScene::geometryChanged);
        QSignalSpy applied(&scene, &BoardScene::documentApplied);

        scene.cardsGeometryChanged(QSet<QString>{QStringLiteral("a")});
        QCOMPARE(geometry.count(), 1);
        QCOMPARE(geometry.takeFirst().at(0).toStringList(), QStringList{QStringLiteral("a")});

        // 筛选隐藏也是“这些卡在屏幕上变了”：整批刷新发一整份 id。
        scene.refreshLinkVisibility();
        QCOMPARE(geometry.count(), 1);
        QCOMPARE(geometry.takeFirst().at(0).toStringList().size(), 2);

        // 补丁：几何卡仍发 geometryChanged，同时有 documentApplied。
        const BoardDocument before = document;
        document.cards[0].rect.translate(8, 8);
        scene.applyDocumentPatch(document, boardDocumentDiff(before, document));
        QCOMPARE(applied.count(), 1);
        QVERIFY(geometry.count() >= 1);

        // 删卡也走同一条事实：宿主据此把贴在已删卡上的东西摘掉。
        const BoardDocument withBoth = document;
        document.cards.removeFirst();
        scene.applyDocumentPatch(document, boardDocumentDiff(withBoth, document));
        QCOMPARE(applied.count(), 2);
        QVERIFY(scene.cardItem(QStringLiteral("a")) == nullptr);
    }

    void linkShapeUpdatesInPlaceAndShowsTheHandle()
    {
        BoardDocument document = documentWith({note(QStringLiteral("a")),
                                               note(QStringLiteral("b"), 300)});
        BoardLink link;
        link.id = QStringLiteral("l");
        link.from = QStringLiteral("a");
        link.to = QStringLiteral("b");
        link.kind = BoardLinkKind::Supports;
        document.links.append(link);

        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardLinkItem *item = scene.linkItem(QStringLiteral("l"));
        QVERIFY(item != nullptr);
        QCOMPARE(static_cast<int>(item->link().shape),
                 static_cast<int>(BoardLinkShape::Curve));

        item->setSelected(true);
        QVERIFY(!item->showsBendHandle());

        const BoardDocument before = document;
        BoardLink edited = item->link();
        edited.shape = BoardLinkShape::Manual;
        edited.bend = QPointF(0, -36);
        document.links[0] = edited;
        scene.applyDocumentPatch(document, boardDocumentDiff(before, document));

        // 原地更新：同一个 item、选中态还在，手柄出现。
        QCOMPARE(scene.linkItem(QStringLiteral("l")), item);
        QVERIFY(item->isSelected());
        QCOMPARE(static_cast<int>(item->link().shape),
                 static_cast<int>(BoardLinkShape::Manual));
        QCOMPARE(item->link().bend, QPointF(0, -36));
        QVERIFY(item->showsBendHandle());
        // 手柄就是手动曲线在 t=0.5 的经过点。
        const QPointF pathMiddle = item->overviewPath().pointAtPercent(0.5);
        QVERIFY((item->bendHandlePos() - pathMiddle).manhattanLength() < 0.01);
    }

    void linkAppearanceUpdatesInPlace()
    {
        BoardDocument document = documentWith({note(QStringLiteral("a")),
                                               note(QStringLiteral("b"), 300)});
        BoardLink link;
        link.id = QStringLiteral("l");
        link.from = QStringLiteral("a");
        link.to = QStringLiteral("b");
        link.kind = BoardLinkKind::Related;
        document.links.append(link);

        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardLinkItem *item = scene.linkItem(QStringLiteral("l"));
        QVERIFY(item != nullptr);
        const QColor defaultColor = item->overviewColor();

        BoardLink edited = item->link();
        edited.text = QStringLiteral("因为");
        edited.color = QStringLiteral("#3b82f6");
        edited.width = 5.0;
        edited.bidirectional = true;
        const BoardDocument before = document;
        document.links[0] = edited;
        scene.applyDocumentPatch(document, boardDocumentDiff(before, document));

        QCOMPARE(scene.linkItem(QStringLiteral("l")), item);
        QCOMPARE(item->link().text, QStringLiteral("因为"));
        QVERIFY(item->overviewColor() != defaultColor);
        QCOMPARE(item->overviewColor(), QColor(0x3b, 0x82, 0xf6));
        QVERIFY(item->link().bidirectional);
        QVERIFY(qAbs(item->link().width - 5.0) < 0.001);
    }

    void selectionRaisesTheFocusedCard()
    {
        const BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300)});
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        QVERIFY(a != nullptr && b != nullptr);
        a->setSelected(true);
        settleSelection();
        QVERIFY(a->zValue() > b->zValue());

        // 焦点换到另一张：后获得焦点的那张在上，前一张回到普通层。
        scene.clearSelection();
        b->setSelected(true);
        settleSelection();
        QVERIFY(b->zValue() > a->zValue());
    }

    void clickingAnAlreadySelectedCardRaisesIt()
    {
        const BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300)});
        PressableScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        QVERIFY(a != nullptr && b != nullptr);

        // a 已选中，但 b 刚刚被抬到最上面（选中态没变，所以没有 selectionChanged）。
        a->setSelected(true);
        settleSelection();
        scene.raiseCardItem(b);
        QVERIFY(b->zValue() > a->zValue());

        // 再点一下已选中的 a：Qt 不会发 selectionChanged，鼠标入口必须自己补抬。
        const QPointF at = a->scenePos() + QPointF(110, 40);
        QGraphicsSceneMouseEvent event(QEvent::GraphicsSceneMousePress);
        event.setScenePos(at);
        event.setPos(at);
        event.setScreenPos(QPoint(10, 10));
        event.setButtonDownScenePos(Qt::LeftButton, at);
        event.setButtonDownScreenPos(Qt::LeftButton, QPoint(10, 10));
        event.setButton(Qt::LeftButton);
        event.setButtons(Qt::LeftButton);
        scene.mousePressEvent(&event);
        // 按下期间不改 z：Qt 正在建立鼠标抓取，这里抬卡会让同一次拖动的后续 move 丢。
        QVERIFY(a->zValue() < b->zValue());

        // z 变化等松手后：释放同一位置，验证“已选中的卡再点一下也置顶”。
        QGraphicsSceneMouseEvent release(QEvent::GraphicsSceneMouseRelease);
        release.setScenePos(at);
        release.setPos(at);
        release.setScreenPos(QPoint(10, 10));
        release.setButton(Qt::LeftButton);
        release.setButtons(Qt::NoButton);
        scene.mouseReleaseEvent(&release);

        QVERIFY(a->zValue() > b->zValue());
    }

    void clearContentsWithASelectedCardIsSafe()
    {
        BoardScene scene(nullptr, QString());
        scene.setDocument(
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300)}));
        scene.cardItem(QStringLiteral("a"))->setSelected(true);
        scene.cardItem(QStringLiteral("b"))->setSelected(true);

        // 窗口析构会先走这一步：clear 删选中项时 selectionChanged 不能再按旧卡表抬卡。
        scene.clearContents();
        QVERIFY(scene.cardItems().isEmpty());
        QVERIFY(scene.frameItems().isEmpty());
        QVERIFY(scene.linkItems().isEmpty());
        QVERIFY(scene.items().isEmpty());
    }

    void removingManyCardsKeepsVectorsAndIndexesConsistent()
    {
        BoardDocument document;
        for (int i = 0; i < 120; ++i) {
            document.cards.append(note(QStringLiteral("c%1").arg(i), i * 240.0));
            if (i > 0) {
                BoardLink link;
                link.id = QStringLiteral("l%1").arg(i);
                link.from = QStringLiteral("c%1").arg(i - 1);
                link.to = QStringLiteral("c%1").arg(i);
                link.kind = BoardLinkKind::Related;
                document.links.append(link);
            }
        }
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        QCOMPARE(scene.cardItems().size(), 120);
        QCOMPARE(scene.linkItems().size(), 119);

        // 选中首尾两张：删除过程中会发 selectionChanged，抬卡不能去碰已删的指针。
        scene.cardItem(QStringLiteral("c0"))->setSelected(true);
        scene.cardItem(QStringLiteral("c119"))->setSelected(true);

        BoardSceneUpdate update;
        for (int i = 0; i < 120; ++i) {
            update.removeCardIds.append(QStringLiteral("c%1").arg(i));
        }
        BoardDocumentPatch patch;
        scene.applyDocumentPatch(document, patch, update);

        QVERIFY(scene.cardItems().isEmpty());
        QVERIFY(scene.linkItems().isEmpty());
        QVERIFY(scene.cardItem(QStringLiteral("c0")) == nullptr);
        QVERIFY(scene.cardItem(QStringLiteral("c119")) == nullptr);
        QVERIFY(scene.debugLinkGraphConsistent());
        // 选中项被删光后补发的那一次 selectionChanged 也不能留下悬空选中。
        QVERIFY(scene.selectedItems().isEmpty());
    }

    void teardownWithASelectedCardIsSafe()
    {
        {
            PressableScene scene(nullptr, QString());
            scene.setDocument(documentWith({note(QStringLiteral("a"))}));
            BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
            QVERIFY(a != nullptr);
            a->setSelected(true);
        }
        QVERIFY(true); // 场景析构时若再发 selectionChanged，不能回去碰已析构的卡片表
    }

    void multiSelectionKeepsRelativeOrder()
    {
        const BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300),
                          note(QStringLiteral("c"), 600)});
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        BoardCardItem *c = scene.cardItem(QStringLiteral("c"));
        QVERIFY(a != nullptr && b != nullptr && c != nullptr);
        a->setSelected(true);
        c->setSelected(true);
        settleSelection();

        // 两张选中的卡都抬到未选中的 b 之上；它们之间只保持当时的前后关系。
        QVERIFY(a->zValue() > b->zValue());
        QVERIFY(c->zValue() > b->zValue());
    }

    void updatingCardKeepsRaisedOrder()
    {
        BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300)});
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        QVERIFY(a != nullptr && b != nullptr);
        a->setSelected(true);
        settleSelection();
        QVERIFY(a->zValue() > b->zValue());

        // 正文/来源就地更新走同一条 updateCardItem：不能把焦点卡重新压回同层。
        BoardDocument before = document;
        document.cards[0].text = QStringLiteral("改过的正文");
        scene.applyDocumentPatch(document, boardDocumentDiff(before, document));

        QVERIFY(scene.cardItem(QStringLiteral("a"))->zValue() > b->zValue());
    }

    void rebuildResetsFocusOrder()
    {
        const BoardDocument document =
            documentWith({note(QStringLiteral("a")), note(QStringLiteral("b"), 300)});
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        QVERIFY(a != nullptr && b != nullptr);
        a->setSelected(true);
        settleSelection();
        QVERIFY(a->zValue() > b->zValue());

        // 整板重建（打开/换模板/换数据目录）后所有卡回到同层：焦点顺序不进板文件。
        scene.setDocument(document);
        BoardCardItem *rebuiltA = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *rebuiltB = scene.cardItem(QStringLiteral("b"));
        QVERIFY(rebuiltA != nullptr && rebuiltB != nullptr);
        QCOMPARE(rebuiltA->zValue(), rebuiltB->zValue());
    }
};

} // namespace jiwei

QTEST_MAIN(jiwei::BoardSceneZOrderTest)
#include "BoardSceneZOrderTest.moc"
