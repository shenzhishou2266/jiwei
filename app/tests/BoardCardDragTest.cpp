// 低缩放下的卡片拖动（2026-11）：鼠标抖几下不能把卡挪走/吸到网格；
// 真正拖过屏幕阈值后必须跟着走。
#include "windows/BoardView.h"

#include <QApplication>
#include <QGraphicsProxyWidget>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalSpy>
#include <QStyleOptionGraphicsItem>
#include <QTest>
#include <QWheelEvent>

#include "windows/BoardCardItem.h"
#include "windows/BoardFrameItem.h"
#include "windows/BoardLinkItem.h"
#include "windows/BoardScene.h"
#include "theme/Theme.h"

namespace jiwei
{

namespace
{

BoardCard note(const QString &id = QStringLiteral("card"), qreal x = 0.0)
{
    BoardCard card;
    card.id = id;
    card.kind = BoardCardKind::Note;
    card.rect = QRectF(x, 0, 220, 80);
    card.fixedSize = true;
    card.text = QStringLiteral("正文");
    return card;
}

QWidget *editorPanel(BoardCardItem *card)
{
    for (QGraphicsItem *child : card->childItems()) {
        if (auto *proxy = qgraphicsitem_cast<QGraphicsProxyWidget *>(child)) {
            return proxy->widget();
        }
    }
    return nullptr;
}

QPushButton *editorButton(BoardCardItem *card, const QString &text)
{
    QWidget *panel = editorPanel(card);
    if (panel == nullptr) {
        return nullptr;
    }
    for (QPushButton *button : panel->findChildren<QPushButton *>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

QColor buttonCenterColor(QPushButton *button)
{
    const QImage image = button->grab().toImage();
    return image.pixelColor(image.width() / 2, image.height() / 2);
}

BoardLink link(const QString &id, const QString &from, const QString &to)
{
    BoardLink value;
    value.id = id;
    value.from = from;
    value.to = to;
    return value;
}

void moveMouse(QWidget *viewport, const QPoint &pos)
{
    QMouseEvent move(QEvent::MouseMove, QPointF(pos),
                     QPointF(viewport->mapToGlobal(pos)), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(viewport, &move);
}

} // namespace

class BoardCardDragTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { m_originalDark = Theme::isDark(); }
    void cleanupTestCase() { Theme::apply(m_originalDark); }

    void restoreViewRestoresCenterAndZoom()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);

        view.restoreView(QPointF(110, 40), 0.25);
        QTest::qWait(20);
        QVERIFY(qAbs(view.transform().m11() - 0.25) < 0.001);
        const QPoint center = view.mapFromScene(QPointF(110, 40));
        const QPoint want = view.viewport()->rect().center();
        QVERIFY2((center - want).manhattanLength() <= 4,
                 qPrintable(QStringLiteral("restore 0.25 center=%1,%2 want=%3,%4")
                                .arg(center.x()).arg(center.y())
                                .arg(want.x()).arg(want.y())));

        view.restoreView(QPointF(300, 200), 1.5);
        QTest::qWait(20);
        QVERIFY(qAbs(view.transform().m11() - 1.5) < 0.001);
        const QPoint center2 = view.mapFromScene(QPointF(300, 200));
        QVERIFY((center2 - view.viewport()->rect().center()).manhattanLength() <= 4);
    }

    void linkBatchingUsesHysteresisAroundTheThreshold()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 300.0)};
        document.links = {link(QStringLiteral("ab"), QStringLiteral("a"), QStringLiteral("b"))};

        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(20);

        // 进入：< 0.34；已经在批量里时，0.35 不再退出（旧口径会在 0.35 翻回去）。
        view.restoreView(QPointF(100, 40), 0.33);
        QVERIFY(scene.linksBatched());
        view.restoreView(QPointF(100, 40), 0.35);
        QVERIFY(scene.linksBatched());
        view.restoreView(QPointF(100, 40), 0.37);
        QVERIFY(!scene.linksBatched());

        // 退出后回到 0.35 不重新进入，掉到 0.33 才再次进入。
        view.restoreView(QPointF(100, 40), 0.35);
        QVERIFY(!scene.linksBatched());
        view.restoreView(QPointF(100, 40), 0.33);
        QVERIFY(scene.linksBatched());
    }

    /// 换主题后旧的整场景/平移快照必须作废，否则拖动背景还在搬上一套配色。
    void themeChangeInvalidatesCachedPanSnapshot()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110, 40);
        QTRY_VERIFY_WITH_TIMEOUT(view.debugIdleSnapshotBuildCount() > 0, 2000);

        const bool wasDark = Theme::isDark();
        const int buildsBefore = view.debugIdleSnapshotBuildCount();
        Theme::apply(!wasDark);
        // 换主题后应当按新配色重新生成低缩放快照（不是继续用旧图）。
        QTRY_VERIFY_WITH_TIMEOUT(view.debugIdleSnapshotBuildCount() > buildsBefore, 2000);
        Theme::apply(wasDark);
        QTest::qWait(120);
    }

    /// 空板单纯点一下（按下→松开，位移 0）不能让视频画面让位；真的拖动了才算手势。
    void emptyBackgroundClickDoesNotStartPanInteraction()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.centerOn(110, 40);
        QTest::qWait(20);

        QSignalSpy nudged(&view, &BoardView::interactionNudged);
        const QPoint blank(20, 20);
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, blank);
        QCOMPARE(nudged.count(), 0);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, blank);
        QCOMPARE(nudged.count(), 0);

        // 真拖动：第一下移动才发信号（视频画面这时才让位）。
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, blank);
        QTest::mouseMove(view.viewport(), QPoint(40, 40));
        QVERIFY(nudged.count() > 0);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(40, 40));
    }

    void lowZoomClickJitterDoesNotMoveTheCard()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110, 40);
        QTest::qWait(20);

        BoardCardItem *card = scene.cardItem(QStringLiteral("card"));
        QVERIFY(card != nullptr);
        const QPointF before = card->pos();
        const QPoint start = view.mapFromScene(card->sceneBoundingRect().center());

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        QVERIFY(card->isSelected());
        moveMouse(view.viewport(), start + QPoint(3, 2));
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, start + QPoint(3, 2));

        QCOMPARE(card->pos(), before);
    }

    void lowZoomRealDragMovesTheCard()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110, 40);
        QTest::qWait(20);

        BoardCardItem *card = scene.cardItem(QStringLiteral("card"));
        QVERIFY(card != nullptr);
        const QPointF before = card->pos();
        const QPoint start = view.mapFromScene(card->sceneBoundingRect().center());
        QVERIFY2(view.viewport()->rect().contains(start), "卡片中心不在视口里");
        QVERIFY2(!view.items(start).isEmpty(), "视口命中列表为空");
        QVERIFY2(scene.itemAt(view.mapToScene(start), QTransform()) == card,
                 "场景命中不是这张卡");
        const QPoint end = start + QPoint(48, 32);

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        QVERIFY2(card->isSelected(), "按下没有选中卡片：命中/平移判定走了别的分支");
        QVERIFY(!view.isPanning());
        // 像真人一样分多拍移动：第一拍只跨过阈值，后面每拍都必须继续跟手。
        QPointF last = card->pos();
        bool movedAfterThreshold = false;
        QString trace;
        for (int step = 1; step <= 12; ++step) {
            const QPoint at = start + (end - start) * step / 12;
            moveMouse(view.viewport(), at);
            QTest::qWait(15);
            const QPointF now = card->pos();
            trace += QStringLiteral("step=%1 pos=%2,%3 moving=%4 started=%5 grabber=%6 "
                                    "snapshot=%7 gesture=%8 panning=%9 selected=%10\n")
                         .arg(step)
                         .arg(now.x())
                         .arg(now.y())
                         .arg(card->debugMoving())
                         .arg(card->debugDragStarted())
                         .arg(scene.mouseGrabberItem() != nullptr ? 1 : 0)
                         .arg(view.debugDragSnapshotActive())
                         .arg(view.debugGestureActive())
                         .arg(view.isPanning())
                         .arg(card->isSelected());
            if (now != last) {
                movedAfterThreshold = true;
            } else if (movedAfterThreshold) {
                QFAIL(qPrintable(QStringLiteral("拖过阈值后又停住了：\n") + trace));
            }
            last = now;
        }
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);

        QVERIFY(card->pos() != before);
    }

    void batchedLinksAreRepaintedLiveDuringDrag()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 400)};
        document.links = {link(QStringLiteral("l"), QStringLiteral("a"), QStringLiteral("b"))};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(200, 40);
        view.viewport()->repaint();
        QTest::qWait(30);
        QVERIFY(scene.linksBatched());
        QGraphicsItem *overlay = scene.linkOverlayItem();
        QVERIFY(overlay != nullptr);

        BoardCardItem *card = scene.cardItem(QStringLiteral("a"));
        QVERIFY(card != nullptr);
        const QPoint start = view.mapFromScene(card->sceneBoundingRect().center());
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        moveMouse(view.viewport(), start + QPoint(40, 30));
        QTest::qWait(40);
        QVERIFY(view.debugDragSnapshotActive());
        QVERIFY2(view.debugDragLiveContains(overlay),
                 "批量连线层不在活 item 列表里：拖动中连线会停在旧位置");
        QVERIFY2(!view.debugDragLiveContains(scene.linkItem(QStringLiteral("l"))),
                 "批量模式下连线 item 不该再进活 item：paintDragLive 会把曲线叠在覆盖层的线上");
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, start + QPoint(40, 30));
    }

    void batchedLinksOnlyDrawWhatIntersectsTheExposedRect()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 300.0),
                          note(QStringLiteral("c"), 4000.0), note(QStringLiteral("d"), 4300.0)};
        document.links = {link(QStringLiteral("ab"), QStringLiteral("a"), QStringLiteral("b")),
                          link(QStringLiteral("cd"), QStringLiteral("c"), QStringLiteral("d"))};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110.0, 40.0);
        QTest::qWait(30);
        QVERIFY(scene.linksBatched());
        QGraphicsItem *overlay = scene.linkOverlayItem();
        QVERIFY(overlay != nullptr);
        QVERIFY(overlay->isVisible());

        scene.debugResetBatchCounters();
        view.viewport()->grab();
        QTest::qWait(30);
        QCOMPARE(scene.debugBatchLinkDrawCount(), 1);
    }

    void batchedLinksOnlyDrawLinksTouchingASmallDirtyRect()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 300.0),
                          note(QStringLiteral("c"), 4000.0), note(QStringLiteral("d"), 4300.0)};
        document.links = {link(QStringLiteral("ab"), QStringLiteral("a"), QStringLiteral("b")),
                          link(QStringLiteral("cd"), QStringLiteral("c"), QStringLiteral("d"))};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        scene.setLinksBatched(true);
        QGraphicsItem *overlay = scene.linkOverlayItem();
        QVERIFY(overlay != nullptr);

        QImage image(320, 120, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        QStyleOptionGraphicsItem option;
        option.exposedRect = QRectF(0, 0, 320, 120);
        option.state = QStyle::State_Enabled;
        scene.debugResetBatchCounters();
        overlay->paint(&painter, &option, nullptr);
        painter.end();
        QCOMPARE(scene.debugBatchLinkDrawCount(), 1);
    }

    void draggingOneCardDoesNotMoveOtherCardsOrItsFrame()
    {
        BoardFrame frame;
        frame.id = QStringLiteral("f");
        frame.rect = QRectF(0, 0, 640, 420);
        BoardDocument document;
        document.frames = {frame};
        BoardCard a = note(QStringLiteral("a"), 30);
        a.frameId = QStringLiteral("f");
        BoardCard b = note(QStringLiteral("b"), 360);
        b.frameId = QStringLiteral("f");
        document.cards = {a, b};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(320, 210);
        QTest::qWait(20);

        BoardCardItem *card = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *other = scene.cardItem(QStringLiteral("b"));
        BoardFrameItem *frameItem = scene.frameItem(QStringLiteral("f"));
        QVERIFY(card != nullptr && other != nullptr && frameItem != nullptr);
        const QPointF cardBefore = card->pos();
        const QPointF otherBefore = other->pos();
        const QPointF frameBefore = frameItem->pos();
        const QPoint start = view.mapFromScene(card->sceneBoundingRect().center());
        const QPoint end = start + QPoint(48, 32);

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        moveMouse(view.viewport(), end);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);

        QVERIFY(card->pos() != cardBefore);
        QCOMPARE(other->pos(), otherBefore);
        QCOMPARE(frameItem->pos(), frameBefore);
    }

    void ctrlClickMultiSelectsAndPlainClickSwitchesSelection()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 320)};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.centerOn(210, 40);
        QTest::qWait(20);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        QVERIFY(a != nullptr && b != nullptr);
        const QPoint atA = view.mapFromScene(a->sceneBoundingRect().center());
        const QPoint atB = view.mapFromScene(b->sceneBoundingRect().center());

        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, atA);
        QVERIFY(a->isSelected());
        QVERIFY(!b->isSelected());

        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::ControlModifier, atB);
        QVERIFY(a->isSelected());
        QVERIFY(b->isSelected());

        // 普通点另一张：只切换选中，不是“加到原来的多选里”。
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, atB);
        QVERIFY(b->isSelected());
        QVERIFY2(!a->isSelected(), "普通点击没有把上一张的选中清掉");
    }

    void multiSelectionDragsTheWholeGroup()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 300)};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(260, 40);
        QTest::qWait(20);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        BoardCardItem *b = scene.cardItem(QStringLiteral("b"));
        QVERIFY(a != nullptr && b != nullptr);
        a->setSelected(true);
        b->setSelected(true);
        QCOMPARE(scene.selectedCardItems().size(), 2);
        const QPointF aBefore = a->pos();
        const QPointF bBefore = b->pos();
        const QPoint start = view.mapFromScene(a->sceneBoundingRect().center());
        const QPoint end = start + QPoint(64, 40);

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        moveMouse(view.viewport(), end);
        QTest::qWait(30);
        QVERIFY(view.debugDragSnapshotActive());
        QVERIFY(view.debugDragLiveContains(a));
        QVERIFY2(view.debugDragLiveContains(b), "多选拖动时第二张卡不在活 item 列表里");
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);

        const QPointF deltaA = a->pos() - aBefore;
        const QPointF deltaB = b->pos() - bBefore;
        QVERIFY(!deltaA.isNull());
        // 整组一起走，相对位置不能被各自的 8px 吸附拆散。
        QCOMPARE(deltaA, deltaB);
        QVERIFY(a->isSelected());
        QVERIFY(b->isSelected());

        // 多选拖动结束后，普通点另一张应该只切换选中，不继续保留整组。
        const QPoint atA = view.mapFromScene(a->sceneBoundingRect().center());
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, atA);
        QVERIFY(a->isSelected());
        QVERIFY2(!b->isSelected(), "多选拖动后普通点击没有清掉整组选中");
    }

    /// 按住拖动时来一份补丁把活 item 删掉：快照必须作废，后续移动/绘制不能碰已释放的 item。
    void documentPatchDropsDragSnapshotBeforeDeletedItemIsPainted()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a")), note(QStringLiteral("b"), 300)};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(210, 40);
        QTest::qWait(20);

        BoardCardItem *a = scene.cardItem(QStringLiteral("a"));
        QVERIFY(a != nullptr);
        const QPoint start = view.mapFromScene(a->sceneBoundingRect().center());
        const QPoint end = start + QPoint(64, 40);

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        moveMouse(view.viewport(), end);
        QTest::qWait(30);
        QVERIFY(view.debugDragSnapshotActive());
        QVERIFY(view.debugDragLiveContains(a));

        // 模拟撤销删卡：文档补丁落场景，快照里的活 item 随之失效。
        BoardDocument after = document;
        after.cards.removeFirst();
        scene.applyDocumentPatch(after, boardDocumentDiff(document, after));
        QVERIFY(scene.cardItem(QStringLiteral("a")) == nullptr);
        QVERIFY(!view.debugDragSnapshotActive());

        // 手还没松：继续移动、抓一帧，再松手。旧实现会在 paintDragLive 里对已释放的
        // item 调 isVisible()/paint()（UAF）；现在快照已作废，这一路只走正常场景绘制。
        moveMouse(view.viewport(), end + QPoint(60, 40));
        QTest::qWait(20);
        view.viewport()->grab();
        QTest::qWait(10);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end + QPoint(60, 40));
        QVERIFY(!view.debugDragSnapshotActive());
    }

    /// 手势中途撤销/重做：卡片与场景的临时手势状态要一起收掉，下一次移动不能跳回旧轨迹。
    void cancelActiveGestureStopsTheCardWhereItIs()
    {
        BoardDocument document;
        document.cards = {note(QStringLiteral("a"))};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110, 40);
        QTest::qWait(20);

        BoardCardItem *card = scene.cardItem(QStringLiteral("a"));
        QVERIFY(card != nullptr);
        const QPoint start = view.mapFromScene(card->sceneBoundingRect().center());
        const QPoint end = start + QPoint(64, 40);

        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        moveMouse(view.viewport(), end);
        QTest::qWait(30);
        QVERIFY(card->debugDragStarted());
        const QPointF afterDrag = card->pos();

        scene.cancelActiveGesture();
        QVERIFY(!card->debugDragStarted());
        QVERIFY(!card->debugMoving());

        // 仍按着鼠标：再移动也不该继续沿旧起点挪卡。
        moveMouse(view.viewport(), end + QPoint(64, 40));
        QTest::qWait(20);
        QCOMPARE(card->pos(), afterDrag);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end + QPoint(64, 40));
    }

    void animationUpdatesDoNotRebuildIdleSnapshot()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110, 40);
        QTest::qWait(20);

        view.debugPreparePanSnapshot();
        // 让 show/内容 bbox 早先排下的 80ms 单次表先落定，再记基线。
        QTest::qWait(250);
        const int before = view.debugIdleSnapshotBuildCount();
        QVERIFY(before >= 1);

        int sceneChanges = 0;
        connect(&scene, &QGraphicsScene::changed, this,
                [&sceneChanges](const QList<QRectF> &) { ++sceneChanges; });

        BoardCardItem *card = scene.cardItem(QStringLiteral("card"));
        QVERIFY(card != nullptr);
        // 20 帧“动画”：只 update()，不改内容。旧判据会在这段时间里反复重抓整场景。
        for (int i = 0; i < 20; ++i) {
            card->update();
            QTest::qWait(10);
        }
        QTest::qWait(250);
        QVERIFY2(sceneChanges > 0, "动画 update 没有产生 scene changed，判据没被真正触发");
        QCOMPARE(view.debugIdleSnapshotBuildCount(), before);

        // 几何真的变了：下一拍必须重抓。
        scene.cardsGeometryChanged(QSet<QString>{QStringLiteral("card")});
        QTest::qWait(400);
        QVERIFY(view.debugIdleSnapshotBuildCount() > before);
    }

    void wheelPanIsCoalescedToFrames()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.resetTransform();
        view.scale(0.25, 0.25);
        view.centerOn(110, 40);
        QTest::qWait(40); // 让低缩放的空闲快照先落定

        view.debugResetPanUpdateCount();
        const QPoint center = view.viewport()->rect().center();
        const QPointF before = view.mapToScene(center);

        // 8 个滚轮事件在同一拍里到达：旧实现会 translate 8 次，各排一整帧。
        for (int i = 0; i < 8; ++i) {
            QWheelEvent wheel(QPointF(center),
                              QPointF(view.viewport()->mapToGlobal(center)), QPoint(),
                              QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(view.viewport(), &wheel);
        }
        QTest::qWait(40);
        QVERIFY2(view.debugPanUpdateCount() <= 3,
                 qPrintable(QStringLiteral("滚轮没有合帧：updates=%1")
                                .arg(view.debugPanUpdateCount())));
        QVERIFY(view.mapToScene(center) != before);
        QVERIFY(view.debugWheelPanning());

        // 停手 160ms 收尾：滚轮会话结束，恢复完整画质。
        QTest::qWait(400);
        QVERIFY(!view.debugWheelPanning());
    }

    void editingCardCanStillBeDraggedFromItsHeader()
    {
        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);

        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);
        view.centerOn(110, 40);
        QTest::qWait(20);

        BoardCardItem *card = scene.cardItem(QStringLiteral("card"));
        QVERIFY(card != nullptr);
        card->setSelected(true);
        card->beginEditing();
        QTest::qWait(20);
        QVERIFY(!card->childItems().isEmpty()); // 编辑器代理已挂上

        const QPointF before = card->pos();
        // 卡头在编辑器代理上方：从那里按下去仍然应该能拖动整张卡。
        const QPoint start = view.mapFromScene(card->scenePos() + QPointF(40, 8));
        const QPoint end = start + QPoint(64, 40);
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        moveMouse(view.viewport(), end);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);

        QVERIFY(card->pos() != before);
        QVERIFY(!card->childItems().isEmpty()); // 拖动不提交/不销毁编辑器
    }

    /// 便签就地编辑器的两颗按钮跟主题走：取消在暗色下不能还是亮色主题的浅灰底，
    /// 悬停 / 焦点状态也不能和静止态混成同一色。两条创建路径（切主题时开着 vs
    /// 暗色下新开）必须得到同一套颜色。
    void editorButtonsFollowTheme()
    {
        Theme::apply(false);

        BoardDocument document;
        document.cards = {note()};
        BoardScene scene(nullptr, QString());
        scene.setDocument(document);
        BoardView view(&scene);
        view.resize(800, 600);
        view.show();
        QTest::qWait(30);

        BoardCardItem *card = scene.cardItem(QStringLiteral("card"));
        QVERIFY(card != nullptr);
        card->setSelected(true);
        card->beginEditing();
        QTest::qWait(20);

        QPushButton *cancel = editorButton(card, QStringLiteral("取消"));
        QPushButton *save = editorButton(card, QStringLiteral("保存"));
        QVERIFY(cancel != nullptr);
        QVERIFY(save != nullptr);

        // 亮色：取消仍是原来的浅灰底（SecondaryBackground 与 HoverColor 同值），保存白字。
        QCOMPARE(buttonCenterColor(cancel), Theme::color(ThemeColor::SecondaryBackground));
        QVERIFY2(save->styleSheet().contains(QStringLiteral("color:white")),
                 qPrintable(save->styleSheet()));
        cancel->setFocus(Qt::MouseFocusReason);
        QCoreApplication::processEvents();
        QCOMPARE(buttonCenterColor(cancel), Theme::color(ThemeColor::SecondaryBackground));
        cancel->clearFocus();

        // 打开着的编辑器直接切到暗色：底与悬停都要重算成暗色主题的角色值。
        Theme::apply(true);
        QTest::qWait(30);
        QCOMPARE(buttonCenterColor(cancel), Theme::color(ThemeColor::SecondaryBackground));
        QVERIFY2(cancel->styleSheet().contains(Theme::color(ThemeColor::SecondaryBackground).name()),
                 qPrintable(cancel->styleSheet()));
        QVERIFY2(cancel->styleSheet().contains(
                     QStringLiteral("QPushButton:hover { background:%1; }")
                         .arg(Theme::color(ThemeColor::HoverColor).name())),
                 qPrintable(cancel->styleSheet()));
        // 暗色下悬停态必须比静止态亮一档（不是同一个颜色）。
        QVERIFY(Theme::color(ThemeColor::HoverColor)
                != Theme::color(ThemeColor::SecondaryBackground));
        // 保存按钮的白字不能被"浅色卡片底 #ffffff"那条换色规则吃掉。
        QVERIFY2(save->styleSheet().contains(QStringLiteral("color:white")),
                 qPrintable(save->styleSheet()));

        cancel->setFocus(Qt::MouseFocusReason);
        QCoreApplication::processEvents();
        QCOMPARE(buttonCenterColor(cancel), Theme::color(ThemeColor::SecondaryBackground));
        cancel->clearFocus();

        // 暗色下新开的编辑器（不是切主题那一刻开着的）也得到同一套颜色。
        card->cancelEditingNow();
        QTest::qWait(20);
        card->beginEditing();
        QTest::qWait(20);
        QPushButton *darkCancel = editorButton(card, QStringLiteral("取消"));
        QVERIFY(darkCancel != nullptr);
        QCOMPARE(buttonCenterColor(darkCancel), Theme::color(ThemeColor::SecondaryBackground));
    }

private:
    bool m_originalDark = false;
};

} // namespace jiwei

QTEST_MAIN(jiwei::BoardCardDragTest)
#include "BoardCardDragTest.moc"
